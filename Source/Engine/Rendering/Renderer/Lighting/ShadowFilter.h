/**
 * @file ShadowFilter.h
 * @brief 그림자 필터 품질(3x3 PCF · PCSS · 지수 · 분산)과 셰이더에 넘기는 값입니다. 식은 셰이더와 같은 글(shared/surface/shading_math.hlsli)이고 테스트(TestShadowFilter)가 잽니다.
 * @details 품질은 사용자 설정 `graphics.shadowFilter`(`gv_shadowFilter`) 하나가 고르고 엔진 상수 `g_ShadowFilter` 로 셰이더에 갑니다.
 *          PCSS 는 빛 원천 크기(`LightShadowSettings::_sourceSize`)로 반그림자 폭을 바꿉니다 — 언리얼 `r.Shadow.FilterMethod 1`(PCSS) · 유니티 HDRP PCSS 와 같은 자리이고,
 *          값싼 단계는 지금까지의 3x3 PCF 그대로입니다(그림이 바뀌지 않는다).
 *          지수 · 분산은 방향광 그림자 맵을 미리 흐려 읽기 비용이 커널 크기와 무관합니다. 파이프라인이 그림자 모멘트 패스(`RenderPassKind::ShadowMoment`)를 두었을 때만 켜지고,
 *          점광 · 스폿과 볼륨 안개는 PCF 로 읽습니다. 가리개가 여러 겹이면 빛이 번지는 방식이라 사용자 설정에는 두지 않습니다(`-gv_shadowFilter=2|3`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 그림자 필터 품질입니다. 값은 `gv_shadowFilter` · 셰이더 `g_ShadowFilter.x` 와 같습니다. */
    ENUM()
    enum class ShadowFilterMode : uint32
    {
        Pcf3x3 = 0,  ///< 고정 3x3 PCF(쌍선형 비교 탭 아홉) — 값싼 단계, 기본
        Pcss,        ///< 가리개 찾기 + 원천 크기에 따른 반그림자 폭(탭 열여섯 둘)
        Exponential, ///< 지수 그림자 맵(ESM) — 가리개 가까이가 밝게 번진다
        Variance,    ///< 분산 그림자 맵 — 가리개 둘이 겹친 자리가 밝게 번진다. 저장소의 VSM 은 가상 그림자 맵이라 줄여 쓰지 않는다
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
        /// @brief 지수 그림자의 지수(1/m) — 가리개보다 5 cm 뒤가 e⁻¹ 이다. 크면 가리개 가까이의 번짐이 줄고 흐린 가장자리가 딱딱해진다.
        static constexpr float32 kExponentialShadowExponent = 20.0f;
        /// @brief 분산 그림자의 분산 하한(m², 5 cm 의 제곱) — 기운 면이 텍셀 안의 깊이 차로 자기를 가리지 않게 한다.
        static constexpr float32 kVarianceShadowMinVariance = 0.0025f;
        /// @brief 분산 그림자의 번짐 줄이기 — 빛 받는 몫이 이보다 작으면 그늘로 본다. 크면 번짐이 줄고 반그림자가 좁아진다.
        static constexpr float32 kVarianceShadowBleedReduction = 0.3f;

        /**
         * @brief 방향광 반그림자 배율입니다 — 받는 점과 가리개의 NDC 깊이 차 1 이 기준 볼륨 텍셀 몇 개의 반그림자 폭이 되는가.
         * @param depthRange     기준 볼륨 깊이 구간(m, `DirectionalShadowProjection::_depthRange`)
         * @param sourceAngle    원천 시직경(라디안)
         * @param texelWorldSize 기준 볼륨 텍셀 하나의 월드 길이(m)
         * @details 평행광의 반그림자 폭은 가리개에서 받는 점까지 거리 × 2 tan(시직경 / 2) 이다(원천이 원반일 때). 캐스케이드 c 는 텍셀이 배율만큼 작으므로 셰이더가 배율을 곱한다.
         */
        [[nodiscard]] static float32 computeDirectionalPenumbraScale( float32 depthRange, float32 sourceAngle, float32 texelWorldSize );

        /** @brief 방향광 기준 볼륨 행렬의 깊이 구간(m)입니다 — NDC 깊이 1 이 월드 몇 m 인가. 볼륨이 무너진 행렬이면 0 입니다. */
        [[nodiscard]] static float32 computeDepthRange( const float4x4& lightViewProj );

        /** @brief 방향광 그림자를 모멘트 맵으로 읽는 품질이면 true 입니다(그림자 모멘트 패스를 돌린다). */
        [[nodiscard]] static bool usesMomentMap( ShadowFilterMode mode );

        /**
         * @brief 셰이더의 `g_ShadowFilter` 입니다 — x 는 품질이고 나머지는 품질마다 다르다.
         * @details PCF · PCSS: y 방향광 반그림자 배율, z 커널 반지름 상한(텍셀), w 하한(텍셀). 지수: y 깊이 구간(m), z 지수(1/m). 분산: y 깊이 구간(m), z 분산 하한(m²), w 번짐 줄이기.
         */
        [[nodiscard]] static float4 makeShaderParams( ShadowFilterMode mode, float32 directionalPenumbraScale, float32 depthRange );
    };
} // namespace sw
