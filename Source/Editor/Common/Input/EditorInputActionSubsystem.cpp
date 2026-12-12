/**
 * @file EditorInputActionSubsystem.cpp
 * @brief 에디터 입력 어댑터 — 포커스 패널 찾기 · 키보드 주인 · ImGui 키 넘기기 · 메뉴 명령 줄. 맵 · 판정은 `EditorShortcutMap`(Model)이다.
 */
#include "pch.h"

#include "Editor/Common/Input/EditorInputActionSubsystem.h"

#include "Core/Container/vector.h"

#include "Editor/Common/Backend/ImGuiKeyForward.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputTriggerRules.h"
#include "Engine/Input/RawInputEvent.h"

#include <imgui.h>

namespace sw::editor
{
    EditorInputActionSubsystem* EditorInputActionSubsystem::findInEditorScope()
    {
        const bool bEditorActive = editor::isEditorShellActive();
        return bEditorActive ? &editor::getSubsystem<EditorInputActionSubsystem>() : nullptr;
    }

    EditorInputActionSubsystem& EditorInputActionSubsystem::getInEditorScope()
    {
        return editor::getSubsystem<EditorInputActionSubsystem>();
    }

    namespace
    {
        /** @brief 에디터 UI 가 넘긴 키 사건으로 넣습니다(`_bEditorUI` — 배타 가상 입력(시나리오)이 OS 이벤트를 버려도 이 키는 남는다). 큐가 차면 false 입니다. */
        bool postEditorKeyEvent( InputSubsystem& input, RawInputEvent event )
        {
            event._bEditorUI = SW_TRUE;
            return input.postRawEvent( event );
        }
    } // namespace

    EditorInputActionSubsystem::EditorInputActionSubsystem()
        : _shortcuts{}
        , _listQueuedCommand{}
        , _keyForwarder{}
        , _toolFocus{}
        , _bCommandsSuspended{ SW_FALSE }
    {
    }

    EditorInputActionSubsystem::~EditorInputActionSubsystem() = default;

    span<const utf8* const> EditorInputActionSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorCommandSubsystem::kSubsystemName, EditorPanelRegistrySubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult EditorInputActionSubsystem::initializeSubsystem()
    {
        // 엔진 입력 매니저는 클라이언트 호스트에 늘 있다(필수) — 에디터 키도 같은 장치 · 같은 맵 규칙으로 판정한다.
        return _shortcuts.connect( editor::getSubsystem<InputSubsystem>() ) ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
    }

    void EditorInputActionSubsystem::shutdownSubsystem()
    {
        // 입력 매니저는 에디터보다 오래 산다 — 키보드 주인과 넣은 키를 돌려 두고, 맵이 그것을 가리킨 채 남지 않게 끊는다(끊긴 맵의 `update` 는 아무것도 하지 않는다).
        forwardEditorKeyboard( false );
        _toolFocus.reset();
        _shortcuts.disconnect();
    }

    void EditorInputActionSubsystem::processFrame( float32 deltaSeconds )
    {
        // 지난 프레임 메뉴에서 고른 명령부터 — 패널을 그리기 전이라 그리는 중인 목록이 없다. 실행이 다시 넣은 것은 다음 프레임이다.
        vector<QueuedCommand> listRun;
        listRun.swap( _listQueuedCommand );
        EditorCommandSubsystem& registry = editor::getSubsystem<EditorCommandSubsystem>();
        for ( const QueuedCommand& queued : listRun )
        {
            (void)registry.request( queued._commandID, queued._target ); // 그 사이 꺼졌으면 아무 일도 없다(메뉴의 회색과 같은 조건). 씬 편집은 게임 스레드가 실행한다
        }
        forwardEditorKeyboard( decideKeyboardOwner() );
        syncFocusedPanelLayer();
        _shortcuts.update( deltaSeconds );
        // ImGui 의 클릭 · 끌기 · 더블클릭 판정(항목 단추 · 맥락 메뉴 · 끌어 놓기)도 엔진 입력 설정의 값 하나를 쓴다 — 두 곳에 숫자를 두지 않는다.
        const InputSettings& input = editor::getSubsystem<InputSubsystem>().getTriggerRules().getSettings();
        ImGuiIO&             io    = ImGui::GetIO();
        io.MouseDragThreshold      = input._dragThreshold;
        io.MouseDoubleClickTime    = input._doubleClickSeconds.toSecondsFloat32();
        io.MouseDoubleClickMaxDist = input._doubleClickMaxDistance;
        // 글을 치는 중에는 Ctrl+S 같은 단축키도 그 글 칸의 것이다(예전 처리와 같다). 재배치 창이 키를 받는 중에도 실행하지 않는다.
        if ( isEveryActionBlocked() )
            return;
        // 발화 판정은 Model 이 한다. 실행은 판정이 끝난 뒤 — 명령이 등록부를 다시 만들어도(모듈 리로드) 순회 중인 목록을 읽지 않는다.
        vector<string> listCommandID;
        _shortcuts.collectTriggeredCommands( registry.getCommands(), listCommandID );
        for ( const string& commandID : listCommandID )
        {
            (void)registry.request( commandID, EditorCommandTarget::none() ); // 꺼진 명령이면 아무 일도 없다(메뉴의 회색과 같은 조건). 씬 편집은 게임 스레드가 실행한다
        }
    }

    void EditorInputActionSubsystem::queueCommand( string_view commandID, const EditorCommandTarget& target )
    {
        _listQueuedCommand.push_back( QueuedCommand{ string( commandID ), target } );
    }

    bool EditorInputActionSubsystem::isEveryActionBlocked() const
    {
        return _bCommandsSuspended || ImGui::GetIO().WantTextInput;
    }

    bool EditorInputActionSubsystem::wasActionTriggered( EditorInputAction action ) const
    {
        return isEveryActionBlocked() == false && _shortcuts.wasActionTriggered( action );
    }

    bool EditorInputActionSubsystem::isActionDown( EditorInputAction action ) const
    {
        return isEveryActionBlocked() == false && _shortcuts.isActionDown( action );
    }

    bool EditorInputActionSubsystem::decideKeyboardOwner()
    {
        // 패널을 그리기 전이라 이번 프레임 포커스는 아직 없다 — 지난 프레임에 게임 뷰 · 게임 입력 면(한 프로세스 재생 뷰포트)이 포커스였는지를 본다.
        EditorRenderViewSubsystem& views            = editor::getSubsystem<EditorRenderViewSubsystem>();
        const bool                 bGameViewFocused = views.wasGameInputFocusedLastFrame();
        const bool                 bEditorOwns      = EditorPlaySessionSubsystem::getUIState().isSimulating() || ( ImGui::GetIO().WantCaptureKeyboard && bGameViewFocused == false );
        views.setEditorOwnsKeyboard( bEditorOwns ); // 엔진 포커스는 게임 스레드가 넘긴 값으로 입힌다(`applyKeyboardOwner`)
        return bEditorOwns;
    }

    void EditorInputActionSubsystem::applyKeyboardOwner( bool bEditorOwns )
    {
        if ( bEditorOwns == false )
            _toolFocus.reset();
        else if ( _toolFocus.isActive() == false )
            _toolFocus = editor::getSubsystem<InputSubsystem>().claimKeyboardFocus( InputKeyboardFocus::Tool );
    }

    void EditorInputActionSubsystem::forwardEditorKeyboard( bool bEditorOwnsKeyboard )
    {
        InputSubsystem&       input = editor::getSubsystem<InputSubsystem>();
        vector<RawInputEvent> listEvent;
        if ( bEditorOwnsKeyboard )
            ImGuiKeyForward::appendKeyChanges( listEvent );
        _keyForwarder.forward( bEditorOwnsKeyboard, listEvent, [&input]( const RawInputEvent& event )
        { return postEditorKeyEvent( input, event ); } );
    }

    void EditorInputActionSubsystem::syncFocusedPanelLayer()
    {
        const EditorPanelRegistrySubsystem& panelManager = editor::getSubsystem<EditorPanelRegistrySubsystem>();
        string_view                         focusedPanelID{};
        for ( const EditorPanelEntry& entry : panelManager.getPanels() )
        {
            const bool bFocusedOpen = entry._pInstance != nullptr && entry._pInstance->isOpen() && entry._pInstance->isWindowFocused();
            if ( bFocusedOpen )
            {
                focusedPanelID = entry._id;
                break;
            }
        }
        _shortcuts.setFocusedPanel( focusedPanelID );
    }
} // namespace sw::editor
