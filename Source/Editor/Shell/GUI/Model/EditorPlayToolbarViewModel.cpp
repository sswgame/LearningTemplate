#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorPlayToolbarViewModel.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"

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

    void EditorPlayToolbarViewModel::startNetPlay()
    {
        EditorNetPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>();
        (void)session.start( session.getPlayParams(), {} ); // 실패 이유는 세션이 로그에 남긴다
    }

    void EditorPlayToolbarViewModel::stopNetPlay()
    {
        editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().requestStop(); // 합친 트레이스는 Profiler 창의 프레임 단계가 Timeline 탭에 연다
    }
} // namespace sw::editor
