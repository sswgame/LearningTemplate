#include "pch.h"

#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"

namespace sw
{
    RenderThreadSubsystem::RenderThreadSubsystem( const RHISubsystem& rhiSubsystem, const FrameRendererSubsystem& frameRendererSubsystem )
        : _renderThread{}
        , _rhiSubsystem{ rhiSubsystem }
        , _frameRendererSubsystem{ frameRendererSubsystem }
    {
    }

    RenderThreadSubsystem::~RenderThreadSubsystem() = default;

    SubsystemInitResult RenderThreadSubsystem::initializeSubsystem()
    {
        RHI* const pRHI = _rhiSubsystem.findRHI();
        if ( pRHI == nullptr )
        {
            SW_LOG_ERROR_ID( "RenderThread.NoRHIDevice", "RenderThread needs a ready RHI device" );
            return SubsystemInitResult::Failed;
        }
        // 화면 밖 씬 렌더러도 디바이스 · 주 렌더러와 함께 붙인다. 스레드가 뜬 뒤 따로 꽂으면 렌더 스레드가 읽는 포인터를 게임 스레드가 덮는다.
        const RenderThread::Bindings bindings{ &pRHI->getDevice(), &_frameRendererSubsystem.getFrameRenderer(), &_frameRendererSubsystem.getOffscreenRenderers() };
        if ( _renderThread.attach( bindings ) == false )
        {
            SW_LOG_ERROR_ID( "RenderThread.FailedAttachRenderThread", "Failed to attach RenderThread!" );
            return SubsystemInitResult::Failed;
        }
        return SubsystemInitResult::Succeeded;
    }

    void RenderThreadSubsystem::shutdownSubsystem()
    {
        // 장치 없이 초기화가 멈춘 객체에도 부른다 — 돌지 않으면 기다릴 것이 없고 멈춤은 놓기만 한다.
        _renderThread.waitIdle( RHIWaitIdleReason::Shutdown );
        _renderThread.stop(); // 붙인 렌더 쪽 객체 셋을 함께 놓는다
    }

    SW_ENGINE_SUBSYSTEM( RenderThreadSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        RenderThreadSubsystem& subsystem = scope.emplaceSubsystem<RenderThreadSubsystem>( scope.get<RHISubsystem>(), scope.get<FrameRendererSubsystem>() );
        (void)scope.exposeMember( subsystem, subsystem.getRenderThread() ); // 새 범위 — 겹치지 않는다
    } );

    // 위 공장이 드러낸 렌더 스레드의 서브시스템 칸. 비어 있을 수 있다 — 렌더러를 두지 않는 호스트(전용 서버 · 테스트 하네스)는 만들지 않는다.
    SW_ENGINE_SUBSYSTEM_SLOT( RenderThread );
} // namespace sw
