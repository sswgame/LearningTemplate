/**
 * @file RainOcclusionComponent.h
 * @brief 씬의 표면이 비 가림 맵을 읽게 하고 맵의 범위를 정합니다 — 지붕 아래의 표면은 젖지 않습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Environment/Rain/RainOcclusionSettings.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class RainOcclusionComponent
     * @brief 비 가림 맵 하나입니다. 씬에 하나다(`WindComponent` 와 같은 규칙). 없으면 표면은 어디서나 젖고, GPU 강수가 읽는 맵은 기본값으로 그립니다.
     * @details 날씨 값(젖음 · 웅덩이 · 눈 · 비)이 모두 0 이고 이 맵을 읽는 GPU 강수도 없는 프레임은 그리지 않는다(`FrameRainOcclusion`).
     */
    REFLECT( Category = "Environment", DisplayName = "Rain Occlusion", Tooltip = "Top-down depth map following the main view that keeps wetness, snow and GPU rain out of covered places", Meta = "Icon=Wind, IconColor=Environment" )
    class SW_API RainOcclusionComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RainOcclusionComponent );

        explicit RainOcclusionComponent( GameObject& owner );
        ~RainOcclusionComponent() override = default;

        /** @brief @p manager 의 켜진 비 가림(씬에 하나)입니다(해상도는 0 — 품질이 채운다). 없거나 둘 이상이면(오류) 기본값을 쓰고 false 입니다. 읽기만 합니다. */
        [[nodiscard]] static bool tryGetRainOcclusion( const GameObjectManager& manager, RainOcclusionSettings& outSettings );

    private:
        PROPERTY( Category = "Rain Occlusion", DisplayName = "Rain Occlusion", Tooltip = "Extent, height range and depth bias of the top-down map" )
        RainOcclusionSettings _settings;
    };
} // namespace sw
