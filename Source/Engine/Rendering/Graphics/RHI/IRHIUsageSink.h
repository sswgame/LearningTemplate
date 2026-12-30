/**
 * @file IRHIUsageSink.h
 * @brief 장치와 커맨드 컨텍스트가 쓴 것(디스패치에 건 버퍼 · bindless 번호 점유)을 기록하는 개발 구현의 인터페이스입니다. 부르는 쪽은 알리기만 하고 무엇을 남기는지 모릅니다.
 * @details 거는 대상은 `EngineDevTable::_rhiUsage` 이고 구현은 `Dev/Engine/Rendering/Graphics/RHI/RHIComputeBindingLog.cpp` 다.
 *          바인드마다 불리는 번호 검사(`IShaderResourceSink`)와 합치지 않는다. 그쪽은 검사를 켜고 끄는 주인이 따로 있고 드로우마다 불린다.
 */
#pragma once

namespace sw
{
    class IRHIDevice;
    struct RHIBindlessSpaceOccupancy;
    struct RHIRecordingBindings;

    /**
     * @class IRHIUsageSink
     * @brief 장치 사용을 받습니다. 디스패치는 병렬 기록 스레드가 함께 부릅니다.
     */
    class IRHIUsageSink
    {
    public:
        virtual ~IRHIUsageSink() = default;

        /** @brief 컴퓨트 디스패치를 내기 직전입니다. @p bindings 에 지금 PSO 와 컴퓨트 슬롯이 들어 있습니다. */
        virtual void onComputeDispatch( const IRHIDevice& device, const RHIRecordingBindings& bindings ) const = 0;
        /** @brief 프레임 시작에 센 bindless 번호 공간별 점유입니다. 프레임에 한 번 부릅니다. */
        virtual void onFrameBindlessOccupancy( const RHIBindlessSpaceOccupancy& occupancy ) const = 0;
    };
} // namespace sw
