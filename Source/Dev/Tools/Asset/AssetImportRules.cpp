#include "pch.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

namespace sw
{
    namespace
    {
        /** @brief 패턴 마디 @p patternIndex 부터가 경로 마디 @p textIndex 부터에 모두 맞는지 봅니다. 마디 `**` 만 폴더를 넘습니다. */
        bool matchesPathSegmentsInternal( const vector<string_view>& listPattern, size_t patternIndex, const vector<string_view>& listText, size_t textIndex )
        {
            while ( patternIndex < listPattern.size() )
            {
                if ( listPattern[patternIndex] == "**" )
                {
                    for ( size_t skipIndex = textIndex; skipIndex <= listText.size(); ++skipIndex )
                    {
                        if ( matchesPathSegmentsInternal( listPattern, patternIndex + 1, listText, skipIndex ) )
                            return true;
                    }
                    return false;
                }
                if ( textIndex >= listText.size() || StringUtil::matchesWildcard( listPattern[patternIndex], listText[textIndex] ) == false )
                    return false;
                ++patternIndex;
                ++textIndex;
            }
            return textIndex == listText.size();
        }
    } // namespace

    AssetImportRules::AssetImportRules( const AssetIdentityRules& rules )
        : _rules{ rules }
    {
    }

    void AssetImportRules::assertSourceFolder( [[maybe_unused]] bool bFound, [[maybe_unused]] string_view sourceFolder )
    {
        SW_LOG_ASSERT( bFound, "%# names no source folder '%#' - the importer and the rules disagree", AssetIdentityRules::kConfigFile, sourceFolder );
    }

    bool AssetImportRules::isImportSource( string_view sourceFolder, string_view path ) const
    {
        bool bSource = false;
        forEachSourceExtension( sourceFolder, [&bSource, path]( string_view extension )
        { bSource = bSource || PathUtil::hasExtension( path, extension ); } );
        return bSource;
    }

    string AssetImportRules::makeImportDigestID( string_view sourceFolderID, string_view digestFileName )
    {
        const bool   bRaw          = AssetPaths::findRootType( sourceFolderID ) == ContentRootType::Source;
        const string contentFolder = bRaw ? AssetIdentityRules::findImportSourceContentID( sourceFolderID ) : AssetPaths::normalizeAssetID( sourceFolderID );
        if ( contentFolder.empty() || digestFileName.empty() )
            return {};
        return AssetPaths::makeAssetID( contentFolder, digestFileName );
    }

    vector<string> AssetImportRules::makeFormatFolderIDs( string_view sideFolderID ) const
    {
        vector<string> listFolderID;
        for ( const AssetImportedFolder& imported : _rules._listImportedFolder )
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

    void AssetImportRules::matchImportedOutputs( const vector<string>& listSourceID, const vector<string>& listOutputID, vector<size_t>& outListSourceIndex ) const
    {
        unordered_map<string, size_t> mapSourceIndex; // 원본 id(정규화) → 번호
        for ( size_t index = 0; index < listSourceID.size(); ++index )
        {
            mapSourceIndex.emplace( PathUtil::normalizePath( listSourceID[index] ).str(), index );
        }
        outListSourceIndex.assign( listOutputID.size(), kNoImportedSource );
        vector<AssetIdentityRules::ImportedSource> listCandidate;
        string                                     keyScratch; // 산출물 × 후보만큼 도는 조회 키
        for ( size_t outputIndex = 0; outputIndex < listOutputID.size(); ++outputIndex )
        {
            listCandidate.clear();
            _rules.collectImportedSources( listOutputID[outputIndex], listCandidate );
            for ( const AssetIdentityRules::ImportedSource& candidate : listCandidate )
            {
                PathUtil::normalizePathInto( candidate._sourceID, keyScratch );
                const auto itSource = mapSourceIndex.find( keyScratch );
                if ( itSource == mapSourceIndex.end() )
                    continue;
                outListSourceIndex[outputIndex] = itSource->second;
                break;
            }
        }
    }

    void AssetImportRules::collectImportedOutputs( const AbsolutePath& contentRoot, string_view sourceID, vector<string>& outListOutputID ) const
    {
        // 산출물 자리는 원본의 콘텐츠 경로 줄기다(`makeOutputID`). 원본 도메인 줄은 `raw/` 를 뗀 자리, 팩 포함 줄은 원본 id 그대로다.
        const string          lowered    = PathUtil::normalizePath( sourceID ).str();
        const ContentRootType sourceRoot = AssetPaths::findRootType( lowered );
        const string          body       = sourceRoot == ContentRootType::Source ? AssetIdentityRules::findImportSourceContentID( lowered ) : lowered;
        string                stemID;
        for ( const AssetImportedFolder& imported : _rules._listImportedFolder )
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
            if ( _rules.classify( outputID ) != AssetIdentityType::Skipped && _rules.hasOwnIdentity( file, outputID ) == false )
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

    string AssetImportRules::findImportedSource( const AbsolutePath& contentRoot, string_view outputID ) const
    {
        vector<AssetIdentityRules::ImportedSource> listCandidate;
        _rules.collectImportedSources( outputID, listCandidate );
        for ( AssetIdentityRules::ImportedSource& candidate : listCandidate )
        {
            if ( FileUtil::isRegularFile( AssetIdentityRules::makeSourceDiskPath( contentRoot, candidate._sourceID ) ) )
                return std::move( candidate._sourceID );
        }
        return {};
    }

    bool AssetImportRules::assignNewIdentity( const AbsolutePath& absPath, string_view assetID ) const
    {
        if ( _rules.classify( assetID ) != AssetIdentityType::Source )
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

    bool AssetImportRules::replaceContentKeepingIdentity( const AbsolutePath& targetAbs, string_view targetID, const AbsolutePath& newContentAbs ) const
    {
        if ( _rules.classify( targetID ) == AssetIdentityType::Source && FileUtil::isRegularFile( AssetMeta::makePath( targetAbs ) ) == false )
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

    void AssetImportRules::renameSource( AssetMeta& inoutMeta, string_view sourcePath )
    {
        optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( inoutMeta._source );
        SW_ASSERT( address.has_value() ); // 읽은 서술이면 늘 있다(`AssetMeta::parseXML`)
        if ( address.has_value() == false )
            return;
        address->_name    = PathUtil::getFileNamePart( sourcePath );
        inoutMeta._source = address->toText();
    }

    bool AssetImportRules::matchesPathPattern( string_view pattern, string_view path )
    {
        if ( pattern.find( '/' ) == string_view::npos )
        {
            const size_t lastSlash = path.rfind( '/' );
            return StringUtil::matchesWildcard( pattern, lastSlash == string_view::npos ? path : path.substr( lastSlash + 1 ) );
        }

        return matchesPathSegmentsInternal( StringUtil::split( pattern, "/", StringUtil::kSplitDropEmpty ), 0, StringUtil::split( path, "/", StringUtil::kSplitDropEmpty ), 0 );
    }

    bool AssetImportRules::matchesAnyPathPattern( const vector<string>& listPattern, string_view path )
    {
        for ( const string& pattern : listPattern )
        {
            if ( matchesPathPattern( pattern, path ) )
                return true;
        }
        return false;
    }
} // namespace sw
