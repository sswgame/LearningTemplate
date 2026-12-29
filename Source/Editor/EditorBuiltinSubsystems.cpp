/**
 * @file EditorBuiltinSubsystems.cpp
 * @brief 에디터 범위에 들어가는 내장 하위 객체 목록과, 확장 등록과 맞추는 순서입니다.
 * @details 모든 매니저를 만드는 조립점이라 셸과 같은 `Source/Editor` 바로 아래(최상위 층)에 둡니다. `Base/Workspace` 는 ImGui 를 모르는 `EditorModel` 이 짓습니다.
 */
#include "pch.h"

#include "Editor/EditorBuiltinSubsystems.h"

#include "Core/File/ProcessRoots.h"

#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveCommands.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Config/EditorToolDefaultsReloadSubsystem.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSyncSubsystem.h"
#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/EditorModuleUnloadSubsystem.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserViewModel.h"
#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Panels/Level/Scene/Model/HierarchyViewModel.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewSubsystem.h"
#include "Editor/Shell/Backend/EditorUICaptureSubsystem.h"
#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorCommandGUI.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Widget/Model/EditorWidgetStateSubsystem.h"
#include "Editor/Shell/Widget/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/SceneViewOverlayLayoutSubsystem.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

namespace sw::editor
{
    void EditorBuiltinSubsystems::install( SubsystemCollection& scope )
    {
        // 도구 기본값은 셸이 install 전에 이 범위에 건다 — 아직 활성 범위가 아니라 `editor::EditorSubsystem::getSubsystem` 으로는 찾지 못한다.
        EditorToolDefaults* const pToolDefaults = ISubsystemLocator::findInLocator<EditorToolDefaults>( scope );
        SW_ASSERT( pToolDefaults != nullptr );
        const EditorToolDefaults& toolDefaults = *pToolDefaults;
        // 하위 객체는 범위가 소유하고 모두 `EditorSubsystem` 이다(`EditorSubsystem::resetAllToFreshEditor` 가 그렇게 훑는다). 넣는 순서는 뜻이 없고, 초기화 순서는 각자 선언한 의존이 정하며 종료 · 소멸은 그 역순이다.
        // 애셋 · 설정 핫 리로드(개발 기능)는 에디터가 켜져 있을 때만 감시하고, 버전 관리는 git LFS 를 비동기로 묻는다(각 initializeSubsystem).
        EditorSelectionSubsystem&       selection    = scope.emplaceSubsystem<EditorSelectionSubsystem>();
        EditorPanelCollectionSubsystem& panelManager = scope.emplaceSubsystem<EditorPanelCollectionSubsystem>();
        (void)scope.expose<IEditorPanelSubsystem>( panelManager ); // 패널 매니저(GUI)를 모르는 레이어가 인터페이스로 찾는다 — 새 범위라 겹치지 않는다
        EditorWorkspaceSubsystem& workspace = scope.emplaceSubsystem<EditorWorkspaceSubsystem>( selection, EditorUndoHistorySubsystem::makeConfiguredLimit( toolDefaults ) );
        scope.emplaceSubsystem<EditorNotificationSubsystem>();
        scope.emplaceSubsystem<EditorCommandSubsystem>();
        // 메인 되돌리기 기록(씬 문서의 스택)과 복사 버퍼 — 인스턴스가 내려갈 때 호스트의 맡김 칸에 맡기고 새 인스턴스가 되찾는다(리로드 · 백엔드 교체).
        scope.emplaceSubsystem<EditorUndoHistorySubsystem>( workspace.getSceneDocument().getStack() );
        [[maybe_unused]] const bool bStackBound = scope.exposeMember( workspace, workspace.getSceneDocument().getStack() ); // `findSubsystem<CommandStack>()` 이 찾는다 — 주인과 함께 지워진다
        SW_ASSERT( bStackBound );
        scope.emplaceSubsystem<ObjectClipboardSubsystem>();
        scope.emplaceSubsystem<EditorSelectionSyncSubsystem>();     // 선택 동기화 채널 — 문맥마다 고른 애셋 한 칸(선택은 옮기지 않는다)
        scope.emplaceSubsystem<EditorObjectEditBindingSubsystem>(); // 커맨드 스택 알림 칸의 주인 — 범위와 함께 놓는다
        scope.emplaceSubsystem<EditorInputActionSubsystem>();       // 에디터 단축키의 입력 맵(editor.input.xml) — 명령 등록부 · 패널 매니저 뒤
        scope.emplaceSubsystem<EditorPopupSubsystem>();
        scope.emplaceSubsystem<AssetHotReloadSubsystem>();
        scope.emplaceSubsystem<EditorToolDefaultsReloadSubsystem>(); // `Config/` 감시는 엔진(ConfigHotReloadSubsystem)이 한다 — 편집기는 도구 기본값 처리기만 건다
        scope.emplaceSubsystem<EditorSourceControlSubsystem>( ProcessRoots::get()._project.str() );
        scope.emplaceSubsystem<ComponentInspectorSubsystem>();
        scope.emplaceSubsystem<PropertyDrawerSubsystem>();
        scope.emplaceSubsystem<EditorDefaultObjectSubsystem>();
        scope.emplaceSubsystem<EditorNetPlaySessionSubsystem>();
        scope.emplaceSubsystem<EditorRenderViewSubsystem>();
        scope.emplaceSubsystem<EditorUICommandQueueSubsystem>();
        scope.emplaceSubsystem<EditorPlaySessionSubsystem>();
        scope.emplaceSubsystem<EditorThemeSubsystem>();
        scope.emplaceSubsystem<EditorUICaptureSubsystem>();
        scope.emplaceSubsystem<SceneViewOverlayLayoutSubsystem>(); // 씬 뷰 오버레이 바 배치 — 씬 뷰 창이 그리지 않아도 명령이 고친다
        // 한 기능의 상태(감시 값이 읽는 값 · 캐시 · 도구 상태)는 그 기능의 주인이 든다 — 형식만 대면 어디서나 상태를 얻는 저장소를 두지 않는다.
        scope.emplaceSubsystem<EditorBackgroundJobSubsystem>();
        scope.emplaceSubsystem<EditorAssetSubsystem>();
        scope.emplaceSubsystem<EditorAutosaveSubsystem>();
        scope.emplaceSubsystem<EditorDragPayloadSubsystem>();
        scope.emplaceSubsystem<EditorAutomationInputSubsystem>();
        scope.emplaceSubsystem<EditorWidgetStateSubsystem>();
        scope.emplaceSubsystem<EditorMainFrameSubsystem>();
        scope.emplaceSubsystem<EditorViewportToolSubsystem>();
        scope.emplaceSubsystem<SceneViewSubsystem>();
        scope.emplaceSubsystem<ContentBrowserRequestSubsystem>();
        scope.emplaceSubsystem<HierarchyRequestSubsystem>();
        scope.emplaceSubsystem<EditorExtensionHostSubsystem>( scope ); // 확장이 기여한 서브시스템(SW_EDITOR_SUBSYSTEM) — 프레임 앞 syncExtensionRegistrations 가 만든다
        // 확장 모듈이 언로드되기 전에 그 모듈의 등록 줄로 만든 인스턴스를 지운다 — 훑는 매니저들에 의존하므로 그들보다 먼저 종료된다.
        scope.emplaceSubsystem<EditorModuleUnloadSubsystem>();
    }

    void EditorBuiltinSubsystems::syncExtensionRegistrations()
    {
        // 확장 모듈이 올린 현지화 프로젝트(`SW_LOCALIZATION_PROJECT`)를 붙인다 — 확장은 에디터 범위가 선 뒤에 올라오고 내려가므로 기동 순서에 기대지 않고 프레임 앞마다 맞춘다.
        // 등록 번호가 같으면 아무것도 하지 않는다. 못 올린 프로젝트는 그 읽기가 이유를 남겼다(프레임마다 되풀이하지 않는다).
        if ( LocalizationSubsystem* const pLocalization = editor::EditorSubsystem::findSubsystem<LocalizationSubsystem>() )
            (void)pLocalization->syncModuleProjects();
        editor::EditorSubsystem::getSubsystem<EditorExtensionHostSubsystem>().syncWithRegistry(); // 패널이 그리기 전에 찾을 수 있게 먼저
        editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().syncWithRegistry();
        editor::EditorSubsystem::getSubsystem<EditorPopupSubsystem>().syncWithRegistry();
        editor::EditorSubsystem::getSubsystem<ComponentInspectorSubsystem>().syncWithRegistry();
        editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>().syncWithRegistry();
        EditorCommandGUI::syncWithRegistry();
    }

    span<const utf8* const> EditorBuiltinSubsystems::getModuleUnloadDependencies()
    {
        // 위 동기화가 부르는 서브시스템 모두와 기본값 인스턴스 저장소다 — 명령 GUI 동기화는 명령 등록부 · 입력 맵을 쓴다. 현지화는 찾아 쓰는 선택이라 뺀다.
        static constexpr const utf8* kArrDependency[] = { EditorExtensionHostSubsystem::kSubsystemName, EditorPanelCollectionSubsystem::kSubsystemName, EditorPopupSubsystem::kSubsystemName,
                                                          ComponentInspectorSubsystem::kSubsystemName, PropertyDrawerSubsystem::kSubsystemName, EditorCommandSubsystem::kSubsystemName,
                                                          EditorInputActionSubsystem::kSubsystemName, EditorDefaultObjectSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw::editor
