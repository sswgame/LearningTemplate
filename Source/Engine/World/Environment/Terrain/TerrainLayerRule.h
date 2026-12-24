/**
 * @file TerrainLayerRule.h
 * @brief 지형 레이어의 자동 규칙(경사 · 고도)입니다. 칠한 스플랫 위에 "가파르면 바위, 높으면 눈, 물가 아래는 모래" 를 데이터로 덮습니다.
 * @details 언리얼 랜드스케이프 오토 머티리얼(Slope · Height 마스크로 레이어를 고르는 머티리얼 그래프)과 같은 자리지만, 규칙을 머티리얼 그래프가 아니라
 *          레이어 데이터(씬의 `TerrainLayer::_rule`)에 둔다 — CPU 질의(`TerrainHeightfield::computeLayerWeightsAt` → 발소리 · 배치 필터)가 같은 규칙을 읽어
 *          그린 땅과 게임플레이가 보는 땅이 같다(언리얼은 오토 머티리얼이 셰이더 안이라 물리 재질이 칠한 가중치만 본다).
 *          띠 · 경사 · 덮는 정도는 셰이더(`terrain.hlsl` 의 `applyLayerRule`)와 같은 파일 terrain_layer_math.hlsli 를 컴파일한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TerrainLayerRule
     * @brief 레이어 하나의 경사 · 고도 띠입니다. 덮는 정도 = 세기 × 경사 띠 × 고도 띠(각 띠는 범위 안이 1 이고 바깥으로 페이드 폭만큼 0 까지 내려가는 사다리꼴)입니다.
     * @details 레이어 순서대로 덮는다(`SurfaceLayerWeights::computeCovered`) — 뒤 레이어의 규칙이 앞 레이어의 규칙을 덮으므로 눈처럼 마지막에 이겨야 하는 레이어를 뒤에 둔다.
     *          세기 0 이면 규칙이 꺼져 칠한 가중치 그대로다(기본값).
     */
    REFLECT()
    struct SW_API TerrainLayerRule
    {
        REFLECT_BODY();

        /// @brief 페이드 폭의 아래 한계입니다 — 0 으로 나누지 않게 하고, 이 폭은 계단과 구별되지 않는다(terrain_layer_math.hlsli 의 kTerrainRuleMinFade 와 같은 정의).
        static constexpr float32 kMinFade = SW_TERRAIN_RULE_MIN_FADE;

        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How strongly the rule overrides the painted weights (0 = off)" )
        float32 _strength{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Lower end of the slope band, from horizontal" )
        Radians _slopeMin{};
        PROPERTY( Min = 0.0, Tooltip = "Upper end of the slope band, from horizontal" )
        Radians _slopeMax{ Radians::fromRadians( MathUtil::kHalfPi ) };
        PROPERTY( Min = 0.0, Tooltip = "Width of the soft edge at both ends of the slope band" )
        Radians _slopeFade{ Radians::fromDegrees( 6.0f ) };
        PROPERTY( Units = m, Tooltip = "World height band (min, max)" )
        float2 _altitudeRange{ -100000.0f, 100000.0f };
        PROPERTY( Units = m, Min = 0.0, Tooltip = "Width of the soft edge at both ends of the height band" )
        float32 _altitudeFade{ 2.0f };

        /** @brief 규칙이 켜졌으면(세기 > 0) true 입니다. */
        bool isActive() const { return _strength > 0.0f; }
        /**
         * @brief 경사 @p slopeRadians(수평에서 잰 각, 라디안 — 엔진이 쥐는 각은 라디안이다) · 높이 @p altitude(월드 m)에서 이 레이어가 덮는 정도(0..1)입니다.
         */
        float32 computeCoverage( float32 slopeRadians, float32 altitude ) const;
        /**
         * @brief 값 @p value 가 띠 [@p low, @p high] 안(끝값 포함)이면 1, 바깥으로 폭 @p fade 만큼 0 까지 선형으로 내려가는 사다리꼴입니다.
         * @details 페이드를 띠 바깥에 둔다 — 경사 [0, 40°] 은 평지(0)가 가득이다(가운데 페이드면 평지가 반만 덮인다).
         */
        static float32 computeBand( float32 value, float32 low, float32 high, float32 fade );
        /** @brief 단위 노멀의 y 로 수평에서 잰 경사(라디안, 0..π/2)입니다. */
        static float32 computeSlopeRadians( float32 normalY );
    };
} // namespace sw
