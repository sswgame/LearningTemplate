#include "pch.h"

#include "Engine/Renderer/RenderThreadSubsystem.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Renderer/RHISubsystem.h"
#include "Engine/Renderer/RenderThread.h"

namespace sw
{
    RenderThreadSubsystem::RenderThreadSubsystem( const RHISubsystem& rhiSubsystem, const FrameRendererSubsystem& frameRendererSubsystem )
        : _renderThread{ nullptr }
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
        if ( _renderThread == nullptr )
            _renderThread = make_unique<RenderThread>(); // 초기화 동안 형식의 용도 태그가 걸려 있다(`SubsystemCollection::initializeAt`)
        // 화면 밖 씬 렌더러도 디바이스 · 주 렌더러와 함께 붙인다. 스레드가 뜬 뒤 따로 꽂으면 렌더 스레드가 읽는 포인터를 게임 스레드가 덮는다.
        if ( _renderThread->attach( &pRHI->getDevice(), &_frameRendererSubsystem.getFrameRenderer(), &_frameRendererSubsystem.getOffscreenRenderers() ) == false )
        {
            SW_LOG_ERROR_ID( "RenderThread.FailedAttachRenderThread", "Failed to attach RenderThread!" );
            return SubsystemInitResult::Failed;
        }
        return SubsystemInitResult::Succeeded;
    }

    void RenderThreadSubsystem::shutdownSubsystem()
    {
        if ( _renderThread == nullptr ) // 장치 없이 초기화가 멈췄다
            return;
        _renderThread->waitIdle( RHIWaitIdleReason::Shutdown );
        _renderThread->stop(); // 붙인 렌더 쪽 객체 셋을 함께 놓는다
    }

    span<const utf8* const> RenderThreadSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { FrameRendererSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemHostMask RenderThreadSubsystem::getSubsystemHost() const
    {
        return EngineSubsystemHost::kClient;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM( RenderThreadSubsystem, Process, Startup, ( RHISubsystem, FrameRendererSubsystem ), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        if ( build._pStartupSetup->_bDedicatedServer )
            return;
        (void)scope.emplaceSubsystem<RenderThreadSubsystem>( scope.get<RHISubsystem>(), scope.get<FrameRendererSubsystem>() );
    } );
} // namespace sw
