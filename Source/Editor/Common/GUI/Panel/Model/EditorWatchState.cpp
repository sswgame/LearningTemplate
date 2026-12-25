/**
 * @file EditorWatchState.cpp
 * @brief 에디터 감시 값이 함께 쓰는 시나리오용 전역 변수의 정의와 읽기 보조 함수입니다(선언은 `EditorWatchState.h`).
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"

#include "Core/Log/LogOnce.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"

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
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_editorWatchAsset, "", "감시 값 Editor.ReferenceCount · 미리보기 창의 DocumentIsWatchAsset 이 볼 에셋 (guid: 참조나 에셋 id, 시나리오용)" );

    const EditorPanel* EditorWatchUtil::findWatchedPanel()
    {
        const EditorPanelCollectionSubsystem* pPanels = findInEditorScope<EditorPanelCollectionSubsystem>();
        return pPanels != nullptr ? pPanels->findPanelByID( gv_editorWatchPanel.get() ) : nullptr;
    }

    optional<string> EditorWatchUtil::findWatchedAssetPath()
    {
        expected<string> path = gv_editorWatchAsset.readPath();
        if ( path.has_value() )
            return std::move( *path );
        // 감시 값은 프레임마다 읽는다 — 틀린 값 하나에 같은 줄이 쌓이지 않게 값마다 한 번이다.
        SW_LOG_ERROR_ONCE_FOR_ID( "EditorWatch.AssetUnresolved", path.error().detail(), "gv_editorWatchAsset 을 풀지 못했다: %#", path.error() );
        return nullopt;
    }

    GameObject* EditorWatchUtil::findPrimarySelectedObject()
    {
        EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
        return pSelection != nullptr ? pSelection->getPrimaryObject() : nullptr;
    }

    const GameObject* EditorWatchUtil::findWatchedObject()
    {
        const GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        return pManager != nullptr ? pManager->findGameObjectByName( hashed_string( gv_editorWatchObject.get().c_str() ) ) : nullptr;
    }

    bool EditorWatchUtil::tryGetWatchedObjectLocalPosition( float3& outPosition )
    {
        const GameObject*     pObject = EditorWatchUtil::findWatchedObject();
        const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        outPosition = pScene->getLocalPosition();
        return true;
    }

    uint64 EditorWatchUtil::findWatchedObjectID()
    {
        const GameObject* pObject = EditorWatchUtil::findWatchedObject();
        return pObject != nullptr ? pObject->getObjectID() : 0;
    }

    bool EditorWatchUtil::tryGetWatchedProperty( GameObject* pObject, Component*& outComponent, const PropertyInfo*& outProperty )
    {
        const string watchedProperty = gv_editorWatchProperty.get();
        string_view  typeName;
        string_view  propertyName;
        if ( pObject == nullptr || StringUtil::trySplitOnce( watchedProperty, '.', typeName, propertyName ) == false )
            return false;
        Component* pComponent = pObject->findComponentByTypeName( hashed_string( typeName ) );
        if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
            return false;
        const PropertyInfo* pProperty = pComponent->getTypeInfo()->findProperty( hashed_string( propertyName ) );
        if ( pProperty == nullptr )
            return false;
        outComponent = pComponent;
        outProperty  = pProperty;
        return true;
    }

    bool EditorWatchUtil::tryGetSelectedObjectLocalRotation( float3& outRotation )
    {
        const GameObject*     pObject = EditorWatchUtil::findPrimarySelectedObject();
        const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        outRotation = pScene->getLocalRotation();
        return true;
    }
} // namespace sw::editor
