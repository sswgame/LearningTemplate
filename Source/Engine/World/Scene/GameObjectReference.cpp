#include "pch.h"

#include "Engine/World/Scene/GameObjectReference.h"

#include "Core/File/FileUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    bool GameObjectReference::tryMakeReference( Scene& scene, uint64 objectID, GameObjectReference& outReference )
    {
        outReference = GameObjectReference{};
        if ( scene.getSourcePath().empty() )
            return false; // 참조를 만들 수 없는 씬의 오브젝트에는 파일 id 도 새로 주지 않는다
        optional<GameObjectReference> reference = makeFileReference( scene, scene.getOrAssignFileID( objectID ) );
        if ( reference.has_value() == false )
            return false;
        outReference = std::move( *reference );
        return true;
    }

    optional<GameObjectReference> GameObjectReference::makeFileReference( const Scene& scene, uint64 fileID )
    {
        GameObjectReference reference;
        if ( fileID == 0 || scene.getSourcePath().empty() )
            return nullopt;
        if ( reference._targetScene.assign( scene.getSourcePath() ) == false )
            return nullopt; // 씬 파일 이름이 아니다 — 이유는 `assign` 이 남겼다
        reference._fileID = fileID;
        return reference;
    }

    bool GameObjectReference::isReferenceTypeName( const hashed_string& typeName )
    {
        static const hashed_string s_referenceType( "GameObjectReference" );
        return typeName == s_referenceType;
    }

    bool GameObjectReference::tryGetReferenceTo( const SceneSubsystem& sceneManager, const TypeRegistry& typeRegistry, const Scene& targetScene, uint64 objectID, string& outHolder )
    {
        outHolder.clear();
        const uint64 fileID = targetScene.findFileID( objectID );
        if ( fileID == 0 || targetScene.getSourcePath().empty() )
            return false;
        // 구조체 값 · 컨테이너 원소 · 맵 값 안까지 읽기 전용으로 걷는다. 맵 키로는 내려가지 않는데, 참조는 해시가 없어 맵 키가 될 수 없다.
        ReflectVisitParams params;
        params._bIntoValues     = SW_TRUE;
        params._bIntoContainers = SW_TRUE;
        const ReflectPropertyVisitor visitor{ typeRegistry, params };
        vector<Scene*>               listScene;
        sceneManager.collectAllScenes( listScene );
        for ( const Scene* pScene : listScene )
        {
            if ( pScene->getObjectManager() == nullptr )
                continue;
            pScene->getObjectManager()->forEachGameObject( SceneIterationKey{}, [&]( GameObject* pObject )
            {
                for ( const Component* pComponent : pObject->getComponents() )
                {
                    const TypeInfo* pType = pComponent != nullptr && pComponent->isPendingDestroy() == false ? pComponent->getTypeInfo() : nullptr;
                    if ( pType == nullptr || outHolder.empty() == false )
                        continue;
                    const PropertyInfo* pTopProperty = nullptr; // 찾으면 이 최상위 칸의 이름을 적는다
                    (void)visitor.visitProperties( *pType, static_cast<const void*>( pComponent ), [&]( const ReflectVisitConstField& field )
                    {
                        if ( field._depth == 0 )
                            pTopProperty = &field._property;
                        const GameObjectReference* pValue = nullptr;
                        if ( field._property._bIsContainer == SW_FALSE && isReferenceTypeName( field._property._typeName ) )
                            pValue = static_cast<const GameObjectReference*>( field._pValue );
                        else if ( isReferenceTypeName( field._owner._name ) )
                            pValue = static_cast<const GameObjectReference*>( field._pObject ); // 컨테이너 원소인 참조는 걷기가 그 안의 칸으로 알린다
                        if ( pValue == nullptr )
                            return ReflectVisitFlow::Continue;
                        if ( pValue->_fileID != fileID || pValue->isTargetScene( targetScene ) == false )
                            return ReflectVisitFlow::SkipChildren;
                        StringBuilder<constant::buffer::kMax512> holder;
                        holder.appendFormat( "%#/%#.%#.%#", pScene->getName(), pObject->getName().c_str(), pType->_name.c_str(), pTopProperty->_name.c_str() );
                        outHolder = holder.toString();
                        return ReflectVisitFlow::Stop;
                    } );
                }
            } );
            if ( outHolder.empty() == false )
                return true;
        }
        return false;
    }

    GameObjectResolveResult GameObjectReference::resolve( const SceneSubsystem& sceneManager, const GameObjectReference& reference, uint64& outObjectID )
    {
        outObjectID = 0;
        if ( reference.isSet() == false )
            return GameObjectResolveResult::Unset;
        for ( const unique_ptr<Scene>& scene : sceneManager.getLoadedScenes() )
        {
            if ( scene == nullptr || reference.isTargetScene( *scene ) == false )
                continue;
            return resolveInScene( *scene, reference, outObjectID );
        }
        return GameObjectResolveResult::SceneNotLoaded;
    }

    GameObjectResolveResult GameObjectReference::resolveInScene( const Scene& scene, const GameObjectReference& reference, uint64& outObjectID )
    {
        outObjectID = 0;
        if ( reference.isSet() == false )
            return GameObjectResolveResult::Unset;
        if ( reference.isTargetScene( scene ) == false )
            return GameObjectResolveResult::SceneNotLoaded;
        outObjectID = scene.findObjectIDByFileID( reference._fileID );
        if ( outObjectID != 0 )
            return GameObjectResolveResult::Resolved;
        return scene.isFileIDHeld( reference._fileID ) ? GameObjectResolveResult::ObjectNotLoaded : GameObjectResolveResult::ObjectMissing;
    }

    bool GameObjectReference::isTargetScene( const Scene& scene ) const
    {
        const string& path = scene.getSourcePath();
        if ( path.empty() || _targetScene.empty() )
            return false;
        if ( _targetScene.getGUID().has_value() )
            return AssetIndex::resolveGUID( path ) == _targetScene.getGUID();
        return PathUtil::isSameAssetID( path, _targetScene.path() ); // 씬 경로는 에셋 id 다
    }
} // namespace sw
