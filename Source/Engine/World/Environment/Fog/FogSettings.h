/**
 * @file FogSettings.h
 * @brief 높이 · 거리 지수 안개 한 벌(색, 밀도, 높이 감쇠, 기준 높이, 시작 거리, 최대 불투명도, 방향광 쪽 산란)과 시선을 따라 쌓인 불투명도 식입니다.
 * @details 값은 씬의 `FogComponent`(와 물속 안개)가 정하고 렌더 패킷(`RenderFramePacket::_fog`)이 렌더 스레드로 나른다. 렌더러가 컴포넌트 헤더를 보지 않도록 값 타입만 따로 둔다.
 *          안개 패스(`Fog`, fog.hlsl)가 같은 식을 셰이더로 센다 — 식은 언리얼 ExponentialHeightFog 와 같은 모양이다:
 *          밀도(h) = `_density` · exp( -`_heightFalloff` · ( h - `_baseHeight` ) ), 시선 위 광학 두께 = 밀도의 선적분, 불투명도 = min( `_maxOpacity`, 1 - exp( -광학 두께 ) ).
 *          `_startDistance` 안쪽 구간은 적분에서 뺀다. 셰이더 상수는 `g_FogColorDensity`(rgb 색, a 밀도) · `g_FogHeightParams`(x 높이 감쇠, y 기준 높이, z 시작 거리, w 최대 불투명도) ·
 *          `g_FogInscatter`(rgb 방향광 산란 색 × 세기, w 지수) · `g_FogVolumeParams`(x 볼륨 안개를 켠 1 · 끈 0, y 볼륨 거리, z 산란 배율, w 이방성)로 싣는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 안개 한 벌입니다. 물속 안개(`WaterBodyComponent::tryGetUnderwaterFog`)도 같은 형식으로 덮는다 — 높이 감쇠 0 의 균일한 안개다.
     * @details `FogComponent` 가 이 값을 칸 하나로 들고 저장한다(언리얼 `FExponentialHeightFogData` 꼴). 색 둘은 적는 꼴(sRGB)과 렌더 꼴(선형)이 달라
     *          컴포넌트가 sRGB 로 들고, 여기의 선형 색은 `FogComponent::makeSettings` 가 렌더 설정으로 넘기는 경계에서 채운다(저장하지 않는다).
     */
    REFLECT()
    struct SW_API FogSettings
    {
        REFLECT_BODY();

        // PROPERTY 가 없는 칸은 저장하지 않는다. `PROPERTY( Transient )` 는 컴포넌트 · 상태 형식만 받는다(파서 ERRORStateDeclarationUnused).
        float3 _color{ 0.50f, 0.60f, 0.70f }; ///< 안개 색(선형 RGB, `FogComponent::_color` 를 푼 값)
        PROPERTY( Category = "Fog", DisplayName = "Density", Min = 0.0, Units = m, Tooltip = "Fog density at the base height (per metre)" )
        float32 _density{ 0.02f };
        PROPERTY( Category = "Fog", DisplayName = "Height Falloff", Min = 0.0, Tooltip = "How fast the density drops with height (per metre); 0 is uniform fog" )
        float32 _heightFalloff{ 0.2f };
        PROPERTY( Category = "Fog", DisplayName = "Base Height", Units = m, Tooltip = "World height where the density equals Density" )
        float32 _baseHeight{ 0.0f };
        PROPERTY( Category = "Fog", DisplayName = "Start Distance", Min = 0.0, Units = m, Tooltip = "No fog closer than this" )
        float32 _startDistance{ 0.0f };
        PROPERTY( Category = "Fog", DisplayName = "Max Opacity", Min = 0.0, Max = 1.0, Tooltip = "Upper bound of the fog opacity" )
        float32 _maxOpacity{ 1.0f };
        float3  _inscatterColor{ 1.0f, 0.9f, 0.7f }; ///< 방향광 쪽 시선에 더하는 산란 색(선형 RGB, `FogComponent::_inscatterColor` 를 푼 값)
        PROPERTY( Category = "Directional Inscattering", DisplayName = "Intensity", Min = 0.0, Tooltip = "0 turns the directional inscattering off" )
        float32 _inscatterIntensity{ 0.0f };
        PROPERTY( Category = "Directional Inscattering", DisplayName = "Exponent", Min = 1.0, Tooltip = "Higher keeps the glow in a narrower cone around the light" )
        float32 _inscatterExponent{ 8.0f };
        PROPERTY( Category = "Volumetric", DisplayName = "Volumetric", Tooltip = "Light the fog with the scene lights (froxel volume); costs two small fullscreen passes" )
        bool _bVolumetric{ false };
        // 언리얼 · HDRP 는 빛마다 칸을 둔다(Cast Volumetric Shadow · Volumetric Shadow Dimmer). 그림자 맵을 가진 방향광이 하나뿐이라 안개 쪽 칸 하나로 둔다.
        PROPERTY( Category = "Volumetric", DisplayName = "Volumetric Shadows", EditCondition = "_bVolumetric", Tooltip = "The sun's shadow map darkens the fog (light shafts)" )
        bool _bVolumetricShadows{ true };
        bool _bUnderwater{ false }; ///< 물속 안개로 덮은 값이다(진단용)
        PROPERTY( Category = "Volumetric", DisplayName = "Volume Distance", Min = 1.0, Units = m, EditCondition = "_bVolumetric", Tooltip = "How far the volume reaches; beyond it the plain fog continues" )
        float32 _volumeDistance{ 64.0f };
        PROPERTY( Category = "Volumetric", DisplayName = "Scattering", Min = 0.0, EditCondition = "_bVolumetric", Tooltip = "Multiplies how bright the lights shine in the fog" )
        float32 _scattering{ 1.0f };
        PROPERTY( Category = "Volumetric", DisplayName = "Anisotropy", Min = -0.95, Max = 0.95, EditCondition = "_bVolumetric", Tooltip = "Phase function: above 0 scatters toward the light, below 0 away" )
        float32 _anisotropy{ 0.3f };

        /** @brief 그 시선의 안개 불투명도입니다: min( `_maxOpacity`, 1 - exp( -광학 두께 ) ). */
        [[nodiscard]] float32 computeOpacity( const float3& eye, const float3& point ) const;
        /** @brief 방향광 산란 항의 가중치입니다: pow( saturate( dot( 시선 방향, 해 쪽 방향 ) ), 지수 ). 방향은 단위 벡터여야 한다. */
        [[nodiscard]] float32 computeInscatterWeight( const float3& viewDirection, const float3& toSunDirection ) const;

    private:
        friend struct FogSettingsTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 눈 @p eye 에서 점 @p point 까지 시선 위의 광학 두께(밀도의 선적분)입니다. 안개 셰이더와 같은 파일(fog_height_math.hlsli)의 식을 부른다.
         * @details 시작 거리 안쪽은 뺀다. 높이 감쇠가 0 이거나 시선이 수평에 가까우면(지수 인자가 0 에 가까우면) 길이 × 밀도다.
         */
        [[nodiscard]] float32 computeOpticalDepth( const float3& eye, const float3& point ) const;
    };
} // namespace sw
