#include "pch.h"

#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetScanCache.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "sw/config/ScriptReadMembers/AssetDatabase.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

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
                return PathUtil::joinPath( scratchDomain, contentRest );
            }

            /** @brief 원본 `.meta` 산출물 표의 한 줄입니다. `build` 가 서술을 모두 올린 뒤에 올린다. */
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
            static void registerGUID( unordered_map<AssetGUID, string>& inoutGUIDToPath, unordered_map<AssetIDKey, AssetGUID>& inoutPathToGUID, const AssetGUID& guid,
                                      string_view assetID, const AssetIdentityIssue& pathTaken, vector<AssetIdentityIssue>& outIssues )
            {
                const auto found = inoutGUIDToPath.find( guid );
                if ( found != inoutGUIDToPath.end() )
                {
                    outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::DuplicateGUID, string( assetID ), found->second } );
                    return;
                }
                if ( inoutPathToGUID.emplace( AssetIDKey( assetID ), guid ).second == false )
                {
                    outIssues.push_back( pathTaken );
                    return;
                }
                inoutGUIDToPath.emplace( guid, string( assetID ) );
            }

            /** @brief @p assetID 가 도메인 뿌리의 리다이렉트 표(`<도메인>/redirects.xml`)이면 true 입니다 — 판정이 그 글을 본다. */
            [[nodiscard]] static bool isRootRedirectTable( string_view assetID )
            {
                return AssetRedirect::isTable( assetID ) && AssetRedirect::makeTableID( assetID ) == assetID;
            }

            /** @brief 훑은 파일 하나입니다. */
            struct ScannedFile
            {
                string       _assetID;
                AbsolutePath _absPath;
                FileStat     _fileStat{};
            };

            /** @brief `build` 가 파일을 종류마다 올리며 채우는 것들입니다(모두 `build` 의 지역 · 색인). */
            struct BuildState
            {
                const AssetIdentityRules&             _rules;
                unordered_map<AssetGUID, string>&     _guidToPath;
                unordered_map<AssetIDKey, AssetGUID>& _pathToGUID;
                vector<AssetIdentityRedirect>&        _redirects;
                const unordered_set<AssetIDKey>&      _sourceIDSet;
                const unordered_set<AssetIDKey>&      _sidecarIDSet;
                unordered_map<AssetIDKey, AssetMeta>& _sourceMetaMap;    ///< 원본 에셋 id(접은 열쇠) → 그 `.meta`
                vector<OutputRow>&                    _outputRows;       ///< 산출물 표의 줄
                vector<AssetIdentityIssue>&           _outputCandidates; ///< 자기 정체성이 없는 파일
                vector<AssetIdentityIssue>&           _outIssues;

                void skipFile( const AssetIdentityFile& /*file*/ ) {}

                void addSidecarFile( const AssetIdentityFile& file )
                {
                    const string&     assetID  = file._assetID;
                    const string_view sourceID = AssetMeta::getSourcePath( assetID ); // 서술 에셋 id(`a/b.png.meta`)의 원본 에셋 id(`a/b.png`)
                    if ( _rules.classify( sourceID ) != AssetIdentityType::Source )
                    {
                        // 곁의 파일이 정체성을 스스로 드는 종류다(건너뛰는 파일 · 서술의 .meta 는 짝이 아니다)
                        _outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::OrphanMeta, assetID, {} } );
                        return;
                    }
                    AssetMeta                          meta;
                    const optional<AssetGUID>          guid    = meta.parseXML( file._text, assetID );
                    const optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( meta._source );
                    const bool                         bBeside = ContainerUtil::contains( _sourceIDSet, AssetIDKey( sourceID ) );
                    const bool                         bOrphan = guid.has_value() && address->isStoredExternally() == false && bBeside == false;
                    if ( bOrphan )
                    {
                        _outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::OrphanMeta, assetID, {} } );
                        return;
                    }
                    // 곁에 파일이 있는데 저장소 주소를 적었으면 어느 쪽이 원본인지 둘이 된다 — 고르지 않고 결함이다
                    const bool bNameMismatch = guid.has_value() == false || address->_name != PathUtil::getFileNamePart( sourceID );
                    if ( bNameMismatch || address->isStoredExternally() == bBeside )
                    {
                        _outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::InvalidMeta, assetID, {} } );
                        return;
                    }
                    // 산출물 표의 줄도 정체성이다 — 디스크에 산출물이 있든 없든 줄마다 자리를 정해 올린다. 커밋한 서술이 정본이라 임포트하기 전의 클론에서도 같은 색인 · 같은 결함이 나온다
                    // (유니티 `.meta` 의 하위 에셋 표 자리 — 언리얼 에셋 레지스트리도 패키지 파일이 선언한 하위 객체를 그 패키지 자리로 적는다). 자리를 못 정하거나 이름 · GUID 가 틀린 줄은 서술 전체의 결함이다.
                    vector<string> rowIDs;
                    bool           bRowsValid = true;
                    for ( size_t rowIndex = 0; rowIndex < meta._outputs.size(); ++rowIndex )
                    {
                        const AssetImportOutput& output      = meta._outputs[rowIndex];
                        const optional<string>   outputID    = _rules.makeOutputID( sourceID, output._name );
                        const bool               bTwice      = meta.findOutputRow( output._name ) != &output; // 같은 이름의 앞 줄이 있다
                        const bool               bNoOwnPlace = outputID.has_value() == false || bTwice;
                        if ( bNoOwnPlace || AssetGUID::tryParse( output._guid ).has_value() == false )
                        {
                            bRowsValid = false;
                            break;
                        }
                        rowIDs.push_back( *outputID );
                    }
                    if ( bRowsValid == false )
                    {
                        _outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::InvalidMeta, assetID, {} } );
                        return;
                    }
                    registerGUID( _guidToPath, _pathToGUID, *guid, sourceID, AssetIdentityIssue{ AssetIdentityIssueType::InvalidMeta, assetID, {} }, _outIssues );
                    for ( size_t rowIndex = 0; rowIndex < rowIDs.size(); ++rowIndex )
                    {
                        _outputRows.push_back( OutputRow{ *AssetGUID::tryParse( meta._outputs[rowIndex]._guid ), std::move( rowIDs[rowIndex] ), assetID } );
                    }
                    _sourceMetaMap.insert_or_assign( AssetIDKey( sourceID ), std::move( meta ) );
                }

                void addSourceFile( const AssetIdentityFile& file )
                {
                    const string& assetID = file._assetID;
                    if ( isRootRedirectTable( assetID ) )
                    {
                        const expected<vector<AssetIdentityRedirect>> rows = AssetRedirect::parseIdentityRows( file._text, assetID );
                        if ( rows.has_value() )
                            _redirects.insert( _redirects.end(), rows->begin(), rows->end() );
                        else
                            _outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::InvalidRedirect, assetID, {} } );
                    }
                    if ( ContainerUtil::contains( _sidecarIDSet, AssetIDKey( AssetMeta::makePath( assetID ) ) ) == false )
                        _outputCandidates.push_back( AssetIdentityIssue{ AssetIdentityIssueType::MissingMeta, assetID, {} } );
                }
            };

            /** @brief 정체성 종류 하나가 하는 일입니다. */
            struct IdentityTypeOps
            {
                bool ( *_pHasOwnIdentity )( const DiskPath& absPath );
                void ( BuildState::*_pAddToDatabase )( const AssetIdentityFile& file );
                bool _bNamedByMeta; ///< 곁의 `.meta` 가 정체성을 든다 — 새 정체성을 주면 `.meta` 를 쓴다
            };

            [[nodiscard]] static bool hasNoIdentity( const DiskPath& /*absPath*/ ) { return false; }
            [[nodiscard]] static bool isItsOwnIdentity( const DiskPath& /*absPath*/ ) { return true; }
            [[nodiscard]] static bool hasMetaBeside( const DiskPath& absPath ) { return FileUtil::isRegularFile( AssetMeta::makePath( absPath ) ); }
        };

        /** @brief 정체성 종류의 표입니다. 줄 순서가 열거자 순서입니다(순서 · 줄 수가 틀리면 컴파일되지 않는다). */
        constexpr EnumArray<AssetIdentityType, AssetDatabaseInternal::IdentityTypeOps> kIdentityTypeOps =
            EnumArray<AssetIdentityType, AssetDatabaseInternal::IdentityTypeOps>::makeKeyed( {
                {AssetIdentityType::Skipped,          { &AssetDatabaseInternal::hasNoIdentity, &AssetDatabaseInternal::BuildState::skipFile, false }},
                {AssetIdentityType::Sidecar, { &AssetDatabaseInternal::isItsOwnIdentity, &AssetDatabaseInternal::BuildState::addSidecarFile, false }},
                { AssetIdentityType::Source,      { &AssetDatabaseInternal::hasMetaBeside, &AssetDatabaseInternal::BuildState::addSourceFile, true }},
        } );
    } // namespace

    void AssetIdentityRules::validate( ValidationContext& context ) const
    {
        const auto validateTexts = [&context]( const vector<string>& texts, const utf8* pKey )
        {
            if ( ContainerUtil::containsIf( texts, []( const string& text )
            { return text.empty(); } ) )
                context.addError( "AssetIdentityRules.EmptyEntry", "'%#' has an empty entry", pKey );
        };
        validateTexts( _skipPatterns, "_skipPatterns" );
        if ( _importedFolders.empty() )
            context.addError( "AssetIdentityRules.NoImportedFolder", "'_importedFolders' is empty" );
        for ( const AssetImportedFolder& folder : _importedFolders )
        {
            if ( folder._folder.empty() )
                context.addError( "AssetIdentityRules.EmptyEntry", "an '_importedFolders' entry has an empty folder name" );
            validateTexts( folder._sourceExtensions, "_importedFolders._sourceExtensions" );
            validateTexts( folder._outputSuffixes, "_importedFolders._outputSuffixes" );
            for ( const AssetFormatFolder& format : folder._formatFolders )
            {
                if ( format._suffix.empty() || format._folder.empty() )
                    context.addError( "AssetIdentityRules.EmptyEntry", "'_importedFolders._formatFolders' has an entry with an empty '_suffix' or '_folder'" );
            }
        }
    }

    bool AssetImportedFolder::isUnderFolder( string_view path, string_view folder )
    {
        // 앞에 `/` 를 붙여 도메인 바로 아래 폴더도 같은 꼴(`/<폴더>/`)로 찾는다.
        string wrapped{ "/" };
        wrapped.append( StringUtil::toLower( PathUtil::normalizePath( path ).str().c_str() ) );
        string marker{ "/" };
        marker.append( StringUtil::toLower( string( folder ).c_str() ) );
        marker.append( "/" );
        return folder.empty() == false && wrapped.find( marker ) != string::npos;
    }

    bool AssetImportedFolder::isExcludedFromPack( string_view path ) const
    {
        if ( _bPackedSource == false || isUnderFolder( path, _folder ) == false )
            return false;
        const string_view fileName    = PathUtil::getFileNamePart( path );
        const auto        endsWithAny = [fileName]( const vector<string>& suffixes )
        {
            return ContainerUtil::containsIf( suffixes, [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix, TextCase::IgnoreCase ); } );
        };
        return endsWithAny( _sourceExtensions ) == false && endsWithAny( _outputSuffixes ) == false;
    }

    string AssetImportedFolder::makePackedOutputID( string_view sourceID, string_view folder, string_view sourceExtension, string_view outputName )
    {
        const string lowered    = PathUtil::normalizePath( sourceID ).str();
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

    string_view AssetImportedFolder::findFormatFolder( string_view outputName ) const
    {
        const auto found = std::find_if( _formatFolders.begin(), _formatFolders.end(), [outputName]( const AssetFormatFolder& format )
        { return StringUtil::endsWith( outputName, format._suffix ); } );
        return found == _formatFolders.end() ? string_view{} : string_view{ found->_folder };
    }

    string AssetImportedFolder::makeFormatFolderID( string_view sideFolderID, string_view formatFolder ) const
    {
        // 끝에 `/` 를 붙여 원본 폴더 자신(`common/models`)도 같은 꼴로 찾는다.
        string side = PathUtil::normalizePath( sideFolderID ).str();
        side.push_back( '/' );
        string marker{ "/" };
        marker.append( _folder ).append( "/" );
        const size_t position = side.find( marker );
        const bool   bUnder   = position != string::npos && position > 0;
        if ( bUnder == false )
            return {};
        string folderID = side.substr( 0, position + 1 );
        folderID.append( formatFolder ).append( side.substr( position + marker.size() - 1 ) );
        folderID.pop_back();
        return folderID;
    }

    string AssetImportedFolder::placeOutput( string_view sideID ) const
    {
        string            side         = PathUtil::normalizePath( sideID ).str();
        const string_view formatFolder = findFormatFolder( side );
        string            marker{ "/" };
        marker.append( formatFolder ).append( "/" );
        const size_t position  = formatFolder.empty() ? string::npos : side.rfind( marker );
        const bool   bDirectly = position != string::npos && side.find( '/', position + marker.size() ) == string::npos;
        string       placed    = bDirectly ? makeFormatFolderID( string_view{ side }.substr( 0, position ), formatFolder ) : string{};
        if ( placed.empty() )
            return side;
        placed.append( side.substr( position + marker.size() - 1 ) );
        return placed;
    }

    string AssetImportedFolder::findSideOutput( string_view outputID ) const
    {
        string     output = PathUtil::normalizePath( outputID ).str();
        const bool bFile  = PathUtil::getFileNamePart( output ).find( '.' ) != string_view::npos;
        if ( placeOutput( output ) != output )
            return {};
        string sourceMarker{ "/" };
        sourceMarker.append( _folder ).append( "/" );
        const size_t middleEnd = bFile ? output.rfind( '/' ) : output.size();
        for ( const AssetFormatFolder& format : _formatFolders )
        {
            if ( bFile && StringUtil::endsWith( output, format._suffix ) == false )
                continue; // 다른 형식 폴더에 두는 종류. 폴더는 접미사가 없어 이름이 맞는 줄을 찾는다
            string formatMarker{ "/" };
            formatMarker.append( format._folder ).append( "/" );
            const size_t position    = output.find( formatMarker );
            const size_t middleBegin = position + formatMarker.size();
            const bool   bUnderHead  = position != string::npos && position > 0 && output.find( sourceMarker ) >= position;
            if ( bUnderHead == false || middleEnd <= middleBegin )
                continue;
            string side = output.substr( 0, position );
            side.append( sourceMarker ).append( output.substr( middleBegin, middleEnd - middleBegin ) ).append( "/" ).append( format._folder ).append( output.substr( middleEnd ) );
            return side;
        }
        return output;
    }

    const string* AssetImportedFolder::findSourceExtension( ContentRootType sourceRoot, string_view body ) const
    {
        const bool bRootMatches = _bPackedSource == ( sourceRoot != ContentRootType::Source );
        if ( bRootMatches == false || body.empty() )
            return nullptr;
        const string* const pExtension = VectorUtil::findIf( _sourceExtensions, [body]( const string& extension )
        { return StringUtil::endsWith( body, extension ); } );
        const bool          bHasStem   = pExtension != nullptr && body.size() > pExtension->size();
        return bHasStem ? pExtension : nullptr;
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
        const bool   bRaw          = AssetPaths::findRootType( sourceFolderID ) == ContentRootType::Source;
        const string contentFolder = bRaw ? findImportSourceContentID( sourceFolderID ) : AssetPaths::normalizeAssetID( sourceFolderID );
        if ( contentFolder.empty() || digestFileName.empty() )
            return {};
        return AssetPaths::makeAssetID( contentFolder, digestFileName );
    }

    vector<string> AssetIdentityRules::makeFormatFolderIDs( string_view sideFolderID ) const
    {
        vector<string> folderIDs;
        for ( const AssetImportedFolder& imported : _importedFolders )
        {
            for ( const AssetFormatFolder& format : imported._formatFolders )
            {
                string folderID = imported.makeFormatFolderID( sideFolderID, format._folder );
                if ( folderID.empty() == false )
                    folderIDs.push_back( std::move( folderID ) );
            }
        }
        VectorUtil::sortUnique( folderIDs );
        return folderIDs;
    }

    AbsolutePath AssetIdentityRules::makeSourceDiskPath( const AbsolutePath& contentRoot, string_view sourceID )
    {
        return AssetPaths::joinContentPath( contentRoot, sourceID );
    }

    bool AssetIdentityRules::isImportSource( string_view sourceFolder, string_view path ) const
    {
        bool bSource = false;
        forEachSourceExtension( sourceFolder, [&bSource, path]( string_view extension )
        { bSource = bSource || PathUtil::hasExtension( path, extension ); } );
        return bSource;
    }

    AssetIdentityType AssetIdentityRules::classify( string_view assetID ) const
    {
        for ( const string& pattern : _skipPatterns )
        {
            if ( StringUtil::matchesWildcard( pattern, assetID ) )
                return AssetIdentityType::Skipped;
        }
        return AssetMeta::isSidecarPath( assetID ) ? AssetIdentityType::Sidecar : AssetIdentityType::Source;
    }

    bool AssetIdentityRules::hasOwnIdentity( const DiskPath& absPath, string_view assetID ) const
    {
        return kIdentityTypeOps[classify( assetID )]._pHasOwnIdentity( absPath );
    }

    expected<string> AssetIdentityRules::makeIdentityReference( string_view assetID, const optional<AssetGUID>& guid ) const
    {
        if ( guid.has_value() )
            return AssetIndex::makeReferenceText( *guid );
        if ( classify( assetID ) == AssetIdentityType::Skipped )
            return string{ assetID };
        return unexpected( Error{ ErrorType::NotFound, "an asset has no identity (.meta or a source .meta row)", assetID } );
    }

    void AssetIdentityRules::collectImportedSources( string_view outputID, vector<AssetImportedSource>& outSources ) const
    {
        // 산출물은 사람이 적는 뿌리의 맨 id 다. 그 콘텐츠 경로가 원본의 콘텐츠 경로와 같고, 형식 폴더에 둔 것은 줄마다 줄기 꼴로 되돌린다.
        const string      contentID = PathUtil::normalizePath( outputID ).str();
        const string_view fileName  = PathUtil::getFileNamePart( contentID );
        const bool        bFile     = fileName.find( '.' ) != string_view::npos; // 폴더는 접미사를 보지 않는다
        if ( contentID.empty() || AssetPaths::findRootType( contentID ) == ContentRootType::Source )
            return;
        for ( const AssetImportedFolder& imported : _importedFolders )
        {
            const bool bOutput = ContainerUtil::containsIf( imported._outputSuffixes, [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix ); } );
            if ( bFile && bOutput == false )
                continue;
            // 줄기 끝을 뒤에서부터 옮긴다 — 마지막 조각은 확장자를 뺀 두 줄기(첫 점 앞 · 마지막 점 앞), 그 앞 조각은 폴더 이름도 줄기다.
            // 도메인 마디는 줄기가 아니다(원본은 도메인 폴더 안에만 있다).
            const string sideID    = imported.findSideOutput( contentID );
            const size_t domainEnd = AssetPaths::parseDomain( sideID )._domain.size();
            for ( size_t segmentEnd = sideID.size(); segmentEnd > domainEnd; )
            {
                const size_t slash        = sideID.rfind( '/', segmentEnd - 1 );
                const size_t segmentStart = slash == string::npos ? 0 : slash + 1;
                const string segment      = sideID.substr( segmentStart, segmentEnd - segmentStart );
                const size_t firstStem    = segment.find( '.' );
                const size_t lastStem     = segment.rfind( '.' );
                const size_t stemEnds[]   = { firstStem == string::npos ? segment.size() : firstStem, lastStem == string::npos ? segment.size() : lastStem };
                for ( size_t stemIndex = 0; stemIndex < SW_COUNT_OF( stemEnds ); ++stemIndex )
                {
                    const bool bSameAsFirstStem = stemIndex > 0 && stemEnds[stemIndex] == stemEnds[0];
                    if ( stemEnds[stemIndex] == 0 || bSameAsFirstStem )
                        continue;
                    const size_t stemEnd = segmentStart + stemEnds[stemIndex];
                    for ( const string& extension : imported._sourceExtensions )
                    {
                        // 원본 도메인 줄의 원본은 `raw/` + 같은 자리, 팩 포함 줄(음성)은 콘텐츠 트리의 같은 자리다.
                        string stemSource = sideID.substr( 0, stemEnd );
                        stemSource.append( extension );
                        outSources.push_back( AssetImportedSource{ imported._bPackedSource ? std::move( stemSource ) : makeImportSourceID( stemSource ), sideID.substr( stemEnd ) } );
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
        const string                lowered     = PathUtil::normalizePath( sourceID ).str();
        const string                loweredName = StringUtil::toLower( string( outputName ).c_str() );
        const ContentRootType       sourceRoot  = AssetPaths::findRootType( lowered );
        const string                contentID   = findImportSourceContentID( lowered );
        vector<AssetImportedSource> sources;
        for ( const AssetImportedFolder& imported : _importedFolders )
        {
            // 원본 도메인 줄은 `raw/` 를 뗀 자리가, 팩 포함 줄은 사람이 적는 뿌리의 원본 id 그대로가 산출물의 콘텐츠 경로를 준다.
            const string_view   body       = imported._bPackedSource ? string_view{ lowered } : string_view{ contentID };
            const string* const pExtension = imported.findSourceExtension( sourceRoot, body );
            if ( pExtension == nullptr )
                continue;
            string outputID;
            if ( imported._bPackedSource )
            {
                // 팩 포함 원본은 콘텐츠 트리의 `_folder` 안에만 있다. 런타임 곁 파일 규칙과 같은 함수로 짓는다.
                outputID = AssetImportedFolder::makePackedOutputID( lowered, imported._folder, *pExtension, loweredName );
            }
            else
            {
                string stemOutput{ body.substr( 0, body.size() - pExtension->size() ) };
                stemOutput.append( loweredName );
                outputID = AssetPaths::normalizeAssetID( imported.placeOutput( stemOutput ) );
            }
            if ( outputID.empty() )
                continue;
            // 거꾸로 풀어 같은 원본 · 같은 이름이 나와야 한다 — 그 원본에서 나오지 않는 종류(`_outputSuffixes` 밖)를 걸러 낸다
            sources.clear();
            collectImportedSources( outputID, sources );
            for ( const AssetImportedSource& candidate : sources )
            {
                if ( candidate._sourceID == lowered && candidate._outputName == loweredName )
                    return outputID;
            }
        }
        return nullopt;
    }

    void AssetIdentityRules::matchImportedOutputs( const vector<string>& sourceIDs, const vector<string>& outputIDs, vector<size_t>& outSourceIndices ) const
    {
        unordered_map<string, size_t> sourceIndexMap; // 원본 id(정규화) → 번호
        for ( size_t index = 0; index < sourceIDs.size(); ++index )
        {
            sourceIndexMap.emplace( PathUtil::normalizePath( sourceIDs[index] ).str(), index );
        }
        outSourceIndices.assign( outputIDs.size(), kNoImportedSource );
        vector<AssetImportedSource> candidates;
        for ( size_t outputIndex = 0; outputIndex < outputIDs.size(); ++outputIndex )
        {
            candidates.clear();
            collectImportedSources( outputIDs[outputIndex], candidates );
            for ( const AssetImportedSource& candidate : candidates )
            {
                const auto itSource = sourceIndexMap.find( PathUtil::normalizePath( candidate._sourceID ).str() );
                if ( itSource == sourceIndexMap.end() )
                    continue;
                outSourceIndices[outputIndex] = itSource->second;
                break;
            }
        }
    }

    void AssetIdentityRules::collectImportedOutputs( const AbsolutePath& contentRoot, string_view sourceID, vector<string>& outOutputIDs ) const
    {
        // 산출물 자리는 원본의 콘텐츠 경로 줄기다(`makeOutputID`). 원본 도메인 줄은 `raw/` 를 뗀 자리, 팩 포함 줄은 원본 id 그대로다.
        const string          lowered    = PathUtil::normalizePath( sourceID ).str();
        const ContentRootType sourceRoot = AssetPaths::findRootType( lowered );
        const string          body       = sourceRoot == ContentRootType::Source ? findImportSourceContentID( lowered ) : lowered;
        string                stemID;
        for ( const AssetImportedFolder& imported : _importedFolders )
        {
            const string* const pExtension = imported.findSourceExtension( sourceRoot, body );
            if ( pExtension != nullptr )
            {
                stemID = AssetPaths::normalizeAssetID( string_view( body ).substr( 0, body.size() - pExtension->size() ) );
                break;
            }
        }
        const size_t slash = stemID.rfind( '/' );
        if ( stemID.empty() || slash == string::npos )
            return; // 임포트하는 원본이 아니다
        const string       folderID  = stemID.substr( 0, slash );
        const string       stemName  = stemID.substr( slash + 1 );
        const AbsolutePath folderAbs = AssetPaths::joinContentPath( contentRoot, folderID );
        // 목록이 도중에 멈추면 보이는 산출물이 모자란다 — 알리고 모은 데까지 보인다(브라우저 표시용 목록이다).
        const auto collectOrWarn = [&sourceID]( const AbsolutePath& folder, ScanDepth depth, vector<AbsolutePath>& inoutFiles )
        {
            if ( FileUtil::collectFiles( folder, {}, inoutFiles, depth ) == false )
                SW_LOG_WARNING_ID( "AssetIdentity.ImportedOutputsUnlisted", "The imported outputs of '%#' under '%#' could not all be listed - the list may be short", sourceID, folder.str() );
        };
        vector<AbsolutePath> files;
        if ( FileUtil::isFolder( folderAbs ) ) // 클립만 내는 원본은 짝 폴더 없이 형식 폴더에만 산출물이 있다
            collectOrWarn( folderAbs, ScanDepth::TopOnly, files );
        (void)VectorUtil::removeIf( files, [&stemName]( const AbsolutePath& file ) // 뺀 수는 쓰지 않는다
        {
            const string_view fileName = PathUtil::getFileNamePart( file.str() );
            return fileName.size() <= stemName.size() || fileName[stemName.size()] != '.' || StringUtil::startsWith( fileName, stemName, TextCase::IgnoreCase ) == false;
        } );
        const AbsolutePath stemFolder = folderAbs.join( stemName ); // 원본 줄기 폴더(`a.glb` 의 `a/`) 아래 전부
        if ( FileUtil::isFolder( stemFolder ) )
            collectOrWarn( stemFolder, ScanDepth::Recursive, files );
        vector<string> candidateIDs;
        const auto     addCandidate = [this, &candidateIDs]( const AbsolutePath& file, string outputID )
        {
            // 곁 형식 변형(`*.astc.dds`)은 건너뛰는 패턴이라, 손으로 둔 곁 파일(`.bonelod.xml` · 정체성을 든 글)은 자기 정체성이 있어 빠진다
            if ( classify( outputID ) != AssetIdentityType::Skipped && hasOwnIdentity( file, outputID ) == false )
                candidateIDs.push_back( std::move( outputID ) );
        };
        for ( const AbsolutePath& file : files )
        {
            string relative;
            if ( PathUtil::tryMakePathUnderRoot( folderAbs.str(), file.str(), relative ) )
                addCandidate( file, AssetPaths::makeAssetID( folderID, relative ) );
        }
        // 형식 폴더로 나눈 산출물(머티리얼 · 클립 · 리그) — 하위 폴더는 이 줄기 폴더 아래 다른 원본의 것이라 직속만 본다
        for ( const string& formatFolderID : makeFormatFolderIDs( stemID ) )
        {
            const AbsolutePath formatFolderAbs = AssetPaths::joinContentPath( contentRoot, formatFolderID );
            if ( FileUtil::isFolder( formatFolderAbs ) == false )
                continue;
            vector<AbsolutePath> formatFiles;
            collectOrWarn( formatFolderAbs, ScanDepth::TopOnly, formatFiles );
            for ( const AbsolutePath& file : formatFiles )
            {
                addCandidate( file, AssetPaths::makeAssetID( formatFolderID, PathUtil::getFileNamePart( file.str() ) ) );
            }
        }
        vector<size_t> sourceIndices;
        matchImportedOutputs( vector<string>{ lowered }, candidateIDs, sourceIndices );
        for ( size_t index = 0; index < candidateIDs.size(); ++index )
        {
            if ( sourceIndices[index] != kNoImportedSource )
                outOutputIDs.push_back( std::move( candidateIDs[index] ) );
        }
    }

    string AssetIdentityRules::findImportedSource( const AbsolutePath& contentRoot, string_view outputID ) const
    {
        vector<AssetImportedSource> candidates;
        collectImportedSources( outputID, candidates );
        for ( AssetImportedSource& candidate : candidates )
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
        vector<AssetImportedSource> candidates;
        collectImportedSources( assetID, candidates );
        // 원본 파일이나 그 `.meta` 하나면 된다 — 처음 임포트하는 원본은 `.meta` 가 아직 없고, 저장소 밖(`store:`) 원본은 `.meta` 만 있다.
        return ContainerUtil::containsIf( candidates, [&contentRoot]( const AssetImportedSource& candidate )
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
            if ( CharUtil::isLowerHexText( address._contentHash ) == false )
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
        if ( isStoredExternally() == false )
            return _name;
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#%#/%#", kStoreScheme, _contentHash, _name );
        return builder.toString();
    }

    string AssetMeta::toXML() const
    {
        // 저장소의 서술(.meta)과 `Scripts/assets/asset_guid.py` 의 make_meta_text 는 끝 줄바꿈이 없다 — 같은 바이트여야 저장 → 다시 읽기 → 저장이 같고
        // (editor.import_settings 되돌리기), 린트의 글 비교가 에디터가 쓴 서술을 바뀐 것으로 보지 않는다.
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
        for ( const AssetMaterialRemap& remap : staged._materialRemaps )
        {
            const bool bTwice = VectorUtil::findBy<&AssetMaterialRemap::_slot>( staged._materialRemaps, remap._slot ) != &remap; // 같은 슬롯의 앞 줄이 있다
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
        address->_name = PathUtil::getFileNamePart( sourcePath );
        _source        = address->toText();
    }

    string AssetMeta::makePath( string_view sourcePath )
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", sourcePath, kExtension );
        return builder.toString();
    }

    bool AssetMeta::isSidecarPath( string_view path )
    {
        return StringUtil::endsWith( path, kExtension, TextCase::IgnoreCase );
    }

    string_view AssetMeta::getSourcePath( string_view sidecarPath )
    {
        SW_ASSERT( isSidecarPath( sidecarPath ) ); // 부르는 쪽이 서술 id 로 가른 뒤에 부른다
        return sidecarPath.substr( 0, sidecarPath.size() - kExtension.size() );
    }

    string AssetMeta::makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& overrides, const vector<AssetImportOutput>& outputs,
                                const vector<AssetMaterialRemap>& materialRemaps )
    {
        AssetMeta meta;
        meta._guid            = guid.toString();
        meta._source          = PathUtil::getFileNamePart( sourcePath );
        meta._importOverrides = overrides;
        meta._outputs         = outputs;
        meta._materialRemaps  = materialRemaps;
        return meta.toXML();
    }

    optional<AssetGUID> AssetMeta::findOutputGUID( string_view outputName ) const
    {
        const AssetImportOutput* const pRow = findOutputRow( outputName );
        if ( pRow != nullptr )
            return AssetGUID::tryParse( pRow->_guid );
        const optional<AssetGUID> sourceGUID = AssetGUID::tryParse( _guid );
        if ( sourceGUID.has_value() == false )
            return nullopt;
        return AssetGUID::fromName( *sourceGUID, outputName );
    }

    const AssetImportOutput* AssetMeta::findOutputRow( string_view outputName ) const
    {
        return VectorUtil::findIf( _outputs, [outputName]( const AssetImportOutput& output )
        { return StringUtil::equals( output._name, outputName, TextCase::IgnoreCase ); } );
    }

    bool AssetMeta::saveSidecar( const AbsolutePath& sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& overrides, const vector<AssetMaterialRemap>& materialRemaps )
    {
        if ( FileUtil::writeFile( makePath( sourcePath ), makeText( sourcePath.str(), guid, overrides, {}, materialRemaps ) ).has_value() )
            return true;
        SW_LOG_ERROR_ID( "AssetMeta.WriteFailed", "Could not write the asset identity beside '%#'", sourcePath.str() );
        return false;
    }

    bool AssetIdentityRules::assignNewIdentity( const AbsolutePath& absPath, string_view assetID ) const
    {
        if ( kIdentityTypeOps[classify( assetID )]._bNamedByMeta == false )
            return true;
        const AssetGUID guid = AssetGUID::create();
        // 베낀 서술의 임포트 예외 · 머티리얼 리맵은 지킨다(유니티 Duplicate 와 같다) — 복사본은 새 에셋이지만 같은 임포트 설정이다. 읽지 못한 서술은 오류를 남기고 설정 없이 새로 쓴다(복사본의 정체성이 먼저다).
        const AbsolutePath metaPath = AssetMeta::makePath( absPath );
        AssetMeta          copied;
        string             copiedText;
        if ( FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, copiedText ).has_value() )
            (void)copied.parseXML( copiedText, AssetMeta::makePath( assetID ) ); // 지면 `copied` 는 빈 값 그대로다(`parseXML` 은 다 읽었을 때만 옮긴다)
        if ( AssetMeta::saveSidecar( absPath, guid, copied._importOverrides, copied._materialRemaps ) )
        {
            AssetIndex::record( guid, assetID );
            return true;
        }
        SW_LOG_ERROR_ID( "AssetIdentity.AssignFailed", "Could not give '%#' its asset GUID - run py -3 -m Scripts asset-ids --fix", assetID );
        return false;
    }

    bool AssetIdentityRules::writeAssetText( const AbsolutePath& absPath, string_view assetID, string_view text, bool* pbOutWritten ) const
    {
        if ( pbOutWritten != nullptr )
            *pbOutWritten = false;
        string     existing;
        const bool bSame = FileUtil::readOptionalTextFile( absPath, existing ) == ReadResult::Read && StringUtil::replace( existing, "\r", "" ) == text; // 체크아웃이 줄 끝을 바꿔도 같은 내용으로 본다
        if ( bSame == false )
        {
            if ( FileUtil::writeFile( absPath, text ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetIdentity.WriteFailed", "Could not write '%#'", absPath.str() );
                return false;
            }
            if ( pbOutWritten != nullptr )
                *pbOutWritten = true;
        }
        const bool bNamedAsset = assetID.empty() == false && classify( assetID ) == AssetIdentityType::Source;
        if ( bNamedAsset == false || FileUtil::isRegularFile( AssetMeta::makePath( absPath ) ) )
            return true;
        const optional<AbsolutePath> contentRoot = AssetPaths::findContentRoot( absPath, assetID );
        if ( contentRoot.has_value() && isImportOutput( *contentRoot, absPath, assetID ) )
            return true; // 산출물의 정체성은 원본 `.meta` 의 산출물 표 줄이다
        const AssetGUID guid = AssetGUID::create();
        if ( AssetMeta::saveSidecar( absPath, guid ) == false )
            return false;                    // 까닭은 쓰기가 남겼다
        AssetIndex::record( guid, assetID ); // 실행 중 색인도 안다(`assignNewIdentity` 와 같다)
        return true;
    }

    bool AssetIdentityRules::writeAssetText( const AbsolutePath& absPath, string_view text ) const
    {
        const AssetPaths* pPaths  = engine::findSubsystem<AssetPaths>();
        const string      assetID = pPaths != nullptr ? pPaths->toAssetID( absPath ) : string{};
        return writeAssetText( absPath, assetID, text );
    }

    bool AssetIdentityRules::replaceContentKeepingIdentity( const AbsolutePath& targetAbs, string_view targetID, const AbsolutePath& newContentAbs ) const
    {
        if ( classify( targetID ) == AssetIdentityType::Source && FileUtil::isRegularFile( AssetMeta::makePath( targetAbs ) ) == false )
        {
            SW_LOG_ERROR_ID( "AssetIdentity.ReplaceNoIdentity", "'%#' has no asset GUID to keep - run py -3 -m Scripts asset-ids --fix first, nothing was replaced", targetID );
            return false;
        }
        // 바이트만 바꾼다(곁의 .meta 는 그대로). 지면 옛 바이트로 되돌린다.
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
        // 형식 글만 종류마다 다르다. 둘째 자리(`_otherAssetID`)는 겹친 GUID 만 쓴다.
        const utf8* pFormat = nullptr;
        switch ( _type )
        {
            case AssetIdentityIssueType::DuplicateGUID:
            {
                pFormat = "%#: has the same GUID as %# - a copy needs a new GUID (py -3 -m Scripts asset-ids --fix)";
                break;
            }
            case AssetIdentityIssueType::MissingMeta:
            {
                pFormat = "%#: has no .meta beside it (py -3 -m Scripts asset-ids --fix)";
                break;
            }
            case AssetIdentityIssueType::OrphanMeta:
            {
                pFormat = "%#: its source file is missing - move the .meta with the file or let asset-ids --fix reattach it";
                break;
            }
            case AssetIdentityIssueType::InvalidMeta:
            {
                pFormat = "%#: the .meta is unreadable or names another source file";
                break;
            }
            case AssetIdentityIssueType::InvalidRedirect:
            {
                pFormat = "%#: an <IdentityRedirect> row of the redirect table is malformed (see the log)";
                break;
            }
            case AssetIdentityIssueType::Unreadable:
            {
                pFormat = "%#: could not be read";
                break;
            }
        }
        if ( pFormat == nullptr )
            return _assetID;
        StringBuilder<constant::buffer::kMax512> builder;
        if ( _type == AssetIdentityIssueType::DuplicateGUID )
            builder.appendFormat( pFormat, _assetID, _otherAssetID );
        else
            builder.appendFormat( pFormat, _assetID );
        return builder.toString();
    }

    AssetDatabase AssetDatabase::build( const vector<AssetIdentityFile>& files, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outIssues )
    {
        using Internal = AssetDatabaseInternal;
        // 순서를 고정한다 — 겹친 GUID 의 어느 쪽이 남는지가 목록 순서에 기대지 않게.
        vector<const AssetIdentityFile*> sortedList;
        unordered_set<AssetIDKey>        sourceIDSet;
        unordered_set<AssetIDKey>        sidecarIDSet;
        for ( const AssetIdentityFile& file : files )
        {
            sortedList.push_back( &file );
            const AssetIdentityType type = rules.classify( file._assetID );
            if ( type == AssetIdentityType::Source )
                sourceIDSet.insert( AssetIDKey( file._assetID ) );
            else if ( type == AssetIdentityType::Sidecar )
                sidecarIDSet.insert( AssetIDKey( file._assetID ) );
        }
        VectorUtil::sort( sortedList, []( const AssetIdentityFile* pLeft, const AssetIdentityFile* pRight )
        { return pLeft->_assetID < pRight->_assetID; } );

        AssetDatabase                        database;
        vector<AssetIdentityIssue>           outputCandidates; // 자기 정체성이 없는 파일 — 원본이 모두 오른 뒤에 산출물인지 보고, 아니면 이 결함이다
        unordered_map<AssetIDKey, AssetMeta> sourceMetaMap;    // 원본 에셋 id(접은 열쇠) → 그 `.meta`(산출물 표를 본다)
        vector<Internal::OutputRow>          outputRows;       // 산출물 표의 줄 — 서술이 모두 오른 뒤에 올린다
        Internal::BuildState                 state{ rules, database._guidToPath, database._pathToGUID, database._redirects, sourceIDSet, sidecarIDSet, sourceMetaMap, outputRows,
                                                    outputCandidates, outIssues };
        for ( const AssetIdentityFile* pFile : sortedList )
        {
            ( state.*kIdentityTypeOps[rules.classify( pFile->_assetID )]._pAddToDatabase )( *pFile );
        }
        // 산출물 자리에 자기 정체성(곁 `.meta`)을 든 파일이 있으면 그 파일이 정체성이고 표 줄은 오르지 않는다(`AssetIdentityRules::hasOwnIdentity`).
        // 줄을 서술 뒤에 따로 올려야 에셋 id 순서와 무관하게 같은 답이 나온다. 표 줄끼리 겹치는 자리는 그 `.meta` 의 결함이다.
        (void)VectorUtil::removeIf( outputRows, [&database]( const Internal::OutputRow& row )
        { return ContainerUtil::contains( database._pathToGUID, AssetIDKey( row._assetID ) ); } );
        for ( const Internal::OutputRow& row : outputRows )
        {
            Internal::registerGUID( database._guidToPath, database._pathToGUID, row._guid, row._assetID, AssetIdentityIssue{ AssetIdentityIssueType::InvalidMeta, row._metaID, {} }, outIssues );
        }
        vector<AssetImportedSource> sources;
        for ( AssetIdentityIssue& candidate : outputCandidates )
        {
            sources.clear();
            rules.collectImportedSources( candidate._assetID, sources );
            const AssetImportedSource* const pSource = VectorUtil::findIf( sources, [&sourceMetaMap]( const AssetImportedSource& source )
            { return ContainerUtil::contains( sourceMetaMap, AssetIDKey( source._sourceID ) ); } );
            if ( pSource == nullptr )
            {
                outIssues.push_back( std::move( candidate ) ); // 내는 원본이 없다 — `.meta` 가 빠진 사람이 적는 에셋이거나 원본을 잃은 산출물이다
                continue;
            }
            // 표의 줄은 위에서 이미 올렸다. 줄이 없는 산출물(표를 아직 커밋하지 않은 임포트 · 새 산출물 종류)은 임포트가 그 줄에 적을 값으로 오른다.
            const AssetMeta&          meta        = sourceMetaMap.find( AssetIDKey( pSource->_sourceID ) )->second;
            const optional<AssetGUID> derivedGUID = meta.findOutputGUID( pSource->_outputName );
            if ( meta.findOutputRow( pSource->_outputName ) == nullptr && derivedGUID.has_value() )
            {
                Internal::registerGUID( database._guidToPath, database._pathToGUID, *derivedGUID, candidate._assetID,
                                        AssetIdentityIssue{ AssetIdentityIssueType::InvalidMeta, AssetMeta::makePath( pSource->_sourceID ), {} }, outIssues );
            }
        }
        return database;
    }

    AssetDatabase AssetDatabase::scan( const AbsolutePath& contentRoot, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outIssues, AssetScanCache* pCache )
    {
        using Internal = AssetDatabaseInternal;
        vector<Internal::ScannedFile> scannedList;
        if ( FileUtil::isFolder( contentRoot ) == false )
        {
            outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::Unreadable, contentRoot.str(), {} } );
            return AssetDatabase{};
        }
        // 작업 도메인(시나리오 · 테스트 사본)은 콘텐츠 도메인이 아니라 들지 않는다 — 원본을 `.meta` 째 복사해 GUID 가 겹친다. 정체성 규칙(`classify`)은 그 안도 보통 에셋으로
        // 본다(사본 안의 가져오기 · 내용 바꾸기가 GUID 를 주고 읽어야 한다 — editor.asset_identity). 원본 폴더가 없는 체크아웃은 그 정체성이 없을 뿐이고, 있는데 읽지 못하면 결함이다.
        for ( const string& domain : AssetPaths::collectContentDomains( contentRoot, { ContentRootType::Authored, ContentRootType::Source, ContentRootType::Development } ) )
        {
            const AbsolutePath domainFolder = AssetPaths::joinContentPath( contentRoot, domain );
            const bool         bListed      = FileUtil::forEachFolderEntry( domainFolder, ScanDepth::Recursive, [&contentRoot, &scannedList]( const FolderEntry& entry )
            {
                if ( entry._bFolder == false )
                    scannedList.push_back( Internal::ScannedFile{ AssetPaths::toContentAssetID( contentRoot, entry._path ), FileUtil::toDiskPath( entry._path ), entry._fileStat } );
                return true;
            } );
            if ( bListed == false )
            {
                outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::Unreadable, domainFolder.str(), {} } );
                return AssetDatabase{};
            }
        }
        vector<AssetIdentityFile> files;
        for ( const Internal::ScannedFile& scanned : scannedList )
        {
            const string&           assetID = scanned._assetID;
            const AssetIdentityType type    = rules.classify( assetID );
            if ( type == AssetIdentityType::Skipped )
                continue;
            AssetIdentityFile file{ assetID, {} };
            if ( type == AssetIdentityType::Sidecar || Internal::isRootRedirectTable( assetID ) )
            {
                const vector<uint8>* pCached = pCache != nullptr ? pCache->find( assetID, scanned._fileStat ) : nullptr;
                if ( pCached != nullptr )
                {
                    file._text.assign( pCached->begin(), pCached->end() );
                }
                else if ( FileUtil::readTextFile( scanned._absPath, file._text ).has_value() == false )
                {
                    outIssues.push_back( AssetIdentityIssue{ AssetIdentityIssueType::Unreadable, assetID, {} } );
                    continue;
                }
                else if ( pCache != nullptr )
                {
                    pCache->record( assetID, scanned._fileStat, vector<uint8>( file._text.begin(), file._text.end() ) );
                }
            }
            files.push_back( std::move( file ) );
        }
        return build( files, rules, outIssues );
    }

    bool AssetIdentityRules::readDiskText( const DiskPath& path, string& outText )
    {
        return FileUtil::readTextFile( path, outText ).has_value();
    }

    optional<AssetGUID> AssetIdentityRules::readIdentity( const DiskPath& absPath, string_view assetID, TextReader readText ) const
    {
        const AssetIdentityType type = classify( assetID );
        string                  text;
        if ( type == AssetIdentityType::Source )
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
        vector<AssetImportedSource> sources;
        collectImportedSources( assetID, sources );
        for ( const AssetImportedSource& source : sources )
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
        const auto found = _guidToPath.find( guid );
        if ( found == _guidToPath.end() )
            return nullopt;
        return found->second;
    }

    optional<AssetGUID> AssetDatabase::findGUID( string_view assetID ) const
    {
        const auto found = _pathToGUID.find( AssetIDKey( assetID ) );
        if ( found == _pathToGUID.end() )
            return nullopt;
        return found->second;
    }

    AssetIndexLayer AssetDatabase::makeIndexLayer( string_view sourceName ) const
    {
        AssetIndexLayer layer{ string( sourceName ), {}, _redirects };
        layer._entryList.reserve( _guidToPath.size() );
        for ( const auto& [guid, assetID] : _guidToPath )
        {
            layer._entryList.push_back( AssetIndexEntry{ guid, assetID } );
        }
        return layer;
    }
} // namespace sw
