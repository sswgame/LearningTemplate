#include "pch.h"

#include "Editor/Common/Asset/ImportedAssetStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Animation/AnimationSet.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Content/AssetGUID.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 공유 저장소의 TU 로컬 상태 · 도우미입니다. */
        struct ImportedAssetStoreInternal
        {
            /** @brief 글에서 찾는 저장소 구간입니다(`/models/_shared/`). */
            static string makeMarker()
            {
                StringBuilder<constant::buffer::kMax64> markerBuilder;
                markerBuilder.appendFormat( "/%#/%#/", ImportedAssetStore::kModelFolderName, ImportedAssetStore::kStoreFolderName );
                return string( markerBuilder.view() );
            }

            /** @brief 공유 머티리얼 글 @p text 의 텍스처(`"….dds"`) 가운데 모델이 꺼낸 이미지(원본 후보가 `raw/<x>/textures/_shared/…`)의 원본이 하나라도 없으면 false 입니다. */
            static bool hasExtractedImages( const AbsolutePath& contentRoot, string_view text )
            {
                const AssetIdentityRules&               rules = AssetIdentityRules::getProjectRules();
                StringBuilder<constant::buffer::kMax32> endingBuilder;
                endingBuilder.appendFormat( "%#\"", TextureImporter::kImportedExtension );
                const string_view           ending = endingBuilder.view();
                vector<AssetImportedSource> listSource;
                for ( size_t at = text.find( ending ); at != string_view::npos; at = text.find( ending, at + ending.size() ) )
                {
                    const size_t begin = text.rfind( '"', at );
                    if ( begin == string_view::npos )
                        continue;
                    listSource.clear();
                    rules.collectImportedSources( text.substr( begin + 1, at + ending.size() - 1 - ( begin + 1 ) ), listSource );
                    bool bExtracted = false;
                    bool bFound     = false;
                    for ( const AssetImportedSource& source : listSource )
                    {
                        if ( TextureImportConfig::findSharedRuleName( source._sourceID ).empty() )
                            continue; // 손으로 둔 텍스처는 이 임포트의 결과가 아니다
                        bExtracted = true;
                        bFound     = bFound || FileUtil::isRegularFile( AssetIdentityRules::makeSourceDiskPath( contentRoot, source._sourceID ) );
                    }
                    if ( bExtracted && bFound == false )
                        return false;
                }
                return true;
            }

            /** @brief 결과 @p importedPath 가 든 콘텐츠 루트입니다 — 저장소 참조 @p reference 의 도메인(`common` · `game/x`)을 디스크 경로에서 찾는다. 못 찾으면 빈 값입니다. */
            static AbsolutePath findContentRoot( const AbsolutePath& importedPath, const string& reference )
            {
                const string                             domain = reference.substr( 0, reference.find( makeMarker() ) );
                StringBuilder<constant::buffer::kMax256> rootBuilder;
                rootBuilder.appendFormat( "/%#/%#/", domain, ImportedAssetStore::kModelFolderName );
                const size_t rootEnd = importedPath.str().find( rootBuilder.view() );
                return rootEnd == string::npos ? AbsolutePath{} : FileUtil::toDiskPath( string_view( importedPath.str() ).substr( 0, rootEnd ) );
            }
        };
    } // namespace

    string ImportedAssetStore::makeKey( const void* pBytes, size_t byteCount, string_view paramsText )
    {
        // 설정 없는 키는 바이트만의 FNV-1a 64 값이어야 한다. 커밋한 내용 주소 원본(`Content_Raw/<x>/textures/_shared/<규칙>/<키>.png`)의 파일 이름이고,
        // 그 `.meta` GUID 도 이 경로에서 나온다(`writeSourceIfAbsent`). 식을 바꾸면 같은 이미지가 새 이름 · 새 GUID 로 다시 뽑혀 커밋한 파일이 고아가 된다.
        // 설정 글은 길이를 앞에 두고 잇는다(바이트 "ab" + 설정 "c" 와 "a" + "bc" 가 갈린다).
        Hasher hasher;
        hasher.add( static_cast<const uint8*>( pBytes ), byteCount );
        if ( paramsText.empty() == false )
            hasher.add( paramsText, TextCase::Exact );
        return HexUtil::encodeUint64( hasher.finish() );
    }

    bool ImportedAssetStore::writeResultText( const AbsolutePath& diskPath, string_view text )
    {
        return AssetIdentityRules::writeImportOutput( diskPath, text );
    }

    AbsolutePath ImportedAssetStore::findDomainFolder( const AbsolutePath& sourcePath )
    {
        // 원본(`Content_Raw/<x>/models/<y>`)과 같은 자리의 결과 쪽 도메인 폴더(`Content/<x>`)다. 저장소는 결과 트리에 있다.
        const optional<AssetImportDigestUtil::SourceSite> site = AssetImportDigestUtil::findSourceSite( sourcePath, ModelImporter::kImportFolder );
        if ( site.has_value() == false )
            return {};
        return site->_domainFolder.empty() ? site->_contentRoot : AssetPaths::joinContentPath( site->_contentRoot, site->_domainFolder );
    }

    AbsolutePath ImportedAssetStore::makeStorePath( const AbsolutePath& domainFolder, string_view kind, string_view key, string_view extension )
    {
        return domainFolder.join( kModelFolderName ).join( kStoreFolderName ).join( kind ).join( key ).appendSuffix( extension );
    }

    bool ImportedAssetStore::writeIfAbsent( const AbsolutePath& storePath, const void* pBytes, size_t byteCount )
    {
        // 잠그지 않는다: 병렬 임포트의 두 원본이 같은 키를 써도 키가 내용 지문이라 같은 바이트이고, `FileUtil::writeFile` 은 저마다의 임시 파일에 쓴 뒤
        // 바꿔 끼운다(언리얼 DDC 의 내용 주소 쓰기와 같다) — 프로세스 전역 잠금이 지킬 상태가 없다.
        const AbsolutePath path{ storePath };
        if ( FileUtil::exists( path ) )
        {
            vector<uint8> existing;
            const bool    bSame = FileUtil::readFile( path, existing ).has_value() && existing.size() == byteCount && ( byteCount == 0 || Memory::compare( existing.data(), pBytes, byteCount ) == 0 );
            if ( bSame == false )
                SW_LOG_ERROR_ID( "ImportedAssetStore.ContentMismatch", "Shared import result '%#' exists with other bytes (a hash collision or a hand edit) - delete it and import again", path.c_str() );
            return bSame;
        }
        if ( FileUtil::writeFile( path, static_cast<const uint8*>( pBytes ), byteCount ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ImportedAssetStore.WriteFailed", "Failed to write shared import result '%#'", path.c_str() );
            return false;
        }
        return true;
    }

    bool ImportedAssetStore::writeSourceIfAbsent( const AssetPaths& assetPaths, const AbsolutePath& sourcePath, const void* pBytes, size_t byteCount )
    {
        if ( writeIfAbsent( sourcePath, pBytes, byteCount ) == false )
            return false;
        const string       assetID  = assetPaths.toAssetID( sourcePath );
        const AbsolutePath metaPath = AssetMeta::makePath( sourcePath );
        if ( assetID.empty() || FileUtil::isRegularFile( metaPath ) )
            return true;
        return AssetMeta::saveBeside( sourcePath, AssetGUID::fromName( assetID ) );
    }

    void ImportedAssetStore::collectReferences( string_view text, vector<string>& outListPath )
    {
        const string marker = ImportedAssetStoreInternal::makeMarker();
        for ( size_t at = text.find( marker ); at != string_view::npos; at = text.find( marker, at + marker.size() ) )
        {
            const size_t begin = text.rfind( '"', at );
            const size_t end   = text.find( '"', at );
            if ( begin == string_view::npos || end == string_view::npos )
                continue;
            outListPath.push_back( string( text.substr( begin + 1, end - begin - 1 ) ) );
        }
    }

    bool ImportedAssetStore::isReferrer( string_view path )
    {
        // 다른 임포트 결과를 이름으로 가리키는 저작 파일 — 머티리얼 · 애니메이션 셋 · 프리팹 원본(XML). 접미사는 각 종류의 표가 정한다
        return Material::kAssetType.findSuffix( path ) != nullptr || AnimationSet::kAssetType.findSuffix( path ) != nullptr || PrefabAsset::findFileFormat( path ) == SerializeFormat::XML;
    }

    bool ImportedAssetStore::hasReferencedOutputs( const AbsolutePath& importedPath, string_view text )
    {
        vector<string> listReference;
        collectReferences( text, listReference );
        for ( const string& reference : listReference )
        {
            const AbsolutePath contentRoot = ImportedAssetStoreInternal::findContentRoot( importedPath, reference );
            if ( contentRoot.empty() )
                continue; // 풀지 못한 참조는 결과 목록에도 없다(`collectReferencedFiles`)
            const AbsolutePath shared = contentRoot.join( reference );
            string             sharedText;
            if ( FileUtil::isRegularFile( shared ) == false )
                return false;
            if ( isReferrer( reference ) && FileUtil::readTextFile( shared, sharedText ).has_value() && ImportedAssetStoreInternal::hasExtractedImages( contentRoot, sharedText ) == false )
                return false;
        }
        return true;
    }

    void ImportedAssetStore::collectReferencedFiles( const AbsolutePath& importedPath, string_view text, vector<AbsolutePath>& outListPath )
    {
        vector<string> listReference;
        collectReferences( text, listReference );
        VectorUtil::sort( listReference );
        for ( const string& reference : listReference )
        {
            const AbsolutePath contentRoot = ImportedAssetStoreInternal::findContentRoot( importedPath, reference );
            if ( contentRoot.empty() == false )
                outListPath.push_back( contentRoot.join( reference ) );
        }
    }

    bool ImportedAssetStore::collectDomainFolders( const AbsolutePath& contentRoot, vector<AbsolutePath>& inoutListDomainFolder )
    {
        vector<string> listDomain( std::begin( constant::path::kArrSharedPack ), std::end( constant::path::kArrSharedPack ) );
        const size_t   sharedCount = listDomain.size();
        bool           bListed     = AssetPaths::collectGamePackDomains( contentRoot, listDomain );
        for ( size_t index = 0; index < listDomain.size(); ++index )
        {
            const AbsolutePath   folder = contentRoot.join( listDomain[index] );
            vector<AbsolutePath> listFolder{ folder };
            // 게임 팩은 소유자 폴더(`game/<팩>/<미니게임>/models`)마다 저장소가 따로 생긴다(`findDomainFolder`). 그래서 한 층 아래도 본다.
            if ( index >= sharedCount && EditorContentScan::collectFolders( folder, listFolder, ScanDepth::TopOnly ) == false )
                bListed = false;
            for ( const AbsolutePath& candidate : listFolder )
            {
                if ( FileUtil::isFolder( candidate.join( kModelFolderName ).join( kStoreFolderName ) ) )
                    VectorUtil::addUnique( inoutListDomainFolder, candidate );
            }
        }
        return bListed;
    }

    uint32 ImportedAssetStore::removeUnreferenced( const vector<AbsolutePath>& listDomainFolder, vector<string>& inoutListProblem )
    {
        uint32 removedCount = 0;
        for ( const AbsolutePath& domainFolder : listDomainFolder )
        {
            const AbsolutePath store = domainFolder.join( kModelFolderName ).join( kStoreFolderName );
            if ( FileUtil::isFolder( store ) == false )
                continue;
            // 같은 도메인의 임포트 결과(`<x>/models/**`)가 가리키는 파일만 남긴다. 손 데이터는 저장소를 직접 가리키지 않는다(키가 내용과 함께 바뀐다) — 셋의 이름으로 찾는다.
            vector<AbsolutePath> listResult;
            vector<AbsolutePath> listStored;
            const bool           bListed = EditorContentScan::collectFiles( store.getParent(), "", listResult, ScanDepth::Recursive ) && EditorContentScan::collectFiles( store, "", listStored, ScanDepth::Recursive );
            if ( bListed == false )
            {
                // 다 훑지 못한 목록으로 "가리키지 않는다" 를 판정하면 쓰는 파일을 지운다.
                StringBuilder<constant::buffer::kMax512> problemBuilder;
                problemBuilder.appendFormat( "%#: could not list the imported results - nothing is removed from it", store.str() );
                inoutListProblem.push_back( string( problemBuilder.view() ) );
                continue;
            }
            unordered_set<string> setReferenced;
            for ( const AbsolutePath& result : listResult )
            {
                if ( isReferrer( result.str() ) == false )
                    continue;
                string text;
                if ( FileUtil::readTextFile( result, text ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "%#: could not read it to find its shared results - nothing is removed from %#", result.str(), store.str() );
                    inoutListProblem.push_back( string( problemBuilder.view() ) );
                    return removedCount;
                }
                vector<string> listReference;
                collectReferences( text, listReference );
                for ( const string& reference : listReference )
                {
                    setReferenced.insert( string( PathText::getFileNamePart( reference ) ) );
                }
            }
            for ( const AbsolutePath& stored : listStored )
            {
                const string fileName{ PathText::getFileNamePart( stored.str() ) }; // 이름 나누기는 `/` · `\` 를 함께 본다
                if ( setReferenced.find( fileName ) != setReferenced.end() )
                    continue;
                // 키가 내용 해시라 파일 이름만으로 가른다. 저장소 안 파일끼리는 가리키지 않는다.
                if ( FileUtil::removeFile( stored ).has_value() )
                {
                    ++removedCount;
                }
                else
                {
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "%#: could not remove the unreferenced shared result", stored.str() );
                    inoutListProblem.push_back( string( problemBuilder.view() ) );
                }
            }
        }
        return removedCount;
    }
} // namespace sw::editor
