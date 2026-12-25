/**
 * @file RHIUploadPhase.h
 * @brief 렌더 스레드가 그래프 기록 앞에 여는 버퍼 업로드 구간의 토큰입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class RHIUploadPhaseKey
     * @brief 업로드 구간(`RHIUploadPhase`)을 여는 열쇠입니다. 준비 단계를 여는 둘만 만들고, 테스트는 `PassKeyAccess<RHIUploadPhaseKey>` 를 물려받아 연다(이 헤더는 테스트 형식 이름을 모른다).
     */
    class RHIUploadPhaseKey : public PassKey
    {
        friend class FrameRenderer;                    // 프레임 준비 단계(패킷 실행 · 파이프라인 셋업)
        friend class RenderThread;                     // 백버퍼 패스를 열기 전의 준비 훅(에디터 UI)
        friend class PassKeyAccess<RHIUploadPhaseKey>; // 테스트의 접근 형식
        explicit RHIUploadPhaseKey() = default;
    };

    /**
     * @class RHIUploadPhase
     * @brief 구조 버퍼 업로드(`RHIStructuredBuffer::upload` · `uploadDirtyRegions`)가 받는 토큰입니다. 장치를 품고, 복사 · 이동이 안 됩니다.
     * @details 패스 안의 업로드는 프레임 스트림에 기록되어 이미 기록한 패스 리스트 앞에 실행된다(그래프가 낸 전이와 어긋난다). 그래서 업로드는 그래프 앞(준비 단계)에서만 한다.
     *          런타임 거절(`IRHIDevice::routeBufferUpload` 의 `RHI.UploadDuringPassRecording`)은 그 자리에 닿아야 드러나므로, 토큰을 만드는 쪽을 준비 단계를 여는 둘
     *          (`FrameRenderer` 의 준비 단계 · `RenderThread` 의 준비 훅)로 묶어 패스 몸통에서 업로드를 부르는 코드가 컴파일되지 않게 한다(언리얼 RDG 도 패스 람다 안에서는
     *          `QueueBufferUpload` 를 못 부르고 빌더 단계에서만 연다). 준비 단계 함수는 토큰을 인자로 넘겨받는다.
     *          패스 람다가 토큰을 참조로 잡아 그래프 실행까지 끌고 가는 틈은 개발 구성 단언이 막는다. 토큰이 살아 있는 동안 그래프 기록 구간(`IRHIDevice::ScopedPassRecording`)을
     *          열면 멈춘다. 렌더 스레드 밖의 업로드는 팩토리의 큐(`IRHIDevice::updateBufferRegions`)가 맡고 토큰을 거치지 않는다.
     */
    class SW_API RHIUploadPhase
    {
    public:
        /** @brief 렌더 스레드에서 그래프 기록 밖일 때만 엽니다(개발 구성 단언). */
        RHIUploadPhase( IRHIDevice& device, const RHIUploadPhaseKey& );
        RHIUploadPhase( const RHIUploadPhase& )            = delete;
        RHIUploadPhase& operator=( const RHIUploadPhase& ) = delete;
        RHIUploadPhase( RHIUploadPhase&& )                 = delete;
        RHIUploadPhase& operator=( RHIUploadPhase&& )      = delete;
        ~RHIUploadPhase();

        /** @brief 업로드를 받을 장치입니다. */
        IRHIDevice& getDevice() const { return _device; }

    private:
        IRHIDevice& _device;
    };
} // namespace sw
