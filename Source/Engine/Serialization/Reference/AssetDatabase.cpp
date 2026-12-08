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
            /** @brief 에셋 id @p assetID 가 도메인 @p domain 아래(`<도메인>/…`, 도메인 이름은 대소문자 무시)면 그 아래 부분(원래 표기)이고, 아니면 빈 글입니다. */
            static string_view findUnderDomain( string_view assetID, string_view domain )
            {
                const bool bUnder = assetID.size() > domain.size() + 1 && ( assetID[domain.size()] == '/' || assetID[domain.size()] == '\\' ) &&
                                    StringUtil::startsWith( assetID, domain, TextCase::IgnoreCase );
                return bUnder ? assetID.substr( domain.size() + 1 ) : string_view{};
            }

            /** @brief 서술 에셋 id(`a/b.png.meta`)의 원본 에셋 id(`a/b.png`)입니다. */
            static string_view toSourceID( string_view sidecarID ) { return sidecarID.substr( 0, sidecarID.size() - AssetMeta::kExtension.size() ); }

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

            /** @brief @p assetID 가 임포트 산출물 자리(산출물 폴더 아래, 원본에서 나오는 접미사)면 true 입니다. 그 정체성은 원본 `.meta` 의 산출물 표 줄이다. */
            [[nodiscard]] static bool isImportOutput( const AssetIdentityRules& rules, string_view assetID )
            {
                vector<AssetImportedSource> listSource;
                rules.collectImportedSources( assetID, listSource );
                return listSource.empty() == false;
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
        validateTexts( _listKeptDerived, "_listKeptDerived" );
        validateTexts( _listPackDomain, "_listPackDomain" );
        if ( _listImportedFolder.empty() )
            context.addError( "AssetIdentityRules.NoImportedFolder", "'_listImportedFolder' is empty" );
        for ( const AssetImportedFolder& folder : _listImportedFolder )
        {
            if ( folder._folder.empty() )
                context.addError( "AssetIdentityRules.EmptyEntry", "an '_listImportedFolder' entry has an empty folder name" );
            if ( folder._packedSourceFolder == folder._folder )
                context.addError( "AssetIdentityRules.PackedSourceInOutputFolder", "'_listImportedFolder' entry '%#' packs its sources in its own output folder", folder._folder );
            validateTexts( folder._listSourceExtension, "_listImportedFolder._listSourceExtension" );
            validateTexts( folder._listOutputSuffix, "_listImportedFolder._listOutputSuffix" );
        }
    }

    bool AssetImportedFolder::isExcludedFromPack( string_view fileName ) const
    {
        if ( _packedSourceFolder.empty() )
            return false;
        return std::none_of( _listSourceExtension.begin(), _listSourceExtension.end(), [fileName]( const string& extension )
        { return PathText::hasExtension( fileName, extension ); } );
    }

    void AssetIdentityRules::assertSourceFolder( [[maybe_unused]] bool bFound, [[maybe_unused]] string_view sourceFolder )
    {
        SW_LOG_ASSERT( bFound, "%# names no source folder '%#' - the importer and the rules disagree", kConfigFile, sourceFolder );
    }

    string AssetIdentityRules::makeImportSourceID( string_view contentID )
    {
        const string id = AssetPaths::normalizeAssetID( contentID );
        if ( id.empty() )
            return {};
        // 작업 도메인 사본은 원본 도메인을 그 안에 둔다(`scratch/<x>` ↔ `scratch/raw/<x>`). 시나리오가 원본과 결과를 한 실행 뿌리 아래에 함께 복사한다.
        const string_view scratchRest = AssetDatabaseInternal::findUnderDomain( id, AssetPaths::kScratchDomain );
        if ( scratchRest.empty() == false )
            return AssetPaths::makeAssetID( AssetPaths::kScratchDomain, AssetPaths::makeAssetID( AssetPaths::kImportSourceDomain, scratchRest ) );
        return AssetPaths::makeAssetID( AssetPaths::kImportSourceDomain, id );
    }

    string AssetIdentityRules::findImportSourceContentID( string_view sourceID )
    {
        const string_view scratchRest = AssetDatabaseInternal::findUnderDomain( sourceID, AssetPaths::kScratchDomain );
        if ( scratchRest.empty() )
            return string( AssetDatabaseInternal::findUnderDomain( sourceID, AssetPaths::kImportSourceDomain ) );
        const string_view contentRest = AssetDatabaseInternal::findUnderDomain( scratchRest, AssetPaths::kImportSourceDomain );
        if ( contentRest.empty() )
            return {};
        StringBuilder<constant::buffer::kMax512> idBuilder;
        idBuilder.appendFormat( "%#/%#", sourceID.substr( 0, sourceID.size() - scratchRest.size() - 1 ), contentRest );
        return string( idBuilder.view() );
    }

    AbsolutePath AssetIdentityRules::makeImportSourceRoot( const AbsolutePath& contentRoot )
    {
        return AssetPaths::joinContentPath( contentRoot, AssetPaths::kImportSourceDomain );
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

    bool AssetIdentityRules::isUnderDerivedFolder( string_view assetID ) const
    {
        // 원본 도메인은 산출물과 같은 폴더 이름을 쓰지만 산출물 자리가 아니다.
        if ( findImportSourceContentID( assetID ).empty() == false )
            return false;
        StringBuilder<constant::buffer::kMax512> wrapped;
        wrapped.appendFormat( "/%#", AssetIDKey( assetID ).view() );
        StringBuilder<constant::buffer::kMax256> marker;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            marker.clear();
            marker.appendFormat( "/%#/", imported._folder );
            if ( wrapped.view().find( marker.view() ) != string_view::npos )
                return true;
        }
        return false;
    }

    expected<string> AssetIdentityRules::makeIdentityReference( string_view assetID, const optional<AssetGUID>& guid ) const
    {
        if ( guid.has_value() )
            return AssetIndex::makeReferenceText( *guid );
        if ( isUnderDerivedFolder( assetID ) )
            return string{ assetID };
        return unexpected( Error{ ErrorKind::NotFound, "an asset has no identity (.meta or header GUID) and is not an import output", assetID } );
    }

    bool AssetIdentityRules::isMisplacedInDerivedFolder( string_view assetID ) const
    {
        if ( classify( assetID ) != AssetIdentityKind::Header || isUnderDerivedFolder( assetID ) == false )
            return false;
        for ( const string& pattern : _listKeptDerived )
        {
            if ( StringUtil::matchesWildcard( pattern, assetID ) )
                return false;
        }
        return true;
    }

    void AssetIdentityRules::collectImportedSources( string_view outputID, vector<AssetImportedSource>& outListSource ) const
    {
        const string      lowered  = PathText::normalizePath( outputID ).str();
        const string_view fileName = PathText::getFileNamePart( lowered );
        const bool        bFile    = fileName.find( '.' ) != string_view::npos; // 폴더는 접미사를 보지 않는다
        if ( findImportSourceContentID( lowered ).empty() == false )
            return; // 원본 도메인 안은 산출물 자리가 아니다
        StringBuilder<constant::buffer::kMax16> sourceDomainPrefix;
        sourceDomainPrefix.appendFormat( "%#/", AssetPaths::kImportSourceDomain );
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            // 원본 도메인 줄의 원본은 `raw/` + 같은 자리, 팩 포함 줄(음성)은 콘텐츠 트리의 이웃 폴더다.
            const string_view sourcePrefix = imported._packedSourceFolder.empty() ? sourceDomainPrefix.view() : string_view{};
            const bool        bOutput      = std::any_of( imported._listOutputSuffix.begin(), imported._listOutputSuffix.end(), [fileName]( const string& suffix )
                        { return StringUtil::endsWith( fileName, suffix ); } );
            if ( bFile && bOutput == false )
                continue;
            StringBuilder<constant::buffer::kMax256> markerBuilder;
            markerBuilder.appendFormat( "/%#/", imported._folder );
            const string_view marker = markerBuilder.view();
            for ( size_t position = lowered.find( marker ); position != string::npos; position = lowered.find( marker, position + 1 ) )
            {
                const size_t tailStart = position + marker.size();
                // 줄기 끝을 뒤에서부터 옮긴다 — 마지막 조각은 확장자를 뺀 두 줄기(첫 점 앞 · 마지막 점 앞), 그 앞 조각은 폴더 이름도 줄기다.
                for ( size_t segmentEnd = lowered.size(); segmentEnd > tailStart; segmentEnd = lowered.rfind( '/', segmentEnd - 1 ) )
                {
                    const size_t slash        = lowered.rfind( '/', segmentEnd - 1 ); // 폴더 표지의 `/` 가 있어 늘 있다
                    const string segment      = lowered.substr( slash + 1, segmentEnd - slash - 1 );
                    const size_t firstStem    = segment.find( '.' );
                    const size_t lastStem     = segment.rfind( '.' );
                    const size_t arrStemEnd[] = { firstStem == string::npos ? segment.size() : firstStem, lastStem == string::npos ? segment.size() : lastStem };
                    for ( size_t stemIndex = 0; stemIndex < SW_COUNT_OF( arrStemEnd ); ++stemIndex )
                    {
                        if ( arrStemEnd[stemIndex] == 0 || ( stemIndex > 0 && arrStemEnd[stemIndex] == arrStemEnd[0] ) )
                            continue;
                        const size_t stemEnd = slash + 1 + arrStemEnd[stemIndex];
                        for ( const string& extension : imported._listSourceExtension )
                        {
                            StringBuilder<constant::buffer::kMax512> sourceBuilder;
                            sourceBuilder.appendFormat( "%#%#/%#/%#%#", sourcePrefix, string_view( lowered ).substr( 0, position ), imported.getSourceFolder(),
                                                        string_view( lowered ).substr( tailStart, stemEnd - tailStart ), extension );
                            outListSource.push_back( AssetImportedSource{ string( sourceBuilder.view() ), lowered.substr( stemEnd ) } );
                        }
                    }
                    if ( slash < tailStart )
                        break; // 산출물 폴더 바로 아래 조각까지 봤다
                }
            }
        }
    }

    optional<string> AssetIdentityRules::makeOutputID( string_view sourceID, string_view outputName ) const
    {
        const string                lowered     = PathText::normalizePath( sourceID ).str();
        const string                loweredName = StringUtil::toLower( string( outputName ).c_str() );
        const string                contentID   = findImportSourceContentID( lowered );
        vector<AssetImportedSource> listSource;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            // 원본 도메인 줄은 `raw/` 를 뗀 자리가, 팩 포함 줄은 원본 id 그대로가 산출물 자리의 앞머리를 준다.
            const bool        bSourceDomain = imported._packedSourceFolder.empty();
            const string_view body          = bSourceDomain ? string_view{ contentID } : string_view{ lowered };
            if ( body.empty() || ( bSourceDomain == false && contentID.empty() == false ) )
                continue;
            StringBuilder<constant::buffer::kMax256> markerBuilder;
            markerBuilder.appendFormat( "/%#/", imported.getSourceFolder() );
            const size_t position = body.rfind( markerBuilder.view() );
            if ( position == string_view::npos || position == 0 )
                continue;
            const string* pExtension = nullptr;
            for ( const string& extension : imported._listSourceExtension )
            {
                if ( pExtension == nullptr && StringUtil::endsWith( body, extension ) )
                    pExtension = &extension;
            }
            const size_t stemStart = position + markerBuilder.view().size();
            if ( pExtension == nullptr || body.size() < stemStart + pExtension->size() )
                continue;
            StringBuilder<constant::buffer::kMax512> outputBuilder;
            outputBuilder.appendFormat( "%#/%#/%#%#", body.substr( 0, position ), imported._folder, body.substr( stemStart, body.size() - pExtension->size() - stemStart ), loweredName );
            // 거꾸로 풀어 같은 원본 · 같은 이름이 나와야 한다 — 그 원본에서 나오지 않는 종류(`_listOutputSuffix` 밖)를 걸러 낸다
            listSource.clear();
            collectImportedSources( outputBuilder.view(), listSource );
            for ( const AssetImportedSource& candidate : listSource )
            {
                if ( candidate._sourceID == lowered && candidate._outputName == loweredName )
                    return string( outputBuilder.view() );
            }
        }
        return nullopt;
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
        if ( text.empty() || text == "." || text == ".." || text.find_first_of( "/\\:" ) != string_view::npos )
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
        string text = XMLSerializer::serialize( this, *StaticType() );
        while ( text.empty() == false && ( text.back() == '\n' || text.back() == '\r' ) )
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
        if ( guid.has_value() )
            *this = std::move( staged );
        return guid;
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

    string AssetMeta::makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride, const vector<AssetImportOutput>& listOutput )
    {
        AssetMeta meta;
        meta._guid               = guid.toString();
        meta._source             = PathText::getFileNamePart( sourcePath );
        meta._listImportOverride = listOverride;
        meta._listOutput         = listOutput;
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

    bool AssetMeta::saveBeside( const AbsolutePath& sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride )
    {
        if ( FileUtil::writeFile( makePath( sourcePath ), makeText( sourcePath.str(), guid, listOverride ) ).has_value() )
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
                // 베낀 서술의 임포트 예외는 지킨다(유니티 Duplicate 와 같다) — 복사본은 새 에셋이지만 같은 임포트 설정이다. 읽지 못한 서술은 오류를 남기고 예외 없이 새로 쓴다(복사본의 정체성이 먼저다).
                const AbsolutePath metaPath = AssetMeta::makePath( absPath );
                AssetMeta          copied;
                string             copiedText;
                const bool         bCopied = FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, copiedText ).has_value() && copied.parseXML( copiedText, AssetMeta::makePath( assetID ) ).has_value();
                if ( AssetMeta::saveBeside( absPath, guid, bCopied ? copied._listImportOverride : vector<AssetImportOverride>{} ) )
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
        // 임포트 산출물 자리에 저장 입구로 쓰는 글도 머리를 벗긴다(`writeImportOutput` 와 같은 규칙). 정체성은 원본 `.meta` 의 산출물 표 줄이다.
        const bool                 bHeaderKind = assetID.empty() == false && classify( assetID ) == AssetIdentityKind::Header;
        const bool                 bOutput     = bHeaderKind && AssetDatabaseInternal::isImportOutput( *this, assetID );
        const bool                 bHeader     = bHeaderKind && bOutput == false;
        const string               existingLF  = StringUtil::replace( existing, "\r", "" ); // 체크아웃이 줄 끝을 바꿔도 같은 내용으로 본다
        string                     desired     = bOutput ? AssetGUIDHeader::remove( text ) : read == ReadResult::Read ? AssetGUIDHeader::carryOver( existingLF, text )
                                                                                                                      : string( text );
        const AssetGUIDHeaderState state       = AssetGUIDHeader::read( desired )._state;
        // 있던 머리를 읽지 못하면 옮겨 쓰지 못한다 — 새 GUID 로 덮으면 그 에셋을 가리키던 참조가 끊긴다.
        if ( bHeader && ( state == AssetGUIDHeaderState::Invalid || AssetGUIDHeader::read( existingLF )._state == AssetGUIDHeaderState::Invalid ) )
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
        vector<const string*>                listOutputID;  // 임포트 산출물 — 원본이 모두 오른 뒤에 줄을 적는다
        unordered_map<AssetIDKey, AssetMeta> mapSourceMeta; // 원본 에셋 id(접은 열쇠) → 그 `.meta`(산출물 표를 본다)
        // 산출물 폴더의 머리 글은 `.meta` 산출물 표가 모두 오른 뒤에 올린다. 표 줄이 그 자리를 가졌으면 머리가 진다(정체성은 표 줄이다 — `readIdentity` 의 산출물 규칙).
        struct DerivedHeader
        {
            const string* _pAssetID;
            AssetGUID     _guid;
        };
        vector<DerivedHeader> listDerivedHeader;
        const auto            headerTaken = []( const string& assetID )
        { return AssetIdentityIssue{ AssetIdentityIssueKind::InvalidHeader, assetID, {} }; };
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
                    if ( header._state == AssetGUIDHeaderState::Found && rules.isUnderDerivedFolder( assetID ) )
                        listDerivedHeader.push_back( DerivedHeader{ &assetID, *header._guid } );
                    else if ( header._state == AssetGUIDHeaderState::Found )
                        Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *header._guid, assetID, headerTaken( assetID ), outListIssue );
                    else if ( header._state == AssetGUIDHeaderState::Missing && rules.isUnderDerivedFolder( assetID ) )
                        listOutputID.push_back( &assetID );
                    else
                        outListIssue.push_back( AssetIdentityIssue{ header._state == AssetGUIDHeaderState::Missing ? AssetIdentityIssueKind::MissingHeader : AssetIdentityIssueKind::InvalidHeader, assetID, {} } );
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
                    if ( guid.has_value() && address->isStored() == false && bBeside == false )
                    {
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::OrphanMeta, assetID, {} } );
                        break;
                    }
                    // 곁에 파일이 있는데 저장소 주소를 적었으면 어느 쪽이 원본인지 둘이 된다 — 고르지 않고 결함이다
                    if ( guid.has_value() == false || address->_name != PathText::getFileNamePart( sourceID ) || address->isStored() == bBeside )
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
                        if ( outputID.has_value() == false || bTwice || AssetGUID::tryParse( output._guid ).has_value() == false )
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
                    const AssetIdentityIssue metaTaken{ AssetIdentityIssueKind::InvalidMeta, assetID, {} };
                    Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *guid, sourceID, metaTaken, outListIssue );
                    for ( size_t rowIndex = 0; rowIndex < listRowID.size(); ++rowIndex )
                    {
                        Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *AssetGUID::tryParse( meta._listOutput[rowIndex]._guid ), listRowID[rowIndex], metaTaken, outListIssue );
                    }
                    mapSourceMeta.insert_or_assign( AssetIDKey( sourceID ), std::move( meta ) );
                    break;
                }
                case AssetIdentityKind::Source:
                {
                    if ( ContainerUtil::contains( setSidecarID, AssetIDKey( AssetMeta::makePath( assetID ) ) ) )
                        break;
                    if ( rules.isUnderDerivedFolder( assetID ) )
                        listOutputID.push_back( &assetID );
                    else
                        outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::MissingMeta, assetID, {} } );
                    break;
                }
            }
        }
        for ( const DerivedHeader& derived : listDerivedHeader )
        {
            Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, derived._guid, *derived._pAssetID, headerTaken( *derived._pAssetID ), outListIssue );
        }
        vector<AssetImportedSource> listSource;
        for ( const string* pOutputID : listOutputID )
        {
            listSource.clear();
            rules.collectImportedSources( *pOutputID, listSource );
            for ( const AssetImportedSource& source : listSource )
            {
                const auto itMeta = mapSourceMeta.find( AssetIDKey( source._sourceID ) );
                if ( itMeta == mapSourceMeta.end() )
                    continue;
                // 표의 줄은 서술을 읽을 때 이미 올렸다. 줄이 없는 산출물(표를 쓰지 않은 자동 실행의 임포트 · 새 산출물 종류)은 임포트가 그 줄에 적을 값으로 오른다.
                const optional<AssetGUID> derivedGUID = itMeta->second.findOutputGUID( source._outputName );
                if ( itMeta->second.hasOutputRow( source._outputName ) == false && derivedGUID.has_value() )
                {
                    Internal::registerGUID( database._mapGUIDToPath, database._mapPathToGUID, *derivedGUID, *pOutputID,
                                            AssetIdentityIssue{ AssetIdentityIssueKind::InvalidMeta, AssetMeta::makePath( source._sourceID ), {} }, outListIssue );
                }
                break;
            }
        }
        return database;
    }

    AssetDatabase AssetDatabase::scan( const AbsolutePath& contentRoot, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue, AssetScanCache* pCache )
    {
        using Internal                     = AssetDatabaseInternal;
        const AbsolutePath            root = contentRoot;
        vector<Internal::ScannedFile> listScanned;
        // 원본 트리(`Content_Raw`)의 파일은 원본 도메인 id(`raw/…`)로 든다 — 원본 `.meta` 가 원본과 산출물의 정체성을 든다.
        const auto collectUnder = [&listScanned]( const AbsolutePath& rootPath, string_view idPrefix )
        {
            return FileUtil::forEachFolderEntry( rootPath, ScanDepth::Recursive, [&rootPath, idPrefix, &listScanned]( const FolderEntry& entry )
            {
                if ( entry._bFolder || entry._path.size() <= rootPath.str().size() + 1 )
                    return true;
                const string_view relative = string_view( entry._path ).substr( rootPath.str().size() + 1 );
                // 작업 도메인(시나리오 · 테스트 사본 — 실행이 쓰고 지운다)은 기동 색인에 넣지 않는다: 원본을 머리째 복사해 GUID 가 겹친다. 정체성 규칙(`classify`)은
                // 그 안도 보통 에셋으로 본다 — 사본 안의 가져오기 · 내용 바꾸기가 GUID 를 주고 읽어야 한다(editor.assetidentity).
                if ( idPrefix.empty() && PathText::normalizePath( relative ).isAtOrUnderComponent( AssetPaths::kScratchDomain ) )
                    return true;
                string assetID{ idPrefix };
                assetID.append( relative );
                listScanned.push_back( Internal::ScannedFile{ std::move( assetID ), FileUtil::toDiskPath( entry._path ), entry._fileStat } );
                return true;
            } );
        };
        if ( FileUtil::isFolder( root ) == false || collectUnder( root, {} ) == false )
        {
            outListIssue.push_back( AssetIdentityIssue{ AssetIdentityIssueKind::Unreadable, root.str(), {} } );
            return AssetDatabase{};
        }
        // 원본 트리가 없는 체크아웃(원본을 빼고 받음 · 테스트 뿌리)은 원본 정체성이 없을 뿐이다. 있는데 읽지 못하면 결함이다.
        const AbsolutePath                      sourceRoot = AssetIdentityRules::makeImportSourceRoot( root );
        StringBuilder<constant::buffer::kMax16> sourcePrefix;
        sourcePrefix.appendFormat( "%#/", AssetPaths::kImportSourceDomain );
        if ( FileUtil::isFolder( sourceRoot ) && collectUnder( sourceRoot, sourcePrefix.view() ) == false )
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

    optional<AssetGUID> AssetIdentityRules::readIdentity( const DiskPath& absPath, string_view assetID ) const
    {
        const AssetIdentityKind kind = classify( assetID );
        string                  text;
        const bool              bHeader = kind == AssetIdentityKind::Header;
        if ( bHeader == false && kind != AssetIdentityKind::Source )
            return nullopt;
        if ( bHeader && FileUtil::readTextFile( absPath, text ).has_value() )
        {
            const optional<AssetGUID> headerGUID = AssetGUIDHeader::read( text )._guid;
            if ( headerGUID.has_value() )
                return headerGUID;
        }
        const DiskPath metaPath = AssetMeta::makePath( absPath );
        if ( bHeader == false && FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, text ).has_value() )
        {
            AssetMeta meta;
            return meta.parseXML( text, AssetMeta::makePath( assetID ) );
        }
        // 자기 정체성이 없는 산출물 자리의 파일은 임포트 산출물이다 — 원본의 `.meta` 와 산출물 이름이 정체성이다.
        if ( isUnderDerivedFolder( assetID ) == false || absPath.str().size() <= assetID.size() )
            return nullopt;
        const AbsolutePath          contentRoot = FileUtil::toDiskPath( absPath.str().substr( 0, absPath.str().size() - assetID.size() ) );
        vector<AssetImportedSource> listSource;
        collectImportedSources( assetID, listSource );
        for ( const AssetImportedSource& source : listSource )
        {
            const AbsolutePath sourceMetaPath = AssetMeta::makePath( makeSourceDiskPath( contentRoot, source._sourceID ) );
            if ( FileUtil::isRegularFile( sourceMetaPath ) == false || FileUtil::readTextFile( sourceMetaPath, text ).has_value() == false )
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
