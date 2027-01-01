#include "pch.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Container/map.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/PathRemovalType.h"
#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @struct AssetImportPipelineInternal
         * @brief `import.stamp` 읽기 · 쓰기 · 대조와 원본 폴더 하나의 일괄 임포트입니다(파일은 병렬로 임포트하고 합치기는 직렬입니다).
         */
        struct AssetImportPipelineInternal
        {
            /**
             * @struct ImportDigest
             * @brief 원본 폴더 하나의 장부(`import.stamp`)입니다. 줄 글의 꼴과 읽기 · 쓰기 · 어긋남 판정이 여기 한 벌이다.
             */
            struct ImportDigest
            {
                /** @brief 스탬프 한 줄과 그 아래 입력 줄들입니다. */
                struct Entry
                {
                    uint64         _sourceHash{ 0 };
                    uint64         _importedHash{ 0 };
                    vector<string> _listInput; ///< 해시에 섞은 입력 파일(원본과 같은 뿌리 기준 · 소문자 · 정렬). 스탬프에는 `@ <경로>` 줄이다
                };

                /** @brief 입력 줄의 머리입니다. 해시 줄은 16진 수로 시작해 겹치지 않고, 이 줄을 모르는 옛 읽기는 해시를 못 읽어 건너뛴다. */
                static constexpr string_view kInputLinePrefix = "@ ";
                /**
                 * @brief 원본 폴더 줄의 머리입니다(머리 줄 바로 아래 한 줄, `< raw/common/models`). 장부는 산출물 곁(도메인의 `resource` · `dev` 폴더)에 있어 자리만으로는 원본 폴더를 되찾지 못한다
                 *        (팩 포함 원본 `common/voice` 는 `raw/` 아래가 아니다) — 장부가 제 원본 폴더 id 를 든다. 입력 역참조가 이 줄로 원본 id 를 짓는다.
                 */
                static constexpr string_view kSourceFolderLinePrefix = "< ";

                AbsolutePath       _path{};           ///< 장부 자리(산출물 곁, `makePath`). 풀지 못하면 빈 경로다
                string             _sourceFolderID{}; ///< 원본 폴더 id(`raw/common/models` · 팩 포함 원본 `common/voice`). 줄이 없는 장부를 읽었으면 빈 글이다
                map<string, Entry> _mapEntry{};       ///< 원본(폴더 기준 상대 경로) → 줄

                /**
                 * @brief 원본 폴더 @p sourceFolderID 의 장부 자리입니다 — 산출물 쪽의 같은 콘텐츠 폴더(`AssetImportRules::makeImportDigestID`, 유니티 ArtifactDB 자리).
                 * @details 장부는 산출물과 함께 커밋되어 새 체크아웃이 다시 굽지 않는다. 원본 폴더 id 를 풀지 못하면 빈 경로다.
                 */
                static AbsolutePath makePath( const AbsolutePath& contentRoot, string_view sourceFolderID, string_view digestFileName )
                {
                    const string digestID = AssetImportRules::makeImportDigestID( sourceFolderID, digestFileName );
                    return digestID.empty() ? AbsolutePath{} : AssetPaths::joinContentPath( contentRoot, digestID );
                }

                /**
                 * @brief 장부 @p path 를 읽습니다. 없거나 머리 줄이 다르면 빈 표입니다(= 모든 원본이 어긋남). @p header 가 비면 머리 줄을 견주지 않는다(입력 역참조). 형식이 아닌 줄은 건너뜁니다.
                 */
                [[nodiscard]] static ImportDigest read( const AbsolutePath& path, string_view header )
                {
                    ImportDigest digest;
                    digest._path = path;
                    string text;
                    if ( FileUtil::readOptionalTextFile( path, text ) != ReadResult::Read )
                        return digest;

                    bool   bHeaderSeen = false;
                    Entry* pLastEntry  = nullptr; // 입력 줄은 바로 앞 해시 줄의 것이다
                    StringUtil::forEachLine( text, [&]( string_view rawLine )
                    {
                        const string_view line = StringUtil::trim( rawLine );
                        if ( bHeaderSeen == false )
                        {
                            bHeaderSeen = true;
                            return header.empty() || line == header; // 머리 줄이 다르면 빈 표
                        }
                        if ( StringUtil::startsWith( line, kSourceFolderLinePrefix ) )
                        {
                            digest._sourceFolderID = string( line.substr( kSourceFolderLinePrefix.size() ) );
                            return true;
                        }
                        if ( StringUtil::startsWith( line, kInputLinePrefix ) )
                        {
                            if ( pLastEntry != nullptr && line.size() > kInputLinePrefix.size() )
                                pLastEntry->_listInput.push_back( string( line.substr( kInputLinePrefix.size() ) ) );
                            return true;
                        }
                        pLastEntry = nullptr;

                        const size_t firstSpace  = line.find( ' ' );
                        const size_t secondSpace = firstSpace == string_view::npos ? string_view::npos : line.find( ' ', firstSpace + 1 );
                        if ( secondSpace == string_view::npos || secondSpace + 1 >= line.size() )
                            return true;

                        Entry      entry;
                        const bool bSourceParsed   = Hash::tryParseText( line.substr( 0, firstSpace ), entry._sourceHash );
                        const bool bImportedParsed = Hash::tryParseText( line.substr( firstSpace + 1, secondSpace - firstSpace - 1 ), entry._importedHash );
                        if ( bSourceParsed && bImportedParsed )
                        {
                            Entry& stored = digest._mapEntry[string( line.substr( secondSpace + 1 ) )];
                            stored        = std::move( entry );
                            pLastEntry    = &stored; // map 의 원소 주소는 뒤 삽입에도 그대로다
                        }
                        return true;
                    } );
                    return digest;
                }

                /** @brief 스탬프 본문입니다(머리 줄 · 원본 폴더 줄 · 원본 줄). 줄은 경로 순이라 같은 테이블은 같은 바이트입니다. */
                [[nodiscard]] string makeText( string_view header ) const
                {
                    StringBuilder<constant::buffer::kMax4096> text;
                    text.appendFormat( "%#\n%#%#\n", header, kSourceFolderLinePrefix, _sourceFolderID );
                    for ( const auto& [relativePath, entry] : _mapEntry )
                    {
                        text.appendFormat( "%# %# %#\n", HexUtil::encodeUint64( entry._sourceHash ), HexUtil::encodeUint64( entry._importedHash ), relativePath );
                        for ( const string& input : entry._listInput )
                        {
                            text.appendFormat( "%#%#\n", kInputLinePrefix, input );
                        }
                    }
                    return text.toString();
                }

                /** @brief 원본 하나가 스탬프와 어긋난 이유입니다. 맞으면 빈 문자열입니다. */
                static string findDriftReason( const Entry* pRecorded, const Entry& current, string_view importedLabel )
                {
                    if ( current._sourceHash == 0 )
                        return "원본을 읽지 못했습니다";
                    StringBuilder<constant::buffer::kMax256> reasonBuilder;
                    if ( current._importedHash == 0 )
                    {
                        reasonBuilder.appendFormat( "%# 가 없습니다", importedLabel );
                        return reasonBuilder.toString();
                    }
                    if ( pRecorded == nullptr )
                        return "스탬프에 없습니다 (임포트된 적이 없습니다)";
                    if ( pRecorded->_sourceHash != current._sourceHash )
                        return "원본이나 규칙이 바뀌었는데 다시 임포트하지 않았습니다";
                    if ( pRecorded->_importedHash != current._importedHash )
                    {
                        reasonBuilder.appendFormat( "%# 가 임포트된 결과와 다릅니다 (손으로 바꿨습니다)", importedLabel );
                        return reasonBuilder.toString();
                    }
                    return {};
                }

                /** @brief 스탬프를 씁니다. 내용이 같으면 쓰지 않습니다 — 맞는 트리에서 임포트를 돌려도 작업 트리가 더러워지지 않습니다. */
                void writeIfChanged( string_view header, AssetImportSummary& inoutSummary ) const
                {
                    const bool bDigestExists = FileUtil::exists( _path );
                    if ( _mapEntry.empty() && bDigestExists == false )
                        return;
                    const string digestText = makeText( header );
                    string       existingText;
                    if ( bDigestExists && FileUtil::readTextFile( _path, existingText ).has_value() )
                    {
                        // 체크아웃이 줄 끝을 CRLF 로 바꿔 둘 수 있으므로 CR 은 빼고 비교한다.
                        VectorUtil::removeValue( existingText, '\r' );
                        if ( existingText == digestText )
                            return;
                    }
                    if ( FileUtil::writeFile( _path, digestText ).has_value() == false )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "스탬프를 쓰지 못했습니다: %#", _path.str() );
                        inoutSummary._listProblem.push_back( problemBuilder.toString() );
                    }
                }
            };

            /**
             * @brief 원본의 입력 @p input 을 기록 줄의 글로 바꿉니다. 파일은 에셋 id(`toImportAssetID` — 원본은 `raw/<도메인>/…`)이고 콘텐츠 뿌리 밖의 파일은 적을 수 없어 뺀다(대조는 해시가 한다). 에셋 참조는 그대로다.
             */
            static vector<string> makeInputPaths( const AbsolutePath& contentRoot, const AssetImportInputList& input )
            {
                vector<string> listPath;
                for ( const string& reference : input._listAssetID )
                {
                    listPath.push_back( PathUtil::normalizePath( reference ).str() );
                }
                for ( const AbsolutePath& file : input._listFile )
                {
                    const string assetID = toImportAssetID( contentRoot, file.str() );
                    if ( assetID.empty() == false )
                        listPath.push_back( PathUtil::normalizePath( assetID ).str() );
                }
                VectorUtil::sortUnique( listPath );
                return listPath;
            }

            /** @brief 경로를 `.../<rawFolderName>` 과 그 아래 상대 경로로 나눕니다. 폴더 이름은 경로 구간 경계에서만 찾습니다. */
            static bool splitRawPath( string_view path, string_view rawFolderName, string& outRawFolder, string& outRelativePath )
            {
                const string      normalized = PathUtil::normalizeSeparators( path );
                const string_view normalizedView{ normalized };
                for ( size_t position = normalizedView.find( rawFolderName ); position != string_view::npos; position = normalizedView.find( rawFolderName, position + 1 ) )
                {
                    const size_t endPosition    = position + rawFolderName.size();
                    const bool   bStartsSegment = position == 0 || normalized[position - 1] == '/';
                    const bool   bEndsSegment   = endPosition + 1 < normalized.size() && normalized[endPosition] == '/';
                    if ( bStartsSegment && bEndsSegment )
                    {
                        outRawFolder    = normalized.substr( 0, endPosition );
                        outRelativePath = normalized.substr( endPosition + 1 );
                        return true;
                    }
                }
                return false;
            }

            /**
             * @brief 원본 폴더 @p folderName 의 원본이 산출물과 같은 폴더에 있으면 true 입니다(정체성 규칙의 팩 포함 줄, 음성).
             * @details 나머지는 원본 도메인(`raw/<도메인>`)에 있다. 규칙에 없는 폴더(테스트 임포터)도 원본 도메인이다.
             */
            static bool isPackedSourceFolder( string_view folderName )
            {
                return ContainerUtil::containsIf( ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules()._listImportedFolder, [folderName]( const AssetImportedFolder& imported )
                { return imported._bPackedSource && string_view{ imported._folder } == folderName; } );
            }

            /** @brief 원본 id @p sourceID 에서 원본 폴더 구간을 찾을 콘텐츠 쪽 자리입니다. 원본 도메인 줄은 `raw/` 를 뗀 자리, 팩 포함 줄은 id 그대로다. 줄과 도메인이 어긋나면 빈 글입니다. */
            static string findSourceContentPart( string_view sourceID, string_view folderName )
            {
                string contentID = AssetIdentityRules::findImportSourceContentID( sourceID );
                if ( isPackedSourceFolder( folderName ) )
                    contentID = contentID.empty() ? string( sourceID ) : string{};
                return contentID;
            }

            /** @brief 콘텐츠 쪽 자리 @p contentID 의 원본 id 입니다 — `findSourceContentPart` 의 짝(원본 도메인 줄은 `raw/` 를 붙이고, 팩 포함 줄은 그대로). */
            static string makeSourceID( string_view contentID, string_view folderName )
            {
                return isPackedSourceFolder( folderName ) ? string( contentID ) : AssetIdentityRules::makeImportSourceID( contentID );
            }

            /** @brief 원본 폴더 @p folderName 의 원본이 사는 종류들입니다. 팩 포함 줄은 에셋이 사는 종류(배포 · 개발 전용)이고 나머지는 임포트 원본이다. */
            static vector<ContentRootType> findSourceTypes( string_view folderName )
            {
                if ( isPackedSourceFolder( folderName ) )
                    return { ContentRootType::Authored, ContentRootType::Development };
                return { ContentRootType::Source };
            }

            /** @brief 콘텐츠 뿌리 @p contentRoot 에 있는 @p listType 종류의 도메인 폴더들입니다(`AssetPaths::collectContentDomains`). */
            static vector<AbsolutePath> collectDomainFolders( const AbsolutePath& contentRoot, const vector<ContentRootType>& listType )
            {
                vector<AbsolutePath> listFolder;
                for ( const string& domain : AssetPaths::collectContentDomains( contentRoot, listType ) )
                {
                    listFolder.push_back( AssetPaths::joinContentPath( contentRoot, domain ) );
                }
                return listFolder;
            }

            /** @brief 디스크 경로 @p path 의 에셋 id(`AssetPaths::toContentAssetID`)를 소문자로 맞춘 글입니다. 스탬프 · 문제 줄 · 범위 표의 열쇠라 대소문자를 접는다. */
            static string toImportAssetID( const AbsolutePath& contentRoot, string_view path ) { return AssetPaths::normalizeAssetID( AssetPaths::toContentAssetID( contentRoot, path ) ); }

            /** @brief 원본 파일 하나의 입력입니다. 준비 단계(직렬)가 채우고, 병렬 구간에서는 읽기만 합니다. */
            struct SourceFile
            {
                AbsolutePath _sourcePath;
                string       _relativePath; ///< 원본 폴더 기준
                string       _assetPath;    ///< 원본 에셋 id(`raw/<도메인>/…`, 팩 포함 원본은 맨 id)
                AbsolutePath _contentRoot;  ///< 결과 · 입력 id 의 기준 콘텐츠 뿌리
                AbsolutePath _importedPath;
                uint64       _byteCount{ 0 };   ///< 원본 크기 — 무거운 원본부터 임포트하는 순서에만 쓴다
                uint32       _folderIndex{ 0 }; ///< 이 원본이 든 `RawFolder` 번호
            };

            /** @brief 원본 폴더 하나의 준비 결과입니다 — 스탬프와, 원본 목록(모든 폴더가 한 목록)에서 이 폴더의 구간. */
            struct RawFolder
            {
                AbsolutePath _path;
                ImportDigest _recorded; ///< 임포트 전에 읽은 장부(자리 · 원본 폴더 id 는 이 폴더의 것이다)

                unordered_map<string, string> _mapImportedOwner; ///< 결과 경로(소문자) → 먼저 나온 원본
                vector<string>                _listProblem;      ///< 준비에서 나온 문제(두 원본이 한 결과에 쓴다)
                unordered_set<string>         _uniqueRejected;   ///< 준비에서 거절한 원본(폴더 기준 상대 경로) — 스탬프 줄을 남기지 않는다
                size_t                        _firstFile{ 0 };
                size_t                        _fileCount{ 0 };
            };

            /** @brief 원본 파일 하나의 결과입니다. 파일마다 자기 칸에만 쓰고, 요약과 스탬프 표에 합치는 일은 파일 순서대로 직렬로 합니다. */
            struct FileResult
            {
                string               _problem;             ///< 비어 있지 않으면 `AssetImportSummary::_listProblem` 에 더할 한 줄
                ImportDigest::Entry  _current;             ///< `_bRecorded` 일 때 스탬프에 쓸 줄
                bool                 _bRecorded{ false };  ///< 맞거나 방금 임포트해 스탬프 표에 넣는다
                bool                 _bImported{ false };  ///< 이번에 임포트했다
                bool                 _bDeferred{ false };  ///< 다른 원본의 결과를 읽는다(`hasOrderDependency`) — 나머지가 모두 끝난 둘째 단계에서 임포트한다
                bool                 _bSkipped{ false };   ///< 취소로 보지 않았다 — 스탬프 줄을 그대로 둔다
                vector<AbsolutePath> _listOverwriteTarget; ///< 덮게 될 제 산출물이 아닌 파일(`collectForeignFiles`) — 있으면 임포트하지 않았다
            };

            /**
             * @brief @p path 가 제 산출물이 아닌 파일(곁 `.meta` 를 든 손 에셋, `AssetIdentityRules::hasOwnIdentity`)이면 true 입니다. 산출물은 원본과 같은 폴더에 있어 손 에셋과 섞인다.
             * @details 모델이 꺼낸 이미지는 텍스처 원본이라 곁 `.meta` 가 있어도 제 산출물이다(`AssetImportPipeline::isExtractedSource`).
             */
            static bool isForeignFile( const AbsolutePath& contentRoot, const AbsolutePath& path )
            {
                return ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules().hasOwnIdentity( path, AssetPaths::toContentAssetID( contentRoot, path.str() ) ) && AssetImportPipeline::isExtractedSource( path ) == false;
            }

            /** @brief 결과 자리 @p importedPath 에 지금 있는 파일(`collectImportedFiles`) 가운데 제 산출물이 아닌 것을 모읍니다. */
            static void collectForeignFiles( const AbsolutePath& contentRoot, const AssetImportPipeline::ISourceImporter& importer, const AbsolutePath& importedPath, vector<AbsolutePath>& outListForeign )
            {
                vector<AbsolutePath> listResult;
                importer.collectImportedFiles( importedPath, listResult );
                for ( AbsolutePath& result : listResult )
                {
                    if ( isForeignFile( contentRoot, result ) )
                        outListForeign.push_back( std::move( result ) );
                }
            }

            /**
             * @class ImportCacheEntry
             * @brief 원본 하나의 DDC 항목입니다. 키 글, 결과 파일을 덩어리로 묶고 푸는 형식, 덩어리 안 이름 규칙이 여기 한 벌이다.
             */
            class ImportCacheEntry
            {
            public:
                ImportCacheEntry( const AssetImportPipeline::ISourceImporter& importer, const DerivedDataCache& derivedDataCache, const SourceFile& file, uint64 sourceHash, uint64 codeDigest )
                    : _importer{ importer }
                    , _derivedDataCache{ derivedDataCache }
                    , _file{ file }
                    , _keyDescription{ makeKeyDescription( sourceHash, codeDigest ) }
                {
                }

                /** @brief DDC 에서 원본 하나의 결과를 찾아 씁니다. 미스 · 못 쓴 것은 false 라 부르는 쪽이 임포트한다. */
                [[nodiscard]] bool restore() const
                {
                    vector<uint8> payload;
                    const uint64  key = Hash::compute( _keyDescription.c_str(), _keyDescription.size(), TextCase::Exact );
                    if ( _derivedDataCache.tryGet( key, _keyDescription, payload ) == false )
                        return false;
                    if ( unpack( payload ) == false )
                    {
                        SW_LOG_WARNING_ID( "AssetImportDigest.CacheEntryNotRestored", "Import: the DDC entry of '%#' could not be written back - imported again", _file._assetPath );
                        return false;
                    }
                    return true;
                }

                /** @brief 방금 임포트한 원본 하나의 결과를 DDC 에 넣습니다. 못 넣어도 임포트는 성공이다(다음 임포트가 다시 넣는다). */
                void store() const
                {
                    vector<uint8> payload;
                    if ( pack( payload ) == false )
                    {
                        SW_LOG_INFO_ID( "AssetImportDigest.CacheEntrySkipped", "Import: '%#' is not stored in the DDC - its results could not be read or lie outside its folder", _file._assetPath );
                        return;
                    }
                    const uint64 key = Hash::compute( _keyDescription.c_str(), _keyDescription.size(), TextCase::Exact );
                    if ( _derivedDataCache.store( key, _keyDescription, payload ) == false )
                        SW_LOG_WARNING_ID( "AssetImportDigest.CacheStoreFailed", "Import: could not store '%#' in the DDC", _file._assetPath );
                }

            private:
                /** @brief DDC 키 서술입니다(`DerivedDataCache` 가 항목 머리에 적어 키 충돌을 미스로 만든다). 원본 해시가 원본 바이트 · 규칙 · 임포터 판 · 대상 형식을 이미 섞는다. */
                [[nodiscard]] string makeKeyDescription( uint64 sourceHash, uint64 codeDigest ) const
                {
                    string text( "import=" );
                    text.append( _importer.getDigestHeader() ).append( "\ncode=" ).append( HexUtil::encodeUint64( codeDigest ) ).append( "\nsource=" ).append( HexUtil::encodeUint64( sourceHash ) );
                    if ( _importer.isImportedPathEmbedded() )
                        text.append( "\npath=" ).append( _file._assetPath );
                    else
                        text.append( "\nnames=stem" ); // 덩어리의 이름이 원본 줄기를 뺀 꼴이다 — 줄기를 박아 넣던 옛 항목은 미스가 된다
                    text.push_back( '\n' );
                    return text;
                }

                /** @brief 결과 파일 이름의 원본 줄기(`<폴더>/x.dds` 의 `x`)입니다. 경로가 박히지 않는 종류는 키가 내용만이라 같은 바이트의 다른 원본이 한 항목을 받는다 — 이름에서 이것을 빼 두고 받는 원본의 줄기로 다시 붙인다. */
                [[nodiscard]] string makeStem() const
                {
                    if ( _importer.isImportedPathEmbedded() )
                        return {};
                    const string_view name = PathUtil::getFileNamePart( _file._importedPath.str() ); // 이름 나누기는 `/` · `\` 를 함께 본다
                    return string( name.substr( 0, name.find( '.' ) ) );
                }

                /** @brief 결과 이름(@p name, 기준 폴더 뒤)에서 줄기를 `*` 로 바꿉니다. 줄기로 시작하지 않으면(다른 원본 이름의 결과) false — 그 원본은 DDC 에 넣지 않는다. */
                [[nodiscard]] static bool replaceStem( string& inoutName, const string& stem )
                {
                    if ( stem.empty() )
                        return true;
                    const bool bHasStem = StringUtil::startsWith( inoutName, stem ) && inoutName.size() > stem.size() && ( inoutName[stem.size()] == '.' || inoutName[stem.size()] == '/' );
                    if ( bHasStem == false )
                        return false;
                    inoutName.replace( 0, stem.size(), "*" );
                    return true;
                }

                /**
                 * @brief 결과 파일 @p path 의 덩어리 안 이름입니다. 경로가 박히는 종류(`isImportedPathEmbedded`)는 에셋 id, 아니면 결과 파일의 폴더 기준 경로에서 줄기를 `*` 로 바꾼 것입니다.
                 * @return 이름을 지을 수 없으면(콘텐츠 밖 · 결과 폴더 밖 · 다른 줄기) 빈 글입니다.
                 */
                [[nodiscard]] string makeName( const AbsolutePath& path ) const
                {
                    if ( _importer.isImportedPathEmbedded() )
                        return AssetPaths::toContentAssetID( _file._contentRoot, path.str() );
                    string     name;
                    const bool bNamed = PathUtil::tryMakePathUnderRoot( _file._importedPath.getParent().str(), path.str(), name ) && replaceStem( name, makeStem() );
                    if ( bNamed == false )
                        name.clear();
                    return name;
                }

                /** @brief `makeName` 의 짝 — 이름 @p name 의 디스크 자리입니다. 그 종류의 이름 꼴이 아니면(줄기 자리가 없는 옛 항목 · 콘텐츠 도메인이 아닌 id) 빈 경로입니다. */
                [[nodiscard]] AbsolutePath findPath( string_view name ) const
                {
                    if ( _importer.isImportedPathEmbedded() )
                        return AssetPaths::joinContentPath( _file._contentRoot, name );
                    const string stem     = makeStem();
                    const bool   bHasStem = name.front() == '*';
                    if ( bHasStem != ( stem.empty() == false ) )
                        return {};
                    string relative = stem;
                    relative.append( name.substr( bHasStem ? 1 : 0 ) );
                    return _file._importedPath.getParent().join( relative );
                }

                /**
                 * @brief 원본 하나의 결과 파일을 (이름, 바이트) 덩어리로 묶습니다. 이름 순서이고 한 파일은 `<이름>\n<바이트 수 hex16>\n<바이트>` 입니다.
                 * @return 결과가 없거나 못 읽었거나 이름을 지을 수 없는 파일(`makeName`)이 있으면 false 입니다(그 원본은 DDC 에 넣지 않는다).
                 */
                [[nodiscard]] bool pack( vector<uint8>& outPayload ) const
                {
                    vector<AbsolutePath> listPath;
                    _importer.collectImportedFiles( _file._importedPath, listPath );
                    if ( listPath.empty() )
                        return false;
                    VectorUtil::sort( listPath );
                    outPayload.clear();
                    for ( const AbsolutePath& path : listPath )
                    {
                        vector<uint8> bytes;
                        if ( FileUtil::readFile( path, bytes ).has_value() == false )
                            return false;
                        string head = makeName( path );
                        if ( head.empty() )
                            return false;
                        head.push_back( '\n' );
                        HexUtil::appendUint64( head, bytes.size() );
                        head.push_back( '\n' );
                        outPayload.insert( outPayload.end(), head.begin(), head.end() );
                        outPayload.insert( outPayload.end(), bytes.begin(), bytes.end() );
                    }
                    return true;
                }

                /**
                 * @brief `pack` 의 덩어리를 결과 자리에 씁니다. 지금 결과 파일은 먼저 지운다 — 옛 임포트가 남긴 클립이 섞이지 않게.
                 * @details 이름은 신뢰 경계다(공유 층은 다른 머신이 쓴 바이트) — 빈 이름 · 절대 경로 · `..` 구간이 든 이름은 덩어리 전체를 거절한다.
                 */
                [[nodiscard]] bool unpack( const vector<uint8>& payload ) const
                {
                    struct Entry
                    {
                        string _name;
                        size_t _offset{ 0 };
                        size_t _size{ 0 };
                    };
                    vector<Entry>     listEntry;
                    const string_view text = StringUtil::viewBytes( payload );
                    for ( size_t cursor = 0; cursor < text.size(); )
                    {
                        const size_t nameEnd   = text.find( '\n', cursor );
                        const size_t sizeEnd   = nameEnd == string_view::npos ? string_view::npos : text.find( '\n', nameEnd + 1 );
                        uint64       size      = 0;
                        const bool   bSizeRead = sizeEnd != string_view::npos && sizeEnd - nameEnd - 1 == CharUtil::kMaxHexDigitCount &&
                                                 CharUtil::tryParseHexFixed( text.substr( nameEnd + 1, CharUtil::kMaxHexDigitCount ), size );
                        if ( bSizeRead == false || size > text.size() - sizeEnd - 1 )
                            return false;
                        Entry entry;
                        entry._name            = string( text.substr( cursor, nameEnd - cursor ) );
                        entry._offset          = sizeEnd + 1;
                        entry._size            = static_cast<size_t>( size );
                        const bool bUnsafeName = entry._name.empty() || entry._name.front() == '/' || entry._name.find( ':' ) != string::npos || entry._name.find( '\\' ) != string::npos ||
                                                 entry._name == ".." || StringUtil::startsWith( entry._name, "../" ) || entry._name.find( "/../" ) != string::npos;
                        if ( bUnsafeName )
                            return false;
                        cursor = entry._offset + entry._size;
                        listEntry.push_back( std::move( entry ) );
                    }
                    if ( listEntry.empty() )
                        return false;

                    // 앞 판을 저널의 백업으로 옮기고 새 판을 쓴다. 도중에 지거나 죽으면 앞 판으로 되돌린다(`EditorFileTransaction`) — 지운 뒤 하나씩 쓰다 멈추면 반쪽 판이 남았다.
                    EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "restore imported files" };
                    if ( transaction.begin() == false )
                        return false;
                    const auto abandon = [&transaction]
                    {
                        (void)transaction.finish( false ); // 되돌리지 못한 것은 finish 가 알리고 저널이 남아 다음 기동이 다시 한다
                        return false;
                    };
                    vector<AbsolutePath> listOld;
                    _importer.collectImportedFiles( _file._importedPath, listOld );
                    for ( const AbsolutePath& oldPath : listOld )
                    {
                        if ( transaction.remove( oldPath ) == false )
                            return abandon();
                    }
                    for ( const Entry& entry : listEntry )
                    {
                        const AbsolutePath path = findPath( entry._name );
                        if ( path.empty() )
                            return abandon();
                        // 앞 판을 치운 뒤에도 남은 파일은 사람이 둔 것이다. 덮지 않고 임포트로 넘긴다(이름이 겹쳤으면 임포터가 알린다).
                        const string_view bytes = text.substr( entry._offset, entry._size );
                        if ( isForeignFile( _file._contentRoot, path ) || AssetImportPipeline::isExtractedSourceTaken( _file._contentRoot, path, bytes ) )
                            return abandon();
                        if ( transaction.setAside( path ) == false || FileUtil::writeFile( path, bytes ).has_value() == false )
                            return abandon();
                    }
                    for ( const AbsolutePath& oldPath : listOld )
                    {
                        if ( FileUtil::isRegularFile( oldPath ) == false && transaction.remove( AssetMeta::makePath( oldPath ) ) == false )
                            return abandon(); // 새 판이 꺼내지 않은 이미지의 서술
                    }
                    return transaction.finish( true ) == EditorFileTransaction::FinishResult::Committed;
                }

            private:
                const AssetImportPipeline::ISourceImporter& _importer;
                const DerivedDataCache&                     _derivedDataCache;
                const SourceFile&                           _file;
                const string                                _keyDescription; ///< 위 셋 뒤에 선언한다 — 만들 때 그것을 읽는다
            };

            /**
             * @brief 모든 원본 폴더의 파일들을 임포트하는 일입니다. 병렬 구간에서 입력은 읽기만 하고 파일마다 자기 결과 칸(`_pListFileResult[파일 번호]`)에만 씁니다.
             * @details 병렬 단위는 사슬(같은 결과 자리에 쓰는 파일의 묶음, `makeChains`)이라 두 스레드가 한 결과 경로를 쓰거나 지우지 않습니다.
             *          스레드는 원자 카운터에서 사슬을 하나씩 가져옵니다(무거운 원본 하나가 청크 끝을 늦추지 않게 동적으로 나눈다). 임포터 함수는 모두 스레드 안전해야 합니다(`AssetImportPipeline::ISourceImporter`).
             *          단계는 둘이다 — 첫 단계가 다른 원본의 결과를 읽지 않는 파일을 모두 임포트하고, 둘째 단계가 읽는 파일(`hasOrderDependency`)을 임포트한다. 단계 안은 둘 다 병렬이다.
             */
            struct ImportJob
            {
                const AssetImportPipeline::ISourceImporter* _pImporter{ nullptr };
                const vector<RawFolder>*                    _pListFolder{ nullptr };
                const vector<SourceFile>*                   _pListFile{ nullptr };
                const vector<vector<uint32>>*               _pListChain{ nullptr };
                const vector<uint32>*                       _pListRunChain{ nullptr };   ///< 이번 단계에서 돌 사슬 번호
                FileResult*                                 _pListFileResult{ nullptr }; ///< 파일 수만큼
                atomic<uint32>                              _nextSlot{ 0 };              ///< `_pListRunChain` 에서 다음에 가져갈 칸
                WriteMode                                   _mode{ WriteMode::Apply };
                bool                                        _bDependentPhase{ false };     ///< 둘째 단계(미룬 파일만)
                TaskSubsystem*                              _pTaskManager{ nullptr };      ///< 사슬을 나눠 돌 작업 시스템(빌림). nullptr 이면 직렬
                const DerivedDataCache*                     _pDerivedDataCache{ nullptr }; ///< 임포트 전에 찾고 임포트 뒤에 넣는 DDC(빌림). nullptr 이면 쓰지 않는다(CheckOnly)
                const AssetImportControl*                   _pControl{ nullptr };          ///< 취소 · 진행(빌림). nullptr 이면 끝까지 돈다

                /** @brief 원본 하나를 대조하고, 어긋났고 Apply 이면 임포트합니다. 결과는 @p outResult 에만 씁니다. */
                void importFile( const SourceFile& file, FileResult& outResult ) const
                {
                    ImportDigest::Entry  current;
                    AssetImportInputList input;
                    current._sourceHash = _pImporter->computeSourceHash( file._sourcePath, file._assetPath, input );
                    if ( current._sourceHash == 0 )
                    {
                        // 해시를 못 만든 원본(읽기 · 규칙 · 입력 실패)은 임포트하지 않는다 — 임포트하면 해시 0 이 스탬프에 남아 실행마다 다시 임포트하고 입력도 기록되지 않는다. 까닭은 임포터가 로그로 남겼다.
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "%#: %#", file._assetPath, ImportDigest::findDriftReason( nullptr, current, _pImporter->getImportedLabel() ) );
                        outResult._problem = problemBuilder.toString();
                        return;
                    }
                    current._importedHash = _pImporter->computeImportedHash( file._importedPath );
                    current._listInput    = makeInputPaths( file._contentRoot, input );

                    const map<string, ImportDigest::Entry>& mapRecorded = ( *_pListFolder )[file._folderIndex]._recorded._mapEntry;
                    const auto                              itRecorded  = mapRecorded.find( file._relativePath );
                    const string                            reason      = ImportDigest::findDriftReason( itRecorded != mapRecorded.end() ? &itRecorded->second : nullptr, current, _pImporter->getImportedLabel() );
                    if ( reason.empty() )
                    {
                        outResult._current   = std::move( current );
                        outResult._bRecorded = true;
                        return;
                    }

                    if ( _mode == WriteMode::CheckOnly )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "%#: %#", file._assetPath, reason );
                        outResult._problem = problemBuilder.toString();
                        return;
                    }

                    // 손 에셋을 묻지 않고 덮지 않는다(언리얼 임포트의 덮어쓰기 확인). 덮으라는 답을 받은 쪽이 그 파일을 지우고 다시 임포트한다 — 스탬프 줄이 없어 다시 돈다.
                    collectForeignFiles( file._contentRoot, *_pImporter, file._importedPath, outResult._listOverwriteTarget );
                    if ( outResult._listOverwriteTarget.empty() == false )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "%#: 제 산출물이 아닌 파일 %# 개를 덮게 되어 임포트하지 않았습니다(%# 등) - 명령줄은 py -3 -m Scripts import-assets 가, 에디터는 확인 창이 덮을지 묻습니다", file._assetPath,
                                                     outResult._listOverwriteTarget.size(), AssetPaths::toContentAssetID( file._contentRoot, outResult._listOverwriteTarget.front().str() ) );
                        outResult._problem = problemBuilder.toString();
                        return;
                    }

                    optional<ImportCacheEntry> cacheEntry; // DDC 를 쓰지 않으면 비어 있다
                    bool                       bServedFromCache = false;
                    if ( _pDerivedDataCache != nullptr )
                    {
                        const uint64 codeDigest = _pImporter->findCodeDigest();
                        if ( codeDigest == 0 )
                        {
                            StringBuilder<constant::buffer::kMax512> problemBuilder;
                            problemBuilder.appendFormat( "%#: 임포터 코드 지문이 없습니다 - Config/Build/CookCodeInputs.json 에 임포터를 적습니다", file._assetPath );
                            outResult._problem = problemBuilder.toString();
                            return;
                        }
                        cacheEntry.emplace( *_pImporter, *_pDerivedDataCache, file, current._sourceHash, codeDigest );
                        // 되살린 결과가 다 서지 않았으면(항목에 없는 결과, 예: 모델이 꺼낸 이미지의 `.meta`) 임포트한다. 그대로 두면 실행마다 같은 항목을 풀고도 결과가 비어 있다.
                        bServedFromCache = cacheEntry->restore() && _pImporter->computeImportedHash( file._importedPath ) != 0;
                    }
                    if ( bServedFromCache == false )
                    {
                        if ( _pImporter->importSource( file._sourcePath, file._importedPath, file._assetPath ) == false )
                        {
                            StringBuilder<constant::buffer::kMax512> problemBuilder;
                            problemBuilder.appendFormat( "%#: 임포트하지 못했습니다", file._assetPath );
                            outResult._problem = problemBuilder.toString();
                            return;
                        }
                        // 임포트하는 동안 원본이 바뀌었으면 이 결과는 앞 원본 해시의 것이 아니다 — 적으면 스탬프 · DDC 가 앞 내용의 자리에 새 내용의 결과를 남겨,
                        // 원본을 되돌렸을 때 다른 결과를 "맞다" 로 답한다(유니티도 임포트 뒤 원본 해시를 다시 견준다).
                        AssetImportInputList inputAfter;
                        if ( _pImporter->computeSourceHash( file._sourcePath, file._assetPath, inputAfter ) != current._sourceHash )
                        {
                            StringBuilder<constant::buffer::kMax512> problemBuilder;
                            problemBuilder.appendFormat( "%#: 임포트하는 동안 원본이 바뀌었습니다 - 다음 임포트가 다시 만듭니다", file._assetPath );
                            outResult._problem = problemBuilder.toString();
                            return;
                        }
                        if ( cacheEntry.has_value() )
                            cacheEntry->store();
                    }

                    current._importedHash = _pImporter->computeImportedHash( file._importedPath );
                    outResult._current    = std::move( current );
                    outResult._bRecorded  = true;
                    outResult._bImported  = true;
                }

                /** @brief 사슬 하나의 이번 단계 파일을 파일 순서대로 임포트합니다. 첫 단계는 다른 원본의 결과를 읽는 파일을 둘째 단계로 미룬다(CheckOnly 는 임포트하지 않으므로 미루지 않는다). */
                void importChain( uint32 chainIndex ) const
                {
                    for ( const uint32 fileIndex : ( *_pListChain )[chainIndex] )
                    {
                        const SourceFile& file   = ( *_pListFile )[fileIndex];
                        FileResult&       result = _pListFileResult[fileIndex];
                        if ( _bDependentPhase )
                        {
                            if ( result._bDeferred == false )
                                continue;
                        }
                        else if ( _mode == WriteMode::Apply && _pImporter->hasOrderDependency( file._sourcePath, file._assetPath ) )
                        {
                            result._bDeferred = true;
                            continue;
                        }
                        if ( _pControl != nullptr && _pControl->isCanceled() )
                        {
                            result._bSkipped = true;
                            continue;
                        }
                        importFile( file, result );
                        if ( _pControl != nullptr )
                            _pControl->recordFinished();
                    }
                }

                /** @brief `_pListRunChain` 의 사슬을 다 떨어질 때까지 가져와 임포트합니다. 구간 인자는 쓰지 않습니다(어느 스레드가 몇 번 불리든 사슬은 한 번씩만 돕니다). */
                void flushPending( [[maybe_unused]] uint32 start, [[maybe_unused]] uint32 end )
                {
                    const uint32 slotCount = static_cast<uint32>( _pListRunChain->size() );
                    for ( ;; )
                    {
                        const uint32 slot = _nextSlot.fetch_add( 1, std::memory_order_relaxed );
                        if ( slot >= slotCount )
                            return;
                        importChain( ( *_pListRunChain )[slot] );
                    }
                }

                /**
                 * @brief @p listRunChain 의 사슬을 임포트합니다. 작업 시스템이 있으면 워커와 나눠 돌고, 아니면 이 스레드가 목록 순서대로 돕니다(결과는 같다).
                 * @details 텍스처 임포트의 밴드 압축(`TextureImporter`)이 이 안에서 다시 `parallelFor` 을 부른다. 기다리는 스레드가 다른 일을 도우므로(`TaskSubsystem::runParallelRange`) 중첩해도 막히지 않는다.
                 *          동시에 열린 원본은 참여자 수(워커 + 1)를 넘지 않는다 — 원본 사이 병렬의 메모리 상한이다.
                 */
                void importChains( const vector<uint32>& listRunChain )
                {
                    _pListRunChain          = &listRunChain;
                    const uint32 chainCount = static_cast<uint32>( listRunChain.size() );
                    _nextSlot.store( 0 );
                    if ( _pTaskManager == nullptr || chainCount <= 1 )
                    {
                        flushPending( 0, chainCount );
                        return;
                    }
                    // 참여자(워커 + 이 스레드)마다 청크 하나라 `flushPending` 이 청크 수만큼 불리고, 먼저 끝난 스레드가 남은 사슬을 이어서 가져간다.
                    const uint32 participantCount = MathUtil::min( chainCount, _pTaskManager->getWorkerCount() + 1 );
                    TaskSubsystem::parallelFor( _pTaskManager, participantCount, ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &ImportJob::flushPending, this ) );
                }

                /** @brief 두 단계를 차례로 돕니다. 사슬은 원본 크기가 큰 것부터 가져간다 — 무거운 원본이 끝에 혼자 남아 워커가 쉬지 않게(LPT 스케줄링). */
                void runPhases()
                {
                    vector<uint32> listRunChain( _pListChain->size() );
                    vector<uint64> listChainBytes( _pListChain->size(), 0 );
                    for ( uint32 chainIndex = 0; chainIndex < static_cast<uint32>( _pListChain->size() ); ++chainIndex )
                    {
                        listRunChain[chainIndex] = chainIndex;
                        for ( const uint32 fileIndex : ( *_pListChain )[chainIndex] )
                        {
                            listChainBytes[chainIndex] += ( *_pListFile )[fileIndex]._byteCount;
                        }
                    }
                    const auto isHeavier = [&listChainBytes]( uint32 lhs, uint32 rhs )
                    { return listChainBytes[lhs] != listChainBytes[rhs] ? listChainBytes[lhs] > listChainBytes[rhs] : lhs < rhs; };
                    VectorUtil::sort( listRunChain, isHeavier );
                    importChains( listRunChain );

                    const auto hasNoDeferred = [this]( uint32 chainIndex )
                    {
                        for ( const uint32 fileIndex : ( *_pListChain )[chainIndex] )
                        {
                            if ( _pListFileResult[fileIndex]._bDeferred )
                                return false;
                        }
                        return true;
                    };
                    VectorUtil::removeIf( listRunChain, hasNoDeferred );
                    _bDependentPhase = true;
                    importChains( listRunChain );
                }
            };

            /**
             * @brief 같은 자리에 쓰는 원본들을 한 사슬로 묶어 @p outListChain 에 담습니다. 사슬 안은 파일 순서이고 사슬은 첫 파일 순서입니다.
             * @details 한 원본의 임포트는 자기 결과 파일과 같은 이름의 옆 폴더를 지우고 다시 씁니다. 그래서 확장자만 다른 결과를 쓰거나(`x.png` → `x.heightfield` · `x_splat.png` → `x.layerweights`),
             *          한 쪽의 자리가 다른 쪽의 옆 폴더 아래이면(`x.glb` 의 `x/` 아래 `x/y.glb` 의 `y.mesh`) 병렬로 돌리면 서로 지우고 씁니다. 그 원본들을 한 사슬로 묶는다.
             */
            static void makeChains( const vector<SourceFile>& listFile, vector<vector<uint32>>& outListChain )
            {
                outListChain.clear();
                vector<string>        listKey;
                unordered_set<string> uniqueKey;
                for ( const SourceFile& file : listFile )
                {
                    listKey.push_back( EditorFileTransaction::makeStemKey( file._importedPath.str() ) );
                    if ( listKey.back().empty() == false )
                        uniqueKey.insert( listKey.back() );
                }

                unordered_map<string, uint32> mapRootToChain;
                for ( uint32 fileIndex = 0; fileIndex < static_cast<uint32>( listFile.size() ); ++fileIndex )
                {
                    const string& key = listKey[fileIndex];
                    if ( key.empty() )
                    {
                        outListChain.push_back( vector<uint32>{ fileIndex } );
                        continue;
                    }

                    // 가장 바깥의 조상 자리(경로 구간 경계)가 사슬의 뿌리다.
                    string root = key;
                    PathRules::forEachAncestorFolder( key, [&uniqueKey, &root]( string_view parent )
                    {
                        if ( ContainerUtil::contains( uniqueKey, parent ) )
                            root = string( parent ); // 가까운 조상부터 걸으니 마지막에 찾은 것이 가장 바깥이다
                    } );

                    const auto itChain = mapRootToChain.find( root );
                    if ( itChain == mapRootToChain.end() )
                    {
                        mapRootToChain.emplace( root, static_cast<uint32>( outListChain.size() ) );
                        outListChain.push_back( vector<uint32>{ fileIndex } );
                    }
                    else
                    {
                        outListChain[itChain->second].push_back( fileIndex );
                    }
                }
            }

            /** @brief 원본 폴더 하나(파일 @p listContentFile)의 스탬프를 읽고 임포트할 원본을 @p inoutListFile 끝에 더합니다(직렬 준비). @p pScope 밖의 원본은 읽지도 해시하지도 않는다. */
            static void collectRawFolder( const AbsolutePath& contentRoot, const AbsolutePath& rawFolder, const vector<EditorContentScan::File>& listContentFile, const AssetImportPipeline::ISourceImporter& importer,
                                          const unordered_set<string>* pScope, vector<RawFolder>& inoutListFolder, vector<SourceFile>& inoutListFile )
            {
                RawFolder folder;
                folder._path                     = rawFolder;
                folder._firstFile                = inoutListFile.size();
                const string sourceFolderID      = toImportAssetID( contentRoot, rawFolder.str() );
                folder._recorded                 = ImportDigest::read( ImportDigest::makePath( contentRoot, sourceFolderID, importer.getDigestFileName() ), importer.getDigestHeader() );
                folder._recorded._sourceFolderID = sourceFolderID; // 장부에 적힌 글이 아니라 지금 폴더의 id 로 다시 쓴다(장부가 없거나 머리 줄이 다르면 읽은 글이 비어 있다)
                if ( folder._recorded._path.empty() )
                {
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "%#: 원본 폴더의 장부 자리를 풀지 못했습니다", rawFolder.str() );
                    folder._listProblem.push_back( problemBuilder.toString() );
                }

                unordered_map<string, uint64> mapByteCount;
                vector<AbsolutePath>          listPath;
                for ( const EditorContentScan::File& contentFile : listContentFile )
                {
                    listPath.push_back( FileUtil::toDiskPath( contentFile._path ) );
                    mapByteCount.emplace( listPath.back().str(), contentFile._fileStat._sizeBytes );
                }
                AssetSourceLocator::collectStoredSources( rawFolder, listPath );
                VectorUtil::sort( listPath );

                for ( const AbsolutePath& path : listPath )
                {
                    SourceFile file;
                    file._sourcePath           = path;
                    file._assetPath            = toImportAssetID( contentRoot, path.str() );
                    const bool bSkipSourceFile = importer.isSourceFile( file._sourcePath.str() ) == false || file._sourcePath.str().size() <= rawFolder.str().size() + 1 || file._assetPath.empty();
                    if ( bSkipSourceFile )
                        continue;

                    file._relativePath = file._sourcePath.str().substr( rawFolder.str().size() + 1 );
                    file._contentRoot  = contentRoot;
                    file._importedPath = importer.makeImportedPath( contentRoot, file._sourcePath );
                    file._folderIndex  = static_cast<uint32>( inoutListFolder.size() );
                    const auto itBytes = mapByteCount.find( file._sourcePath.str() );
                    file._byteCount    = itBytes != mapByteCount.end() ? itBytes->second : 0; // 저장소 주소만 적은 원본은 크기를 모른다 — 순서에만 쓰는 값이다
                    // 두 원본이 한 결과에 쓰면(`a.jpg` · `a.png` → `a.dds`) 돌 때마다 서로 덮어 둘 다 영원히 어긋난다 — 뒤의 것을 문제로 알리고 임포트하지 않는다.
                    const auto owner       = folder._mapImportedOwner.emplace( PathUtil::normalizePath( file._importedPath.str() ).str(), file._assetPath );
                    const bool bOutOfScope = pScope != nullptr && ContainerUtil::contains( *pScope, PathUtil::normalizePath( file._assetPath ).str() ) == false;
                    if ( bOutOfScope )
                        continue;
                    if ( file._importedPath.empty() == false && owner.second == false )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "%#: '%#' 와 같은 결과에 씁니다 - 이름을 바꾸거나 하나를 지웁니다", file._assetPath, owner.first->second );
                        folder._listProblem.push_back( problemBuilder.toString() );
                        folder._uniqueRejected.insert( file._relativePath );
                        continue;
                    }
                    inoutListFile.push_back( std::move( file ) );
                }
                folder._fileCount = inoutListFile.size() - folder._firstFile;
                inoutListFolder.push_back( std::move( folder ) );
            }

            /**
             * @brief 원본 하나의 `.meta` 산출물 표(`AssetMeta::_listOutput`)를 그 결과 파일(`collectImportedFiles`)에 맞춥니다. 맞지 않으면 Apply 는 고친 글을 대기 줄로 모으고(`_listPendingMeta`) CheckOnly 는 문제로 낸다.
             * @details 유니티가 임포트마다 `.meta` 의 하위 에셋 표를 고쳐 쓰는 자리다. 줄 이름은 정체성 규칙의 산출물 이름(`AssetIdentityRules::collectImportedSources` 가 이 원본으로 푸는 것)이고,
             *          있던 이름은 그 GUID 를 그대로, 새 이름은 원본 GUID 와 이름에서 만든다(`AssetGUID::fromName`) — 다시 임포트해도 · 다른 PC 에서 처음 임포트해도 같은 GUID 다.
             *          결과에서 사라진 이름의 줄은 지운다. 곁에 `.meta` 가 없는 원본은 정체성이 없다(`asset-ids` 가 알린다) — 표를 만들지 않는다.
             *          결과에 정체성이 없는 임포터(텍스처 형식 변형 `a.astc.dds`)는 표의 주인이 아니다 — 맞추면 같은 원본의 다른 임포터가 적은 줄(`.dds`)을 지운다.
             */
            static void syncOutputTable( const AbsolutePath& contentRoot, const SourceFile& file, const AssetImportPipeline::ISourceImporter& importer, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                const AssetIdentityRules& rules = ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules();
                if ( rules.classify( AssetPaths::toContentAssetID( contentRoot, file._importedPath.str() ) ) == AssetIdentityType::Skipped )
                    return;
                const AbsolutePath metaPath = AssetMeta::makePath( file._sourcePath );
                string             metaText;
                if ( FileUtil::readOptionalTextFile( metaPath, metaText ) != ReadResult::Read )
                    return;
                AssetMeta                                meta;
                const optional<AssetGUID>                sourceGUID = meta.parseXML( metaText, AssetMeta::makePath( file._assetPath ) );
                StringBuilder<constant::buffer::kMax512> problemBuilder;
                if ( sourceGUID.has_value() == false )
                {
                    problemBuilder.appendFormat( "%#: 원본 .meta 를 읽지 못해 산출물 표를 맞추지 못했습니다", file._assetPath );
                    inoutSummary._listProblem.push_back( problemBuilder.toString() );
                    return;
                }
                const AssetIDKey     sourceKey{ PathUtil::normalizeSeparators( file._assetPath ) };
                vector<AbsolutePath> listImported;
                importer.collectImportedFiles( file._importedPath, listImported );
                vector<string>                             listName;
                vector<AssetIdentityRules::ImportedSource> listSource;
                for ( const AbsolutePath& importedPath : listImported )
                {
                    // 산출물 id 는 원본과 같은 콘텐츠 경로다(모델이 꺼낸 이미지는 원본 도메인에 있고 제 서술이 있어 표에 들지 않는다).
                    const string outputID = AssetPaths::toContentAssetID( contentRoot, importedPath.str() );
                    if ( outputID.empty() )
                        continue;
                    listSource.clear();
                    rules.collectImportedSources( outputID, listSource );
                    for ( const AssetIdentityRules::ImportedSource& source : listSource )
                    {
                        if ( AssetIDKey( source._sourceID ) != sourceKey )
                            continue;
                        listName.push_back( source._outputName );
                        break;
                    }
                }
                VectorUtil::sortUnique( listName );
                vector<AssetImportOutput> listOutput;
                listOutput.reserve( listName.size() );
                for ( const string& name : listName )
                {
                    listOutput.push_back( AssetImportOutput{ name, meta.findOutputGUID( name )->toString() } ); // 원본 GUID 를 읽었으니 늘 있다(있던 줄 또는 원본 GUID + 이름)
                }
                if ( listOutput == meta._listOutput )
                    return;
                if ( mode == WriteMode::CheckOnly )
                {
                    problemBuilder.appendFormat( "%#: 원본 .meta 의 산출물 표가 결과와 다릅니다(%# 줄, 결과 %# 개) - App --import-* 를 돌려 표를 쓰고 커밋합니다", file._assetPath,
                                                 meta._listOutput.size(), listOutput.size() );
                    inoutSummary._listProblem.push_back( problemBuilder.toString() );
                    return;
                }
                meta._listOutput = std::move( listOutput );
                inoutSummary._listPendingMeta.push_back( AssetImportSummary::MetaPendingWrite{ metaPath, file._assetPath, std::move( metaText ), meta.toXML() } );
            }

            /**
             * @brief 원본 폴더 하나의 결과를 요약에 합치고, Apply 이면 사라진 원본의 결과를 지우고 스탬프를 다시 씁니다(직렬, 파일 순서).
             * @details 스탬프는 쓰기 직전에 다시 읽어 이번에 본 줄만 바꾼다 — 그 사이 다른 실행(에디터 핫 리로드와 `App --import-*`)이 적은 줄을 지우지 않는다. 지워져도 다음 임포트가 DDC 에서 되살리므로
             *          파일 잠금은 두지 않는다.
             */
            static void mergeRawFolder( const AbsolutePath& contentRoot, const RawFolder& folder, const vector<SourceFile>& listFile, const vector<FileResult>& listFileResult, const AssetImportPipeline::ISourceImporter& importer,
                                        WriteMode mode, const unordered_set<string>* pScope, AssetImportSummary& inoutSummary )
            {
                const AbsolutePath& rawFolder = folder._path;
                inoutSummary._sourceCount += static_cast<uint32>( folder._listProblem.size() );
                inoutSummary._listProblem.insert( inoutSummary._listProblem.end(), folder._listProblem.begin(), folder._listProblem.end() );

                ImportDigest          current{ folder._recorded._path, folder._recorded._sourceFolderID, {} };
                unordered_set<string> uniqueChecked = folder._uniqueRejected; // 이번에 판정한 원본 — 이 줄들은 판정대로 바꾼다
                for ( size_t fileIndex = folder._firstFile; fileIndex < folder._firstFile + folder._fileCount; ++fileIndex )
                {
                    const FileResult& fileResult = listFileResult[fileIndex];
                    ++inoutSummary._sourceCount;
                    if ( fileResult._bSkipped )
                    {
                        inoutSummary._listSkippedPath.push_back( listFile[fileIndex]._assetPath );
                        continue;
                    }
                    uniqueChecked.insert( listFile[fileIndex]._relativePath );
                    if ( fileResult._problem.empty() == false )
                        inoutSummary._listProblem.push_back( fileResult._problem );
                    if ( fileResult._listOverwriteTarget.empty() == false )
                        inoutSummary._listOverwriteRefused.push_back( AssetImportSummary::OverwriteRefusal{ listFile[fileIndex]._assetPath, fileResult._listOverwriteTarget } );
                    if ( fileResult._bRecorded )
                    {
                        current._mapEntry[listFile[fileIndex]._relativePath] = fileResult._current;
                        syncOutputTable( contentRoot, listFile[fileIndex], importer, mode, inoutSummary ); // 결과가 맞는 원본 — 방금 임포트했거나 그대로다
                    }
                    if ( fileResult._bImported )
                        ++inoutSummary._importedCount;
                }

                // 이번에 보지 않은 줄 — 범위 밖 · 취소한 원본, 훑은 뒤 다른 실행이 더한 원본. 지우면 다음 전체 대조가 그 원본들을 모두 다시 임포트한다.
                ImportDigest onDisk;
                if ( mode == WriteMode::Apply )
                    onDisk = ImportDigest::read( current._path, importer.getDigestHeader() );
                for ( const auto& [relativePath, entry] : onDisk._mapEntry )
                {
                    const bool bKeep = ContainerUtil::contains( uniqueChecked, relativePath ) == false && ( pScope != nullptr || FileUtil::exists( rawFolder.join( relativePath ) ) );
                    if ( bKeep )
                        current._mapEntry.emplace( relativePath, entry );
                }

                // 원본이 사라진 줄 — 그 결과(임포터가 답한 파일)도 지운다. 남겨 두면 지운 원본을 아직 가리키는 코드 · 데이터가
                // 이 PC 에서만 그려져 숨는다(2026-11-02 — 지운 원본의 `models/nile_city/tree_large.mesh` 를 C++ 표가 계속 읽었다). 옆 폴더 아래에 남은 원본의 자리가 있으면
                // (`x.glb` 를 지웠는데 `x/y.glb` 는 있다) 옆 폴더는 두고 결과 파일만 지운다.
                // 남은 원본의 자리마다 조상 자리를 한 번 색인한다 — 지울 결과마다 남은 원본 전체를 훑으면 지운 수 × 남은 수다. 지울 것이 있을 때만 만든다.
                unordered_set<string> uniqueLiveAncestor;
                bool                  bLiveAncestorBuilt = false;
                for ( const auto& [relativePath, entry] : folder._recorded._mapEntry )
                {
                    const bool bAlreadyChecked = ContainerUtil::contains( current._mapEntry, relativePath ) || ContainerUtil::contains( uniqueChecked, relativePath );
                    if ( pScope != nullptr || bAlreadyChecked )
                        continue;
                    const AbsolutePath sourcePath = rawFolder.join( relativePath );
                    if ( FileUtil::exists( sourcePath ) )
                        continue; // 원본은 있다 — 위에서 어긋남 · 실패로 이미 보고했다
                    if ( mode == WriteMode::CheckOnly )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "%#: 원본이 없는데 스탬프에 남아 있습니다", toImportAssetID( contentRoot, sourcePath.str() ) );
                        inoutSummary._listProblem.push_back( problemBuilder.toString() );
                        continue;
                    }
                    const AbsolutePath importedPath = importer.makeImportedPath( contentRoot, sourcePath );
                    if ( ContainerUtil::contains( folder._mapImportedOwner, PathUtil::normalizePath( importedPath.str() ).str() ) )
                        continue; // 남은 원본이 그 결과의 주인이다(`a.png` 를 지우고 `a.jpg` 를 두었다)
                    if ( bLiveAncestorBuilt == false )
                    {
                        for ( const auto& [importedKey, ownerPath] : folder._mapImportedOwner )
                        {
                            collectStemAncestors( importedKey, uniqueLiveAncestor );
                        }
                        bLiveAncestorBuilt = true;
                    }
                    removeOrphanedResult( contentRoot, importer, importedPath, uniqueLiveAncestor, inoutSummary );
                }

                if ( mode == WriteMode::CheckOnly || current._path.empty() )
                    return; // 자리를 풀지 못한 장부는 준비가 문제로 알렸다
                current.writeIfChanged( importer.getDigestHeader(), inoutSummary );
            }

            /** @brief 남은 원본의 결과 @p importedPath 의 자리(`EditorFileTransaction::makeStemKey`)에서 그 조상 자리(`a/b/c` → `a/b` · `a`)를 모읍니다. */
            static void collectStemAncestors( const string& importedPath, unordered_set<string>& outUniqueAncestor )
            {
                PathRules::forEachAncestorFolder( EditorFileTransaction::makeStemKey( importedPath ), [&outUniqueAncestor]( string_view folder )
                { outUniqueAncestor.insert( string( folder ) ); } );
            }

            /**
             * @brief 원본이 사라진 결과를 지웁니다 — 임포터가 자기 결과라고 답한 파일(`collectImportedFiles`)만 지우고, 비게 된 결과 폴더를 거둡니다. 못 지우면 문제로 남깁니다.
             * @details 이름이 같다고 옆 폴더를 통째로 지우지 않는다 — 텍스처처럼 옆 폴더를 만들지 않는 종류의 같은 이름 폴더(`textures/rock/`)에는 커밋한 파일이 있을 수 있다.
             *          옆 폴더 아래에 남은 원본의 결과 자리가 있으면
             *          (@p uniqueLiveAncestor — 남은 자리의 조상 `collectStemAncestors`) 옆 폴더 안은 두고 나머지만 지운다.
             */
            static void removeOrphanedResult( const AbsolutePath& contentRoot, const AssetImportPipeline::ISourceImporter& importer, const AbsolutePath& importedPath, const unordered_set<string>& uniqueLiveAncestor,
                                              AssetImportSummary& inoutSummary )
            {
                const string stemKey = EditorFileTransaction::makeStemKey( importedPath.str() );
                if ( stemKey.empty() )
                    return;
                const AbsolutePath sideFolder = importedPath.removeExtension();
                const bool         bSideInUse = ContainerUtil::contains( uniqueLiveAncestor, stemKey );

                vector<AbsolutePath> listResult;
                importer.collectImportedFiles( importedPath, listResult );
                vector<AbsolutePath> listStaleResult;
                for ( const AbsolutePath& result : listResult )
                {
                    // 글 판정으로 된다: 이 판정은 지우지 않고 남길 것을 고를 뿐이고, 지울 목록은 임포터가 결과 경로에서 만든다.
                    const bool bInSideFolder = PathUtil::isPathUnderRoot( sideFolder.str(), PathUtil::normalizeSeparators( result.str() ), RootInclusion::IncludeRoot );
                    // 제 산출물이 아닌 파일(옆 폴더에 둔 손 에셋)은 원본이 사라져도 지우지 않는다 — 임포트가 묻지 않고 덮지 않는 것과 같은 규칙이다.
                    const bool bKept = isForeignFile( contentRoot, result ) || ( bSideInUse && bInSideFolder );
                    if ( bKept )
                        continue;
                    listStaleResult.push_back( result );
                    const AbsolutePath metaPath = AssetMeta::makePath( result ); // 꺼낸 이미지의 서술
                    if ( FileUtil::isRegularFile( metaPath ) )
                        listStaleResult.push_back( metaPath );
                }
                vector<uint8> listStaleRemoved;
                (void)engine::PathRemovalUtil::removePaths( listStaleResult, engine::PathRemovalType::File, listStaleRemoved );
                for ( size_t index = 0; index < listStaleResult.size(); ++index )
                {
                    if ( listStaleRemoved[index] == SW_TRUE )
                        continue;
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "%#: 원본이 사라진 결과를 지우지 못했습니다", listStaleResult[index].str() );
                    inoutSummary._listProblem.push_back( problemBuilder.toString() );
                }

                // 결과 파일의 폴더는 옆 폴더 밖에도 있다(모델의 형식 폴더 · 꺼낸 이미지 폴더). 결과 자리의 폴더 자신은 다른 원본과 함께 쓰므로 두고 본다.
                vector<AbsolutePath> listEmptied{ sideFolder };
                for ( const AbsolutePath& result : listStaleResult )
                {
                    const AbsolutePath parent = result.getParent();
                    const bool         bKnown = PathUtil::isPathUnderRoot( sideFolder.str(), parent.str(), RootInclusion::IncludeRoot ) || parent == importedPath.getParent();
                    if ( bKnown == false )
                        (void)VectorUtil::addUnique( listEmptied, parent );
                }
                for ( const AbsolutePath& folder : listEmptied )
                {
                    vector<AbsolutePath> listRemaining;
                    const bool           bFolder = FileUtil::isFolder( folder );
                    const bool           bEmpty  = bFolder && EditorContentScan::collectFiles( folder, "", listRemaining, ScanDepth::Recursive ) && listRemaining.empty();
                    if ( bEmpty && FileUtil::removeFolder( folder ).has_value() == false )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "%#: 원본이 사라진 결과의 폴더를 지우지 못했습니다", folder.str() );
                        inoutSummary._listProblem.push_back( problemBuilder.toString() );
                    }
                }
                SW_LOG_INFO_ID( "AssetImportDigest.RemovedOrphanedResult", "Removed '%#' - its source is gone", importedPath.str() );
            }

            /** @brief @p pScope 의 원본(에셋 id)이 든 원본 폴더(절대 경로)를 모읍니다. 트리를 훑지 않는다(비용이 바뀐 파일 수에 비례한다). */
            static void collectScopeFolders( const AbsolutePath& contentRoot, const vector<string>& listAssetPath, string_view rawFolderName, vector<AbsolutePath>& outListFolder )
            {
                unordered_set<string> uniqueFolder;
                for ( const string& assetPath : listAssetPath )
                {
                    string rawFolder;
                    string relativePath;
                    if ( splitRawPath( findSourceContentPart( assetPath, rawFolderName ), rawFolderName, rawFolder, relativePath ) == false )
                        continue;
                    const string folderID = makeSourceID( rawFolder, rawFolderName );
                    if ( uniqueFolder.insert( PathUtil::normalizePath( folderID ).str() ).second == false )
                        continue;
                    const AbsolutePath folder = AssetIdentityRules::makeSourceDiskPath( contentRoot, folderID );
                    if ( FileUtil::isFolder( folder ) )
                        outListFolder.push_back( folder );
                }
            }

            /**
             * @brief 원본 폴더들(@p listSourceRoot — `findSourceTypes` 의 도메인 폴더)을 한 번 훑어 원본 폴더마다 파일을 모읍니다(폴더 경로 순). 원본 폴더를 먼저 찾고 다시 훑지 않는다.
             * @details 폴더 구간은 도메인 폴더 아래 상대 경로에서만 찾는다(그 위 디스크 폴더 이름이 `textures` 여도 걸리지 않는다).
             */
            [[nodiscard]] static bool collectRawFolders( const vector<AbsolutePath>& listSourceRoot, string_view rawFolderName, map<string, vector<EditorContentScan::File>>& outMapFolder )
            {
                for ( const AbsolutePath& sourceRoot : listSourceRoot )
                {
                    vector<EditorContentScan::File> listTreeFile;
                    if ( EditorContentScan::collectTreeFiles( sourceRoot, AbsolutePath{}, listTreeFile ) == false )
                        return false;
                    for ( EditorContentScan::File& file : listTreeFile )
                    {
                        string relative;
                        string rawFolder;
                        string relativePath;
                        if ( PathUtil::tryMakePathUnderRoot( sourceRoot.str(), file._path, relative ) && splitRawPath( relative, rawFolderName, rawFolder, relativePath ) )
                            outMapFolder[sourceRoot.join( rawFolder ).str()].push_back( std::move( file ) );
                    }
                }
                return true;
            }

            /**
             * @brief 파일이 하나도 남지 않은 원본 폴더를 장부로 찾아 @p inoutMapFolder 에 빈 파일 목록으로 더합니다(전체 대조만 부른다).
             * @details 장부는 산출물 곁에 있어 원본 트리 훑기(`collectRawFolders`)가 마지막 원본을 지운 폴더를 보지 못한다. 그러면 그 폴더의 결과와 장부 줄이 남는다.
             *          장부의 원본 폴더 줄(`ImportDigest::kSourceFolderLinePrefix`)로 폴더를 되찾는다. 훑기가 이미 찾은 폴더는 파일이 남은 폴더라 더하지 않는다.
             *          원본 폴더(@p listSourceRoot)를 받지 않은 도메인의 장부는 되찾지 않는다 — 되찾으면 모든 줄이 원본이 사라진 줄로 읽혀 커밋한 산출물과 장부를 통째로 지운다.
             */
            static void collectRecordedRawFolders( const AbsolutePath& contentRoot, const vector<AbsolutePath>& listSourceRoot, const AssetImportPipeline::ISourceImporter& importer,
                                                   map<string, vector<EditorContentScan::File>>& inoutMapFolder )
            {
                const string_view    digestFileName = importer.getDigestFileName();
                vector<AbsolutePath> listDigest;
                for ( const AbsolutePath& root : collectDomainFolders( contentRoot, { ContentRootType::Authored, ContentRootType::Development } ) )
                {
                    (void)EditorContentScan::collectFiles( root, PathUtil::getExtension( digestFileName ), listDigest, ScanDepth::Recursive ); // 덜 훑었으면 다음 전체 대조가 거둔다
                }
                unordered_set<string> uniqueScanned;
                for ( const auto& scanned : inoutMapFolder )
                {
                    uniqueScanned.insert( PathUtil::normalizePath( scanned.first ).str() );
                }
                for ( const AbsolutePath& digestPath : listDigest )
                {
                    if ( StringUtil::equals( PathUtil::getFileNamePart( digestPath.str() ), digestFileName, TextCase::IgnoreCase ) == false )
                        continue;
                    const ImportDigest digest = ImportDigest::read( digestPath, importer.getDigestHeader() );
                    if ( digest._mapEntry.empty() || digest._sourceFolderID.empty() )
                        continue;
                    const AbsolutePath rawFolder   = AssetIdentityRules::makeSourceDiskPath( contentRoot, digest._sourceFolderID );
                    const bool         bCheckedOut = ContainerUtil::containsIf( listSourceRoot, [&rawFolder]( const AbsolutePath& sourceRoot )
                    { return PathUtil::isPathUnderRoot( sourceRoot.str(), rawFolder.str(), RootInclusion::ExcludeRoot ); } );
                    if ( bCheckedOut && uniqueScanned.insert( PathUtil::normalizePath( rawFolder.str() ).str() ).second )
                        (void)inoutMapFolder.try_emplace( rawFolder.str() );
                }
            }

            /**
             * @brief 콘텐츠 루트 아래 원본 폴더들을 스탬프와 대조하고, Apply 이면 어긋난 것을 임포트합니다. @p pListScopePath 가 있으면 그 원본(에셋 경로)만 봅니다.
             * @details 단계는 준비(직렬: 폴더마다 스탬프 · 파일 목록, 모든 폴더에 걸친 사슬) → 병렬 임포트(다른 원본의 결과를 읽지 않는 원본, 그 뒤 읽는 원본) → 합치기(직렬, 폴더 · 파일 순서)입니다.
             *          폴더마다 끝을 기다리지 않는다 — 폴더 하나의 무거운 원본이 도는 동안 다른 폴더의 원본이 워커를 채운다.
             *          파일마다 결과가 자기 칸에 담기고 요약 · 스탬프 표는 폴더 · 파일 순서대로만 만들어지므로, 문제 목록의 순서와 스탬프의 내용은 직렬로 돌 때와 같습니다.
             */
            static AssetImportSummary importFolders( const AbsolutePath& contentRoot, const AssetImportPipeline::ISourceImporter& importer, WriteMode mode, const vector<string>* pListScopePath,
                                                     TaskSubsystem* pTaskManager, const DerivedDataCache* pDerivedDataCache, const AssetImportControl* pControl )
            {
                AssetImportSummary                           summary;
                const AbsolutePath                           rootDir = contentRoot.join( {} );
                map<string, vector<EditorContentScan::File>> mapRawFolder;
                unordered_set<string>                        uniqueScope;
                if ( pListScopePath != nullptr )
                {
                    for ( const string& assetPath : *pListScopePath )
                    {
                        uniqueScope.insert( PathUtil::normalizePath( assetPath ).str() );
                    }
                    vector<AbsolutePath> listScopeFolder;
                    collectScopeFolders( rootDir, *pListScopePath, importer.getSourceFolderName(), listScopeFolder );
                    for ( const AbsolutePath& rawFolder : listScopeFolder )
                    {
                        (void)EditorContentScan::collectTreeFiles( rawFolder, AbsolutePath{}, mapRawFolder[rawFolder.str()] ); // 폴더가 있는 것을 방금 보았다 — 도중에 멈춘 목록은 훑기가 알린다
                    }
                }
                else
                {
                    const vector<AbsolutePath> listSourceRoot = collectDomainFolders( rootDir, findSourceTypes( importer.getSourceFolderName() ) );
                    if ( collectRawFolders( listSourceRoot, importer.getSourceFolderName(), mapRawFolder ) == false )
                    {
                        StringBuilder<constant::buffer::kMax512> problemBuilder;
                        problemBuilder.appendFormat( "원본 폴더를 훑지 못했습니다: %#", importer.getSourceFolderName() );
                        summary._listProblem.push_back( problemBuilder.toString() );
                        return summary;
                    }
                    collectRecordedRawFolders( rootDir, listSourceRoot, importer, mapRawFolder );
                }

                const unordered_set<string>* const pScope = pListScopePath != nullptr ? &uniqueScope : nullptr;
                vector<RawFolder>                  listFolder;
                vector<SourceFile>                 listFile;
                for ( const auto& [rawFolder, listContentFile] : mapRawFolder )
                {
                    collectRawFolder( rootDir, FileUtil::toDiskPath( rawFolder ), listContentFile, importer, pScope, listFolder, listFile );
                }

                vector<vector<uint32>> listChain;
                makeChains( listFile, listChain );
                vector<FileResult> listFileResult( listFile.size() );
                ImportJob          job;
                job._pImporter         = &importer;
                job._pListFolder       = &listFolder;
                job._pListFile         = &listFile;
                job._pListChain        = &listChain;
                job._pListFileResult   = listFileResult.data();
                job._mode              = mode;
                job._pTaskManager      = pTaskManager;
                job._pDerivedDataCache = mode == WriteMode::Apply ? pDerivedDataCache : nullptr;
                job._pControl          = pControl;
                job.runPhases();

                for ( const RawFolder& folder : listFolder )
                {
                    mergeRawFolder( rootDir, folder, listFile, listFileResult, importer, mode, pScope, summary );
                    for ( const string& rejectedPath : folder._uniqueRejected )
                    {
                        summary._listSourcePath.push_back( toImportAssetID( rootDir, folder._path.join( rejectedPath ).str() ) );
                    }
                }
                for ( const SourceFile& file : listFile )
                {
                    summary._listSourcePath.push_back( file._assetPath );
                }
                VectorUtil::sort( summary._listSourcePath );
                return summary;
            }

            /**
             * @brief 임포트 기록 파일(산출물 곁의 `import*.stamp`) @p digestPath 에 적힌 (원본, 입력) 짝을 @p outListRecord 에 더합니다. 원본은 장부의 원본 폴더 줄(`< <원본 폴더 id>`) 아래 경로이고,
             *        입력은 적힌 그대로(원본과 같은 뿌리 기준)입니다.
             * @details 머리 줄은 보지 않는다 — 입력 줄(`@ <경로>`)은 머리가 바뀌어도 뜻이 같다. 파일이 없거나 원본 폴더 줄이 없으면 더할 것이 없다.
             */
            static void readRecordedInputs( const AbsolutePath& digestPath, vector<pair<string, string>>& outListRecord )
            {
                const ImportDigest digest = ImportDigest::read( digestPath, {} );
                if ( digest._sourceFolderID.empty() )
                    return; // 원본 폴더 줄이 없는 장부는 원본 id 를 지을 수 없다 — 다음 임포트가 그 줄과 함께 다시 쓴다
                for ( const auto& [relativePath, entry] : digest._mapEntry )
                {
                    if ( entry._listInput.empty() )
                        continue;
                    const string sourceID = AssetPaths::makeAssetID( digest._sourceFolderID, relativePath );
                    for ( const string& input : entry._listInput )
                    {
                        outListRecord.emplace_back( sourceID, input );
                    }
                }
            }

            /**
             * @brief 에셋 id @p assetID 의 자리를 `joinContentPath` · `toContentAssetID` 로 잇고 되돌릴 때 넘기는 콘텐츠 루트입니다 — 작업 도메인(`scratch/…`)은 실행 뿌리(`getScratchFolderPath` 의 부모), 나머지는 `getRootFolderPath`.
             * @details 콘텐츠 루트를 받는 코드(임포트 스탬프 · 임포터)가 콘텐츠 트리가 없는 프로세스에서도 작업 도메인 id 를 다루게 한다.
             */
            static const AbsolutePath& getRootFolderPathFor( const AssetPaths& self, string_view assetID )
            {
                return AssetPaths::isScratchAssetID( assetID ) ? ProcessRoots::get()._run : self.getRootFolderPath();
            }
        };
    } // namespace

    uint64 AssetImportPipeline::ISourceImporter::computeImportedHash( const AbsolutePath& importedPath ) const
    {
        // 읽지 못한 결과는 없는 결과(0)다 — 다시 임포트가 그 자리를 새로 쓰고, 쓰지 못하면 그 실패를 알린다.
        const expected<uint64> primaryHash = AssetImportPipeline::computeFileHash( importedPath );
        const bool             bPrimary    = primaryHash.has_value() && *primaryHash != 0;
        if ( bPrimary == false || hasAllOutputs( importedPath ) == false )
            return 0;
        vector<AbsolutePath> listFile;
        collectImportedFiles( importedPath, listFile );
        VectorUtil::sort( listFile );
        const string folder = importedPath.getParent().str();
        Hasher       hasher{ *primaryHash };
        bool         bMixed = false;
        for ( const AbsolutePath& file : listFile )
        {
            if ( file == importedPath )
                continue;
            // 이름도 섞어 같은 바이트의 파일이 사라지거나 이름이 바뀌어도 어긋나게 한다. 결과 폴더 밖(형식 폴더 · 꺼낸 이미지)은 파일 이름만 섞는다(클론 자리가 달라도 같은 값).
            if ( StringUtil::startsWith( file.str(), folder ) )
                hasher.add( string_view( file.str() ).substr( folder.size() ), TextCase::Exact );
            else
                hasher.add( PathUtil::getFileNamePart( file.str() ), TextCase::Exact );
            const expected<uint64> fileHash = AssetImportPipeline::computeFileHash( file );
            if ( fileHash.has_value() == false )
                return 0; // 결과 한 벌의 어느 파일이든 읽지 못하면 결과가 없는 것으로 본다(위와 같다)
            hasher.add( *fileHash );
            bMixed = true;
        }
        return bMixed ? hasher.finish() : *primaryHash; // 결과가 파일 하나면 바이트 해시 그대로라 그 종류의 스탬프가 이 식 때문에 어긋나지 않는다
    }

    void AssetImportPipeline::ISourceImporter::collectImportedFiles( const AbsolutePath& importedPath, vector<AbsolutePath>& outListPath ) const
    {
        if ( FileUtil::isRegularFile( importedPath ) )
            outListPath.push_back( importedPath );
    }

    AssetImportSummary AssetImportPipeline::importAllWithCache( const AbsolutePath& contentRoot, const ISourceImporter& importer, WriteMode mode, TaskSubsystem* pTaskManager,
                                                                const DerivedDataCache& derivedDataCache )
    {
        return AssetImportPipelineInternal::importFolders( contentRoot, importer, mode, nullptr, pTaskManager, &derivedDataCache, nullptr );
    }

    AssetImportSummary AssetImportPipeline::importAll( const AbsolutePath& contentRoot, const ISourceImporter& importer, WriteMode mode, TaskSubsystem* pTaskManager )
    {
        const expected<DerivedDataCache> derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Import );
        if ( derivedDataCache.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "DDC config: %#", derivedDataCache.error() );
            return AssetImportSummary::makeFailed( problemBuilder.toString() );
        }
        return importAllWithCache( contentRoot, importer, mode, pTaskManager, *derivedDataCache );
    }

    AssetImportSummary AssetImportPipeline::importSources( const AbsolutePath& contentRoot, const ISourceImporter& importer, const vector<string>& listAssetPath,
                                                           TaskSubsystem* pTaskManager, const DerivedDataCache& derivedDataCache, const AssetImportControl* pControl )
    {
        return AssetImportPipelineInternal::importFolders( contentRoot, importer, WriteMode::Apply, &listAssetPath, pTaskManager, &derivedDataCache, pControl );
    }

    void AssetImportSummary::append( AssetImportSummary other )
    {
        _sourceCount += other._sourceCount;
        _importedCount += other._importedCount;
        _listProblem.insert( _listProblem.end(), std::make_move_iterator( other._listProblem.begin() ), std::make_move_iterator( other._listProblem.end() ) );
        _listPendingMeta.insert( _listPendingMeta.end(), std::make_move_iterator( other._listPendingMeta.begin() ), std::make_move_iterator( other._listPendingMeta.end() ) );
        _listOverwriteRefused.insert( _listOverwriteRefused.end(), std::make_move_iterator( other._listOverwriteRefused.begin() ), std::make_move_iterator( other._listOverwriteRefused.end() ) );
    }

    bool AssetImportPipeline::removeOverwriteTargets( const vector<AbsolutePath>& listTarget )
    {
        // 곁 `.meta` 를 먼저 한꺼번에 지우고, 지운 것의 본 파일만 한꺼번에 지운다(meta 가 남은 채 본 파일만 사라지지 않게)
        vector<AbsolutePath> listMeta;
        vector<size_t>       listMetaOwner;
        for ( size_t index = 0; index < listTarget.size(); ++index )
        {
            const AbsolutePath metaPath = AssetMeta::makePath( listTarget[index] );
            if ( FileUtil::isRegularFile( metaPath ) == false )
                continue;
            listMeta.push_back( metaPath );
            listMetaOwner.push_back( index );
        }
        vector<uint8> listMetaRemoved;
        (void)engine::PathRemovalUtil::removePaths( listMeta, engine::PathRemovalType::File, listMetaRemoved );
        vector<uint8> listOK( listTarget.size(), SW_TRUE ); // 지워야 할 것이 없거나 지웠으면 SW_TRUE
        for ( size_t metaIndex = 0; metaIndex < listMeta.size(); ++metaIndex )
        {
            if ( listMetaRemoved[metaIndex] == SW_FALSE )
                listOK[listMetaOwner[metaIndex]] = SW_FALSE;
        }
        vector<AbsolutePath> listFile;
        vector<size_t>       listFileOwner;
        for ( size_t index = 0; index < listTarget.size(); ++index )
        {
            if ( listOK[index] == SW_FALSE || FileUtil::isRegularFile( listTarget[index] ) == false )
                continue;
            listFile.push_back( listTarget[index] );
            listFileOwner.push_back( index );
        }
        vector<uint8> listFileRemoved;
        (void)engine::PathRemovalUtil::removePaths( listFile, engine::PathRemovalType::File, listFileRemoved );
        for ( size_t fileIndex = 0; fileIndex < listFile.size(); ++fileIndex )
        {
            if ( listFileRemoved[fileIndex] == SW_FALSE )
                listOK[listFileOwner[fileIndex]] = SW_FALSE;
        }
        bool bRemoved = true;
        for ( size_t index = 0; index < listTarget.size(); ++index )
        {
            if ( listOK[index] == SW_TRUE )
                continue;
            SW_LOG_ERROR_ID( "AssetImportDigest.OverwriteTargetNotRemoved", "Could not remove '%#' to import over it", listTarget[index].str() );
            bRemoved = false;
        }
        return bRemoved;
    }

    void AssetImportSummary::writePendingMeta()
    {
        // 자동 실행(`-unattended` · 고정 단계 `Import.assets`)도 쓴다. 산출물과 `import.stamp` 가 Content 에 커밋되므로 표만 빠지면 커밋에 GUID 줄 없는 산출물이 남는다.
        // 유니티 배치 모드 · 언리얼 커맨드릿 · Godot `--import` 도 임포트 메타를 쓴다. 트리가 맞으면 같은 표라 쓰지 않는다.
        for ( const MetaPendingWrite& pending : _listPendingMeta )
        {
            const AssetWriteResult written = AssetImportPipeline::replaceMetaText( pending._metaPath, pending._readText, pending._text );
            if ( written == AssetWriteResult::Written )
                continue;
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            if ( written == AssetWriteResult::Refused )
                problemBuilder.appendFormat( "%#: 원본 .meta 가 임포트하는 동안 바뀌어 산출물 표를 쓰지 않았습니다 - 다음 임포트가 맞춥니다", pending._assetPath );
            else
                problemBuilder.appendFormat( "%#: 원본 .meta 에 산출물 표를 쓰지 못했습니다", pending._assetPath );
            _listProblem.push_back( problemBuilder.toString() );
        }
        _listPendingMeta.clear();
    }

    void AssetImportPipeline::importChangedSources( AssetSourceBatch& batch, const vector<AssetSourceBatchEntry>& listEntry, const ISourceImporter& importer )
    {
        using Internal = AssetImportPipelineInternal;
        if ( listEntry.empty() )
            return;
        vector<AbsolutePath> listRoot;
        for ( const AssetSourceBatchEntry& entry : listEntry )
        {
            AssetSourceBatchItem& item = batch._listItem[entry._itemIndex];
            item._bRan                 = true;
            item._bHandled             = true;
            VectorUtil::addUnique( listRoot, AssetImportPipelineInternal::getRootFolderPathFor( batch._assetPaths, item._relativePath ) );
        }
        const expected<DerivedDataCache> derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Import );
        if ( derivedDataCache.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetImportDigest.DerivedDataConfigUnreadable", "Import of '%#' skipped: %#", importer.getSourceFolderName(), derivedDataCache.error() );
            return;
        }
        for ( const AbsolutePath& root : listRoot )
        {
            vector<string> listSourcePath;
            for ( const AssetSourceBatchEntry& entry : listEntry )
            {
                if ( AssetImportPipelineInternal::getRootFolderPathFor( batch._assetPaths, batch._listItem[entry._itemIndex]._relativePath ) == root )
                    listSourcePath.insert( listSourcePath.end(), entry._listSourcePath.begin(), entry._listSourcePath.end() );
            }
            // 대조한 원본 폴더의 기록 파일 — 잡이 입력 역참조(`AssetImportInputIndex::refreshRecord`)를 이것으로 고친다.
            for ( const string& sourcePath : listSourcePath )
            {
                const string_view folderName = importer.getSourceFolderName();
                string            rawFolder;
                string            relativePath;
                if ( Internal::splitRawPath( Internal::findSourceContentPart( sourcePath, folderName ), folderName, rawFolder, relativePath ) )
                {
                    const AbsolutePath digestPath = Internal::ImportDigest::makePath( root, Internal::makeSourceID( rawFolder, folderName ), importer.getDigestFileName() );
                    if ( digestPath.empty() == false )
                        (void)VectorUtil::addUnique( batch._listDigestPath, digestPath );
                }
            }
            AssetImportSummary summary = importSources( root, importer, listSourcePath, batch._pTaskManager, *derivedDataCache, &batch._control );
            summary.writePendingMeta();
            for ( const string& problem : summary._listProblem )
            {
                SW_LOG_ERROR_ID( "AssetImportDigest.ChangedSourceNotImported", "Import failed: %#", problem.c_str() );
            }
            unordered_set<string> uniqueSkipped;
            for ( const string& skippedPath : summary._listSkippedPath )
            {
                uniqueSkipped.insert( PathUtil::normalizePath( skippedPath ).str() );
            }
            unordered_map<string, const AssetImportSummary::OverwriteRefusal*> mapRefused;
            for ( const AssetImportSummary::OverwriteRefusal& refusal : summary._listOverwriteRefused )
            {
                mapRefused.emplace( PathUtil::normalizePath( refusal._assetPath ).str(), &refusal );
            }
            for ( const AssetSourceBatchEntry& entry : listEntry )
            {
                AssetSourceBatchItem& item = batch._listItem[entry._itemIndex];
                for ( const string& sourcePath : entry._listSourcePath )
                {
                    const string key       = PathUtil::normalizePath( sourcePath ).str();
                    const auto   itRefused = mapRefused.find( key );
                    if ( itRefused != mapRefused.end() ) // 에디터가 덮을지 묻는다
                        item._listOverwriteTarget.insert( item._listOverwriteTarget.end(), itRefused->second->_listTarget.begin(), itRefused->second->_listTarget.end() );
                    if ( ContainerUtil::contains( uniqueSkipped, key ) == false )
                        continue;
                    item._bRan     = false;
                    item._bHandled = false;
                }
            }
            SW_LOG_INFO_ID( "AssetImportDigest.ChangedSourcesImported", "Import of '%#': %# changed -> %# imported", importer.getSourceFolderName(), static_cast<uint32>( listSourcePath.size() ), summary._importedCount );
        }
    }

    bool AssetImportPipeline::isUnderSourceFolder( string_view path, string_view rawFolderName )
    {
        string rawFolder;
        string relativePath;
        return AssetImportPipelineInternal::splitRawPath( AssetImportPipelineInternal::findSourceContentPart( path, rawFolderName ), rawFolderName, rawFolder, relativePath );
    }

    string AssetImportPipeline::makeImportedPath( string_view sourceID, string_view rawFolderName, string_view importedExtension )
    {
        const string contentID = AssetImportPipelineInternal::findSourceContentPart( sourceID, rawFolderName );
        string       rawFolder;
        string       relativePath;
        if ( AssetImportPipelineInternal::splitRawPath( contentID, rawFolderName, rawFolder, relativePath ) == false )
            return {};
        return AssetPaths::normalizeAssetID( PathUtil::replaceExtension( contentID, importedExtension ) );
    }

    AbsolutePath AssetImportPipeline::makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& rawPath, string_view rawFolderName, string_view importedExtension )
    {
        const string outputID = makeImportedPath( AssetPaths::toContentAssetID( contentRoot, rawPath.str() ), rawFolderName, importedExtension );
        return outputID.empty() ? AbsolutePath{} : AssetPaths::joinContentPath( contentRoot, outputID );
    }

    optional<AssetImportPipeline::AssetSourcePath> AssetImportPipeline::findSourcePath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath, string_view folderName )
    {
        using Internal = AssetImportPipelineInternal;
        string rawFolder;
        string relativePath;
        if ( Internal::splitRawPath( Internal::findSourceContentPart( AssetPaths::toContentAssetID( contentRoot, sourcePath.str() ), folderName ), folderName, rawFolder, relativePath ) == false )
            return nullopt;
        return AssetSourcePath{ contentRoot, string( PathUtil::getFolderPart( rawFolder ) ), std::move( relativePath ) };
    }

    bool AssetImportPipeline::isExtractedSource( const AbsolutePath& sourcePath )
    {
        const optional<AbsolutePath> contentRoot = EditorPaths::findContentRootOf( sourcePath );
        string                       metaText;
        if ( contentRoot.has_value() == false || FileUtil::readOptionalTextFile( AssetMeta::makePath( sourcePath ), metaText ) != ReadResult::Read )
            return false;
        const optional<AssetGUID> guid = AssetMeta::findGUID( metaText );
        return guid.has_value() && *guid == AssetGUID::fromName( AssetPaths::toContentAssetID( *contentRoot, sourcePath.str() ) );
    }

    bool AssetImportPipeline::isExtractedSourceTaken( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath, string_view bytes )
    {
        const string sourceID = AssetPaths::toContentAssetID( contentRoot, sourcePath.str() );
        if ( AssetIdentityRules::findImportSourceContentID( sourceID ).empty() )
            return false;
        for ( const AssetImportedFolder& imported : ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules()._listImportedFolder )
        {
            if ( isUnderSourceFolder( sourceID, imported._folder ) == false )
                continue;
            for ( const string& extension : imported._listSourceExtension )
            {
                const AbsolutePath sibling = sourcePath.removeExtension().appendSuffix( extension );
                if ( ( sibling == sourcePath ) == false && FileUtil::isRegularFile( sibling ) )
                    return true;
            }
        }
        if ( FileUtil::isRegularFile( sourcePath ) )
        {
            vector<uint8> existing;
            return AssetSourceLocator::readBytes( sourcePath, existing ) == false || StringUtil::viewBytes( existing ) != bytes;
        }
        return FileUtil::isRegularFile( AssetMeta::makePath( sourcePath ) ) && isExtractedSource( sourcePath ) == false;
    }

    AbsolutePath AssetImportPipeline::AssetSourcePath::makeOutputDomainFolder() const
    {
        return AssetPaths::joinContentPath( _contentRoot, _domainFolder );
    }

    AbsolutePath AssetImportPipeline::AssetSourcePath::makeSourceDomainFolder() const
    {
        return AssetPaths::joinContentPath( _contentRoot, AssetIdentityRules::makeImportSourceID( _domainFolder ) );
    }

    expected<uint64> AssetImportPipeline::computeFileHash( const DiskPath& path )
    {
        FileStat   fileStat{};
        const bool bMissingOrEmpty = FileUtil::tryGetFileStat( path, fileStat ) == false || fileStat._sizeBytes == 0;
        if ( bMissingOrEmpty )
            return uint64{ 0 };
        return ContentHash::computeFile( path );
    }

    void AssetImportInputList::addAsset( string_view reference )
    {
        if ( reference.empty() )
            return;
        if ( AssetIndex::isReferenceText( reference ) )
        {
            _listAssetID.emplace_back( reference );
            return;
        }
        // 경로 id 는 정체성으로 바꿔 적는다 — 그 에셋을 옮겨도(GUID 그대로) 기록이 깨지지 않는다. 정체성이 없는 에셋만 경로다.
        const optional<AssetGUID> guid = AssetIndex::resolveGUID( reference );
        _listAssetID.push_back( guid.has_value() ? AssetIndex::makeReferenceText( *guid ) : AssetPaths::normalizeAssetID( reference ) );
    }

    // ======================================================================
    // AssetImportInputIndex
    // ======================================================================

    AssetImportInputIndex::AssetImportInputIndex()
        : _mapFileRecord{}
        , _mapDependent{}
        , _bBuilt{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool AssetImportInputIndex::rebuild( const AssetPaths& assetPaths, const StopToken& stopToken )
    {
        _mapFileRecord.clear();
        _mapDependent.clear();
        // 장부는 산출물 곁(배포 · 개발 전용 폴더의 `import.stamp`)과 작업 도메인 사본(`scratch/…`)에 있다.
        vector<AbsolutePath> listRoot = AssetImportPipelineInternal::collectDomainFolders( assetPaths.getRootFolderPath(), { ContentRootType::Authored, ContentRootType::Development } );
        listRoot.push_back( AssetPaths::getScratchFolderPath() );
        vector<EditorContentScan::File> listFile;
        bool                            bComplete = true;
        for ( const AbsolutePath& root : listRoot )
        {
            if ( FileUtil::isFolder( root ) )
                bComplete = EditorContentScan::collectTreeFiles( root, AbsolutePath{}, listFile, stopToken ) && bComplete;
        }
        for ( const EditorContentScan::File& file : listFile )
        {
            if ( PathUtil::hasExtension( file._path, ".stamp" ) )
                refreshRecord( FileUtil::toDiskPath( file._path ) );
        }
        _bBuilt = SW_TRUE; // 덜 훑었어도 다시 짓지 않는다 — 다음 임포트가 그 묶음의 기록을 고친다
        return bComplete;
    }

    void AssetImportInputIndex::refreshRecord( const AbsolutePath& digestPath )
    {
        const string recordKey = PathUtil::normalizePath( digestPath.str() ).str();
        removeRecord( recordKey );
        vector<pair<string, string>> listRecord;
        AssetImportPipelineInternal::readRecordedInputs( digestPath, listRecord );
        if ( listRecord.empty() )
            return;
        for ( const pair<string, string>& record : listRecord )
        {
            _mapDependent[record.second].push_back( record.first ); // 형식 변형의 기록(`import.astc.stamp`)이 같은 짝을 또 적는다 — 파일마다 한 번씩 세고 뺀다
        }
        _mapFileRecord.emplace( recordKey, std::move( listRecord ) );
    }

    void AssetImportInputIndex::removeRecord( const string& recordKey )
    {
        const auto itRecord = _mapFileRecord.find( recordKey );
        if ( itRecord == _mapFileRecord.end() )
            return;
        for ( const pair<string, string>& record : itRecord->second )
        {
            const auto itDependent = _mapDependent.find( record.second );
            if ( itDependent == _mapDependent.end() )
                continue;
            const optional<size_t> found = VectorUtil::findIndex( itDependent->second, record.first );
            if ( found.has_value() )
                VectorUtil::removeAt( itDependent->second, *found );
            if ( itDependent->second.empty() )
                _mapDependent.erase( itDependent );
        }
        _mapFileRecord.erase( itRecord );
    }

    void AssetImportInputIndex::findDependents( string_view assetPath, vector<string>& outListSource ) const
    {
        appendDependents( PathUtil::normalizePath( assetPath ).str(), outListSource );
        // GUID 로 적힌 입력(다른 에셋)은 바뀐 파일의 정체성으로 찾는다 — 그 에셋을 옮겼어도 같은 GUID 다.
        const optional<AssetGUID> guid = AssetIndex::resolveGUID( assetPath );
        if ( guid.has_value() )
            appendDependents( AssetIndex::makeReferenceText( *guid ), outListSource );
    }

    void AssetImportInputIndex::appendDependents( const string& inputKey, vector<string>& outListSource ) const
    {
        const auto itDependent = _mapDependent.find( inputKey );
        if ( itDependent == _mapDependent.end() )
            return;
        // 많은 원본이 한 입력을 쓰면 addUnique 가 제곱이라 집합으로 겹침을 건다(순서는 그대로).
        unordered_set<string> uniqueSource;
        for ( const string& source : outListSource )
        {
            uniqueSource.insert( source );
        }
        for ( const string& source : itDependent->second )
        {
            if ( uniqueSource.insert( source ).second )
                outListSource.push_back( source );
        }
    }

    AssetWriteResult AssetImportPipeline::replaceMetaText( const AbsolutePath& metaPath, string_view readText, string_view text )
    {
        string           currentText;
        const ReadResult read = FileUtil::readOptionalTextFile( metaPath, currentText );
        if ( read == ReadResult::Invalid )
            return AssetWriteResult::Failed; // 읽기가 이유를 남겼다
        if ( read == ReadResult::Missing || currentText != readText )
            return AssetWriteResult::Refused;
        return FileUtil::writeFile( metaPath, text ).has_value() ? AssetWriteResult::Written : AssetWriteResult::Failed;
    }
} // namespace sw::editor
