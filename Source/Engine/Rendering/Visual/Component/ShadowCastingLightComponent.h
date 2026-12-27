/**
 * @file ShadowCastingLightComponent.h
 * @brief 그림자를 드리우는 3D 빛(방향광 · 점광 · 스폿)이 함께 쓰는 그림자 켜기 · 그림자 모양 칸의 바탕입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/LightShadowSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ShadowCastingLightComponent
     * @brief 방향광(`DirectionalLightComponent`)과 지역 그림자 빛(`LocalShadowLightComponent`)의 바탕입니다.
     * @details 그림자 칸을 `LightComponent` 에 두지 않는 까닭은 그 `findShadowSettings` 머리말에 있다(2D 빛 · 면광원 인스펙터에 쓸모없는 칸이 생긴다).
     *          그림자 켜기 기본값과 그림자 모양 기본값은 종류마다 달라 파생이 생성자로 넘긴다.
     */
    REFLECT( Abstract, Category = "Rendering 3D", DisplayName = "Shadow Casting Light", Tooltip = "Base of the lights that can cast shadows", Meta = "Icon=LightPoint, IconColor=Light, Billboard" )
    class SW_API ShadowCastingLightComponent : public LightComponent
    {
    public:
        REFLECT_BODY();

        ~ShadowCastingLightComponent() override = default;

        /** @brief 그림자를 드리우면 true 입니다. */
        bool castsShadow() const override { return _bCastShadow == SW_TRUE; }
        /** @brief 그림자 사용 여부를 설정합니다. */
        void setCastShadows( bool bCastShadow );

        /** @brief 그림자 모양 값(원천 크기 · 접촉 그림자 길이)입니다. 늘 갖는다. */
        const LightShadowSettings* findShadowSettings() const override { return &_shadowSettings; }
        /** @brief 그림자 모양 값을 설정합니다. */
        void setShadowSettings( const LightShadowSettings& settings );

    protected:
        /** @brief `LightComponent` 의 생성자 인자와 그림자 켜기 · 그림자 모양 기본값을 받습니다. */
        ShadowCastingLightComponent( GameObject& owner, uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity, bool bDefaultCastShadow, const LightShadowSettings& defaultShadowSettings );
        /** @brief 그림자 모양 값입니다(파생이 읽는 길 — 늘 있어 `findShadowSettings` 의 nullptr 갈래가 없다). */
        const LightShadowSettings& getShadowSettings() const { return _shadowSettings; }

    private:
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Shape", Tooltip = "Light source size for soft shadows and contact shadow length" )
        LightShadowSettings _shadowSettings;
        PROPERTY( Category = "Shadow", DisplayName = "Cast Shadow", Tooltip = "Render this light into the shadow map (directional: cascades; point: six atlas cells; spot: one atlas cell)" )
        uint8                  _bCastShadow                : 1;
        [[maybe_unused]] uint8 _reservedShadowCastingLight : 7;
    };
} // namespace sw
