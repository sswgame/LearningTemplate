#include "pch.h"

#include "Engine/World/Scene/SceneObjectReference.h"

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
    bool SceneObjectReference::makeReference( Scene& scene, uint64 objectID, SceneObjectReference& outReference )
    {
        outReference = SceneObjectReference{};
        if ( scene.getSourcePath().empty() )
            return false;
        const uint64 fileID = scene.getOrAssignFileID( objectID );
        if ( fileID == 0 )
            return false;
        if ( outReference._targetScene.assign( scene.getSourcePath() ) == false )
            return false; // 씬 파일 이름이 아니다 — 이유는 `assign` 이 남겼다
        outReference._fileID = fileID;
        return true;
    }

    bool SceneObjectReference::isReferenceTypeName( const hashed_string& typeName )
    {
        static const hashed_string s_referenceType( "SceneObjectReference" );
        return typeName == s_referenceType;
    }

    bool SceneObjectReference::findReferenceTo( const SceneSubsystem& sceneManager, const TypeRegistry& typeRegistry, const Scene& targetScene, uint64 objectID, string& outHolder )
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
        for ( const Scene* scene : listScene )
        {
            if ( scene->getObjectManager() == nullptr )
                continue;
            scene->getObjectManager()->forEachGameObject( SceneIterationKey{}, [&]( GameObject* pObject )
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
                        const SceneObjectReference* pValue = nullptr;
                        if ( field._property._bIsContainer == SW_FALSE && isReferenceTypeName( field._property._typeName ) )
                            pValue = static_cast<const SceneObjectReference*>( field._pValue );
                        else if ( isReferenceTypeName( field._owner._name ) )
                            pValue = static_cast<const SceneObjectReference*>( field._pObject ); // 컨테이너 원소인 참조는 걷기가 그 안의 칸으로 알린다
                        if ( pValue == nullptr )
                            return ReflectVisitFlow::Continue;
                        if ( pValue->_fileID != fileID || pValue->isTargetScene( targetScene ) == false )
                            return ReflectVisitFlow::SkipChildren;
                        StringBuilder<constant::buffer::kMax512> holder;
                        holder.appendFormat( "%#/%#.%#.%#", scene->getName(), pObject->getName().c_str(), pType->_name.c_str(), pTopProperty->_name.c_str() );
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

    SceneObjectResolveResult SceneObjectReference::resolve( const SceneSubsystem& sceneManager, const SceneObjectReference& reference, uint64& outObjectID )
    {
        outObjectID = 0;
        if ( reference.isSet() == false )
            return SceneObjectResolveResult::Unset;
        for ( const unique_ptr<Scene>& scene : sceneManager.getLoadedScenes() )
        {
            if ( scene == nullptr || reference.isTargetScene( *scene ) == false )
                continue;
            return resolveInScene( *scene, reference, outObjectID );
        }
        return SceneObjectResolveResult::SceneNotLoaded;
    }

    SceneObjectResolveResult SceneObjectReference::resolveInScene( const Scene& scene, const SceneObjectReference& reference, uint64& outObjectID )
    {
        outObjectID = 0;
        if ( reference.isSet() == false )
            return SceneObjectResolveResult::Unset;
        if ( reference.isTargetScene( scene ) == false )
            return SceneObjectResolveResult::SceneNotLoaded;
        outObjectID = scene.findObjectIDByFileID( reference._fileID );
        if ( outObjectID != 0 )
            return SceneObjectResolveResult::Resolved;
        return scene.isFileIDHeld( reference._fileID ) ? SceneObjectResolveResult::ObjectNotLoaded : SceneObjectResolveResult::ObjectMissing;
    }

    bool SceneObjectReference::isTargetScene( const Scene& scene ) const
    {
        const string& path = scene.getSourcePath();
        if ( path.empty() || _targetScene.empty() )
            return false;
        if ( _targetScene.getGUID().has_value() )
            return AssetIndex::resolveGUID( path ) == _targetScene.getGUID();
        return PathText::isSameAssetID( path, _targetScene.path() ); // 씬 경로는 에셋 id 다
    }
} // namespace sw
