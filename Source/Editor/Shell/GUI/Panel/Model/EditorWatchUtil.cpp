/**
 * @file EditorWatchUtil.cpp
 * @brief 에디터 감시 값이 함께 쓰는 시나리오용 전역 변수의 정의와 읽기 보조 함수입니다(선언은 `EditorWatchUtil.h`).
 */
#include "pch.h"

#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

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
        const EditorPanelCollectionSubsystem* pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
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

    bool EditorWatchUtil::tryGetWatchedProperty( GameObject* pObject, Component*& pOutComponent, const PropertyInfo*& pOutProperty )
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
        pOutComponent = pComponent;
        pOutProperty  = pProperty;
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

    /**
     * @brief 편집 중인 씬의 내용 해시입니다. 오브젝트마다 (이름, 부모 이름, 상태 XML — 다른 오브젝트 참조는 빼고)를 이름 순으로 접습니다.
     * @details 씬 뷰 카메라(에디터 카메라 오브젝트)는 뺀다 — 카메라를 움직이는 것은 편집이 아니다. 상태 XML 은 저장과 같은 직렬화기라 인스펙터로 고친 값이 다 들어간다.
     *          `-gv_automationHashDump=1` 이면 오브젝트마다 해시를 로그로 남긴다(두 시점의 로그를 비교해 바뀐 오브젝트를 찾는다).
     */
    optional<uint64> EditorWatchUtil::computeEditedSceneHash()
    {
        const GameObjectManager* pActive = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pActive == nullptr )
            return nullopt;
        vector<pair<string, uint64>> listEntry;
        ObjectSaveParams             params{ SerializePurpose::Authoring };
        params._bOmitExternalParent = SW_TRUE;
        pActive->forEachGameObject( DevSceneIterationAccess::getKey(), [&listEntry, &params]( const GameObject* pObject )
        {
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                return;
            const CameraComponent* pCamera = pObject->getComponent<CameraComponent>();
            if ( pCamera != nullptr && pCamera->getRole() == CameraRole::Viewport )
                return;
            const GameObject*                        pParent = pObject->getParent();
            StringBuilder<constant::buffer::kMax256> keyBuilder;
            keyBuilder.appendFormat( "%#|%#", pObject->getName().c_str(), pParent != nullptr ? pParent->getName().c_str() : "" );
            string                 key   = keyBuilder.toString();
            const expected<string> state = ObjectStateSerializer::save( pObject, SerializeFormat::XML, params );
            if ( state.has_value() == false )
            {
                // 저장하지 못한 오브젝트는 0 으로 접는다 — 해시가 같아 보이지 않게 오류를 남긴다.
                SW_LOG_ERROR_ID( "EditorWorkspaceWatches.StateNotSaved", "Scene hash: '%#' could not be saved: %#", pObject->getName().c_str(), state.error() );
                listEntry.emplace_back( std::move( key ), uint64{ 0 } );
                return;
            }
            listEntry.emplace_back( std::move( key ), Hash::compute( *state, TextCase::Exact ) );
        } );
        VectorUtil::sort( listEntry );
        const bool bDump = gv_automationHashDump != 0;
        uint64     hash  = Hash::kSeed64;
        for ( const pair<string, uint64>& entry : listEntry )
        {
            hash = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute( entry.first, TextCase::Exact ) );
            hash = Hash::compute<HashAlgorithm::Local>( hash, entry.second );
            if ( bDump )
                SW_LOG_INFO_ID( "EditorWorkspaceWatches.SceneHashItem", "[Scenario] scene hash item %# %#", entry.first.c_str(), HexUtil::encodeUint64( entry.second ).c_str() );
        }
        return hash;
    }
} // namespace sw::editor
