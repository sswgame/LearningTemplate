/**
 * @file RainOcclusionSettings.h
 * @brief 비 가림 맵 — 주 시점을 따라다니며 위에서 내려다본 정사영 깊이 한 장의 값과 투영입니다.
 * @details 젖음 · 웅덩이 · 눈 · 빗방울 링(material_functions.hlsli `computeRainExposure`)과 GPU 강수(`VFXCollisionMethod::RainOcclusion`)가 읽는다. 값은 씬의 `RainOcclusionComponent` 가 정하고(없으면 기본값 — 강수만 읽는다)
 *          렌더 패킷이 나른다 — 렌더러가 컴포넌트 헤더를 보지 않도록 값 타입만 따로 둔다(`SkyGradient` 와 같다).
 *          Godot `GPUParticlesCollisionHeightField3D`(카메라를 따르는 높이 맵 — 비 · 눈용)와 언리얼 · 유니티 게임이 위에서 찍은 깊이로 비를 가리는 것과 같은 자리다.
 *          게임플레이의 실내 판정(`WeatherShelter`: 캐릭터 젖음 · 소리)은 물리 광선 그대로라 GPU 깊이를 되읽지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct RainOcclusionSettings @brief 비 가림 맵 한 벌의 값입니다. 해상도가 0 이면 맵이 없다(품질이 껐다).
     * @details `RainOcclusionComponent` 가 이 값을 칸 하나로 들고 저장한다(`FogComponent` 와 `FogSettings` 의 꼴).
     */
    REFLECT()
    struct SW_API RainOcclusionSettings
    {
        REFLECT_BODY();

        PROPERTY( Category = "Rain Occlusion", DisplayName = "Extent", Min = 1.0, Units = m, Tooltip = "Side of the square around the main view the map covers; larger is coarser", Meta = "Shape=None" )
        float32 _extent{ 64.0f };
        PROPERTY( Category = "Rain Occlusion", DisplayName = "Height Above", Min = 1.0, Units = m, Tooltip = "Roofs higher than this above the view do not cover" )
        float32 _heightAbove{ 60.0f };
        PROPERTY( Category = "Rain Occlusion", DisplayName = "Depth Below", Min = 1.0, Units = m, Tooltip = "How far below the view the map reaches" )
        float32 _depthBelow{ 40.0f };
        PROPERTY( Category = "Rain Occlusion", DisplayName = "Depth Bias", Min = 0.0, Units = m, Tooltip = "Height difference still counted as the same surface" )
        float32 _depthBias{ 0.15f };
        PROPERTY( Category = "Rain Occlusion", DisplayName = "Normal Offset", Min = 0.0, Units = m, Tooltip = "Surfaces read the map this far along their normal so walls are not covered by their own top" )
        float32 _normalOffset{ 0.25f };
        uint32  _resolution{ 0 };            ///< 한 변 텍셀 수. 품질(`RenderSettings::_rainOcclusionResolution`)이라 렌더 패킷이 채운다(PROPERTY 가 없어 저장하지 않는다)
        uint8   _bCoverSurfaces{ SW_FALSE }; ///< 표면(젖음 · 눈)도 맵을 읽는다. 씬에 `RainOcclusionComponent` 가 있으면 켜진다(`tryGetRainOcclusion`). 꺼져 있으면 맵은 강수만 읽는다

        /** @brief 이번 프레임에 맵이 있으면 true 입니다. */
        [[nodiscard]] bool isEnabled() const { return _resolution > 0 && _extent > 0.0f && _heightAbove + _depthBelow > 0.0f; }
        /** @brief @p viewPosition 을 따르는 맵의 눈입니다. 가로는 텍셀 격자, 높이는 1 m 에 맞춘다 — 카메라가 조금 움직여도 맵이 떨리지 않는다(방향광 캐스케이드의 텍셀 스냅과 같다). */
        [[nodiscard]] float3 computeEye( const float3& viewPosition ) const;
        /** @brief @p eye 에서 곧장 내려다본 정사영 뷰-투영입니다. */
        [[nodiscard]] float4x4 computeViewProjection( const float3& eye ) const;
        /** @brief 엔진 상수 `g_RainOcclusionParams`(깊이 바이어스 NDC, 노멀 오프셋 m, 1 / 한 변, 표면이 읽으면 1)입니다. */
        [[nodiscard]] float4 makeShaderParams() const;
    };
} // namespace sw
