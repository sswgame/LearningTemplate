/**
 * @file GPUDiagnosticsDevCommands.cpp
 * @brief GPU 진단 개발 명령입니다. `gpu.inspect x y [첨부] | off`(픽셀 검사 · 셰이더 출력 선택), `gpu.thread n` · `gpu.vertex n` · `gpu.primitive n`(컴퓨트 스레드 · 정점 · 프리미티브 선택), `gpu.rhicontract`(RHI 계약 검사, `RHIContractCheck`), `gpu.timings [on|off]`(패스별 GPU 시간 줄).
 * @details 언리얼 `r.ShaderPrint` 커서 · `stat gpu`, RenderDoc 픽셀 기록과 같은 자리다. 상태는 서브시스템(`GPUPixelInspectorSubsystem` · `ProfilerLaunchSubsystem`)이 들고, 이 파일은 명령 줄만 푼다.
 *          셰이더 출력(`SW_GPU_PRINT_TEXT`)은 `-gv_gpuMessages=1` 로 띄운 실행에서만 줄이 나온다(메시지 변형 PSO). 첨부 값 줄(`GPUInspect.Pixel`)은 늘 나온다.
 *          우편함(`RenderDebugRegistrySubsystem`) 요청을 렌더 스레드에서 처리하는 검사 셋은 `RenderDebugChecks.cpp` 다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Render/RHIContractCheck.h"
#include "Dev/Tools/Profiling/ProfilerLaunchSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUPixelInspectorSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimingRow.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"

namespace sw
{
    namespace
    {
        struct GPUDiagnosticsDevCommandsInternal
        {
            /** @brief 음이 아닌 정수 인자를 읽습니다. */
            [[nodiscard]] static bool parseCoordinate( const string& text, uint32& outValue )
            {
                int32 value = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( text, 0, MathUtil::kMaxInt32, value ) == false )
                    return false;
                outValue = static_cast<uint32>( value );
                return true;
            }

            /** @brief 픽셀 검사기 서브시스템입니다. 이 프로세스에 없으면 명령이 돌려줄 실패를 담는다(선택 명령과 `gpu.show` 가 함께 쓴다). */
            static expected<GPUPixelInspectorSubsystem*, DevCommandFailure> findInspectorOrFailure()
            {
                GPUPixelInspectorSubsystem* const pInspector = engine::EngineScopeUtil::findSubsystem<GPUPixelInspectorSubsystem>();
                if ( pInspector == nullptr )
                    return DevCommandFailure::make( "no GPU pixel inspector in this process" );
                return pInspector;
            }

            static DevCommandResult runInspect( const vector<string>& listArgument )
            {
                const expected<GPUPixelInspectorSubsystem*, DevCommandFailure> inspector = findInspectorOrFailure();
                if ( inspector.has_value() == false )
                    return DevCommandFailure::make( inspector.error() );
                GPUPixelInspectorSubsystem* const pInspector = *inspector;
                if ( listArgument.size() == 1 && listArgument[0] == "off" )
                {
                    pInspector->clearSelection();
                    return DevCommandReply::ok( "GPU pixel selection cleared" );
                }
                uint32     x      = 0;
                uint32     y      = 0;
                const bool bValid = ( listArgument.size() == 2 || listArgument.size() == 3 ) && parseCoordinate( listArgument[0], x ) && parseCoordinate( listArgument[1], y );
                if ( bValid == false )
                    return DevCommandFailure::invalidArguments(); // 사용법 줄을 낸다
                const string_view attachment = listArgument.size() == 3 ? string_view( listArgument[2] ) : string_view{};
                pInspector->requestPixelInspection( x, y, attachment );
                return DevCommandReply::okFormat( "inspecting pixel %#,%# - attachment values (GPUInspect.Pixel) after this frame, shader prints (GPUMessage.Print) a few frames later with -gv_gpuMessages=1", x, y );
            }

            /** @brief 번호 하나를 받는 선택 명령의 본문입니다. @p pType 는 답에 적을 번호의 종류다. */
            static DevCommandResult selectIndex( const vector<string>& listArgument, void ( GPUPixelInspectorSubsystem::*pfnSelect )( uint32 ), const utf8* pType )
            {
                const expected<GPUPixelInspectorSubsystem*, DevCommandFailure> inspector = findInspectorOrFailure();
                if ( inspector.has_value() == false )
                    return DevCommandFailure::make( inspector.error() );
                GPUPixelInspectorSubsystem* const pInspector = *inspector;
                uint32                            index      = 0;
                if ( parseCoordinate( listArgument[0], index ) == false )
                    return DevCommandFailure::invalidArguments();
                ( pInspector->*pfnSelect )( index );
                return DevCommandReply::okFormat( "SW_GPU_PRINT_TEXT now writes for %# %#", pType, index );
            }

            static DevCommandResult runThread( const vector<string>& listArgument ) { return selectIndex( listArgument, &GPUPixelInspectorSubsystem::selectThread, "compute dispatch thread" ); }
            static DevCommandResult runVertex( const vector<string>& listArgument ) { return selectIndex( listArgument, &GPUPixelInspectorSubsystem::selectVertex, "vertex" ); }
            static DevCommandResult runPrimitive( const vector<string>& listArgument ) { return selectIndex( listArgument, &GPUPixelInspectorSubsystem::selectPrimitive, "primitive" ); }

            static DevCommandResult runShow( const vector<string>& listArgument )
            {
                const expected<GPUPixelInspectorSubsystem*, DevCommandFailure> inspector = findInspectorOrFailure();
                if ( inspector.has_value() == false )
                    return DevCommandFailure::make( inspector.error() );
                GPUPixelInspectorSubsystem* const pInspector = *inspector;
                const bool                        bOff       = listArgument[0] == "off";
                pInspector->setVisualizedAttachment( bOff ? string_view{} : string_view( listArgument[0] ) );
                if ( bOff )
                    return DevCommandReply::ok( "showing the normal output" );
                return DevCommandReply::okFormat( "showing attachment '%#' on screen (gpu.show off to return)", listArgument[0].c_str() );
            }

            static DevCommandResult runRHIContract( const vector<string>& /*listArgument*/ )
            {
                RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "no render debug registry in this process" );
                const RHISubsystem* const pRHISubsystem = engine::EngineScopeUtil::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI          = pRHISubsystem != nullptr ? pRHISubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return DevCommandFailure::make( "no RHI device in this process" );
                if ( RHIContractCheck::request( pRHI->getDevice(), *pRegistry ) == false )
                    return DevCommandFailure::make( "the RHI contract shader could not be compiled - see the shader error above" );
                return DevCommandReply::ok( "checking the RHI contract on this device - RHIContractCheck.Done follows in a few frames" );
            }

            static DevCommandResult runTimings( const vector<string>& listArgument )
            {
                ProfilerLaunchSubsystem* const pLaunch = engine::EngineScopeUtil::findSubsystem<ProfilerLaunchSubsystem>();
                if ( pLaunch == nullptr )
                    return DevCommandFailure::make( "no profiler launch subsystem in this process" );
                if ( listArgument.size() == 1 )
                {
                    bool bOn = false;
                    if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 0, bOn ) == false )
                        return DevCommandFailure::invalidArguments();
                    pLaunch->getCommandRequests().setGPUTimings( bOn );
                    return DevCommandReply::ok( bOn ? "GPU timings on - run gpu.timings again after a few frames" : "GPU timings off" );
                }
                const FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
                if ( profiler.isEnabled() == false )
                    return DevCommandFailure::make( "the profiler is off - run gpu.timings on first" );
                const vector<GPUTimingRow> listRow = GPUTimingRow::collect( profiler );
                for ( const GPUTimingRow& row : listRow )
                {
                    SW_LOG_INFO_ID( "GPUTiming.Pass", "GPU %# ms %#", row._milliseconds, row._name.c_str() );
                }
                return DevCommandReply::okFormat( "%# GPU scopes logged (GPUTiming.Pass, slowest first)", static_cast<uint32>( listRow.size() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( GPUInspectPixel, "gpu.inspect", "gpu.inspect <x> <y> [attachment] | gpu.inspect off",
                    "Log the attachment values at a pixel and select it for SW_GPU_PRINT_TEXT (shader prints need -gv_gpuMessages=1)", &GPUDiagnosticsDevCommandsInternal::runInspect );
    SW_DEV_COMMAND( GPUSelectThread, "gpu.thread", "gpu.thread <dispatch thread>", "Select the compute dispatch thread for SW_GPU_PRINT_TEXT", &GPUDiagnosticsDevCommandsInternal::runThread );
    SW_DEV_COMMAND( GPUSelectVertex, "gpu.vertex", "gpu.vertex <vertex id>", "Select the vertex (SV_VertexID) for SW_GPU_PRINT_TEXT in vertex shaders", &GPUDiagnosticsDevCommandsInternal::runVertex );
    SW_DEV_COMMAND( GPUSelectPrimitive, "gpu.primitive", "gpu.primitive <primitive id>", "Select the primitive (SV_PrimitiveID) for SW_GPU_PRINT_TEXT in hull, domain and geometry shaders",
                    &GPUDiagnosticsDevCommandsInternal::runPrimitive );
    SW_DEV_COMMAND( GPUShowAttachment, "gpu.show", "gpu.show <attachment> | gpu.show off", "Show a pipeline attachment (GBuffer, depth, ...) on screen instead of the normal output",
                    &GPUDiagnosticsDevCommandsInternal::runShow );
    SW_DEV_COMMAND( GPURHIContract, "gpu.rhicontract", "gpu.rhicontract", "Check the common RHI entry points on the live device (rejections, bindings, readback) and log RHIContractCheck.Done",
                    &GPUDiagnosticsDevCommandsInternal::runRHIContract );
    SW_DEV_COMMAND( GPUTimings, "gpu.timings", "gpu.timings [on|off]", "Log the last frame GPU time per pass (GPUTiming.Pass), or turn GPU timing on/off", &GPUDiagnosticsDevCommandsInternal::runTimings );
} // namespace sw
