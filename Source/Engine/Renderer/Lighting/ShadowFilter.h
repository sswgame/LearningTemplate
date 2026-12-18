/**
 * @file ShadowFilter.h
 * @brief 그림자 필터 품질(3x3 PCF · PCSS)과 셰이더에 넘기는 PCSS 값입니다. 커널 크기 식은 셰이더(`lighting.hlsli`)에만 있고 CPU 기준 구현은 테스트(TestShadowFilter)에 있다.
 * @details 품질은 사용자 설정 `graphics.shadowFilter`(`gv_shadowFilter`) 하나가 고르고 엔진 상수 `g_ShadowFilter` 로 셰이더에 갑니다.
 *          PCSS 는 빛 원천 크기(`LightShadowSettings::_sourceSize`)로 반그림자 폭을 바꿉니다 — 언리얼 `r.Shadow.FilterMethod 1`(PCSS) · 유니티 HDRP PCSS 와 같은 자리이고,
 *          값싼 단계는 지금까지의 3x3 PCF 그대로입니다(그림이 바뀌지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 그림자 필터 품질입니다. 값은 `gv_shadowFilter` · 셰이더 `g_ShadowFilter.x` 와 같습니다. */
    enum class ShadowFilterMode : uint32
    {
        Pcf3x3 = 0, ///< 고정 3x3 PCF(쌍선형 비교 탭 아홉) — 값싼 단계, 기본
        Pcss,       ///< 가리개 찾기 + 원천 크기에 따른 반그림자 폭(탭 열여섯 둘)
        Count,
    };

    /**
     * @class ShadowFilter
     * @brief 그림자 필터 품질을 고르고 PCSS 셰이더 상수를 만듭니다.
     */
    class SW_API ShadowFilter
    {
    public:
        /// @brief PCSS 커널 반지름의 상한(텍셀) — 탭 열여섯이 넓게 퍼지면 띠가 보인다. 가리개 찾기 반지름도 이 값을 넘지 않는다.
        static constexpr float32 kMaxKernelRadiusTexels = 8.0f;
        /// @brief PCSS 커널 반지름의 하한(텍셀) — 원천 크기 0 이어도 텍셀 계단이 보이지 않게(3x3 PCF 와 비슷한 폭).
        static constexpr float32 kMinKernelRadiusTexels = 1.0f;

        /**
         * @brief 이번 프레임의 필터 품질입니다. @p value 는 프레임 설정 사본의 요청(`RenderFrameSettings::_shadowFilter` — 사용자 설정 graphics.shadowFilter)입니다.
         * @details 범위 밖 값은 단언한다. 설정 스키마의 Enum 은 범위 밖을 넣지 못하지만 정수 전역 변수는 범위를 선언할 수 없어 명령줄(`-gv_shadowFilter=`) · 시나리오 값은 막지 못한다.
         *          검사 없는 구성은 오류를 한 번 남기고 3x3 PCF 로 그린다.
         */
        [[nodiscard]] static ShadowFilterMode getActiveMode( int32 value );

        /**
         * @brief 방향광 반그림자 배율입니다 — 받는 점과 가리개의 NDC 깊이 차 1 이 기준 볼륨 텍셀 몇 개의 반그림자 폭이 되는가.
         * @param depthRange     기준 볼륨 깊이 구간(m, `DirectionalShadowProjection::_depthRange`)
         * @param sourceAngle    원천 시직경(라디안)
         * @param texelWorldSize 기준 볼륨 텍셀 하나의 월드 길이(m)
         * @details 평행광의 반그림자 폭은 가리개에서 받는 점까지 거리 × 2 tan(시직경 / 2) 이다(원천이 원반일 때). 캐스케이드 c 는 텍셀이 배율만큼 작으므로 셰이더가 배율을 곱한다.
         */
        [[nodiscard]] static float32 computeDirectionalPenumbraScale( float32 depthRange, float32 sourceAngle, float32 texelWorldSize );

        /** @brief 셰이더의 `g_ShadowFilter` 입니다 — x 품질, y 방향광 반그림자 배율, z 커널 반지름 상한(텍셀), w 하한(텍셀). */
        [[nodiscard]] static float4 makeShaderParams( ShadowFilterMode mode, float32 directionalPenumbraScale );
    };
} // namespace sw
