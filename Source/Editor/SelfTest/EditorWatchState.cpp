/**
 * @file EditorWatchState.cpp
 * @brief 에디터 감시 값이 함께 쓰는 시나리오용 전역 변수의 정의와 읽기 보조 함수입니다(선언은 `EditorWatchState.h`).
 */
#include "pch.h"

#include "Editor/SelfTest/EditorWatchState.h"

#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    /** @brief 감시 값 `Editor.VisualizerOn` 이 볼 시각화 id 입니다. 시나리오가 `<Variable>` 로 정합니다. */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchVisualizer, "", "감시 값 Editor.VisualizerOn 이 볼 뷰포트 시각화 id (시나리오용)" );
    /** @brief 감시 값 `Editor.PanelOpen` 이 볼 패널 id 입니다. 시나리오가 `<Variable>` 로 정합니다. */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchPanel, "", "감시 값 Editor.PanelOpen 이 볼 패널 id (시나리오용)" );
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchObject, "", "감시 값 Editor.HierarchyRowIcon · Editor.BillboardIcon 이 볼 오브젝트 이름 (시나리오용)" );
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchOverlay, "view", "감시 값 Editor.Overlay* 가 볼 씬 뷰 오버레이 바 id (view · transform · display · tools, 시나리오용)" );
    /** @brief 감시 값 `Editor.SelectedProperty` 가 볼 `<컴포넌트 타입>.<프로퍼티>` 입니다. */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchProperty, "", "감시 값 Editor.SelectedProperty 가 볼 <컴포넌트 타입>.<프로퍼티> (시나리오용)" );

    EditorContext* getWatchContext( const utf8* pWatch )
    {
        EditorContext* pContext = editor::findSubsystem<EditorContext>(); // 필수 서비스: 없으면 버그
        if ( pContext == nullptr )
            SW_LOG_ERROR_ID( "EditorWatchSupport.EditorContextMissingReadsNothing", "[Watch] EditorContext is missing - %# reads nothing", pWatch );
        return pContext;
    }

    EditorPanelRegistrySubsystem* getWatchPanelManager( const utf8* pWatch )
    {
        EditorContext* pContext = getWatchContext( pWatch );
        return pContext != nullptr ? &pContext->getSubsystem<EditorPanelRegistrySubsystem>() : nullptr;
    }

    const GameObject* findWatchedObject()
    {
        const GameObjectManager* pManager = editor::getActiveObjectManager();
        return pManager != nullptr ? pManager->findGameObjectByName( hashed_string( gv_editorWatchObject.get().c_str() ) ) : nullptr;
    }

    bool readWatchedObjectLocalPosition( float3& outPosition )
    {
        const GameObject*     pObject = findWatchedObject();
        const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        outPosition = pScene->getLocalPosition();
        return true;
    }

    uint64 findWatchedObjectID()
    {
        const GameObject* pObject = findWatchedObject();
        return pObject != nullptr ? pObject->getObjectID() : 0;
    }

    bool readSelectedObjectLocalRotation( float3& outRotation )
    {
        const GameObject*     pObject = editor::getMainSceneSelection().getPrimaryObject();
        const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        outRotation = pScene->getLocalRotation();
        return true;
    }
} // namespace sw::editor
