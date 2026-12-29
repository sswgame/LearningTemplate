/**
 * @file DisplayEncoding.h
 * @brief HDR 출력 인코딩의 CPU 거울입니다 — PQ(SMPTE ST 2084) 인코딩 · 디코딩과 Rec.709 → BT.2020 원색 변환. 셰이더 `display_encode.hlsli` 와 같은 식이다.
 * @details 셰이더가 같은 상수 · 같은 식을 씁니다. 운영 코드는 상수 · 행렬만 셰이더와 대조하고(`FrameDisplayEncode.cpp`), 함수 셋은 ST 2084 표 값 단위 테스트가 식을 고정합니다.
 *          휘도 단위는 nits(cd/m²)다. PQ 는 0 ~ 10000 nits 를 0 ~ 1 신호로 옮긴다(범위 밖은 자른다). 언리얼 `LinearToST2084` · `ST2084ToLinear` 와 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief HDR 출력 인코딩 함수 묶음입니다. 파일 머리말 참고. */
    struct SW_API DisplayEncoding
    {
        /** @brief PQ 가 나타내는 최대 휘도(nits)입니다. */
        static constexpr float32 kPQMaxNits = 10000.0f;
        /** @brief scRGB 의 1.0 이 뜻하는 휘도(nits)입니다(sRGB 기준 흰색). */
        static constexpr float32 kScRGBReferenceNits = 80.0f;
        /**
         * @brief SMPTE ST 2084 상수입니다(정의 그대로의 분수). 차례로 표준의 m1 · m2 · c1 · c2 · c3 이다.
         * @details 셰이더 짝은 binding_slots.hlsli `SW_DISPLAY_PQ_*` 이고 FrameDisplayEncode.cpp 의 static_assert 가 견준다.
         */
        static constexpr float64 kPQInputExponent    = 2610.0 / 16384.0;
        static constexpr float64 kPQOutputExponent   = 2523.0 / 4096.0 * 128.0;
        static constexpr float64 kPQOffset           = 3424.0 / 4096.0;
        static constexpr float64 kPQNumeratorScale   = 2413.0 / 4096.0 * 32.0;
        static constexpr float64 kPQDenominatorScale = 2392.0 / 4096.0 * 32.0;
        /** @brief Rec.709 → BT.2020 원색 행렬(ITU-R BT.2087 표 1, 행 우선)입니다. 행마다 합이 1 이라 흰색은 그대로다. 셰이더 짝은 `SW_DISPLAY_REC709_TO_REC2020_*` 이다. */
        static constexpr float32 kArrRec709ToRec2020[3][3] = {
            {0.6274040f, 0.3292820f, 0.0433136f},
            {0.0690970f, 0.9195400f, 0.0113612f},
            {0.0163916f, 0.0880132f, 0.8955950f},
        };

        /** @brief 휘도 @p nits 를 PQ 신호(0 ~ 1)로 인코딩합니다. 0 아래 · 10000 위는 자릅니다. */
        [[nodiscard]] static float32 encodePQ( float32 nits ) noexcept;
        /** @brief PQ 신호 @p signal(0 ~ 1)을 휘도(nits)로 디코딩합니다. 범위 밖 신호는 자릅니다. */
        [[nodiscard]] static float32 decodePQ( float32 signal ) noexcept;
        /** @brief 선형 Rec.709 원색 색을 선형 BT.2020 원색으로 옮깁니다(ITU-R BT.2087 행렬 — 흰색은 그대로다). */
        [[nodiscard]] static float3 convertRec709ToRec2020( const float3& linearRec709 ) noexcept;
    };
} // namespace sw
