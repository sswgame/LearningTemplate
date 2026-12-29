/**
 * @file RHIFenceWait.h
 * @brief CPU 가 GPU 의 한 지점(펜스 · 이벤트 쿼리 · 퓨처)을 기다리는 공통 루프입니다. 백엔드는 "조각 시간만큼 기다려 보기" 하나만 준다.
 * @details 제한 시간(`EngineConfig::_rhi._gpuWaitTimeout`)을 넘기면 장치 소실 경로로 넘긴다(`IRHIDevice::waitForGPU`). 백엔드마다 무한 대기(UINT64_MAX · INFINITE)와
 *          유한 대기가 섞여 있으면 드라이버가 멈췄을 때 어떤 백엔드는 영원히 서고 어떤 백엔드는 오류를 낸다. 언리얼 D3D12 · Vulkan RHI 도 펜스 대기에 시한을 두고 넘기면
 *          GPU 행으로 보고한다(기억에 의존한 비교).
 *          차단 대기 API(vkWaitForFences · SetEventOnCompletion · glClientWaitSync · wgpuInstanceWaitAny)는 공급사 헤더가 그 백엔드의 다른 함수와 함께 선언해 include 로 가둘 수 없다.
 *          그래서 백엔드마다 이 루프를 지나는 멤버 하나(Vulkan `waitForFence`, DX12 `waitForFenceValue`, DX11 `waitForEventQuery`, GL `waitForSync`, WebGPU `waitForFuture`)만 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 조각 한 번의 결과입니다. 백엔드의 대기 함수가 돌려준다. */
    ENUM()
    enum class RHIFenceWaitStep : uint8
    {
        Reached,    ///< GPU 가 그 지점을 지났다
        Pending,    ///< 조각 시간 안에 지나지 않았다(장치는 살아 있다)
        DeviceLost, ///< 장치를 잃었다(VK_ERROR_DEVICE_LOST · GetDeviceRemovedReason 실패 · 쿼리 실패 · WebGPU 장치 소실)
    };

    /** @brief CPU 가 GPU 를 기다린 결과입니다(펜스 `RHIFenceWait` · 전송 `RHITransferUtil`). `AsyncLoadState` 에 "시한 넘김" 을 끼워 넣지 않으려고 따로 둔다. */
    ENUM()
    enum class RHIWaitResult : uint8
    {
        Completed, ///< GPU 가 그 지점을 지났다(전송이 끝났다)
        Failed,    ///< 장치를 잃었거나 백엔드가 전송을 실패로 답했다(티켓이 잘못됐다)
        TimedOut,  ///< 제한 시간을 넘겼고 장치는 아직 살아 있다고 답한다(드라이버 행). 읽기 티켓이면 부른 쪽이 버린다
    };

    /**
     * @class RHIFenceWait
     * @brief 제한 시간 안에서 조각 대기를 되풀이합니다. 시계를 받으므로 테스트는 `ManualClock` 으로 시한 판정을 본다.
     */
    class RHIFenceWait
    {
    public:
        /** @brief 조각 한 번의 상한입니다. 조각마다 백엔드가 장치 소실을 다시 묻는다. */
        static constexpr Duration kSlice = Duration::fromMilliseconds( 500 );

        /**
         * @brief @p fnWaitSlice( Duration slice ) → `RHIFenceWaitStep` 을 시한까지 부릅니다. 적어도 한 번은 부르고, 시한이 지난 뒤에는 더 부르지 않는다.
         * @details 조각 시간은 남은 시간을 넘지 않는다(시한이 지났으면 0 — 기다리지 않고 한 번 묻는다). 폴링 백엔드(DX11 이벤트 쿼리)는 조각 시간을 무시하고 바로 돌아와도 된다.
         */
        template <typename FnWaitSlice>
        [[nodiscard]] static RHIWaitResult run( ClockReference clock, Duration timeout, FnWaitSlice&& fnWaitSlice )
        {
            const Deadline deadline = Deadline::after( clock, timeout );
            for ( ;; )
            {
                const Duration         remaining = deadline.getRemaining();
                const RHIFenceWaitStep step      = fnWaitSlice( remaining < kSlice ? remaining : kSlice );
                if ( step == RHIFenceWaitStep::Reached )
                    return RHIWaitResult::Completed;
                if ( step == RHIFenceWaitStep::DeviceLost )
                    return RHIWaitResult::Failed;
                if ( deadline.isExpired() )
                    return RHIWaitResult::TimedOut;
            }
        }
    };
} // namespace sw
