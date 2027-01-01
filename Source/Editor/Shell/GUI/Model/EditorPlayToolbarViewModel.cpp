#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorPlayToolbarViewModel.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"

namespace sw::editor
{
    void EditorPlayToolbarViewModel::updateNetPlay()
    {
        editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().update();
    }

    const EditorPlayToolbarViewModel::State& EditorPlayToolbarViewModel::gather()
    {
        State&                                          outState    = _viewState;
        EditorNetPlaySessionSubsystem&                  netSession  = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>();
        const EditorPlaySessionSubsystem::StateSnapshot play        = EditorPlaySessionSubsystem::getUIState(); // UI 는 넘긴 상태만 읽는다
        const PlaySessionState                          playState   = play._state;
        const bool                                      bSimulating = play.isSimulating();
        outState._netPlayParams                                     = netSession.getPlayParams();
        outState._netConnectedClients                               = netSession.isRunning() ? netSession.getConnectedClientCount() : 0;
        outState._netProcessCount                                   = netSession.getProcessCount();
        outState._bNetRunning                                       = netSession.isRunning() ? SW_TRUE : SW_FALSE;
        outState._bNetStopping                                      = netSession.isStopping() ? SW_TRUE : SW_FALSE;
        outState._bStopped                                          = play.isStopped() ? SW_TRUE : SW_FALSE;
        outState._bPlayQueued                                       = play.isPlayQueued() ? SW_TRUE : SW_FALSE;
        outState._bPlaying                                          = playState == PlaySessionState::Playing && bSimulating == false ? SW_TRUE : SW_FALSE;
        outState._bSimulating                                       = playState == PlaySessionState::Playing && bSimulating ? SW_TRUE : SW_FALSE;
        outState._bPaused                                           = playState == PlaySessionState::Paused ? SW_TRUE : SW_FALSE;
        outState._timeScale                                         = editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().getSetting(); // 정지(0)가 아니라 정한 배율 — 정지 메뉴가 뜬 채 끌면 0 부터 적혀 재개해도 멈춘다
        return outState;
    }

    void EditorPlayToolbarViewModel::requestSession( EditorPlaySessionMode session )
    {
        _uiState._pendingSession = session;
        const bool bSceneDirty   = editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().isSceneUnsaved();
        if ( bSceneDirty && EditorPlaySessionSubsystem::getUIState().isStopped() )
            _uiState._bConfirmUnsavedPlay = SW_TRUE;
        else
            startSession( session );
    }

    void EditorPlayToolbarViewModel::startSession( EditorPlaySessionMode session ) const
    {
        // 카메라에서 시작은 플레이어가 조종하는 세션만 쓴다(Simulate 는 옮길 플레이어가 없다). 멈춤에서 시작할 때만 정하는 것은 적용 쪽이 본다.
        const bool bStartAtCamera = session == EditorPlaySessionMode::Play && _uiState._bStartAtCamera != SW_FALSE;
        EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeStart( session, bStartAtCamera ) );
    }

    void EditorPlayToolbarViewModel::pause()
    {
        EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandType::Pause ) );
    }

    void EditorPlayToolbarViewModel::stepOnce()
    {
        EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeStep( 1 ) );
    }

    void EditorPlayToolbarViewModel::stepFrames()
    {
        clampStepFrameCount();
        EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeStep( static_cast<uint32>( _uiState._stepFrameCount ) ) );
    }

    void EditorPlayToolbarViewModel::stop()
    {
        EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandType::Stop ) );
    }

    void EditorPlayToolbarViewModel::clampStepFrameCount()
    {
        _uiState._stepFrameCount = MathUtil::clamp( _uiState._stepFrameCount, 1, static_cast<int32>( EditorPlaySessionSubsystem::kMaxStepFrameCount ) );
    }

    void EditorPlayToolbarViewModel::setTimeScale( float32 timeScale )
    {
        editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().set( timeScale );
    }

    void EditorPlayToolbarViewModel::setNetPlayParams( const EditorNetPlayParams& playParams )
    {
        editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().getPlayParams() = playParams;
    }

    bool EditorPlayToolbarViewModel::usesNetPlay()
    {
        EditorNetPlaySessionSubsystem& session     = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>();
        const bool                     bNetSession = session.isRunning() || session.getPlayParams()._mode != EditorNetMode::Standalone;
        return bNetSession && EditorPlaySessionSubsystem::getLiveState().isStopped();
    }

    void EditorPlayToolbarViewModel::startNetPlay()
    {
        EditorNetPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>();
        (void)session.start( session.getPlayParams(), {} ); // 실패 이유는 세션이 로그에 남긴다
    }

    void EditorPlayToolbarViewModel::stopNetPlay()
    {
        editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().requestStop(); // 합친 트레이스는 Profiler 창의 프레임 단계가 Timeline 탭에 연다
    }

    namespace
    {
        /** @brief 재생 명령의 동작과 켜짐입니다. 툴바의 단추 · Play 메뉴 · 단축키 · 콘솔(`editor play.start`)이 모두 이 길로 온다 — 저장하지 않은 씬을 묻는 창도 같다. */
        struct EditorPlayToolbarViewModelInternal
        {
            static EditorPlayToolbarViewModel& getModel() { return editor::EditorSubsystem::getSubsystem<EditorMainFrameSubsystem>().getPlayToolbar(); }

            static void runSimulate() { getModel().requestSession( EditorPlaySessionMode::Simulate ); }

            /** @brief Net Mode 가 Standalone 이 아니면 툴바의 Play 처럼 서버 · 클라이언트 프로세스를 띄웁니다(언리얼 Alt+P 도 고른 Net Mode 로 시작한다). */
            static void runPlay()
            {
                if ( EditorPlayToolbarViewModel::usesNetPlay() )
                    getModel().startNetPlay();
                else
                    getModel().requestSession( EditorPlaySessionMode::Play );
            }

            static bool canRunPlay()
            {
                if ( EditorPlayToolbarViewModel::usesNetPlay() == false )
                    return canRunSession<EditorPlaySessionMode::Play>();
                const EditorNetPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>();
                return session.isRunning() == false && session.isStopping() == false; // 앞 세션을 거두는 동안은 `start` 가 거절한다
            }

            /** @brief 그 종류로 이미 돌고 있지 않으면 true 입니다(멈춤이면 시작, 일시 정지면 잇기, 다른 종류면 바꾸기). */
            template <EditorPlaySessionMode TMode>
            static bool canRunSession()
            {
                const EditorPlaySessionSubsystem::StateSnapshot play = EditorPlaySessionSubsystem::getLiveState();
                return play._state != PlaySessionState::Playing || play.isSimulating() != ( TMode == EditorPlaySessionMode::Simulate );
            }

            static void runPause() { getModel().pause(); }

            static bool canPause() { return EditorPlaySessionSubsystem::getLiveState()._state == PlaySessionState::Playing; }

            static void runStep() { getModel().stepOnce(); }

            /** @brief 에디터 안 재생이 있으면 그것을, 없으면 멀티 프로세스 재생을 멈춥니다. */
            static void runStop()
            {
                if ( isEditorPlayActive() )
                    getModel().stop();
                else
                    getModel().stopNetPlay();
            }

            static bool canStop() { return isEditorPlayActive() || editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().isRunning(); }

            /** @brief 에디터 안 재생이 돌고 있거나 씬 로드를 기다려 시작할 참이면 true 입니다. */
            static bool isEditorPlayActive()
            {
                const EditorPlaySessionSubsystem::StateSnapshot play = EditorPlaySessionSubsystem::getLiveState();
                return play.isStopped() == false || play.isPlayQueued();
            }
        };
    } // namespace

    // 전역 키라 게임 뷰에서도 돈다. 언리얼의 Simulate 키 Alt+S 는 게임에서 Alt 를 누른 채 뒤로 걷는 조합과 겹쳐 두지 않고, Escape(언리얼의 정지)는 게임의 메뉴 키라 Alt+Shift+P 를 쓴다.
    SW_EDITOR_COMMAND( PlayStart, EditorCommandIDs::kPlayStart, "Play", "Starts play mode with player control, or resumes the paused game",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Play" ) ).inMenu( EditorMenuType::Play, 4010 ).withKey( Key::P, ModifierKey::Alt ),
                       &EditorPlayToolbarViewModelInternal::runPlay, &EditorPlayToolbarViewModelInternal::canRunPlay, NoScene, nullptr );
    SW_EDITOR_COMMAND( PlaySimulate, EditorCommandIDs::kPlaySimulate, "Simulate", "Runs the scene without a player or game input, so it can be watched from the scene view",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Globe" ) ).inMenu( EditorMenuType::Play, 4020 ),
                       &EditorPlayToolbarViewModelInternal::runSimulate, &EditorPlayToolbarViewModelInternal::canRunSession<EditorPlaySessionMode::Simulate>, NoScene, nullptr );
    SW_EDITOR_COMMAND( PlayPause, EditorCommandIDs::kPlayPause, "Pause", "Freezes the running game on this frame",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Pause" ) ).inMenu( EditorMenuType::Play, 4030 ).withKey( Key::Pause ),
                       &EditorPlayToolbarViewModelInternal::runPause, &EditorPlayToolbarViewModelInternal::canPause, NoScene, nullptr );
    SW_EDITOR_COMMAND( PlayStep, EditorCommandIDs::kPlayStep, "Step", "Advances the game by exactly one frame and pauses it",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "StepForward" ) ).inMenu( EditorMenuType::Play, 4040 ),
                       &EditorPlayToolbarViewModelInternal::runStep, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( PlayStop, EditorCommandIDs::kPlayStop, "Stop", "Ends play mode and restores the scene to its state before Play",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Stop" ) ).inMenu( EditorMenuType::Play, 4050 ).withKey( Key::P, ModifierKey::Alt | ModifierKey::Shift ),
                       &EditorPlayToolbarViewModelInternal::runStop, &EditorPlayToolbarViewModelInternal::canStop, NoScene, nullptr );
} // namespace sw::editor
