#include "pch.h"

#include "Engine/World/Scene/ScenePreloadList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneDocument.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct ScenePreloadListInternal
        {
            /** @brief 프리로드할 에셋 경로인가 — 확장자가 있고(내장 id 가 아니고) 씬 파일(저작본 · 쿠킹본)이 아니다. */
            static bool isPreloadable( string_view path )
            {
                const string_view extension = PathUtil::getExtension( path );
                if ( extension.empty() )
                    return false;
                return SceneDocument::kAssetType.findSuffix( path, { AssetSuffixRole::CookSource, AssetSuffixRole::Cooked } ) == nullptr;
            }
        };
    } // namespace

    string ScenePreloadList::makeListPath( string_view scenePath )
    {
        // 저작본 · 쿠킹본만 받는다. 맨 `.scene` 은 파일이 없는 별칭이다.
        return SceneDocument::kAssetType.makeCompanionPath( scenePath, { AssetSuffixRole::CookSource, AssetSuffixRole::Cooked }, kExtension );
    }

    void ScenePreloadList::collect( const SceneIterationKey& key, const GameObjectManager& objects, vector<string>& outListPath )
    {
        outListPath.clear();
        objects.forEachGameObject( key, [&outListPath]( const GameObject* pObject )
        {
            for ( Component* pComponent : pObject->getComponents() )
            {
                if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                    continue;
                ComponentAssetPathUtil::forEachAssetPath( *pComponent, SW_DELEGATE_LAMBDA( AssetPathVisitor, [&outListPath]( const AssetPathValue& value )
                {
                    const string_view path = value.getPath();
                    if ( ScenePreloadListInternal::isPreloadable( path ) )
                        outListPath.push_back( PathUtil::normalizeSeparators( path ) );
                } ) );
            }
        } );
        VectorUtil::sortUnique( outListPath );
    }

    bool ScenePreloadList::write( const AbsolutePath& diskPath, const vector<string>& listPath )
    {
        JSONDocument document;
        JSONValue    root = document.makeObject();
        root.set( "version" ).setUint( kFormat._version );
        JSONValue paths = root.set( "paths" );
        paths.setArray();
        for ( const string& path : listPath )
        {
            paths.pushBack().setString( path );
        }
        return document.saveToFile( diskPath, 2 );
    }

    bool ScenePreloadList::read( const AssetID& assetID, vector<string>& outListPath )
    {
        const string_view listAssetID = assetID.view();
        outListPath.clear();
        JSONDocument document;
        if ( document.loadAsset( assetID ) == false )
        {
            SW_LOG_ERROR_ID( "ScenePreloadList.ScenePreloadListCould", "Scene preload list '%#' could not be read: %#", listAssetID, document.getLastError().c_str() );
            return false;
        }
        const JSONValue root    = document.getRoot();
        uint32          version = 0;
        if ( root.readMember( "version", Requirement::Required, version ) == false || kFormat.accept( version, listAssetID ) == false )
            return false; // 칸이 없으면 readMember 가 알렸다
        const JSONValue paths = root.get( "paths" );
        if ( paths.isArray() == false )
        {
            SW_LOG_ERROR_ID( "ScenePreloadList.ScenePreloadListNo", "Scene preload list '%#' has no 'paths' array", listAssetID );
            return false;
        }
        for ( size_t index = 0; index < paths.size(); ++index )
        {
            const optional<string> path = paths.at( index ).read<string>();
            if ( path.has_value() == false )
            {
                outListPath.clear();
                SW_LOG_ERROR_ID( "ScenePreloadList.ScenePreloadListPath", "Scene preload list '%#': path %# is not a string", listAssetID, static_cast<uint32>( index ) );
                return false;
            }
            outListPath.push_back( *path );
        }
        return true;
    }
} // namespace sw
