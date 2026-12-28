/**
 * @file GPUTimingRow.h
 * @brief 지난 프레임의 패스별 GPU 시간(프로파일러의 `ProfileStatGroup::kGPUPass` 구간)을 표 한 장으로 읽습니다. 개발 명령 `gpu.timings` 의 로그 줄, 렌더 디버거의 패스 시간, 감시 값 `GPU.FrameMs` 가 쓴다.
 * @details 시간을 쓰는 쪽은 `GPUPassTimeline`(타임스탬프 → 프로파일러)이고, 이 파일은 읽기만 한다. 언리얼 `stat gpu`(패스별 GPU ms 표)와 같은 자리다.
 *          통합이 측정할 때 같은 값을 로그 · 시나리오로 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    class FrameProfilerSubsystem;

    /**
     * @struct GPUTimingRow
     * @brief 패스 하나의 지난 프레임 GPU 시간입니다.
     */
    struct SW_API GPUTimingRow
    {
        string  _name;              ///< 구간 이름(표시 라벨, `makePassScopeName` 이 만든 것)
        float64 _milliseconds{ 0 }; ///< 마지막으로 접힌 프레임의 GPU 시간

        /** @brief 패스 @p passName 의 구간 이름(표시 라벨)입니다. 쓰는 쪽(`GPUPassTimeline`)과 이름으로 찾는 쪽이 이 함수 하나로 만든다. */
        [[nodiscard]] static string makePassScopeName( string_view passName );
        /** @brief @p profiler 의 GPU 패스 구간을 시간이 큰 순서로 모읍니다. 프레임 · 컴퓨트 합계는 넣지 않는다. 계측이 꺼져 있으면(타임스탬프를 쓰지 않는다) 모두 0 이다. */
        [[nodiscard]] static vector<GPUTimingRow> collect( const FrameProfilerSubsystem& profiler );
        /** @brief 패스 @p passName 의 지난 프레임 GPU 시간입니다. 그 구간이 없으면 false 입니다. */
        [[nodiscard]] static bool tryGetMilliseconds( const FrameProfilerSubsystem& profiler, string_view passName, float64& outMilliseconds );
        /** @brief 지난 프레임 전체의 GPU 시간(`ProfileStatGroup::kGPUFrame`)입니다. 그 구간이 아직 없으면 false 입니다. */
        [[nodiscard]] static bool tryGetFrameMilliseconds( const FrameProfilerSubsystem& profiler, float64& outMilliseconds );
    };
} // namespace sw
