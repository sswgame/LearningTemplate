#include "pch.h"

#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "sw/config/ScriptReadMembers/AssetIdentityRules.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AssetIdentityRulesInternal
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
        };
    } // namespace

    void AssetIdentityRules::validate( ValidationContext& context ) const
    {
        const auto validateTexts = [&context]( const vector<string>& listText, const utf8* pKey )
        {
            if ( ContainerUtil::containsIf( listText, []( const string& text )
            { return text.empty(); } ) )
                context.addError( "AssetIdentityRules.EmptyEntry", "'%#' has an empty entry", pKey );
        };
        validateTexts( _listSkipPattern, "_listSkipPattern" );
        if ( _listImportedFolder.empty() )
            context.addError( "AssetIdentityRules.NoImportedFolder", "'_listImportedFolder' is empty" );
        for ( const AssetImportedFolder& folder : _listImportedFolder )
        {
            if ( folder._folder.empty() )
                context.addError( "AssetIdentityRules.EmptyEntry", "an '_listImportedFolder' entry has an empty folder name" );
            validateTexts( folder._listSourceExtension, "_listImportedFolder._listSourceExtension" );
            validateTexts( folder._listOutputSuffix, "_listImportedFolder._listOutputSuffix" );
            for ( const AssetFormatFolder& format : folder._listFormatFolder )
            {
                if ( format._suffix.empty() || format._folder.empty() )
                    context.addError( "AssetIdentityRules.EmptyEntry", "'_listImportedFolder._listFormatFolder' has an entry with an empty '_suffix' or '_folder'" );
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
        const auto        endsWithAny = [fileName]( const vector<string>& listSuffix )
        {
            return ContainerUtil::containsIf( listSuffix, [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix, TextCase::IgnoreCase ); } );
        };
        return endsWithAny( _listSourceExtension ) == false && endsWithAny( _listOutputSuffix ) == false;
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
        const auto found = std::find_if( _listFormatFolder.begin(), _listFormatFolder.end(), [outputName]( const AssetFormatFolder& format )
        { return StringUtil::endsWith( outputName, format._suffix ); } );
        return found == _listFormatFolder.end() ? string_view{} : string_view{ found->_folder };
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
        for ( const AssetFormatFolder& format : _listFormatFolder )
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
        const string* const pExtension = VectorUtil::findIf( _listSourceExtension, [body]( const string& extension )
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
        return AssetIdentityRulesInternal::makeUnderRootDomain( AssetPaths::getDomainName( AssetDomainRole::ImportSource ), contentID );
    }

    string AssetIdentityRules::findImportSourceContentID( string_view sourceID )
    {
        return AssetIdentityRulesInternal::findContentID( AssetPaths::getDomainName( AssetDomainRole::ImportSource ), sourceID );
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
        vector<string> listFolderID;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            for ( const AssetFormatFolder& format : imported._listFormatFolder )
            {
                string folderID = imported.makeFormatFolderID( sideFolderID, format._folder );
                if ( folderID.empty() == false )
                    listFolderID.push_back( std::move( folderID ) );
            }
        }
        VectorUtil::sortUnique( listFolderID );
        return listFolderID;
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
        for ( const string& pattern : _listSkipPattern )
        {
            if ( StringUtil::matchesWildcard( pattern, assetID ) )
                return AssetIdentityType::Skipped;
        }
        return AssetMeta::isSidecarPath( assetID ) ? AssetIdentityType::Sidecar : AssetIdentityType::Source;
    }

    bool AssetIdentityRules::hasOwnIdentity( const DiskPath& absPath, string_view assetID ) const
    {
        const AssetIdentityType type = classify( assetID );
        return type == AssetIdentityType::Sidecar || ( type == AssetIdentityType::Source && FileUtil::isRegularFile( AssetMeta::makePath( absPath ) ) );
    }

    expected<string> AssetIdentityRules::makeIdentityReference( string_view assetID, const optional<AssetGUID>& guid ) const
    {
        if ( guid.has_value() )
            return AssetIndex::makeReferenceText( *guid );
        if ( classify( assetID ) == AssetIdentityType::Skipped )
            return string{ assetID };
        return unexpected( Error{ Error::Type::NotFound, "an asset has no identity (.meta or a source .meta row)", assetID } );
    }

    void AssetIdentityRules::collectImportedSources( string_view outputID, vector<ImportedSource>& outListSource ) const
    {
        // 산출물은 사람이 적는 뿌리의 맨 id 다. 그 콘텐츠 경로가 원본의 콘텐츠 경로와 같고, 형식 폴더에 둔 것은 줄마다 줄기 꼴로 되돌린다.
        const string      contentID = PathUtil::normalizePath( outputID ).str();
        const string_view fileName  = PathUtil::getFileNamePart( contentID );
        const bool        bFile     = fileName.find( '.' ) != string_view::npos; // 폴더는 접미사를 보지 않는다
        if ( contentID.empty() || AssetPaths::findRootType( contentID ) == ContentRootType::Source )
            return;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            const bool bOutput = ContainerUtil::containsIf( imported._listOutputSuffix, [fileName]( const string& suffix )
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
                        string stemSource = sideID.substr( 0, stemEnd );
                        stemSource.append( extension );
                        outListSource.push_back( ImportedSource{ imported._bPackedSource ? std::move( stemSource ) : makeImportSourceID( stemSource ), sideID.substr( stemEnd ) } );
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
        const string           lowered     = PathUtil::normalizePath( sourceID ).str();
        const string           loweredName = StringUtil::toLower( string( outputName ).c_str() );
        const ContentRootType  sourceRoot  = AssetPaths::findRootType( lowered );
        const string           contentID   = findImportSourceContentID( lowered );
        vector<ImportedSource> listSource;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
        {
            // 원본 도메인 줄은 `raw/` 를 뗀 자리가, 팩 포함 줄은 사람이 적는 뿌리의 원본 id 그대로가 산출물의 콘텐츠 경로를 준다.
            const string_view   body       = imported._bPackedSource ? string_view{ lowered } : string_view{ contentID };
            const string* const pExtension = imported.findSourceExtension( sourceRoot, body );
            if ( pExtension == nullptr )
                continue;
            optional<string> outputID{ std::in_place };
            if ( imported._bPackedSource )
            {
                // 팩 포함 원본은 콘텐츠 트리의 `_folder` 안에만 있다. 런타임 곁 파일 규칙과 같은 함수로 짓는다.
                *outputID = AssetImportedFolder::makePackedOutputID( lowered, imported._folder, *pExtension, loweredName );
            }
            else
            {
                string stemOutput{ body.substr( 0, body.size() - pExtension->size() ) };
                stemOutput.append( loweredName );
                *outputID = AssetPaths::normalizeAssetID( imported.placeOutput( stemOutput ) );
            }
            if ( outputID->empty() )
                continue;
            // 거꾸로 풀어 같은 원본 · 같은 이름이 나와야 한다 — 그 원본에서 나오지 않는 종류(`_listOutputSuffix` 밖)를 걸러 낸다
            listSource.clear();
            collectImportedSources( *outputID, listSource );
            for ( const ImportedSource& candidate : listSource )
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
            mapSourceIndex.emplace( PathUtil::normalizePath( listSourceID[index] ).str(), index );
        }
        outListSourceIndex.assign( listOutputID.size(), kNoImportedSource );
        vector<ImportedSource> listCandidate;
        for ( size_t outputIndex = 0; outputIndex < listOutputID.size(); ++outputIndex )
        {
            listCandidate.clear();
            collectImportedSources( listOutputID[outputIndex], listCandidate );
            for ( const ImportedSource& candidate : listCandidate )
            {
                const auto itSource = mapSourceIndex.find( PathUtil::normalizePath( candidate._sourceID ).str() );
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
        const string          lowered    = PathUtil::normalizePath( sourceID ).str();
        const ContentRootType sourceRoot = AssetPaths::findRootType( lowered );
        const string          body       = sourceRoot == ContentRootType::Source ? findImportSourceContentID( lowered ) : lowered;
        string                stemID;
        for ( const AssetImportedFolder& imported : _listImportedFolder )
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
        const auto collectOrWarn = [&sourceID]( const AbsolutePath& folder, ScanDepth depth, vector<AbsolutePath>& inoutListFile )
        {
            if ( FileUtil::collectFiles( folder, {}, inoutListFile, depth ) == false )
                SW_LOG_WARNING_ID( "AssetIdentity.ImportedOutputsUnlisted", "The imported outputs of '%#' under '%#' could not all be listed - the list may be short", sourceID, folder.str() );
        };
        vector<AbsolutePath> listFile;
        if ( FileUtil::isFolder( folderAbs ) ) // 클립만 내는 원본은 짝 폴더 없이 형식 폴더에만 산출물이 있다
            collectOrWarn( folderAbs, ScanDepth::TopOnly, listFile );
        (void)VectorUtil::removeIf( listFile, [&stemName]( const AbsolutePath& file ) // 뺀 수는 쓰지 않는다
        {
            const string_view fileName = PathUtil::getFileNamePart( file.str() );
            return fileName.size() <= stemName.size() || fileName[stemName.size()] != '.' || StringUtil::startsWith( fileName, stemName, TextCase::IgnoreCase ) == false;
        } );
        const AbsolutePath stemFolder = folderAbs.join( stemName ); // 원본 줄기 폴더(`a.glb` 의 `a/`) 아래 전부
        if ( FileUtil::isFolder( stemFolder ) )
            collectOrWarn( stemFolder, ScanDepth::Recursive, listFile );
        vector<string> listCandidateID;
        const auto     addCandidate = [this, &listCandidateID]( const AbsolutePath& file, string outputID )
        {
            // 곁 형식 변형(`*.astc.dds`)은 건너뛰는 패턴이라, 손으로 둔 곁 파일(`.bonelod.xml` · 정체성을 든 글)은 자기 정체성이 있어 빠진다
            if ( classify( outputID ) != AssetIdentityType::Skipped && hasOwnIdentity( file, outputID ) == false )
                listCandidateID.push_back( std::move( outputID ) );
        };
        for ( const AbsolutePath& file : listFile )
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
            vector<AbsolutePath> listFormatFile;
            collectOrWarn( formatFolderAbs, ScanDepth::TopOnly, listFormatFile );
            for ( const AbsolutePath& file : listFormatFile )
            {
                addCandidate( file, AssetPaths::makeAssetID( formatFolderID, PathUtil::getFileNamePart( file.str() ) ) );
            }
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
        vector<ImportedSource> listCandidate;
        collectImportedSources( outputID, listCandidate );
        for ( ImportedSource& candidate : listCandidate )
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
        vector<ImportedSource> listCandidate;
        collectImportedSources( assetID, listCandidate );
        // 원본 파일이나 그 `.meta` 하나면 된다 — 처음 임포트하는 원본은 `.meta` 가 아직 없고, 저장소 밖(`store:`) 원본은 `.meta` 만 있다.
        return ContainerUtil::containsIf( listCandidate, [&contentRoot]( const ImportedSource& candidate )
        {
            const AbsolutePath sourcePath = makeSourceDiskPath( contentRoot, candidate._sourceID );
            return FileUtil::isRegularFile( sourcePath ) || FileUtil::isRegularFile( AssetMeta::makePath( sourcePath ) );
        } );
    }

    bool AssetIdentityRules::assignNewIdentity( const AbsolutePath& absPath, string_view assetID ) const
    {
        if ( classify( assetID ) != AssetIdentityType::Source )
            return true;
        const AssetGUID guid = AssetGUID::create();
        // 베낀 서술의 임포트 예외 · 머티리얼 리맵은 지킨다(유니티 Duplicate 와 같다) — 복사본은 새 에셋이지만 같은 임포트 설정이다. 읽지 못한 서술은 오류를 남기고 설정 없이 새로 쓴다(복사본의 정체성이 먼저다).
        const AbsolutePath metaPath = AssetMeta::makePath( absPath );
        AssetMeta          copied;
        string             copiedText;
        if ( FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, copiedText ).has_value() )
            (void)copied.parseXML( copiedText, AssetMeta::makePath( assetID ) ); // 지면 `copied` 는 빈 값 그대로다(`parseXML` 은 다 읽었을 때만 옮긴다)
        if ( AssetMeta::saveSidecar( absPath, guid, copied._listImportOverride, copied._listMaterialRemap ) )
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
        const AssetPaths* pPaths  = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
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
        vector<ImportedSource> listSource;
        collectImportedSources( assetID, listSource );
        for ( const ImportedSource& source : listSource )
        {
            const AbsolutePath sourceMetaPath = AssetMeta::makePath( makeSourceDiskPath( *contentRoot, source._sourceID ) );
            if ( FileUtil::isRegularFile( sourceMetaPath ) == false || readText( sourceMetaPath, text ) == false )
                continue;
            AssetMeta meta;
            return meta.parseXML( text, AssetMeta::makePath( source._sourceID ) ).has_value() ? meta.findOutputGUID( source._outputName ) : nullopt;
        }
        return nullopt;
    }
} // namespace sw
