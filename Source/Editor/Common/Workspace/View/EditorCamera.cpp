#include "pch.h"

#include "Editor/Common/Workspace/View/EditorCamera.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorCameraInternal
        {
            static constexpr const utf8* kEditorCameraObjectName = "EditorCamera";

            static CameraComponent* createEditorCamera( GameObjectManager* pObjectManager )
            {
                return CameraComponent::getOrCreateNamed( pObjectManager, hashed_string{ kEditorCameraObjectName }, CameraRole::Viewport,
                                                          EditorCamera::getSpawnPosition(), float3( 0.0f, 0.0f, 0.0f ) );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    CameraComponent* EditorCamera::find( const Scene* pScene )
    {
        if ( pScene == nullptr )
            return nullptr;
        GameObjectManager* pObjectManager = pScene->getObjectManager();
        if ( pObjectManager == nullptr )
            return nullptr;

        // 레지스트리의 규칙(역할 · 우선순위) 하나로 고른다. 프레임마다 세 번(뷰포트 update · draw, 게임 스레드의 뷰 카메라) 불리는 곳이라
        // 씬 전체를 돌며 오브젝트마다 `getComponent<CameraComponent>()` 를 묻지 않는다. 오브젝트 이름으로 다시 찾지 않는다 — 같은 이름의 다른 오브젝트를 집는다.
        return pObjectManager->getCameraRegistry().selectCamera( CameraRole::Viewport );
    }

    CameraComponent* EditorCamera::ensure( Scene* pScene )
    {
        CameraComponent* pExisting = find( pScene );
        if ( pExisting != nullptr && pExisting->isPendingDestroy() == false )
            return pExisting;
        if ( pScene == nullptr )
            return nullptr;

        GameObjectManager* pObjectManager = pScene->getObjectManager();
        if ( pObjectManager == nullptr )
            return nullptr;

        pObjectManager->flushSceneTransforms();
        CameraComponent* pCreated = EditorCameraInternal::createEditorCamera( pObjectManager );
        pObjectManager->flushSceneTransforms();
        return pCreated;
    }

} // namespace sw::editor
