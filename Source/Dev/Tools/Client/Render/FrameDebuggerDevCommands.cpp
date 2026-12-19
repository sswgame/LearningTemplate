/**
 * @file FrameDebuggerDevCommands.cpp
 * @brief 프레임 디버거 개발 명령 `framedebug` 입니다 — 게임 중(에디터 없이)에 유니티 Frame Debugger 의 이벤트 고르기를 한다.
 * @details `framedebug on`(전체 프레임을 기록 — 건너뛰지 않음) · `framedebug <패스> <드로우>`(그 드로우까지 그린다) · `framedebug next|prev`(기록 안에서 한 칸) · `framedebug off`.
 *          상태는 `RenderDebugRegistrySubsystem` 가 들고 에디터 렌더 디버거 창 · HUD `framedebug` 범주가 같은 값을 본다. 화면과 렌더 타깃(`gpu.show` — 언리얼 `vis`)이 그 지점의 그림이다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Renderer/Debug/RenderDebugRegistrySubsystem.h"

namespace sw
{
    namespace
    {
        struct FrameDebuggerDevCommandsInternal
        {
            /** @brief 지금 멈춤 지점을 한 줄로 적습니다(기록에 있으면 그 드로우의 PSO · 인덱스 · 묶음 수까지). */
            static string describeStop( const RenderDebugRegistrySubsystem& registry )
            {
                const FrameDebuggerSettings settings = registry.getFrameDebugger();
                if ( settings._bEnabled == SW_FALSE )
                    return "frame debugger off";
                if ( settings._stopPass.empty() )
                    return "frame debugger on - recording the whole frame (framedebug next to stop at the first draw)";
                vector<FrameDebugDrawEvent> listEvent;
                registry.copyDrawEvents( listEvent );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "stopped at %# draw %#", settings._stopPass.c_str(), settings._stopDraw );
                if ( const optional<uint32> index = RenderDebugRegistrySubsystem::findStopEvent( listEvent, settings ) )
                {
                    const FrameDebugDrawEvent& event = listEvent[*index];
                    reply.appendFormat( " (event %# of %#, PSO %#, %# indices, %# batches)", *index + 1, static_cast<uint32>( listEvent.size() ), event._pso, event._indexCount,
                                        event._groupCount );
                }
                return string( reply.view() );
            }

            static DevCommandResult runFrameDebug( const vector<string>& listArgument )
            {
                RenderDebugRegistrySubsystem* const pRegistry = engine::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "no renderer debug registry in this process" );
                FrameDebuggerSettings settings    = pRegistry->getFrameDebugger();
                const bool            bStepsEvent = listArgument.size() == 1 && ( listArgument[0] == "next" || listArgument[0] == "prev" );
                bool                  bEnabled    = false;
                const bool            bToggles    = listArgument.size() == 1 && DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 0, bEnabled );
                if ( bToggles )
                {
                    if ( bEnabled )
                        settings = FrameDebuggerSettings{}; // 켤 때는 멈춤 자리를 비운다
                    settings._bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
                }
                else if ( bStepsEvent )
                {
                    vector<FrameDebugDrawEvent> listEvent;
                    pRegistry->copyDrawEvents( listEvent );
                    settings = RenderDebugRegistrySubsystem::stepStop( listEvent, settings, listArgument[0] == "next" ? 1 : -1 );
                }
                else if ( listArgument.size() == 2 )
                {
                    int32 drawIndex = 0;
                    if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 0, MathUtil::kMaxInt32, drawIndex ) == false )
                        return DevCommandFailure::invalidArguments(); // 사용법 줄을 낸다
                    settings._stopPass = listArgument[0];
                    settings._stopDraw = static_cast<uint32>( drawIndex );
                    settings._bEnabled = SW_TRUE;
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                pRegistry->setFrameDebugger( settings );
                return DevCommandReply::ok( describeStop( *pRegistry ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( FrameDebug, "framedebug", "framedebug on | off | next | prev | <pass> <draw>",
                    "Frame debugger: draw the main view only up to one scene draw (later draws and passes are skipped) and record every draw with its PSO bindings",
                    &FrameDebuggerDevCommandsInternal::runFrameDebug );
} // namespace sw
