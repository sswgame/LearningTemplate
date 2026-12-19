/**
 * @file LocalShadowLightComponent.h
 * @brief 그림자 아틀라스에 그리는 지역 빛(점광 · 스폿)이 함께 쓰는 그림자 켜기 · 그림자 모양 · 쿠키 칸의 바탕입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Graphics/Texture/Texture2DAssetKind.h"
#include "Engine/Visual/Component/LightComponent.h"
#include "Engine/Visual/LightShadowSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LocalShadowLightComponent
     * @brief 점광(`PointLightComponent`) · 스폿(`SpotLightComponent`)의 바탕입니다. 처리 표(`LightKindTable`)의 LocalShadow 를 받는 종류다.
     * @details 그림자 칸을 `LightComponent` 에 두지 않는 까닭은 그 머리말에 있다(2D 빛 · 면광원 인스펙터에 쓸모없는 칸이 생긴다). 반경은 기즈모 Meta(점광의 구)와
     *          기본값이 종류마다 달라 파생에 둔다.
     */
    REFLECT( Abstract, Category = "Rendering 3D", DisplayName = "Local Shadow Light", Tooltip = "Base of the point and spot lights", Meta = "Icon=LightPoint, IconColor=Light, Billboard" )
    class SW_API LocalShadowLightComponent : public LightComponent
    {
    public:
        REFLECT_BODY();

        ~LocalShadowLightComponent() override = default;

        /** @brief 그림자를 드리우면 true 입니다. */
        bool castsShadow() const override { return _bCastShadow == SW_TRUE; }
        /** @brief 그림자 사용 여부를 설정합니다. */
        void setCastShadow( bool bCastShadow );

        /** @brief 그림자 모양 값(원천 크기 · 접촉 그림자 길이)입니다. 늘 갖는다. */
        const LightShadowSettings* findShadowSettings() const override { return &_shadowSettings; }
        /** @brief 그림자 모양 값을 설정합니다. */
        void setShadowSettings( const LightShadowSettings& settings );

        /**
         * @brief 쿠키(빛에 곱하는 텍스처)의 경로입니다. 비면 쿠키가 없습니다.
         * @details 점광은 빛 로컬 방향의 옥타헤드럴 사상이다(가운데가 로컬 +Z, +U 가 로컬 +X 쪽, lighting.hlsli LightExtension::samplePointCookie). 큐브맵 쿠키는 옥타헤드럴로 바꿔 넣는다.
         *          스폿은 바깥 원뿔을 덮는 정사각 투영이고 +U 가 빛의 로컬 +X 다(LightExtension::sampleSpotCookie). 아틀라스 칸은 2D 빛 쿠키와 나눠 쓴다(`LightCookieAtlas`).
         */
        hashed_string getCookieTexturePath() const override { return _cookieTexturePath.key(); }
        /** @brief 쿠키 텍스처 경로를 정합니다. 빈 경로는 쿠키를 끈다. */
        void setCookieTexturePath( string_view path );

    protected:
        /** @brief `LightComponent` 의 생성자 인자를 넘깁니다. 그림자는 끈 채 시작한다(언리얼 · 유니티의 점광 · 스폿 기본값과 같다). */
        LocalShadowLightComponent( uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity );

    private:
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Shape", Tooltip = "Light source size for soft shadows and contact shadow length" )
        LightShadowSettings _shadowSettings{};
        PROPERTY( Category = "Light", DisplayName = "Cookie Texture", Tooltip = "Texture multiplied into the light color (point: octahedral map centered on local +Z; spot: covers the outer cone, +U along local +X)" )
        AssetRef<Texture2D> _cookieTexturePath;
        PROPERTY( Category = "Shadow", DisplayName = "Cast Shadow", Tooltip = "Render this light into the shadow atlas (six cells for a point light, one for a spot light)" )
        uint8                  _bCastShadow              : 1;
        [[maybe_unused]] uint8 _reservedLocalShadowLight : 7;
    };
} // namespace sw
