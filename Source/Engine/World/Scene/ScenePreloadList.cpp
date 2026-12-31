#include "pch.h"

#include "Engine/World/Scene/ScenePreloadList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneDocument.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @brief 프리로드 목록 파일(`….preload.json`)의 스키마입니다. */
    REFLECT()
    struct ScenePreloadListFile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        uint32 _version{ 0 };
        PROPERTY( Required, Name = "paths" )
        vector<string> _listPath;
    };

    namespace
    {
        /** @brief 프리로드할 에셋 경로인가 — 확장자가 있고(내장 id 가 아니고) 씬 파일(저작본 · 쿠킹본)이 아니다. */
        bool isPreloadable( string_view path )
        {
            const string_view extension = PathUtil::getExtension( path );
            if ( extension.empty() )
                return false;
            return SceneDocument::kAssetType.findSuffix( path, { AssetSuffixRole::CookSource, AssetSuffixRole::Cooked } ) == nullptr;
        }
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
                ComponentAssetPathUtil::forEachAssetPath( *pComponent, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&outListPath]( const ComponentAssetPathUtil::Value& value )
                {
                    const string_view path = value.getPath();
                    if ( isPreloadable( path ) )
                        outListPath.push_back( PathUtil::normalizeSeparators( path ) );
                } ) );
                // 데이터 동작(`object.spawn(prefab=…)`)은 경로 칸이 아니라 동작 목록 글에 적힌다 — 그것도 미리 읽는다.
                vector<string> listActionPath;
                ComponentAssetPathUtil::appendComponentActionPaths( *pComponent, listActionPath );
                for ( const string& path : listActionPath )
                {
                    if ( isPreloadable( path ) )
                        outListPath.push_back( PathUtil::normalizeSeparators( path ) );
                }
            }
        } );
        VectorUtil::sortUnique( outListPath );
    }

    bool ScenePreloadList::write( const AbsolutePath& diskPath, const vector<string>& listPath )
    {
        // 읽는 형식에 담아 쓴다 — 칸을 고치면 읽기와 쓰기가 함께 따라온다.
        ScenePreloadListFile file{};
        file._version  = kFormat._version;
        file._listPath = listPath;
        JSONDocument document;
        JSONFields::writeProperties( document.makeObject(), file );
        return document.saveToFile( diskPath, 2 );
    }

    bool ScenePreloadList::read( const AssetID& assetID, vector<string>& outListPath )
    {
        outListPath.clear();
        auto [file, bValid] = JSONFields::readAsset<ScenePreloadListFile>( assetID );
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "ScenePreloadList.ScenePreloadListCould", "Scene preload list '%#' could not be read (the log above names the key)", assetID.view() );
            return false;
        }
        if ( kFormat.accept( file._version, assetID.view() ) == false )
            return false;
        outListPath = std::move( file._listPath );
        return true;
    }
} // namespace sw

#include "ScenePreloadList.cpp.gen.inl"
