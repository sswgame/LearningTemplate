#include "pch.h"

#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetScanCache.h"
#include "Engine/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AssetDatabaseInternal
        {
            /**
             * @brief 콘텐츠 id @p contentID 를 뿌리 도메인 @p domain(`raw`) 아래 id 로 옮깁니다. 맞출 수 없는 id 면 빈 글입니다.
             * @details 작업 도메인 사본은 그 도메인을 사본 안에 둔다(`scratch/<x>` ↔ `scratch/raw/<x>`). 시나리오가 원본과 결과를 한 실행 뿌리 아래에 함께 복사한다.
             */
            [[nodiscard]] static string makeUnderRootDomain( string_view domain, string_view contentID )
            {
                const string id = AssetPaths::normalizeAssetID( contentID );
                if ( id.empty() )
                    return {};
                const string_view scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
                const string_view scratchRest   = AssetPaths::findUnderDomain( id, scratchDomain );
                if ( scratchRest.empty() == false )
                    return AssetPaths::makeAssetID( scratchDomain, AssetPaths::makeAssetID( domain, scratchRest ) );
                return AssetPaths::makeAssetID( domain, id );
            }

            /** @brief `makeUnderRootDomain` 의 짝 — 뿌리 도메인 @p domain 아래 id @p rootID 의 콘텐츠 쪽 같은 자리입니다. 그 도메인 아래가 아니면 빈 글입니다. */
            [[nodiscard]] static string findContentID( string_view domain, string_view rootID )
            {
                const string_view scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
                const string_view scratchRest   = AssetPaths::findUnderDomain( rootID, scratchDomain );
                if ( scratchRest.empty() )
                    return string( AssetPaths::findUnderDomain( rootID, domain ) );
                const string_view contentRest = AssetPaths::findUnderDomain( scratchRest, domain );
                if ( contentRest.empty() )
                    return {};
                return PathText::joinPath( scratchDomain, contentRest );
            }

            /** @brief 서술 에셋 id(`a/b.png.meta`)의 원본 에셋 id(`a/b.png`)입니다. */
            static string_view toSourceID( string_view sidecarID ) { return sidecarID.substr( 0, sidecarID.size() - AssetMeta::kExtension.size() ); }

            /** @brief 원본 `.meta` 산출물 표의 한 줄입니다. `build` 가 머리 · 서술을 모두 올린 뒤에 올린다. */
            struct OutputRow
            {
                AssetGUID _guid;
                string    _assetID;
                string    _metaID; ///< 줄을 적은 `.meta` 의 에셋 id(자리가 겹치면 이 서술의 결함이다)
            };

            /**
             * @brief @p guid 를 @p assetID 로 올립니다. GUID 가 이미 있으면 겹침을, 에셋 id 에 이미 다른 정체성이 있으면 @p pathTaken 을 결함으로 남기고 올리지 않습니다.
             * @details 한 에셋 id 에 GUID 가 둘이면 색인 층에 같은 id 가 두 번 들어 엔진 기동이 멈춘다(`AssetIndex::merge`). 먼저 오른 쪽이 이긴다.
             */
            static void registerGUID( unordered_map<AssetGUID, string>& inoutMapGUIDToPath, unordered_map<AssetIDKey, AssetGUID>& inoutMapPathToGUID, const AssetGUID& guid,
                                      string_view assetID, const AssetIdentityIssue& pathTaken, vector<AssetIdentityIssue>& outListIssue )
            {
                const auto found = inoutMapGUIDToPath.find( guid );
                if ( found != inoutMapGUIDToPath.end() )
                {
                    outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::DuplicateGUID, string( assetID ), found->second } );
                    return;
                }
                if ( inoutMapPathToGUID.emplace( AssetIDKey( assetID ), guid ).second == false )
                {
                    outListIssue.push_back( pathTaken );
                    return;
                }
                inoutMapGUIDToPath.emplace( guid, string( assetID ) );
            }

            /** @brief 정체성을 드는 파일의 글 @p text 에서 `AssetDatabase::build` 가 보는 것만 남긴 글입니다(훑기 캐시에 둔다). 결함이 있는 글은 없음입니다 — 다음 훑기가 다시 읽는다. */
            [[nodiscard]] static optional<string> makeScanPayload( AssetIdentityKind kind, string_view assetID, const string& text )
            {
                if ( kind == AssetIdentityKind::Sidecar || AssetRedirect::isTable( assetID ) )
                    return text;
                const AssetGUIDHeader header = AssetGUIDHeader::read( text );
                switch ( header._state )
                {
                    case AssetGUIDHeaderState::Found:
                        return AssetGUIDHeader::write( {}, *header._guid );
                    case AssetGUIDHeaderState::Missing:
                        return string{}; // 머리 없는 글(임포트 산출물)은 빈 글과 같다
                    case AssetGUIDHeaderState::Invalid:
                        break;
                }
                return nullopt;
            }

            /** @brief 훑은 파일 하나입니다. */
            struct ScannedFile
            {
                string       _assetID;
                AbsolutePath _absPath;
                FileStat     _fileStat{};
            };
        };
    } // namespace

    // 규칙 파일 읽기(`load` · `getProjectRules`)는 설정 읽기를 쓰므로 에셋 층에 있다(`Engine/Asset/AssetIdentityProjectRules.cpp`).

    void AssetIdentityRules::validate( ValidationContext& context ) const
    {
        const auto validateTexts = [&context]( const vector<string>& listText, const utf8* pKey )
        {
            if ( VectorUtil::containsIf( listText, []( const string& text )
            { return text.empty(); } ) )
                context.addError( "AssetIdentityRules.EmptyEntry", "'%#' has an empty entry", pKey );
        };
        validateTexts( _listHeaderSuffix, "_listHeaderSuffix" );
        validateTexts( _listSkipPattern, "_listSkipPattern" );
        validateTexts( _listPackDomain, "_listPackDomain" );
        if ( _listImportedFolder.empty() )
            context.addError( "AssetIdentityRules.NoImportedFolder", "'_listImportedFolder' is empty" );
        for ( const AssetImportedFolder& folder : _listImportedFolder )
        {
            if ( folder._folder.empty() )
                context.addError( "AssetIdentityRules.EmptyEntry", "an '_listImportedFolder' entry has an empty folder name" );
            validateTexts( folder._listSourceExtension, "_listImportedFolder._listSourceExtension" );
            validateTexts( folder._listOutputSuffix, "_listImportedFolder._listOutputSuffix" );
        }
    }

    bool AssetImportedFolder::isUnderFolder( string_view path, string_view folder )
    {
        // 앞에 `/` 를 붙여 도메인 바로 아래 폴더도 같은 꼴(`/<폴더>/`)로 찾는다.
        string wrapped{ "/" };
        wrapped.append( StringUtil::toLower( PathText::normalizePath( path ).str().c_str() ) );
        string marker{ "/" };
        marker.append( StringUtil::toLower( string( folder ).c_str() ) );
        marker.append( "/" );
        return folder.empty() == false && wrapped.find( marker ) != string::npos;
    }

    bool AssetImportedFolder::isExcludedFromPack( string_view path ) const
    {
        if ( _bPackedSource == false || isUnderFolder( path, _folder ) == false )
            return false;
        const string_view fileName    = PathText::getFileNamePart( path );
        const auto        endsWithAny = [fileName]( const vector<string>& listSuffix )
        {
            return std::any_of( listSuffix.begin(), listSuffix.end(), [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix, TextCase::IgnoreCase ); } );
        };
        return endsWithAny( _listSourceExtension ) == false && endsWithAny( _listOutputSuffix ) == false;
    }

    string AssetImportedFolder::makePackedOutputID( string_view sourceID, string_view folder, string_view sourceExtension, string_view outputName )
    {
        const string lowered    = PathText::normalizePath( sourceID ).str();
        const bool   bExtension = lowered.size() > sourceExtension.size() && StringUtil::endsWith( lowered, sourceExtension, TextCase::IgnoreCase );
        // 팩 포함 원본은 콘텐츠 트리에만 있다. 원본 도메인(`raw/` · `scratch/raw/`) 안의 같은 자리는 원본이 아니다.
        const bool bInSourceDomain = AssetIdentityRules::findImportSourceContentID( lowered ).empty() == false;
        const bool bPackedSource   = bExtension && isUnderFolder( lowered, folder );
        if ( bPackedSource == false || bInSourceDomain )
            return {};
        string stemOutput{ string_view{ lowered }.substr( 0, lowered.size() - sourceExtension.size() ) };
        stemOutput.append( StringUtil::toLower( string( outputName ).c_str() ) );
        return AssetPaths::normalizeAssetID( stemOutput );
    }

    void AssetIdentityRules::assertSourceFolder( [[maybe_unused]] bool bFound, [[maybe_unused]] string_view sourceFolder )
    {
        SW_LOG_ASSERT( bFound, "%# names no source folder '%#' - the importer and the rules disagree", kConfigFile, sourceFolder );
    }

    string AssetIdentityRules::makeImportSourceID( string_view contentID )
    {
        return AssetDatabaseInternal::makeUnderRootDomain( AssetPaths::getDomainName( AssetDomainRole::ImportSource ), contentID );
    }

    string AssetIdentityRules::findImportSourceContentID( string_view sourceID )
    {
        return AssetDatabaseInternal::findContentID( AssetPaths::getDomainName( AssetDomainRole::ImportSource ), sourceID );
    }

    string AssetIdentityRules::makeImportDigestID( string_view sourceFolderID, string_view digestFileName )
    {
        const bool   bRaw          = AssetPaths::findRootKind( sourceFolderID ) == ContentRootKind::Source;
        const string contentFolder = bRaw ? findImportSourceContentID( sourceFolderID ) : AssetPaths::normalizeAssetID( sourceFolderID );
        if ( contentFolder.empty() || digestFileName.empty() )
            return {};
        return AssetPaths::makeAssetID( contentFolder, digestFileName );
    }

    AbsolutePath AssetIdentityRules::makeImportSourceRoot( const AbsolutePath& contentRoot )
    {
        return AssetPaths::joinContentPath( contentRoot, AssetPaths::getDomainName( AssetDomainRole::ImportSource ) );
    }

    AbsolutePath AssetIdentityRules::makeSourceDiskPath( const AbsolutePath& contentRoot, string_view sourceID )
    {
        return AssetPaths::joinContentPath( contentRoot, sourceID );
    }

    bool AssetIdentityRules::isImportSource( string_view sourceFolder, string_view path ) const
    {
        bool bSource = false;
        forEachSourceExtension( sourceFolder, [&bSource, path]( string_view extension )
        { bSource = bSource || PathText::hasExtension( path, extension ); } );
        return bSource;
    }

    AssetIdentityKind AssetIdentityRules::classify( string_view assetID ) const
    {
        for ( const string& pattern : _listSkipPattern )
        {
            if ( StringUtil::matchesWildcard( pattern, assetID ) )
                return AssetIdentityKind::Skipped;
        }
        if ( StringUtil::endsWith( assetID, AssetMeta::kExtension, TextCase::IgnoreCase ) )
            return AssetIdentityKind::Sidecar;
        for ( const string& suffix : _listHeaderSuffix )
        {
            if ( StringUtil::endsWith( assetID, suffix, TextCase::IgnoreCase ) )
                return AssetIdentityKind::Header;
        }
        return AssetIdentityKind::Source;
    }

    bool AssetIdentityRules::hasOwnIdentity( const DiskPath& absPath, string_view assetID ) const
    {
        switch ( classify( assetID ) )
        {
            case AssetIdentityKind::Skipped:
            {
                return false;
            }
            case AssetIdentityKind::Sidecar:
            {
                return true;
            }
            case AssetIdentityKind::Header:
            {
                if ( FileUtil::exists( absPath ) == false )
                    return false; // 아직 없는 파일(처음 쓰는 산출물)
                string text;
                return readDiskText( absPath, text ) == false || AssetGUIDHeader::read( text )._state != AssetGUIDHeaderState::Missing; // 읽지 못한 글은 남의 것으로 본다(덮지 않는다)
            }
            case AssetIdentityKind::Source:
            {
                return FileUtil::isRegularFile( AssetMeta::makePath( absPath ) );
            }
        }
        return true;
    }

    expected<string> AssetIdentityRules::makeIdentityReference( string_view assetID, const optional<AssetGUID>& guid ) const
    {
        if ( guid.has_value() )
            return AssetIndex::makeReferenceText( *guid );
        if ( classify( assetID ) == AssetIdentityKind::Skipped )
            return string{ assetID };
        return unexpected( Error{ ErrorKind::NotFound, "an asset has no identity (.meta, header GUID or a source .meta row)", assetID } );
    }

    void AssetIdentityRules::collectImportedSources( string_view outputID, vector<AssetImportedSource>& outListSource ) const
    {
        // 산출물은 사람이 적는 뿌리의 맨 id 다. 그 콘텐츠 경로가 원본의 콘텐츠 경로와 같다.
        const string      contentID = PathText::normalizePath( outputID ).str();
        const string_view fileName  = PathText::getFileNamePart( contentID );
        const bool        bFile     = fileName.find( '.' ) != string_view::npos; // 폴더는 접미사를 보지 않는다
        if ( contentID.empty() || AssetPaths::findRootKind( contentID ) != ContentRootKind::Authored )
            return;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            const bool bOutput = std::any_of( imported._listOutputSuffix.begin(), imported._listOutputSuffix.end(), [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix ); } );
            if ( bFile && bOutput == false )
                continue;
            // 줄기 끝을 뒤에서부터 옮긴다 — 마지막 조각은 확장자를 뺀 두 줄기(첫 점 앞 · 마지막 점 앞), 그 앞 조각은 폴더 이름도 줄기다.
            for ( size_t segmentEnd = contentID.size(); segmentEnd > 0; )
            {
                const size_t slash        = contentID.rfind( '/', segmentEnd - 1 );
                const size_t segmentStart = slash == string::npos ? 0 : slash + 1;
                const string segment      = contentID.substr( segmentStart, segmentEnd - segmentStart );
                const size_t firstStem    = segment.find( '.' );
                const size_t lastStem     = segment.rfind( '.' );
                const size_t arrStemEnd[] = { firstStem == string::npos ? segment.size() : firstStem, lastStem == string::npos ? segment.size() : lastStem };
                for ( size_t stemIndex = 0; stemIndex < SW_COUNT_OF( arrStemEnd ); ++stemIndex )
                {
                    const bool bSameAsFirstStem = stemIndex > 0 && arrStemEnd[stemIndex] == arrStemEnd[0];
                    if ( arrStemEnd[stemIndex] == 0 || bSameAsFirstStem )
                        continue;
                    const size_t stemEnd = segmentStart + arrStemEnd[stemIndex];
                    for ( const string& extension : imported._listSourceExtension )
                    {
                        // 원본 도메인 줄의 원본은 `raw/` + 같은 자리, 팩 포함 줄(음성)은 콘텐츠 트리의 같은 자리다.
                        string stemSource = contentID.substr( 0, stemEnd );
                        stemSource.append( extension );
                        outListSource.push_back( AssetImportedSource{ imported._bPackedSource ? std::move( stemSource ) : makeImportSourceID( stemSource ), contentID.substr( stemEnd ) } );
                    }
                }
                if ( slash == string::npos )
                    break;
                segmentEnd = slash;
            }
        }
    }

    optional<string> AssetIdentityRules::makeOutputID( string_view sourceID, string_view outputName ) const
    {
        const string                lowered     = PathText::normalizePath( sourceID ).str();
        const string                loweredName = StringUtil::toLower( string( outputName ).c_str() );
        const ContentRootKind       sourceRoot  = AssetPaths::findRootKind( lowered );
        const string                contentID   = findImportSourceContentID( lowered );
        vector<AssetImportedSource> listSource;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            // 원본 도메인 줄은 `raw/` 를 뗀 자리가, 팩 포함 줄은 사람이 적는 뿌리의 원본 id 그대로가 산출물의 콘텐츠 경로를 준다.
            const bool        bRootMatches = imported._bPackedSource ? sourceRoot == ContentRootKind::Authored : sourceRoot == ContentRootKind::Source;
            const string_view body         = imported._bPackedSource ? string_view{ lowered } : string_view{ contentID };
            if ( bRootMatches == false || body.empty() )
                continue;
            const auto itExtension = std::find_if( imported._listSourceExtension.begin(), imported._listSourceExtension.end(), [body]( const string& extension )
            { return StringUtil::endsWith( body, extension ); } );
            if ( itExtension == imported._listSourceExtension.end() || body.size() <= itExtension->size() )
                continue;
            string outputID;
            if ( imported._bPackedSource )
            {
                // 팩 포함 원본은 콘텐츠 트리의 `_folder` 안에만 있다. 런타임 곁 파일 규칙과 같은 함수로 짓는다.
                outputID = AssetImportedFolder::makePackedOutputID( lowered, imported._folder, *itExtension, loweredName );
            }
            else
            {
                string stemOutput{ body.substr( 0, body.size() - itExtension->size() ) };
                stemOutput.append( loweredName );
                outputID = AssetPaths::normalizeAssetID( stemOutput );
            }
            if ( outputID.empty() )
                continue;
            // 거꾸로 풀어 같은 원본 · 같은 이름이 나와야 한다 — 그 원본에서 나오지 않는 종류(`_listOutputSuffix` 밖)를 걸러 낸다
            listSource.clear();
            collectImportedSources( outputID, listSource );
            for ( const AssetImportedSource& candidate : listSource )
            {
                if ( candidate._sourceID == lowered && candidate._outputName == loweredName )
                    return outputID;
            }
        }
        return nullopt;
    }

    void AssetIdentityRules::matchImportedOutputs( const vector<string>& listSourceID, const vector<string>& listOutputID, vector<size_t>& outListSourceIndex ) const
    {
        unordered_map<string, size_t> mapSourceIndex; // 원본 id(정규화) → 번호
        for ( size_t index = 0; index < listSourceID.size(); ++index )
        {
            mapSourceIndex.emplace( PathText::normalizePath( listSourceID[index] ).str(), index );
        }
        outListSourceIndex.assign( listOutputID.size(), kNoImportedSource );
        vector<AssetImportedSource> listCandidate;
        for ( size_t outputIndex = 0; outputIndex < listOutputID.size(); ++outputIndex )
        {
            listCandidate.clear();
            collectImportedSources( listOutputID[outputIndex], listCandidate );
            for ( const AssetImportedSource& candidate : listCandidate )
            {
                const auto itSource = mapSourceIndex.find( PathText::normalizePath( candidate._sourceID ).str() );
                if ( itSource == mapSourceIndex.end() )
                    continue;
                outListSourceIndex[outputIndex] = itSource->second;
                break;
            }
        }
    }

    void AssetIdentityRules::collectImportedOutputs( const AbsolutePath& contentRoot, string_view sourceID, vector<string>& outListOutputID ) const
    {
        // 산출물 자리는 원본의 콘텐츠 경로 줄기다(`makeOutputID`). 원본 도메인 줄은 `raw/` 를 뗀 자리, 팩 포함 줄은 원본 id 그대로다.
        const string          lowered    = PathText::normalizePath( sourceID ).str();
        const ContentRootKind sourceRoot = AssetPaths::findRootKind( lowered );
        const string          body       = sourceRoot == ContentRootKind::Source ? findImportSourceContentID( lowered ) : sourceRoot == ContentRootKind::Authored ? lowered
                                                                                                                                                                  : string{};
        string                stemID;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            const bool bRootMatches = imported._bPackedSource ? sourceRoot == ContentRootKind::Authored : sourceRoot == ContentRootKind::Source;
            const auto itExtension  = std::find_if( imported._listSourceExtension.begin(), imported._listSourceExtension.end(), [&body]( const string& extension )
             { return StringUtil::endsWith( body, extension ); } );
            const bool bHasStem     = itExtension != imported._listSourceExtension.end() && body.size() > itExtension->size();
            if ( bRootMatches && bHasStem )
            {
                stemID = AssetPaths::normalizeAssetID( string_view( body ).substr( 0, body.size() - itExtension->size() ) );
                break;
            }
        }
        const size_t slash = stemID.rfind( '/' );
        if ( stemID.empty() || slash == string::npos )
            return; // 임포트하는 원본이 아니다
        const string       folderID  = stemID.substr( 0, slash );
        const string       stemName  = stemID.substr( slash + 1 );
        const AbsolutePath folderAbs = AssetPaths::joinContentPath( contentRoot, folderID );
        if ( FileUtil::isFolder( folderAbs ) == false )
            return; // 짝 폴더가 없으면 산출물도 없다(아직 임포트하지 않았다)
        // 목록이 도중에 멈추면 보이는 산출물이 모자란다 — 알리고 모은 데까지 보인다(브라우저 표시용 목록이다).
        const auto collectOrWarn = [&sourceID]( const AbsolutePath& folder, ScanDepth depth, vector<AbsolutePath>& inoutListFile )
        {
            if ( FileUtil::collectFiles( folder, {}, inoutListFile, depth ) == false )
                SW_LOG_WARNING_ID( "AssetIdentity.ImportedOutputsUnlisted", "The imported outputs of '%#' under '%#' could not all be listed - the list may be short", sourceID, folder.str() );
        };
        vector<AbsolutePath> listFile;
        collectOrWarn( folderAbs, ScanDepth::TopOnly, listFile );
        (void)VectorUtil::removeIf( listFile, [&stemName]( const AbsolutePath& file ) // 뺀 수는 쓰지 않는다
        {
            const string_view fileName = PathText::getFileNamePart( file.str() );
            return fileName.size() <= stemName.size() || fileName[stemName.size()] != '.' || StringUtil::startsWith( fileName, stemName, TextCase::IgnoreCase ) == false;
        } );
        const AbsolutePath stemFolder = folderAbs.join( stemName ); // 원본 줄기 폴더(`a.glb` 의 `a/`) 아래 전부
        if ( FileUtil::isFolder( stemFolder ) )
            collectOrWarn( stemFolder, ScanDepth::Recursive, listFile );
        vector<string> listCandidateID;
        for ( const AbsolutePath& file : listFile )
        {
            string relative;
            if ( PathText::tryMakePathUnderRoot( folderAbs.str(), file.str(), relative ) == false )
                continue;
            string outputID = AssetPaths::makeAssetID( folderID, relative );
            // 곁 형식 변형(`*.astc.dds`)은 건너뛰는 패턴이라, 손으로 둔 곁 파일(`.bonelod.xml` · 정체성을 든 글)은 자기 정체성이 있어 빠진다
            if ( classify( outputID ) != AssetIdentityKind::Skipped && hasOwnIdentity( file, outputID ) == false )
                listCandidateID.push_back( std::move( outputID ) );
        }
        vector<size_t> listSourceIndex;
        matchImportedOutputs( vector<string>{ lowered }, listCandidateID, listSourceIndex );
        for ( size_t index = 0; index < listCandidateID.size(); ++index )
        {
            if ( listSourceIndex[index] != kNoImportedSource )
                outListOutputID.push_back( std::move( listCandidateID[index] ) );
        }
    }

    string AssetIdentityRules::findImportedSource( const AbsolutePath& contentRoot, string_view outputID ) const
    {
        vector<AssetImportedSource> listCandidate;
        collectImportedSources( outputID, listCandidate );
        for ( AssetImportedSource& candidate : listCandidate )
        {
            if ( FileUtil::isRegularFile( makeSourceDiskPath( contentRoot, candidate._sourceID ) ) )
                return std::move( candidate._sourceID );
        }
        return {};
    }

    bool AssetIdentityRules::isImportOutput( const AbsolutePath& contentRoot, const DiskPath& absPath, string_view assetID ) const
    {
        if ( hasOwnIdentity( absPath, assetID ) )
            return false;
        vector<AssetImportedSource> listCandidate;
        collectImportedSources( assetID, listCandidate );
        // 원본 파일이나 그 `.meta` 하나면 된다 — 처음 임포트하는 원본은 `.meta` 가 아직 없고, 저장소 밖(`store:`) 원본은 `.meta` 만 있다.
        return std::any_of( listCandidate.begin(), listCandidate.end(), [&contentRoot]( const AssetImportedSource& candidate )
        {
            const AbsolutePath sourcePath = makeSourceDiskPath( contentRoot, candidate._sourceID );
            return FileUtil::isRegularFile( sourcePath ) || FileUtil::isRegularFile( AssetMeta::makePath( sourcePath ) );
        } );
    }

    optional<AssetSourceAddress> AssetSourceAddress::tryParse( string_view text )
    {
        AssetSourceAddress address;
        if ( StringUtil::startsWith( text, kStoreScheme ) )
        {
            const string_view rest = text.substr( kStoreScheme.size() );
            if ( rest.size() <= kContentHashLength || rest[kContentHashLength] != '/' )
                return nullopt;
            address._contentHash = rest.substr( 0, kContentHashLength );
            text                 = rest.substr( kContentHashLength + 1 );
            const bool bHex      = std::all_of( address._contentHash.begin(), address._contentHash.end(), []( utf8 character )
                 { return ( '0' <= character && character <= '9' ) || ( 'a' <= character && character <= 'f' ); } );
            if ( bHex == false )
                return nullopt;
        }
        const bool bDotName = text.empty() || text == "." || text == "..";
        if ( bDotName || text.find_first_of( "/\\:" ) != string_view::npos )
            return nullopt;
        address._name = text;
        return address;
    }

    string AssetSourceAddress::toText() const
    {
        if ( isStored() == false )
            return _name;
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#%#/%#", kStoreScheme, _contentHash, _name );
        return string( builder.view() );
    }

    string AssetMeta::toXML() const
    {
        // 저장소의 서술(.meta)과 `Scripts/lint/asset_guid.py` 의 make_meta_text 는 끝 줄바꿈이 없다 — 같은 바이트여야 저장 → 다시 읽기 → 저장이 같고
        // (editor.importsettings 되돌리기), 린트의 글 비교가 에디터가 쓴 서술을 바뀐 것으로 보지 않는다.
        string     text        = XMLSerializer::serialize( this, *StaticType() );
        const auto isLineBreak = []( utf8 character )
        { return character == '\n' || character == '\r'; };
        while ( text.empty() == false && isLineBreak( text.back() ) )
        {
            text.pop_back();
        }
        return text;
    }

    optional<AssetGUID> AssetMeta::parseXML( string_view text, string_view sourceLabel )
    {
        // 설정 XML 과 같은 엄격한 읽기다 — 모르는 속성, 빠진 필수 칸, 읽지 못한 값이 모두 오류다.
        // 새 값에 읽어 GUID · 원본 자리까지 맞아야 옮긴다. 지면 이 서술은 그대로다.
        const string label{ sourceLabel };
        AssetMeta    staged;
        if ( XMLSerializer::deserialize( &staged, *StaticType(), text, SerializeReadParams().reportAs( label ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead() == false )
            return nullopt;
        optional<AssetGUID> guid = AssetGUID::tryParse( staged._guid );
        if ( guid.has_value() == false )
            SW_LOG_ERROR_ID( "AssetMeta.InvalidGUID", "%# has guid '%#' - a GUID is 32 lowercase hex digits", label, staged._guid );
        if ( AssetSourceAddress::tryParse( staged._source ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetMeta.InvalidSource", "%# has source '%#' - a source is a file name or store:<SHA-256>/<file name>", label, staged._source );
            return nullopt;
        }
        // 리맵 줄은 GUID 참조로만 가리키고 슬롯 하나에 한 줄이다 — 경로 글이나 겹친 슬롯은 어느 머티리얼을 쓸지 둘이 된다.
        for ( size_t rowIndex = 0; rowIndex < staged._listMaterialRemap.size(); ++rowIndex )
        {
            const AssetMaterialRemap& remap  = staged._listMaterialRemap[rowIndex];
            const bool                bTwice = std::any_of( staged._listMaterialRemap.begin(), staged._listMaterialRemap.begin() + static_cast<ptrdiff_t>( rowIndex ), [&remap]( const AssetMaterialRemap& earlier )
                           { return earlier._slot == remap._slot; } );
            if ( bTwice || AssetIndex::parseReferenceText( remap._material ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetMeta.InvalidMaterialRemap", "%# remaps slot '%#' to '%#' - each slot appears once and points at a guid:<32 hex> reference", label, remap._slot, remap._material );
                return nullopt;
            }
        }
        if ( guid.has_value() )
            *this = std::move( staged );
        return guid;
    }

    optional<AssetGUID> AssetMeta::findGUID( string_view text )
    {
        constexpr string_view kGUIDKey = "_guid=\""; // `_guid` 칸의 XML 속성 머리(`toXML` 이 쓰는 꼴)
        const size_t          keyAt    = text.find( kGUIDKey );
        if ( keyAt == string_view::npos )
            return nullopt;
        const size_t valueAt  = keyAt + kGUIDKey.size();
        const size_t valueEnd = text.find( '"', valueAt );
        return valueEnd == string_view::npos ? nullopt : AssetGUID::tryParse( text.substr( valueAt, valueEnd - valueAt ) );
    }

    void AssetMeta::renameSource( string_view sourcePath )
    {
        optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( _source );
        SW_ASSERT( address.has_value() ); // 읽은 서술이면 늘 있다(`parseXML`)
        if ( address.has_value() == false )
            return;
        address->_name = PathText::getFileNamePart( sourcePath );
        _source        = address->toText();
    }

    string AssetMeta::makePath( string_view sourcePath )
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", sourcePath, kExtension );
        return string( builder.view() );
    }

    string AssetMeta::makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride, const vector<AssetImportOutput>& listOutput,
                                const vector<AssetMaterialRemap>& listMaterialRemap )
    {
        AssetMeta meta;
        meta._guid               = guid.toString();
        meta._source             = PathText::getFileNamePart( sourcePath );
        meta._listImportOverride = listOverride;
        meta._listOutput         = listOutput;
        meta._listMaterialRemap  = listMaterialRemap;
        return meta.toXML();
    }

    optional<AssetGUID> AssetMeta::findOutputGUID( string_view outputName ) const
    {
        for ( const AssetImportOutput& output : _listOutput )
        {
            if ( StringUtil::equals( output._name, outputName, TextCase::IgnoreCase ) )
                return AssetGUID::tryParse( output._guid );
        }
        const optional<AssetGUID> sourceGUID = AssetGUID::tryParse( _guid );
        if ( sourceGUID.has_value() == false )
            return nullopt;
        return AssetGUID::fromName( *sourceGUID, outputName );
    }

    bool AssetMeta::hasOutputRow( string_view outputName ) const
    {
        return std::any_of( _listOutput.begin(), _listOutput.end(), [outputName]( const AssetImportOutput& output )
        { return StringUtil::equals( output._name, outputName, TextCase::IgnoreCase ); } );
    }

    bool AssetMeta::saveBeside( const AbsolutePath& sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride, const vector<AssetMaterialRemap>& listMaterialRemap )
    {
        if ( FileUtil::writeFile( makePath( sourcePath ), makeText( sourcePath.str(), guid, listOverride, {}, listMaterialRemap ) ).has_value() )
            return true;
        SW_LOG_ERROR_ID( "AssetMeta.WriteFailed", "Could not write the asset identity beside '%#'", sourcePath.str() );
        return false;
    }

    bool AssetIdentityRules::assignNewIdentity( const AbsolutePath& absPath, string_view assetID ) const
    {
        const AssetGUID guid = AssetGUID::create();
        switch ( classify( assetID ) )
        {
            case AssetIdentityKind::Skipped:
            case AssetIdentityKind::Sidecar:
            {
                return true;
            }
            case AssetIdentityKind::Header:
            {
                const AbsolutePath diskPath = absPath;
                string             text;
                optional<string>   written;
                if ( FileUtil::readTextFile( diskPath, text ).has_value() )
                    written = AssetGUIDHeader::write( text, guid ); // 선언이 깨진 글은 없음이다 — 머리를 붙여 정상으로 보이게 하지 않는다
                if ( written.has_value() && FileUtil::writeFile( diskPath, *written ).has_value() )
                {
                    AssetIndex::record( guid, assetID ); // 실행 중 색인도 안다 — 이 에셋을 가리키는 참조가 다음 기동 전에도 GUID 로 쓰인다
                    return true;
                }
                break;
            }
            case AssetIdentityKind::Source:
            {
                // 베낀 서술의 임포트 예외 · 머티리얼 리맵은 지킨다(유니티 Duplicate 와 같다) — 복사본은 새 에셋이지만 같은 임포트 설정이다. 읽지 못한 서술은 오류를 남기고 설정 없이 새로 쓴다(복사본의 정체성이 먼저다).
                const AbsolutePath metaPath = AssetMeta::makePath( absPath );
                AssetMeta          copied;
                string             copiedText;
                if ( FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, copiedText ).has_value() )
                    (void)copied.parseXML( copiedText, AssetMeta::makePath( assetID ) ); // 지면 `copied` 는 빈 값 그대로다(`parseXML` 은 다 읽었을 때만 옮긴다)
                if ( AssetMeta::saveBeside( absPath, guid, copied._listImportOverride, copied._listMaterialRemap ) )
                {
                    AssetIndex::record( guid, assetID );
                    return true;
                }
                break;
            }
        }
        SW_LOG_ERROR_ID( "AssetIdentity.AssignFailed", "Could not give '%#' its asset GUID - run py -3 -m Scripts asset-ids --fix", assetID );
        return false;
    }

    bool AssetIdentityRules::writeHeaderText( const AbsolutePath& absPath, string_view assetID, string_view text, bool* pOutbWritten ) const
    {
        if ( pOutbWritten != nullptr )
            *pOutbWritten = false;
        string           existing;
        const ReadResult read = FileUtil::readOptionalTextFile( absPath, existing );
        if ( read == ReadResult::Invalid )
        {
            // 없는 파일처럼 쓰면 있던 GUID 를 잃는다(잠김 · 디스크).
            SW_LOG_ERROR_ID( "AssetIdentity.WriteSourceNotRead", "'%#' could not be read - not written, its asset guid would be lost", absPath.str() );
            return false;
        }
        // 임포트 산출물에 저장 입구로 쓰는 글은 머리를 받지 않는다(`writeImportOutput` 와 같은 규칙). 정체성은 원본 `.meta` 의 산출물 표 줄이다.
        // 머리를 든 파일은 손 에셋이라 머리를 지킨다 — 임포트가 그 자리를 덮을지는 덮어쓰기 확인(`AssetImportDigestUtil`)이 먼저 정하고, 덮으면 지운 뒤 쓴다.
        const AssetIdentityKind      kind        = assetID.empty() ? AssetIdentityKind::Skipped : classify( assetID );
        const optional<AbsolutePath> contentRoot = kind == AssetIdentityKind::Header ? AssetPaths::findContentRoot( absPath, assetID ) : nullopt;
        const bool                   bOutput     = contentRoot.has_value() && isImportOutput( *contentRoot, absPath, assetID );
        const bool                   bHeader     = kind == AssetIdentityKind::Header && bOutput == false;
        const string                 existingLF  = StringUtil::replace( existing, "\r", "" ); // 체크아웃이 줄 끝을 바꿔도 같은 내용으로 본다
        string                       desired     = bOutput ? AssetGUIDHeader::remove( text ) : read == ReadResult::Read ? AssetGUIDHeader::carryOver( existingLF, text )
                                                                                                                        : string( text );
        const AssetGUIDHeaderState   state       = AssetGUIDHeader::read( desired )._state;
        // 있던 머리를 읽지 못하면 옮겨 쓰지 못한다 — 새 GUID 로 덮으면 그 에셋을 가리키던 참조가 끊긴다.
        const bool bBrokenHeader = bHeader && ( state == AssetGUIDHeaderState::Invalid || AssetGUIDHeader::read( existingLF )._state == AssetGUIDHeaderState::Invalid );
        if ( bBrokenHeader )
        {
            SW_LOG_ERROR_ID( "AssetIdentity.WriteInvalidHeader", "'%#' has a broken asset guid header - not written (run py -3 -m Scripts asset-ids)", assetID );
            return false;
        }
        optional<AssetGUID> newGUID;
        if ( bHeader && state == AssetGUIDHeaderState::Missing )
        {
            newGUID = AssetGUID::create();
            desired = *AssetGUIDHeader::write( desired, *newGUID ); // `Missing` 인 글은 선언이 닫혀 있다
        }
        if ( read == ReadResult::Read && existingLF == desired )
            return true;
        if ( FileUtil::writeFile( absPath, desired ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetIdentity.WriteFailed", "Could not write '%#'", absPath.str() );
            return false;
        }
        if ( newGUID.has_value() )
            AssetIndex::record( *newGUID, assetID ); // 실행 중 색인도 안다(`assignNewIdentity` 와 같다)
        if ( pOutbWritten != nullptr )
            *pOutbWritten = true;
        return true;
    }

    bool AssetIdentityRules::writeImportOutput( const AbsolutePath& absPath, string_view bytes )
    {
        if ( AssetGUIDHeader::read( bytes )._state == AssetGUIDHeaderState::Missing )
            return FileUtil::writeFile( absPath, bytes ).has_value();
        return FileUtil::writeFile( absPath, AssetGUIDHeader::remove( bytes ) ).has_value();
    }

    bool AssetIdentityRules::writeHeaderText( const AbsolutePath& absPath, string_view text ) const
    {
        const AssetPaths* pPaths  = engine::findSubsystem<AssetPaths>();
        const string      assetID = pPaths != nullptr ? pPaths->toAssetID( absPath ) : string{};
        return writeHeaderText( absPath, assetID, text );
    }

    bool AssetIdentityRules::replaceContentKeepingIdentity( const AbsolutePath& targetAbs, string_view targetID, const AbsolutePath& newContentAbs ) const
    {
        const AssetIdentityKind kind = classify( targetID );
        if ( kind == AssetIdentityKind::Header )
        {
            string oldText;
            string newText;
            if ( FileUtil::readTextFile( targetAbs, oldText ).has_value() == false || FileUtil::readTextFile( newContentAbs, newText ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetIdentity.ReplaceUnreadable", "Could not read '%#' or the new content '%#' - nothing was replaced", targetID, string( newContentAbs.str() ) );
                return false;
            }
            const AssetGUIDHeader header = AssetGUIDHeader::read( oldText );
            if ( header._state != AssetGUIDHeaderState::Found )
            {
                SW_LOG_ERROR_ID( "AssetIdentity.ReplaceNoIdentity", "'%#' has no asset GUID to keep - run py -3 -m Scripts asset-ids --fix first, nothing was replaced", targetID );
                return false;
            }
            // 쓰기는 임시 파일을 바꿔 끼운다(`writeFile`) — 지면 옛 글이 그대로다.
            const optional<string> replaced = AssetGUIDHeader::write( newText, *header._guid );
            if ( replaced.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetIdentity.ReplaceBrokenDeclaration", "The new content '%#' has an unclosed XML declaration - nothing was replaced", string( newContentAbs.str() ) );
                return false;
            }
            if ( FileUtil::writeFile( targetAbs, *replaced ).has_value() )
                return true;
            SW_LOG_ERROR_ID( "AssetIdentity.ReplaceWriteFailed", "Could not write '%#' - nothing was replaced", targetID );
            return false;
        }
        if ( kind == AssetIdentityKind::Source && FileUtil::isRegularFile( AssetMeta::makePath( targetAbs ) ) == false )
        {
            SW_LOG_ERROR_ID( "AssetIdentity.ReplaceNoIdentity", "'%#' has no asset GUID to keep - run py -3 -m Scripts asset-ids --fix first, nothing was replaced", targetID );
            return false;
        }
        // 원본 · 정체성이 없는 파일은 바이트만 바꾼다(곁의 .meta 는 그대로). 지면 옛 바이트로 되돌린다.
        const AbsolutePath backupAbs = targetAbs.appendSuffix( ".replacing" );
        if ( FileUtil::copyFile( targetAbs, backupAbs ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetIdentity.ReplaceWriteFailed", "Could not write '%#' - nothing was replaced", targetID );
            return false;
        }
        if ( FileUtil::copyFile( newContentAbs, targetAbs ).has_value() )
        {
            (void)FileUtil::tryRemoveFile( backupAbs ); // 남아도 다음 바꾸기가 덮는다
            return true;
        }
        if ( FileUtil::copyFile( backupAbs, targetAbs ).has_value() )
        {
            (void)FileUtil::tryRemoveFile( backupAbs );
            SW_LOG_ERROR_ID( "AssetIdentity.ReplaceWriteFailed", "Could not write '%#' - nothing was replaced", targetID );
            return false;
        }
        SW_LOG_ERROR_ID( "AssetIdentity.ReplaceRestoreFailed", "Could not replace '%#' nor put it back - the old bytes are kept in '%#'", targetID, backupAbs.str() );
        return false;
    }

    string AssetIdentityIssue::toString() const
    {
        StringBuilder<constant::buffer::kMax512> builder;
        switch ( _kind )
        {
            case AssetIdentityIssueKind::DuplicateGUID:
            {
                builder.appendFormat( "%#: has the same GUID as %# - a copy needs a new GUID (py -3 -m Scripts asset-ids --fix)", _assetID, _otherAssetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::MissingHeader:
            {
                builder.appendFormat( "%#: has no <?asset guid?> header (py -3 -m Scripts asset-ids --fix)", _assetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::InvalidHeader:
            {
                builder.appendFormat( "%#: the <?asset guid?> header is unreadable, misplaced or repeated", _assetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::MissingMeta:
            {
                builder.appendFormat( "%#: has no .meta beside it (py -3 -m Scripts asset-ids --fix)", _assetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::OrphanMeta:
            {
                builder.appendFormat( "%#: its source file is missing - move the .meta with the file or let asset-ids --fix reattach it", _assetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::InvalidMeta:
            {
                builder.appendFormat( "%#: the .meta is unreadable or names another source file", _assetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::InvalidRedirect:
            {
                builder.appendFormat( "%#: an <IdentityRedirect> row of the redirect table is malformed (see the log)", _assetID );
                return string( builder.view() );
            }
            case AssetIdentityIssueKind::Unreadable:
            {
                builder.appendFormat( "%#: could not be read", _assetID );
                return string( builder.view() );
            }
        }
        return _assetID;
    }

    AssetDatabase AssetDatabase::build( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue )
    {
        using Internal = AssetDatabaseInternal;
        // 순서를 고정한다 — 겹친 GUID 의 어느 쪽이 남는지가 목록 순서에 기대지 않게.
        vector<const AssetIdentityFile*> listSorted;
        unordered_set<AssetIDKey>        setSourceID;
        unordered_set<AssetIDKey>        setSidecarID;
        for ( const AssetIdentityFile& file : listFile )
        {
            listSorted.push_back( &file );
            const AssetIdentityKind kind = rules.classify( file._assetID );
            if ( kind == AssetIdentityKind::Source )
                setSourceID.insert( AssetIDKey( file._assetID ) );
            else if ( kind == AssetIdentityKind::Sidecar )
                setSidecarID.insert( AssetIDKey( file._assetID ) );
        }
        VectorUtil::sort( listSorted, []( const AssetIdentityFile* pLeft, const AssetIdentityFile* pRight )
        { return pLeft->_assetID < pRight->_assetID; } );

        AssetDatabase                        database;
        vector<AssetIdentityIssue>           listOutputCandidate; // 자기 정체성이 없는 파일 — 원본이 모두 오른 뒤에 산출물인지 보고, 아니면 이 결함이다
        unordered_map<AssetIDKey, AssetMeta> mapSourceMeta;       // 원본 에셋 id(접은 열쇠) → 그 `.meta`(산출물 표를 본다)
        vector<Internal::OutputRow>          listOutputRow;       // 산출물 표의 줄 — 머리 · 서술이 모두 오른 뒤에 올린다
        for ( const AssetIdentityFile* pFile : listSorted )
        {
            const string& assetID = pFile->_assetID;
            switch ( rules.classify( assetID ) )
            {
                case AssetIdentityKind::Skipped:
                {
                    break;
                }
                case AssetIdentityKind::Header:
                {
                    if ( AssetRedirect::isTable( assetID ) && AssetRedirect::makeTableID( assetID, rules._listPackDomain ) == assetID )
                    {
                        const expected<vector<AssetIdentityRedirect>> rows = AssetRedirect::parseIdentityRows( pFile->_text, assetID );
                        if ( rows.has_value() )
                            database._listRedirect.insert( database._listRedirect.end(), rows->begin(), rows->end() );
                        else
                            outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::InvalidRedirect, assetID, {} } );
                    }
                    const AssetGUIDHeader header = AssetGUIDHeader::read( pFile->_text );
                    if ( header._state == AssetGUIDHeaderState::Found )
                        Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *header._guid, assetID, AssetIdentityIssue{ AssetIdentityIssueKind::InvalidHeader, assetID, {} }, outListIssue );
                    else if ( header._state == AssetGUIDHeaderState::Missing )
                        listOutputCandidate.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::MissingHeader, assetID, {} } );
                    else
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::InvalidHeader, assetID, {} } );
                    break;
                }
                case AssetIdentityKind::Sidecar:
                {
                    const string_view sourceID = Internal::toSourceID( assetID );
                    if ( rules.classify( sourceID ) != AssetIdentityKind::Source )
                    {
                        // 곁의 파일이 정체성을 스스로 드는 종류다(머리 글 · 건너뛰는 파일의 .meta 는 짝이 아니다)
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::OrphanMeta, assetID, {} } );
                        break;
                    }
                    AssetMeta                          meta;
                    const optional<AssetGUID>          guid    = meta.parseXML( pFile->_text, assetID );
                    const optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( meta._source );
                    const bool                         bBeside = ContainerUtil::contains( setSourceID, AssetIDKey( sourceID ) );
                    const bool                         bOrphan = guid.has_value() && address->isStored() == false && bBeside == false;
                    if ( bOrphan )
                    {
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::OrphanMeta, assetID, {} } );
                        break;
                    }
                    // 곁에 파일이 있는데 저장소 주소를 적었으면 어느 쪽이 원본인지 둘이 된다 — 고르지 않고 결함이다
                    const bool bNameMismatch = guid.has_value() == false || address->_name != PathText::getFileNamePart( sourceID );
                    if ( bNameMismatch || address->isStored() == bBeside )
                    {
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::InvalidMeta, assetID, {} } );
                        break;
                    }
                    // 산출물 표의 줄도 정체성이다 — 디스크에 산출물이 있든 없든 줄마다 자리를 정해 올린다. 커밋한 서술이 정본이라 임포트하기 전의 클론에서도 같은 색인 · 같은 결함이 나온다
                    // (유니티 `.meta` 의 하위 에셋 표 자리 — 언리얼 에셋 레지스트리도 패키지 파일이 선언한 하위 객체를 그 패키지 자리로 적는다). 자리를 못 정하거나 이름 · GUID 가 틀린 줄은 서술 전체의 결함이다.
                    vector<string> listRowID;
                    bool           bRowsValid = true;
                    for ( size_t rowIndex = 0; rowIndex < meta._listOutput.size(); ++rowIndex )
                    {
                        const AssetImportOutput& output   = meta._listOutput[rowIndex];
                        const optional<string>   outputID = rules.makeOutputID( sourceID, output._name );
                        bool                     bTwice   = false;
                        for ( size_t earlierIndex = 0; earlierIndex < rowIndex; ++earlierIndex )
                        {
                            bTwice = bTwice || StringUtil::equals( meta._listOutput[earlierIndex]._name, output._name, TextCase::IgnoreCase );
                        }
                        const bool bNoOwnPlace = outputID.has_value() == false || bTwice;
                        if ( bNoOwnPlace || AssetGUID::tryParse( output._guid ).has_value() == false )
                        {
                            bRowsValid = false;
                            break;
                        }
                        listRowID.push_back( *outputID );
                    }
                    if ( bRowsValid == false )
                    {
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::InvalidMeta, assetID, {} } );
                        break;
                    }
                    Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *guid, sourceID, AssetIdentityIssue{ AssetIdentityIssueKind::InvalidMeta, assetID, {} }, outListIssue );
                    for ( size_t rowIndex = 0; rowIndex < listRowID.size(); ++rowIndex )
                    {
                        listOutputRow.push_back( Internal::OutputRow{ *AssetGUID::tryParse( meta._listOutput[rowIndex]._guid ), std::move( listRowID[rowIndex] ), assetID } );
                    }
                    mapSourceMeta.insert_or_assign( AssetIDKey( sourceID ), std::move( meta ) );
                    break;
                }
                case AssetIdentityKind::Source:
                {
                    if ( ContainerUtil::contains( setSidecarID, AssetIDKey( AssetMeta::makePath( assetID ) ) ) == false )
                        listOutputCandidate.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::MissingMeta, assetID, {} } );
                    break;
                }
            }
        }
        // 산출물 자리에 자기 정체성(머리 · 곁 `.meta`)을 든 파일이 있으면 그 파일이 정체성이고 표 줄은 오르지 않는다(`AssetIdentityRules::hasOwnIdentity`).
        // 줄을 머리 · 서술 뒤에 따로 올려야 에셋 id 순서(머리가 `.meta` 앞인지 뒤인지)와 무관하게 같은 답이 나온다. 표 줄끼리 겹치는 자리는 그 `.meta` 의 결함이다.
        (void)VectorUtil::removeIf( listOutputRow, [&database]( const Internal::OutputRow& row )
        { return ContainerUtil::contains( database._mapPathToGUID, AssetIDKey( row._assetID ) ); } );
        for ( const Internal::OutputRow& row : listOutputRow )
        {
            Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, row._guid, row._assetID, AssetIdentityIssue{ AssetIdentityIssueKind::InvalidMeta, row._metaID, {} }, outListIssue );
        }
        vector<AssetImportedSource> listSource;
        for ( AssetIdentityIssue& candidate : listOutputCandidate )
        {
            listSource.clear();
            rules.collectImportedSources( candidate._assetID, listSource );
            const auto itSource = std::find_if( listSource.begin(), listSource.end(), [&mapSourceMeta]( const AssetImportedSource& source )
            { return ContainerUtil::contains( mapSourceMeta, AssetIDKey( source._sourceID ) ); } );
            if ( itSource == listSource.end() )
            {
                outListIssue.push_back( std::move( candidate ) ); // 내는 원본이 없다 — 머리 · `.meta` 가 빠진 사람이 적는 에셋이거나 원본을 잃은 산출물이다
                continue;
            }
            // 표의 줄은 위에서 이미 올렸다. 줄이 없는 산출물(표를 아직 커밋하지 않은 임포트 · 새 산출물 종류)은 임포트가 그 줄에 적을 값으로 오른다.
            const AssetMeta&          meta        = mapSourceMeta.find( AssetIDKey( itSource->_sourceID ) )->second;
            const optional<AssetGUID> derivedGUID = meta.findOutputGUID( itSource->_outputName );
            if ( meta.hasOutputRow( itSource->_outputName ) == false && derivedGUID.has_value() )
            {
                Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *derivedGUID, candidate._assetID,
                                        AssetIdentityIssue{ AssetIdentityIssueKind::InvalidMeta, AssetMeta::makePath( itSource->_sourceID ), {} }, outListIssue );
            }
        }
        return database;
    }

    AssetDatabase AssetDatabase::scan( const AbsolutePath& contentRoot, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue, AssetScanCache* pCache )
    {
        using Internal                     = AssetDatabaseInternal;
        const AbsolutePath            root = contentRoot;
        vector<Internal::ScannedFile> listScanned;
        // 원본 뿌리의 파일은 그 도메인 id(`raw/…`)로 든다 — 원본 `.meta` 가 원본과 산출물의 정체성을 든다.
        const auto collectUnder = [&listScanned]( const AbsolutePath& rootPath, string_view domain )
        {
            return FileUtil::forEachFolderEntry( rootPath, ScanDepth::Recursive, [&rootPath, domain, &listScanned]( const FolderEntry& entry )
            {
                if ( entry._bFolder || entry._path.size() <= rootPath.str().size() + 1 )
                    return true;
                const string_view relative = string_view( entry._path ).substr( rootPath.str().size() + 1 );
                // 작업 도메인(시나리오 · 테스트 사본 — 실행이 쓰고 지운다)은 기동 색인에 넣지 않는다: 원본을 머리째 복사해 GUID 가 겹친다. 정체성 규칙(`classify`)은
                // 그 안도 보통 에셋으로 본다 — 사본 안의 가져오기 · 내용 바꾸기가 GUID 를 주고 읽어야 한다(editor.assetidentity).
                if ( domain.empty() && AssetPaths::isScratchAssetID( PathText::normalizeSeparators( relative ) ) )
                    return true;
                string assetID = domain.empty() ? string( relative ) : PathText::joinPath( domain, relative );
                listScanned.push_back( Internal::ScannedFile{ std::move( assetID ), FileUtil::toDiskPath( entry._path ), entry._fileStat } );
                return true;
            } );
        };
        if ( FileUtil::isFolder( root ) == false || collectUnder( root, {} ) == false )
        {
            outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::Unreadable, root.str(), {} } );
            return AssetDatabase{};
        }
        // 원본 뿌리가 없는 체크아웃(원본을 빼고 받음 · 테스트 뿌리)은 그 정체성이 없을 뿐이다. 있는데 읽지 못하면 결함이다.
        const AbsolutePath sourceRoot = AssetPaths::joinContentPath( root, AssetPaths::getDomainName( AssetDomainRole::ImportSource ) );
        if ( FileUtil::isFolder( sourceRoot ) && collectUnder( sourceRoot, AssetPaths::getDomainName( AssetDomainRole::ImportSource ) ) == false )
        {
            outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::Unreadable, sourceRoot.str(), {} } );
            return AssetDatabase{};
        }
        vector<AssetIdentityFile> listFile;
        for ( const Internal::ScannedFile& scanned : listScanned )
        {
            const string&           assetID = scanned._assetID;
            const AssetIdentityKind kind    = rules.classify( assetID );
            if ( kind == AssetIdentityKind::Skipped )
                continue;
            AssetIdentityFile file{ assetID, {} };
            if ( kind == AssetIdentityKind::Header || kind == AssetIdentityKind::Sidecar )
            {
                const vector<uint8>* pCached = pCache != nullptr ? pCache->find( assetID, scanned._fileStat ) : nullptr;
                if ( pCached != nullptr )
                {
                    file._text.assign( pCached->begin(), pCached->end() );
                }
                else if ( FileUtil::readTextFile( scanned._absPath, file._text ).has_value() == false )
                {
                    outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::Unreadable, assetID, {} } );
                    continue;
                }
                else if ( pCache != nullptr )
                {
                    const optional<string> payload = Internal::makeScanPayload( kind, assetID, file._text );
                    if ( payload.has_value() )
                        pCache->record( assetID, scanned._fileStat, vector<uint8>( payload->begin(), payload->end() ) );
                }
            }
            listFile.push_back( std::move( file ) );
        }
        return build( listFile, rules, outListIssue );
    }

    bool AssetIdentityRules::readDiskText( const DiskPath& path, string& outText )
    {
        return FileUtil::readTextFile( path, outText ).has_value();
    }

    optional<AssetGUID> AssetIdentityRules::readIdentity( const DiskPath& absPath, string_view assetID, TextReader readText ) const
    {
        const AssetIdentityKind kind = classify( assetID );
        string                  text;
        if ( kind == AssetIdentityKind::Header )
        {
            if ( readText( absPath, text ) == false )
                return nullopt;
            const AssetGUIDHeader header = AssetGUIDHeader::read( text );
            if ( header._state != AssetGUIDHeaderState::Missing )
                return header._guid; // 깨진 머리는 없음이다 — 산출물로 짐작하지 않는다
        }
        else if ( kind == AssetIdentityKind::Source )
        {
            const DiskPath metaPath = AssetMeta::makePath( absPath );
            if ( FileUtil::isRegularFile( metaPath ) )
            {
                AssetMeta meta;
                return readText( metaPath, text ) ? meta.parseXML( text, AssetMeta::makePath( assetID ) ) : nullopt;
            }
        }
        else
        {
            return nullopt;
        }
        // 자기 정체성이 없는 파일은 임포트 산출물일 수 있다 — 원본의 `.meta` 와 산출물 이름이 정체성이다.
        const optional<AbsolutePath> contentRoot = AssetPaths::findContentRoot( absPath, assetID );
        if ( contentRoot.has_value() == false )
            return nullopt;
        vector<AssetImportedSource> listSource;
        collectImportedSources( assetID, listSource );
        for ( const AssetImportedSource& source : listSource )
        {
            const AbsolutePath sourceMetaPath = AssetMeta::makePath( makeSourceDiskPath( *contentRoot, source._sourceID ) );
            if ( FileUtil::isRegularFile( sourceMetaPath ) == false || readText( sourceMetaPath, text ) == false )
                continue;
            AssetMeta meta;
            return meta.parseXML( text, AssetMeta::makePath( source._sourceID ) ).has_value() ? meta.findOutputGUID( source._outputName ) : nullopt;
        }
        return nullopt;
    }

    optional<string> AssetDatabase::findPath( const AssetGUID& guid ) const
    {
        const auto found = _mapGUIDToPath.find( guid );
        if ( found == _mapGUIDToPath.end() )
            return nullopt;
        return found->second;
    }

    optional<AssetGUID> AssetDatabase::findGUID( string_view assetID ) const
    {
        const auto found = _mapPathToGUID.find( AssetIDKey( assetID ) );
        if ( found == _mapPathToGUID.end() )
            return nullopt;
        return found->second;
    }

    AssetIndexLayer AssetDatabase::makeIndexLayer( string_view sourceName ) const
    {
        AssetIndexLayer layer{ string( sourceName ), {}, _listRedirect };
        layer._listEntry.reserve( _mapGUIDToPath.size() );
        for ( const auto& [guid, assetID] : _mapGUIDToPath )
        {
            layer._listEntry.push_back( AssetIndexEntry{ guid, assetID } );
        }
        return layer;
    }
} // namespace sw
