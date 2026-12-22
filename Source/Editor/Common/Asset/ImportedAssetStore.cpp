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
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/PathRemoval.h"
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
            /** @brief 공유 머티리얼 글 @p text 의 텍스처(`"….dds"`) 가운데 모델이 꺼낸 이미지(원본 후보가 `raw/<x>/textures/extracted/…`)의 원본이 하나라도 없으면 false 입니다. */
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
                        if ( TextureImportConfig::isSharedSource( source._sourceID ) == false )
                            continue; // 손으로 둔 텍스처는 이 임포트의 결과가 아니다
                        bExtracted = true;
                        bFound     = bFound || FileUtil::isRegularFile( AssetIdentityRules::makeSourceDiskPath( contentRoot, source._sourceID ) );
                    }
                    if ( bExtracted && bFound == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    string ImportedAssetStore::makeKey( const void* pBytes, size_t byteCount, string_view paramsText )
    {
        // 설정 없는 키는 바이트만의 FNV-1a 64 값이어야 한다. 커밋한 내용 주소 원본(`Content_Raw/<x>/textures/extracted/<묶음>/<키>.png`)의 파일 이름이고,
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
        return FileUtil::writeFile( diskPath, text ).has_value();
    }

    AbsolutePath ImportedAssetStore::findDomainFolder( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath )
    {
        // 원본(`Content_Raw/<x>/models/<y>`)과 같은 콘텐츠 경로의 도메인 폴더(`Content/<x>`)다. 저장소는 결과 쪽에 있다.
        const optional<AssetImportDigestUtil::SourceSite> site = AssetImportDigestUtil::findSourceSite( contentRoot, sourcePath, ModelImporter::kImportFolder );
        return site.has_value() ? site->makeOutputDomainFolder() : AbsolutePath{};
    }

    bool ImportedAssetStore::isStoreID( string_view assetID )
    {
        const string contentID = PathText::normalizePath( assetID ).str();
        if ( contentID.empty() || AssetPaths::findRootKind( contentID ) == ContentRootKind::Source )
            return false; // 원본 트리(`raw/`)에는 저장소가 없다
        StringBuilder<constant::buffer::kMax32> componentBuilder;
        componentBuilder.appendFormat( "/%#/", kStoreFolderName );
        return contentID.find( componentBuilder.view() ) != string::npos;
    }

    AbsolutePath ImportedAssetStore::makeStorePath( const AbsolutePath& domainFolder, string_view kind, string_view key, string_view extension )
    {
        return domainFolder.join( kind ).join( kStoreFolderName ).join( key ).appendSuffix( extension );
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

    bool ImportedAssetStore::writeSourceIfAbsent( const AssetPaths& assetPaths, const AbsolutePath& sourcePath, const void* pBytes, size_t byteCount,
                                                  const vector<AssetImportOverride>& listOverride )
    {
        if ( writeIfAbsent( sourcePath, pBytes, byteCount ) == false )
            return false;
        const string       assetID  = assetPaths.toAssetID( sourcePath );
        const AbsolutePath metaPath = AssetMeta::makePath( sourcePath );
        if ( assetID.empty() || FileUtil::isRegularFile( metaPath ) )
            return true;
        return AssetMeta::saveBeside( sourcePath, AssetGUID::fromName( assetID ), listOverride );
    }

    void ImportedAssetStore::collectReferences( string_view text, vector<string>& outListPath )
    {
        // 결과 글의 저장소 참조는 따옴표 안의 산출물 id 다. 저장소 구간이 든 따옴표 글만 본다.
        StringBuilder<constant::buffer::kMax32> componentBuilder;
        componentBuilder.appendFormat( "/%#/", kStoreFolderName );
        const string_view component = componentBuilder.view();
        for ( size_t at = text.find( component ); at != string_view::npos; at = text.find( component, at + component.size() ) )
        {
            const size_t begin = text.rfind( '"', at );
            const size_t end   = text.find( '"', at );
            if ( begin == string_view::npos || end == string_view::npos )
                continue;
            const string_view reference = text.substr( begin + 1, end - begin - 1 );
            if ( isStoreID( reference ) )
                outListPath.push_back( string( reference ) );
        }
    }

    bool ImportedAssetStore::isReferrer( string_view path )
    {
        // 다른 임포트 결과를 이름으로 가리키는 저작 파일 — 머티리얼 · 애니메이션 셋 · 스켈레톤(공유 스켈레톤을 가리키는 변형) · 프리팹 원본(XML). 접미사는 각 종류의 표가 정한다
        return Material::kAssetType.findSuffix( path ) != nullptr || AnimationSet::kAssetType.findSuffix( path ) != nullptr || Skeleton::kAssetType.findSuffix( path ) != nullptr || PrefabAsset::findFileFormat( path ) == SerializeFormat::XML;
    }

    bool ImportedAssetStore::hasReferencedOutputs( const AbsolutePath& importedPath, string_view text )
    {
        vector<string> listReference;
        collectReferences( text, listReference );
        const optional<AbsolutePath> contentRoot = AssetPaths::findContentRootOf( importedPath );
        if ( listReference.empty() || contentRoot.has_value() == false )
            return listReference.empty(); // 뿌리 밖 결과의 참조는 풀 수 없다 — 결과가 다 서지 않은 것으로 본다
        for ( const string& reference : listReference )
        {
            const AbsolutePath shared = AssetPaths::joinContentPath( *contentRoot, reference );
            string             sharedText;
            if ( FileUtil::isRegularFile( shared ) == false )
                return false;
            const bool bImagesMissing = isReferrer( reference ) && FileUtil::readTextFile( shared, sharedText ).has_value() && ImportedAssetStoreInternal::hasExtractedImages( *contentRoot, sharedText ) == false;
            if ( bImagesMissing )
                return false;
        }
        return true;
    }

    void ImportedAssetStore::collectReferencedFiles( const AbsolutePath& importedPath, string_view text, vector<AbsolutePath>& outListPath )
    {
        vector<string> listReference;
        collectReferences( text, listReference );
        const optional<AbsolutePath> contentRoot = AssetPaths::findContentRootOf( importedPath );
        if ( contentRoot.has_value() == false )
            return; // 풀지 못한 참조는 결과 목록에도 없다
        VectorUtil::sort( listReference );
        for ( const string& reference : listReference )
        {
            outListPath.push_back( AssetPaths::joinContentPath( *contentRoot, reference ) );
        }
    }

    bool ImportedAssetStore::collectDomainFolders( const AbsolutePath& contentRoot, vector<AbsolutePath>& inoutListDomainFolder )
    {
        // 팩은 콘텐츠 뿌리에서 나열한다 — 모델 원본이 모두 사라진 팩의 저장소도 거둔다.
        vector<string> listDomain( std::begin( constant::path::kArrSharedPack ), std::end( constant::path::kArrSharedPack ) );
        const size_t   sharedCount = listDomain.size();
        bool           bListed     = AssetPaths::collectGamePackDomains( contentRoot, listDomain );
        for ( size_t index = 0; index < listDomain.size(); ++index )
        {
            const AbsolutePath   folder = AssetPaths::joinContentPath( contentRoot, listDomain[index] );
            vector<AbsolutePath> listFolder{ folder };
            // 게임 팩은 소유자 폴더(`game/<팩>/<미니게임>/models`)마다 저장소가 따로 생긴다(`findDomainFolder`). 그래서 한 층 아래도 본다.
            const bool bGamePackFolder = index >= sharedCount && FileUtil::isFolder( folder );
            if ( bGamePackFolder && EditorContentScan::collectFolders( folder, listFolder, ScanDepth::TopOnly ) == false )
                bListed = false;
            for ( const AbsolutePath& candidate : listFolder )
            {
                for ( const string_view kind : kArrStoreKind )
                {
                    if ( FileUtil::isFolder( candidate.join( kind ).join( kStoreFolderName ) ) )
                        VectorUtil::addUnique( inoutListDomainFolder, candidate );
                }
            }
        }
        return bListed;
    }

    uint32 ImportedAssetStore::removeUnreferenced( const vector<AbsolutePath>& listDomainFolder, vector<string>& inoutListProblem )
    {
        uint32 removedCount = 0;
        for ( const AbsolutePath& domainFolder : listDomainFolder )
        {
            // 같은 도메인의 글(`Content/<x>/**` — 임포트 결과와 손 데이터)이 가리키는 파일만 남긴다. 손 데이터는 저장소를 직접 가리키지 않는다(키가 내용과 함께 바뀐다) — 셋의 이름으로 찾는다.
            vector<AbsolutePath> listResult;
            vector<AbsolutePath> listStored;
            vector<AbsolutePath> listStore;
            for ( const string_view kind : kArrStoreKind )
            {
                AbsolutePath store = domainFolder.join( kind ).join( kStoreFolderName );
                if ( FileUtil::isFolder( store ) )
                    listStore.push_back( std::move( store ) );
            }
            if ( listStore.empty() )
                continue;
            bool bListed = EditorContentScan::collectFiles( domainFolder, "", listResult, ScanDepth::Recursive );
            for ( const AbsolutePath& store : listStore )
            {
                if ( EditorContentScan::collectFiles( store, "", listStored, ScanDepth::Recursive ) == false )
                    bListed = false;
            }
            if ( bListed == false )
            {
                // 다 훑지 못한 목록으로 "가리키지 않는다" 를 판정하면 쓰는 파일을 지운다.
                StringBuilder<constant::buffer::kMax512> problemBuilder;
                problemBuilder.appendFormat( "%#: could not list the imported results - nothing is removed from it", domainFolder.str() );
                inoutListProblem.push_back( problemBuilder.toString() );
                continue;
            }
            unordered_set<string> uniqueReferenced;
            for ( const AbsolutePath& result : listResult )
            {
                if ( isReferrer( result.str() ) == false )
                    continue;
                string text;
                if ( FileUtil::readTextFile( result, text ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "%#: could not read it to find its shared results - nothing is removed from %#", result.str(), domainFolder.str() );
                    inoutListProblem.push_back( problemBuilder.toString() );
                    return removedCount;
                }
                vector<string> listReference;
                collectReferences( text, listReference );
                for ( const string& reference : listReference )
                {
                    uniqueReferenced.insert( string( PathText::getFileNamePart( reference ) ) );
                }
            }
            vector<AbsolutePath> listUnreferenced;
            for ( const AbsolutePath& stored : listStored )
            {
                const string fileName{ PathText::getFileNamePart( stored.str() ) }; // 이름 나누기는 `/` · `\` 를 함께 본다
                if ( uniqueReferenced.find( fileName ) != uniqueReferenced.end() )
                    continue;
                // 키가 내용 해시라 파일 이름만으로 가른다. 저장소 안 파일끼리는 가리키지 않는다.
                listUnreferenced.push_back( stored );
            }
            vector<uint8> listRemoved;
            removedCount += engine::removePaths( listUnreferenced, engine::PathRemoval::File, listRemoved );
            for ( size_t index = 0; index < listUnreferenced.size(); ++index )
            {
                if ( listRemoved[index] == SW_TRUE )
                    continue;
                StringBuilder<constant::buffer::kMax512> problemBuilder;
                problemBuilder.appendFormat( "%#: could not remove the unreferenced shared result", listUnreferenced[index].str() );
                inoutListProblem.push_back( problemBuilder.toString() );
            }
        }
        return removedCount;
    }
} // namespace sw::editor
