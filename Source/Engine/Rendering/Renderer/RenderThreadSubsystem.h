/**
 * @file RenderThreadSubsystem.h
 * @brief 기동 순서에서 RenderThread 를 맡는 서브시스템입니다. 렌더 스레드를 디바이스와 렌더러에 연결하고 소유합니다.
 * @details 렌더 스레드 객체는 이 서브시스템의 멤버라 수명이 같고, 백엔드 교체로 다시 시작할 때도 같은 객체에 붙입니다. 호스트가 건 프레젠트 훅과 렌더 스레드 참조가
 *          그대로 남습니다. 쓰는 쪽은 드러낸 `RenderThread` 를 찾고, 시작했는지는 `RenderThread::isAttached` 로 묻습니다. 전용 서버는 이 서브시스템을 만들지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

namespace sw
{
    class FrameRendererSubsystem;
    class RHISubsystem;

    /**
     * @class RenderThreadSubsystem
     * @brief 렌더 스레드를 시작하는 서브시스템입니다.
     */
    class SW_API RenderThreadSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 항목이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "RenderThread", MemoryTag::RenderCPU );
        SW_SUBSYSTEM_SLOT( RenderThreadSubsystem, Optional, ScopeOnly );

        /** @brief @p rhiSubsystem 과 @p frameRendererSubsystem 은 이것보다 오래 삽니다(같은 목록에 있고, 공장이 둘을 받아 의존이 적힌다 — `ScopedEngineSubsystemFactory::get`). */
        RenderThreadSubsystem( const RHISubsystem& rhiSubsystem, const FrameRendererSubsystem& frameRendererSubsystem );
        ~RenderThreadSubsystem() override;

        RenderThreadSubsystem( const RenderThreadSubsystem& )            = delete;
        RenderThreadSubsystem& operator=( const RenderThreadSubsystem& ) = delete;

        SubsystemInitResult initializeSubsystem() override;
        /** @brief 남은 패킷을 기다린 뒤 스레드를 멈춥니다(객체는 다시 시작할 때 같은 것을 씁니다). */
        void                               shutdownSubsystem() override;
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient; ///< 전용 서버는 만들지 않는다(등록 줄이 읽는다)

        /** @brief 드러낼 렌더 스레드입니다(`SubsystemCollection::exposeMember`). 시작하기 전에도 있다 — 붙었는지는 `RenderThread::isAttached` 다. */
        RenderThread& getRenderThread() { return _renderThread; }

    private:
        RenderThread                  _renderThread;
        const RHISubsystem&           _rhiSubsystem;
        const FrameRendererSubsystem& _frameRendererSubsystem;
    };
} // namespace sw
