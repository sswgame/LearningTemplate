/**
 * @file LocalShadowLightComponent.h
 * @brief 그림자 아틀라스에 그리는 지역 빛(점광 · 스폿)이 함께 쓰는 쿠키 칸의 바탕입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/Texture/Texture2DAssetType.h"
#include "Engine/Rendering/Visual/Component/ShadowCastingLightComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LocalShadowLightComponent
     * @brief 점광(`PointLightComponent`) · 스폿(`SpotLightComponent`)의 바탕입니다. 처리 표(`LightTypeTable`)의 LocalShadow 를 받는 종류다.
     * @details 그림자 칸은 방향광과 함께 `ShadowCastingLightComponent` 에 있고, 여기는 방향광이 갖지 않는 쿠키만 더한다. 반경은 기즈모 Meta(점광의 구)와
     *          기본값이 종류마다 달라 파생에 둔다.
     */
    REFLECT( Abstract, Category = "Rendering 3D", DisplayName = "Local Shadow Light", Tooltip = "Base of the point and spot lights", Meta = "Icon=LightPoint, IconColor=Light, Billboard" )
    class SW_API LocalShadowLightComponent : public ShadowCastingLightComponent
    {
    public:
        REFLECT_BODY();

        ~LocalShadowLightComponent() override = default;

        /**
         * @brief 쿠키(빛에 곱하는 텍스처)의 경로입니다. 비면 쿠키가 없습니다.
         * @details 점광은 빛 로컬 방향의 옥타헤드럴 사상이다(가운데가 로컬 +Z, +U 가 로컬 +X 쪽, lighting.hlsli LightExtension::samplePointCookie). 큐브맵 쿠키는 옥타헤드럴로 바꿔 넣는다.
         *          스폿은 바깥 원뿔을 덮는 정사각 투영이고 +U 가 빛의 로컬 +X 다(LightExtension::sampleSpotCookie). 아틀라스 칸은 2D 빛 쿠키와 나눠 쓴다(`LightCookieAtlas`).
         */
        hashed_string getCookieTexturePath() const override { return _cookieTexturePath.getKey(); }
        /** @brief 쿠키 텍스처 경로를 정합니다. 빈 경로는 쿠키를 끈다. */
        void setCookieTexturePath( string_view path );

    protected:
        /** @brief `LightComponent` 의 생성자 인자를 넘깁니다. 그림자는 끈 채 시작한다(언리얼 · 유니티의 점광 · 스폿 기본값과 같다). */
        LocalShadowLightComponent( GameObject& owner, uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity );

    private:
        PROPERTY( Category = "Light", DisplayName = "Cookie Texture", Tooltip = "Texture multiplied into the light color (point: octahedral map centered on local +Z; spot: covers the outer cone, +U along local +X)" )
        AssetRef<Texture2D> _cookieTexturePath;
    };
} // namespace sw
