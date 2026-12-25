/**
 * @file FogComponent.h
 * @brief 씬의 안개입니다. 높이 · 거리 지수 안개(색, 밀도, 높이 감쇠, 기준 높이, 시작 거리, 최대 불투명도)와 방향광 쪽 산란, 선택으로 라이트 산란을 넣는 볼륨 안개를 정합니다.
 * @details 렌더러는 이 값을 패킷으로 받아 안개 패스(`RenderPassKind::Fog`, fog.hlsl)가 불투명 · 반투명을 그린 뒤 장면 색에 섞는다(`FogSettings` 머리 주석의 식).
 *          언리얼 ExponentialHeightFog(+ Volumetric Fog), 유니티 HDRP Fog 자리다.
 *          카메라가 물속이면(`WaterBodyComponent::findUnderwaterFog`) 물의 안개 값이 이 컴포넌트의 값을 덮는다 — 균일한 안개이고 안개 컴포넌트가 없는 씬도 물속은 안개가 낀다(`findFog`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"

#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class FogComponent
     * @brief 전역 안개 하나입니다. 켜진 것이 둘이면 오류로 쓰지 않습니다(`findFog`, `SkyComponent` 와 같은 규칙). 없으면 안개 패스가 돌지 않습니다(물속만 예외).
     */
    REFLECT( Category = "Environment", DisplayName = "Fog", Tooltip = "Global exponential height fog with optional light-scattering volume", Meta = "Icon=LightGlobal, IconColor=Environment" )
    class SW_API FogComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FogComponent );

        explicit FogComponent( GameObject& owner );
        ~FogComponent() override = default;

        /** @brief 지금 값입니다. */
        FogSettings makeSettings() const;
        void        setDensity( float32 density ) { _settings._density = density; }
        /** @brief 적은 밀도에 곱할 배율입니다(날씨 — 짙은 안개). 저장하지 않습니다. 음수는 0 으로 자릅니다. */
        void setDensityScale( float32 scale ) { _densityScale = scale > 0.0f ? scale : 0.0f; }
        /** @brief 적은 안개색에 곱할 색조입니다(시간대 x 날씨 — 노을빛 · 폭풍의 잿빛). 선형으로 풀어 곱하고 저장하지 않습니다. 흰색이면 적은 색 그대로입니다. */
        void setColorTint( const SRGBColor& tint ) { _colorTint = tint; }
        /** @brief 이 안개 속에서 AI 시야 거리에 곱할 배율입니다(날씨 — 모래폭풍). 저장하지 않습니다. 0 ~ 1 로 자릅니다. */
        void    setSightScale( float32 scale ) { _sightScale = scale < 0.0f ? 0.0f : ( scale > 1.0f ? 1.0f : scale ); }
        float32 getSightScale() const { return _sightScale; }
        void    setHeightFalloff( float32 heightFalloff ) { _settings._heightFalloff = heightFalloff; }
        void    setColor( const SRGBColor& color ) { _color = color; }
        void    setVolumetric( bool bVolumetric ) { _settings._bVolumetric = bVolumetric; }

        /**
         * @brief @p manager 의 안개를 @p outSettings 에 구합니다. @p viewPosition(주 시점의 눈)이 어떤 물의 물속이면 그 물의 안개가 컴포넌트의 값을 덮습니다.
         * @return 안개가 있으면(컴포넌트 또는 물속) true, 없거나 켜진 안개 컴포넌트가 둘 이상이면(씬에 하나 — 오류) false 이고 @p outSettings 는 기본값입니다. 읽기만 합니다.
         */
        [[nodiscard]] static bool findFog( const GameObjectManager& manager, const float3& viewPosition, FogSettings& outSettings );

    private:
        // 색 둘은 sRGB 로 적어 여기 둔다. `FogSettings` 의 색은 선형이라 `makeSettings` 가 풀어 채운다.
        PROPERTY( Category = "Fog", DisplayName = "Color", Tooltip = "Fog color (alpha unused)" )
        SRGBColor _color{ 0.50f, 0.60f, 0.70f };
        PROPERTY( Category = "Directional Inscattering", DisplayName = "Color", Tooltip = "Color added toward the directional light (alpha unused)" )
        SRGBColor _inscatterColor{ 1.0f, 0.9f, 0.7f };
        PROPERTY( Category = "Fog", DisplayName = "Fog", Tooltip = "Density, height falloff, directional inscattering and volumetric values" )
        FogSettings _settings;

        PROPERTY( Transient )
        float32 _densityScale; ///< 날씨 같은 실행 중 배율(저장하지 않는다)

        PROPERTY( Transient )
        float32 _sightScale; ///< 날씨가 정하는 AI 시야 배율

        PROPERTY( Transient )
        SRGBColor _colorTint; ///< 시간대 x 날씨가 정하는 안개 색조(저장하지 않는다)
    };
} // namespace sw
