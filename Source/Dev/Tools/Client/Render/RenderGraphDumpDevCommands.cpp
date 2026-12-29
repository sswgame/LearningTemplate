#include "pch.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"

namespace sw
{
    namespace
    {
        struct RenderGraphDumpDevCommandsInternal
        {
            /**
             * @brief `render.graph`: 주 렌더러의 컴파일된 렌더 그래프(레벨 · 패스 · 읽고 쓰는 자원, `RenderGraph::describeCompiledOrder`)를 답합니다.
             * @details "왜 이 패스가 저것보다 먼저 도나" 에 답한다. 그래프는 렌더 스레드의 것이라 그 스레드에서 읽는다(`RenderThread::executeAndWait`).
             *          예전에는 전역 변수 하나가 런타임 패스 실행기 안에서 파이프라인을 묶을 때마다 로그로 남겼다 — 기동 때 보려면 `-gv_devConsoleExec=render.graph`.
             */
            static DevCommandResult runDump( const vector<string>& /*listArgument*/ )
            {
                const FrameRendererSubsystem* const pFrameRenderer = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                const RenderThreadSubsystem* const  pRenderThread  = engine::EngineScopeUtil::findSubsystem<RenderThreadSubsystem>();
                RenderThread* const                 pThread        = pRenderThread != nullptr ? pRenderThread->findRenderThread() : nullptr;
                if ( pFrameRenderer == nullptr || pThread == nullptr )
                    return DevCommandFailure::make( "no renderer in this run" );
                string     text;
                const bool bRan = pThread->executeAndWait( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pFrameRenderer, &text]( IRHIDevice& )
                { text = pFrameRenderer->getFrameRenderer().getGraph().describeCompiledOrder(); } ) );
                if ( bRan == false )
                    return DevCommandFailure::make( "the render thread could not run the command (see the log)" );
                return DevCommandReply::ok( text );
            }
        };
    } // namespace

    SW_DEV_COMMAND( RenderGraphDump, "render.graph", "render.graph", "Print the compiled render graph of the main renderer (levels, passes, read and written resources)",
                    &RenderGraphDumpDevCommandsInternal::runDump );
} // namespace sw
