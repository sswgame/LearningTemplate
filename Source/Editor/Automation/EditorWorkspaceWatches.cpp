/**
 * @file EditorWorkspaceWatches.cpp
 * @brief 편집 작업 공간 전체(플레이 상태 · 선택 · 되돌리기 · 씬 변경)를 읽는 에디터 감시 값(`Editor.*`)입니다. 한 패널의 것이 아니라 패널을 넘는 값이라 자체 테스트 폴더에 둡니다(작업 공간 폴더는 ImGui 를 모르는 코어라 EditorTest 도 받는데, 이 감시 값들은 EditorModule 에서만 읽는다).
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"
#include "Dev/Tools/RenderDoc/RenderDocCapture.h"

#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

namespace sw::editor
{
    namespace
    {
        [[nodiscard]] bool tryGetPlayState( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            outValue.setEnum( EditorPlaySessionSubsystem::getState() );
            return true;
        }

        [[nodiscard]] bool tryGetSceneDirty( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorWorkspaceSubsystem* const pWorkspace = editor::findSubsystem<EditorWorkspaceSubsystem>();
            if ( pWorkspace == nullptr )
                return false;
            outValue = pWorkspace->isSceneUnsaved() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 창 제목에 미저장 표시(`*`)가 있으면 1 입니다. 셸이 실제로 창에 설정한 제목을 읽습니다. */
        [[nodiscard]] bool tryGetWindowTitleDirty( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const MainWindowSubsystem* pWindowHost = editor::findSubsystem<MainWindowSubsystem>();
            if ( pWindowHost == nullptr ) // 필수 서비스: 없으면 버그
            {
                SW_LOG_ERROR_ID( "EditorWorkspaceWatches.WatchEditorWindowTitleDirtyMainWindowSubsystem", "[Scenario] watch Editor.WindowTitleDirty: MainWindowSubsystem is missing" );
                return false;
            }
            const GenericWindow* pWindow = pWindowHost->findWindow();
            if ( pWindow == nullptr )
                return false; // 창 없는 실행(헤드리스)에서는 값이 없다
            // 창에는 엔진이 프레임 끝에 건 제목(실행 정보 포함)이 있어 한 프레임 늦다 — 에디터가 정한 평소 제목을 본다.
            outValue = EditorWorkspaceSubsystem::isDirtyWindowTitle( pWindowHost->getBaseTitle() ) ? 1.0 : 0.0;
            return true;
        }

        [[nodiscard]] bool tryGetRenderDocAvailable( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = RenderDocCapture::isAvailable() ? 1.0 : 0.0;
            return true;
        }

        [[nodiscard]] bool tryGetObjectCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const GameObjectManager* pActive = editor::EditorSceneUtil::getActiveObjectManager();
            if ( pActive == nullptr )
                return false;
            uint32 count = 0;
            pActive->forEachGameObject( DevSceneIterationAccess::getKey(), [&count]( const GameObject* pVisited )
            {
                if ( pVisited != nullptr && pVisited->isPendingDestroy() == false )
                    ++count;
            } );
            outValue = static_cast<float64>( count );
            return true;
        }

        [[nodiscard]] bool tryGetSelectionCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
            if ( pSelection == nullptr )
                return false;
            outValue = static_cast<float64>( pSelection->getSelectedObjectCount() );
            return true;
        }

        /** @brief 디버그 대상(`DebugHUDRegistrySubsystem::getTarget`)을 메인 씬의 첫 선택과 견줍니다(씬 뷰 HUD 가 선택을 따르는지). 선택이 없으면 `None` 입니다. */
        [[nodiscard]] bool tryGetDebugTargetFollowsSelection( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
            if ( pSelection == nullptr )
                return false;
            const uint64 selectedID = pSelection->getPrimaryObjectID();
            if ( selectedID == 0 )
                outValue.setEnum( AutomationObjectMatch::None );
            else
                outValue.setEnum( editor::getSubsystem<DebugHUDRegistrySubsystem>().getTarget().objectID() == selectedID ? AutomationObjectMatch::Same : AutomationObjectMatch::Other );
            return true;
        }

        [[nodiscard]] bool tryGetSelectedIsEditorCamera( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
            if ( pSelection == nullptr )
                return false;
            const GameObject*      pPrimary = pSelection->getPrimaryObject();
            const CameraComponent* pCamera  = pPrimary != nullptr ? pPrimary->getComponent<CameraComponent>() : nullptr;
            outValue                        = ( pCamera != nullptr && pCamera->getRole() == CameraRole::Viewport ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief 필수 서비스인 스택 @p pStack 을 그대로 돌려줍니다. 없으면 버그라 감시 값 @p pWatch 이름으로 오류를 남기고 nullptr 입니다. */
        [[nodiscard]] const CommandStack* findWatchCommandStack( const CommandStack* pStack, const utf8* pWatch )
        {
            if ( pStack == nullptr )
                SW_LOG_ERROR_ID( "EditorWorkspaceWatches.WatchCommandStackMissing", "[Scenario] watch %#: CommandStack is missing", pWatch );
            return pStack;
        }

        /** @brief Ctrl+Z 가 가는 스택(포커스한 문서 패널의 스택, 없으면 메인 스택 — 감사 E-3)의 기록 수입니다. History 창이 보이는 것과 같다. */
        [[nodiscard]] bool tryGetUndoCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const CommandStack* pStack = findWatchCommandStack( editor::EditorFocusUtil::getFocusedCommandStack(), "Editor.UndoCount" );
            if ( pStack == nullptr )
                return false;
            outValue = static_cast<float64>( pStack->getCommandCount() );
            return true;
        }

        /** @brief Ctrl+Z 가 되돌릴 명령(위치 바로 앞)이 쥔 바이트입니다(`CommandStack::measureHeldBytes`). 되돌릴 것이 없으면 0 — 거래 하나의 크기 판정(설계 E-6 · E-7). */
        [[nodiscard]] bool tryGetLastUndoBytes( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const CommandStack* pStack = findWatchCommandStack( editor::EditorFocusUtil::getFocusedCommandStack(), "Editor.LastUndoBytes" );
            if ( pStack == nullptr )
                return false;
            const size_t index = pStack->getCurrentIndex();
            outValue           = index > 0 ? static_cast<float64>( CommandStack::measureHeldBytes( pStack->getCommand( index - 1 ) ) ) : 0.0;
            return true;
        }

        /** @brief Ctrl+Z 가 가는 스택의 위치입니다(`tryGetUndoCount` 와 같은 스택). */
        [[nodiscard]] bool tryGetUndoIndex( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const CommandStack* pStack = findWatchCommandStack( editor::EditorFocusUtil::getFocusedCommandStack(), "Editor.UndoIndex" );
            if ( pStack == nullptr )
                return false;
            outValue = static_cast<float64>( pStack->getCurrentIndex() );
            return true;
        }

        /** @brief 툴이 겨누는 씬과 Undo 스택이 메인 씬의 것이면 1 입니다 — 포커스를 쥔 미리보기 창이 닫힌 뒤에도 남아 있으면 0 입니다(선택은 포커스를 잃어도 남는 것이 정상이라 보지 않는다). */
        [[nodiscard]] bool tryGetToolFocusIsMain( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const CommandStack* pMainStack = findWatchCommandStack( editor::findSubsystem<CommandStack>(), "Editor.ToolFocusIsMain" );
            if ( pMainStack == nullptr )
                return false;
            if ( editor::EditorSceneUtil::getActiveScene() == nullptr )
                return false; // 열린 씬이 없으면 값이 없다
            outValue = editor::EditorFocusUtil::getFocusedScene() == editor::EditorSceneUtil::getActiveScene() && editor::EditorFocusUtil::getFocusedCommandStack() == pMainStack ? 1.0 : 0.0;
            return true;
        }

        /** @brief 고른 오브젝트 이름(이름 순, 쉼표로 이음). 아무것도 고르지 않았으면 `(none)` 입니다. */
        bool makeSelectedNames( string& outText )
        {
            const EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
            if ( pSelection == nullptr )
                return false;
            vector<GameObject*> listSelected;
            pSelection->getSelectedObjects( listSelected );
            vector<string> listName;
            for ( const GameObject* pObject : listSelected )
            {
                if ( pObject != nullptr )
                    listName.emplace_back( pObject->getName().c_str() );
            }
            VectorUtil::sort( listName );
            outText = StringUtil::join( listName, "," );
            if ( outText.empty() )
                outText = "(none)";
            return true;
        }

        /** @brief Ctrl+Z 가 가는 스택을 `<위치>/<수>:<레이블>|<레이블>…` 로 씁니다(아래에서 위로). */
        bool makeUndoState( string& outText )
        {
            const CommandStack* pStack = editor::EditorFocusUtil::getFocusedCommandStack();
            if ( pStack == nullptr )
                return false;
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%#/%#:", pStack->getCurrentIndex(), pStack->getCommandCount() );
            outText = textBuilder.toString();
            for ( size_t index = 0; index < pStack->getCommandCount(); ++index )
            {
                if ( index > 0 )
                    outText += "|";
                outText += pStack->getCommand( index )._label;
            }
            return true;
        }

        [[nodiscard]] bool tryGetSceneHash( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            uint64 hash = 0;
            if ( EditorWatchUtil::computeEditedSceneHash( hash ) == false )
            {
                outValue.setText( "no edited scene" );
                return false;
            }
            outValue.setText( HexUtil::encodeUint64( hash ) );
            return true;
        }

        [[nodiscard]] bool tryGetSelectedNames( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            string text;
            if ( makeSelectedNames( text ) == false )
            {
                outValue.setText( "no editor context" );
                return false;
            }
            outValue.setText( text );
            return true;
        }

        [[nodiscard]] bool tryGetUndoState( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            string text;
            if ( makeUndoState( text ) == false )
            {
                outValue.setText( "no undo stack" );
                return false;
            }
            outValue.setText( text );
            return true;
        }

        /** @brief 씬 내용 · 선택 · 되돌리기 스택 · 변경 표시를 한 해시로 접습니다. 경계 하나를 넘은 뒤 "편집 상태가 그대로다" 를 한 줄로 단언합니다. */
        [[nodiscard]] bool tryGetEditorStateHash( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            uint64                                sceneHash = 0;
            string                                selected;
            string                                undoState;
            const EditorWorkspaceSubsystem* const pWorkspace = editor::findSubsystem<EditorWorkspaceSubsystem>();
            const bool                            bReadable  = pWorkspace != nullptr && EditorWatchUtil::computeEditedSceneHash( sceneHash ) && makeSelectedNames( selected ) && makeUndoState( undoState );
            if ( bReadable == false )
            {
                outValue.setText( "no editor state" );
                return false;
            }
            uint64 hash = Hash::compute<HashAlgorithm::Local>( sceneHash, Hash::compute( selected, TextCase::Exact ) );
            hash        = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute( undoState, TextCase::Exact ) );
            hash        = Hash::compute<HashAlgorithm::Local>( hash, pWorkspace->isSceneUnsaved() ? 1u : 0u );
            outValue.setText( HexUtil::encodeUint64( hash ) );
            return true;
        }

        [[nodiscard]] bool tryGetLoadingScreenShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = editor::getSubsystem<UISubsystem>().isLoadingScreenShown() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 플레이 세션이 Simulate(조종 없이 월드만 실행)이면 1, 플레이어가 조종하면 0 입니다. 정지 상태이면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetPlaySimulating( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            if ( EditorPlaySessionSubsystem::isStopped() )
                return false;
            outValue = EditorPlaySessionSubsystem::isSimulating() ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchObject` 오브젝트 자신의 활성 비트(1 또는 0)입니다. */
        [[nodiscard]] bool tryGetObjectActive( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const GameObject* pObject = EditorWatchUtil::findWatchedObject();
            if ( pObject == nullptr )
                return false;
            outValue = pObject->isActiveSelf() ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchObject` 오브젝트를 에디터에서만 숨겼으면 1 입니다. */
        [[nodiscard]] bool tryGetObjectHiddenInEditor( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const GameObject* pObject = EditorWatchUtil::findWatchedObject();
            if ( pObject == nullptr )
                return false;
            outValue = pObject->isRenderHidden() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 게임 디버그 HUD 의 켜짐(`debug.hud`) 상태입니다. 화면이 열렸는지(엔진 감시 값 `DebugHUDSubsystem.Shown`)와 달리 정지 상태에서도 켜짐 여부를 반환합니다. 조종자가 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetDebugHUDEnabled( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
            if ( pHUD == nullptr )
                return false; // HUD 를 아직 만들지 않았다
            outValue = pHUD->isShown() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 켜진 디버그 HUD 섹션 수입니다. HUD 가 꺼져 있어도 셉니다. */
        [[nodiscard]] bool tryGetDebugHUDShownSections( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( DebugHUDSubsystem::getShownSectionCount() );
            return true;
        }

        /** @brief 렌더 스레드에 살아 있는 화면 밖 씬 렌더러 수입니다(미리보기 씬 하나에 하나). 그 씬이 사라진 다음 렌더 프레임에 줄어듭니다. 서브시스템이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetScenePreviewRenderers( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const OffscreenSceneRenderers* pRenderers = editor::findSubsystem<OffscreenSceneRenderers>();
            if ( pRenderers == nullptr ) // 필수 서비스: 없으면 버그
            {
                SW_LOG_ERROR_ID( "EditorWorkspaceWatches.WatchScenePreviewRenderersFrameRendererMissing", "[Scenario] watch ScenePreviewRenderers: OffscreenSceneRenderers is missing" );
                return false;
            }
            outValue = static_cast<float64>( pRenderers->getLiveCount() ); // 서지 못한 항목은 창 하나에 하나라는 이 값의 뜻에 들지 않는다(실패는 오류 로그가 알린다)
            return true;
        }
    } // namespace

    /**
     * @brief 편집 중인 씬의 내용 해시입니다. 오브젝트마다 (이름, 부모 이름, 상태 XML — 다른 오브젝트 참조는 빼고)를 이름 순으로 접습니다.
     * @details 씬 뷰 카메라(에디터 카메라 오브젝트)는 뺀다 — 카메라를 움직이는 것은 편집이 아니다. 상태 XML 은 저장과 같은 직렬화기라 인스펙터로 고친 값이 다 들어간다.
     *          `-gv_automationHashDump=1` 이면 오브젝트마다 해시를 로그로 남긴다(두 시점의 로그를 비교해 바뀐 오브젝트를 찾는다).
     */
    bool EditorWatchUtil::computeEditedSceneHash( uint64& outHash )
    {
        const GameObjectManager* pActive = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pActive == nullptr )
            return false;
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
        const GlobalVariableInfo* pDump = editor::getSubsystem<GlobalVariableManager>().findVariable( "gv_automationHashDump" );
        const bool                bDump = pDump != nullptr && pDump->getValue<int32>() != 0;
        uint64                    hash  = Hash::kSeed64;
        for ( const pair<string, uint64>& entry : listEntry )
        {
            hash = Hash::compute<HashAlgorithm::Local>( hash, Hash::compute( entry.first, TextCase::Exact ) );
            hash = Hash::compute<HashAlgorithm::Local>( hash, entry.second );
            if ( bDump )
                SW_LOG_INFO_ID( "EditorWorkspaceWatches.SceneHashItem", "[Scenario] scene hash item %# %#", entry.first.c_str(), HexUtil::encodeUint64( entry.second ).c_str() );
        }
        outHash = hash;
        return true;
    }

    SW_AUTOMATION_WATCH( editorPlayState, "Editor.PlayState", "PlaySessionState name of the play session", &tryGetPlayState, Simulation );
    SW_AUTOMATION_WATCH( editorPlaySimulating, "Editor.PlaySimulating", "While a session runs: 1 simulating (ejected or Simulate), 0 the player is possessed",
                         &tryGetPlaySimulating, Simulation );
    SW_AUTOMATION_WATCH( editorSceneDirty, "Editor.SceneDirty", "1 while the edited scene has unsaved changes", &tryGetSceneDirty, Simulation );
    SW_AUTOMATION_WATCH( editorWindowTitleDirty, "Editor.WindowTitleDirty", "1 when the editor window title carries the unsaved mark (*)",
                         &tryGetWindowTitleDirty, Simulation );
    SW_AUTOMATION_WATCH( editorRenderDocAvailable, "Editor.RenderDocAvailable", "1 when RenderDoc is attached (-renderdoc or launched from RenderDoc)",
                         &tryGetRenderDocAvailable, Render );
    SW_AUTOMATION_WATCH( editorObjectCount, "Editor.ObjectCount", "Objects in the active scene", &tryGetObjectCount, Simulation );
    SW_AUTOMATION_WATCH( editorSelectionCount, "Editor.SelectionCount", "Selected objects", &tryGetSelectionCount, Simulation );
    SW_AUTOMATION_WATCH( editorDebugTargetFollowsSelection, "Editor.DebugTargetFollowsSelection",
                         "AutomationObjectMatch name of the debug target (debug.target) against the main scene's primary selection (None without a selection)",
                         &tryGetDebugTargetFollowsSelection, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedIsEditorCamera, "Editor.SelectedIsEditorCamera", "1 when the primary selection is the viewport's editor camera",
                         &tryGetSelectedIsEditorCamera, Simulation );
    SW_AUTOMATION_WATCH( editorUndoCount, "Editor.UndoCount", "Commands on the undo stack Ctrl+Z goes to (the focused document panel's stack, else the main stack)", &tryGetUndoCount, Simulation );
    SW_AUTOMATION_WATCH( editorUndoIndex, "Editor.UndoIndex", "Position on the undo stack Ctrl+Z goes to (commands not undone)", &tryGetUndoIndex, Simulation );
    SW_AUTOMATION_WATCH( editorLastUndoBytes, "Editor.LastUndoBytes", "Bytes the command Ctrl+Z would undo holds (name and steps; 0 when there is nothing to undo)", &tryGetLastUndoBytes, Simulation );
    SW_AUTOMATION_WATCH( editorToolFocusIsMain, "Editor.ToolFocusIsMain", "1 when the scene and undo stack tools aim at are the main scene's (0 while a preview window holds the focus)",
                         &tryGetToolFocusIsMain, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorSceneHash, "Editor.SceneHash", "Hash of the edited scene content (every object's name, parent and saved state; the scene view camera is left out)",
                               &tryGetSceneHash, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorSelectedNames, "Editor.SelectedNames", "Selected object names, sorted and comma separated ('(none)' when nothing is selected)",
                               &tryGetSelectedNames, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorUndoState, "Editor.UndoState", "Undo stack as '<index>/<count>:<label>|<label>...' from the oldest command",
                               &tryGetUndoState, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorStateHash, "Editor.StateHash", "Hash of the edited scene content, the selection, the undo stack and the unsaved flag",
                               &tryGetEditorStateHash, false, false, Simulation );
    // 활동 수 없음: 로딩 화면은 비동기 씬 로드를 따른다 — `Scene.Transitioning` 과 같은 까닭(워커 잡 하나가 끝에 넘긴다)으로 낼 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorLoadingScreenShown, "Editor.LoadingScreenShown", "1 while the runtime UI shows its loading screen",
                              &tryGetLoadingScreenShown, nullptr, Simulation );
    SW_AUTOMATION_WATCH( editorObjectActive, "Editor.ObjectActive", "Own active bit of the object named by gv_editorWatchObject", &tryGetObjectActive, Simulation );
    SW_AUTOMATION_WATCH( editorObjectHiddenInEditor, "Editor.ObjectHiddenInEditor", "1 when the object named by gv_editorWatchObject is hidden in the editor only",
                         &tryGetObjectHiddenInEditor, Simulation );
    SW_AUTOMATION_WATCH( editorDebugHUDEnabled, "Editor.DebugHUDEnabled", "1 when the game debug HUD is switched on (debug.hud), even while stopped",
                         &tryGetDebugHUDEnabled, Simulation );
    SW_AUTOMATION_WATCH( editorDebugHUDShownSections, "Editor.DebugHUDShownSections", "Debug HUD sections switched on (debug.hudSections plus defaults)",
                         &tryGetDebugHUDShownSections, Simulation );
    SW_AUTOMATION_WATCH( editorScenePreviewRenderers, "Editor.ScenePreviewRenderers",
                         "Scene preview renderers alive on the render thread (one per open preview window, retired the render frame after it closes)",
                         &tryGetScenePreviewRenderers, Render );
} // namespace sw::editor
