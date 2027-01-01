#include "pch.h"

#include "Engine/Platform/Window/FramePacer.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Platform/Window/GenericWindow.h"

namespace sw
{
    /**
     * @brief `-gv_backgroundFrameRate=<초당 프레임>`: 포커스 없는 창의 프레임 상한입니다(0 이하 = 상한 없음).
     * @details 배경 창이 전속으로 돌며 CPU · GPU 를 태우지 않게 한다. 자동화 · 리슨 호스트 · `FullSpeed` 는 이 값을 받지 않는다(`FramePacingState`).
     */
    SW_GLOBAL_VARIABLE( int32, gv_backgroundFrameRate, 30, "포커스 없는 창의 초당 프레임 상한 (0=상한 없음)" );

    /**
     * @brief `-gv_frameRateLimit=<초당 프레임>`: 전경 창 · 리슨 호스트의 프레임 상한입니다(0 이하 = 상한 없음). 사용자 설정 `display.frameRateLimit` 가 넣는다.
     * @details 기본값은 설정 스키마가 플랫폼마다 정한다(Android 30 — 유니티 모바일의 기본 `targetFrameRate`). 자동화 · `FullSpeed` 는 받지 않는다.
     */
    // shortcut: CPU 쪽 잠으로만 묶는다. 디스플레이 주기에 맞추지 않아 VSync 화면에서 간격이 흔들릴 수 있다 — 실기기에서 프레임 간격이 고르지 않으면 Swappy · ANativeWindow_setFrameRate 를 붙인다.
    SW_GLOBAL_VARIABLE( int32, gv_frameRateLimit, 0, "전경 창의 초당 프레임 상한 (0=상한 없음, 사용자 설정 display.frameRateLimit)" );

    /**
     * @brief `-gv_framePacing=<Auto|FullSpeed|WindowState>`: 앱 루프 페이싱을 실행 인자로 고릅니다(`FramePacingRequest`).
     * @details 에디터 멀티플레이는 자식 프로세스에 `FullSpeed` 를 준다(포커스 없는 클라이언트가 배경 상한에 걸리지 않게). 시나리오는 `WindowState` 로
     *          자동화 중에도 배경 · 유휴 페이싱을 본다(`editor.idle`).
     */
    SW_GLOBAL_VARIABLE( FramePacingRequest, gv_framePacing, FramePacingRequest::Auto, "앱 루프 페이싱 요청 (Auto=실행 방식과 창 상태대로, FullSpeed=늘 전속, WindowState=자동화여도 창 상태대로)" );

    FramePacingState FramePacer::resolve( const PacingInputs& inputs, FramePacingRequest request, uint32 editorQuietFrames )
    {
        if ( request == FramePacingRequest::FullSpeed )
            return FramePacingState::FullSpeed;
        if ( inputs._bAutomationRun && request != FramePacingRequest::WindowState )
            return FramePacingState::Automation;
        if ( inputs._bListenHost )
            return FramePacingState::Server;
        if ( inputs._bMinimized )
            return FramePacingState::Minimized;
        if ( editorQuietFrames >= kEditorIdleStabilityFrames )
            return FramePacingState::EditorIdle;
        return inputs._bFocused ? FramePacingState::Foreground : FramePacingState::Background;
    }

    MonotonicNanoseconds FramePacer::computeFrameDeadline( MonotonicNanoseconds frameStart, int32 frameRateLimit )
    {
        if ( frameRateLimit <= 0 )
            return frameStart;
        return frameStart + Duration::fromSeconds( 1 ) / frameRateLimit;
    }

    void FramePacer::markFrameStart()
    {
        _frameStart = MonotonicClock::now();
    }

    void FramePacer::beginFrame( const PacingInputs& inputs )
    {
        _editorQuietFrames = inputs._bEditorQuiet ? MathUtil::min( _editorQuietFrames + 1, kEditorIdleStabilityFrames ) : 0;
        _state             = resolve( inputs, gv_framePacing, _editorQuietFrames );
        _frameRateLimit    = 0;
        if ( _state == FramePacingState::Background )
            _frameRateLimit = gv_backgroundFrameRate;
        else if ( _state == FramePacingState::Foreground || _state == FramePacingState::Server )
            _frameRateLimit = gv_frameRateLimit;
        if ( _frameRateLimit > 0 && _frameRateLimit != _loggedFrameRateLimit )
        {
            SW_LOG_INFO_ID( "FramePacer.FrameRateLimit", "프레임 상한 %# fps", _frameRateLimit );
            _loggedFrameRateLimit = _frameRateLimit;
        }
    }

    void FramePacer::endFrame( GenericWindow& window ) const
    {
        if ( _state == FramePacingState::Minimized )
            window.waitForMessages( kMinimizedWakeMilliseconds );
        else if ( _state == FramePacingState::EditorIdle )
            window.waitForMessages( kEditorIdleWakeMilliseconds );
        else // 기다리는 방법은 창이 정한다 — 전속 상태도 마감(= 시작)을 알려 웹이 미뤄 둔 프레임 콜백을 되돌린다
            window.waitForNextFrame( _frameStart, computeFrameDeadline( _frameStart, _frameRateLimit ) );
    }
} // namespace sw
