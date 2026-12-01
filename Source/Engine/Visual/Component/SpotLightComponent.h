/**
 * @file SpotLightComponent.h
 * @brief 스포트라이트 하나입니다. 위치 · 방향 · 원뿔각 · 반경을 선언으로 다룹니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Radians.h"

#include "Engine/Graphics/Texture/Texture2DAssetKind.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Visual/Component/LightComponent.h"
#include "Engine/Visual/LightShadowSettings.h"

namespace sw
{
    /**
     * @class SpotLightComponent
     * @brief 한 점에서 원뿔 안으로만 퍼지는 빛입니다. 위치와 방향이 모두 월드 트랜스폼에서 나옵니다.
     * @details 점광에 원뿔을 곱한 것입니다. 거리 감쇠는 `PointLightComponent` 와 같은 식을 쓰고
     *          (`lighting.hlsli` 의 한 분기), 거기에 안쪽/바깥쪽 각 사이의 부드러운 감쇠를 곱합니다.
     *          언리얼 `USpotLightComponent` 의 `InnerConeAngle` / `OuterConeAngle` 과 같은 규약입니다.
     * @note 방향은 기본 방향(아래)을 이 컴포넌트의 월드 회전으로 돌린 것입니다(`LightComponent` 의 방향 규약). 기본이 아래인
     *       까닭: 전방 +Z 를 쓰면 카메라 쪽으로 쏴 화면이 통째로 하얘져 "스폿인지" 를 알 수 없습니다.
     * @note 그림자는 켤 때만 드리웁니다(`_bCastShadow`, 기본 끔). 그림자 아틀라스의 칸 하나에 바깥 원뿔을 덮는 원근으로 그립니다(`FrameShadowData`).
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Spot Light", Tooltip = "Cone-shaped light with inner/outer falloff", Meta = "Icon=LightSpot, IconColor=Light, Billboard" )
    class SW_API SpotLightComponent : public LightComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 기본 스포트라이트 값으로 만듭니다. */
        SpotLightComponent();
        /** @brief 기본 소멸자입니다. */
        ~SpotLightComponent() override = default;

        /** @brief 빛이 닿는 반경입니다. 이 밖은 0 이 되어 계산에서 빠집니다. */
        float32 getRadius() const { return _radius; }
        /** @brief 반경을 설정합니다. */
        void setRadius( float32 radius );

        /** @brief 안쪽 원뿔 반각(라디안)입니다. 이 안은 감쇠가 없습니다. */
        float32 getInnerConeAngle() const { return _innerConeAngle.radians(); }
        /** @brief 안쪽 원뿔 반각을 설정합니다. 바깥 각을 넘으면 바깥 각으로 잘립니다. */
        void setInnerConeAngle( float32 radians );

        /** @brief 바깥 원뿔 반각(라디안)입니다. 이 밖은 완전히 어둡습니다. */
        float32 getOuterConeAngle() const { return _outerConeAngle.radians(); }
        /** @brief 바깥 원뿔 반각을 설정합니다. */
        void setOuterConeAngle( float32 radians );

        /** @brief 빛이 나아가는 방향(정규화)입니다 — 로컬 앞(+Z)을 월드 회전으로 돌린 것이다(카메라와 같은 규약). */
        float3 getLightDirection() const;

        /** @brief 그림자를 드리우면 true 입니다. */
        bool castsShadow() const override { return _bCastShadow == SW_TRUE; }
        /** @brief 그림자 사용 여부를 설정합니다. */
        void setCastShadow( bool bCastShadow );

        /** @brief 그림자 모양 값(원천 크기 · 접촉 그림자 길이)입니다. 스폿은 늘 갖는다. */
        const LightShadowSettings* findShadowSettings() const override { return &_shadowSettings; }
        /** @brief 그림자 모양 값을 설정합니다. */
        void setShadowSettings( const LightShadowSettings& settings );

        /**
         * @brief 쿠키(빛에 곱하는 텍스처)의 경로입니다. 비면 쿠키가 없습니다.
         * @details 바깥 원뿔을 덮는 정사각 투영이고 +U 가 빛의 로컬 +X 다(lighting.hlsli LightExtension::sampleSpotCookie). 아틀라스 칸은 2D 빛 쿠키와 나눠 쓴다(`LightCookieAtlas`).
         */
        hashed_string getCookieTexturePath() const override { return _cookieTexturePath.key(); }
        /** @brief 쿠키 텍스처 경로를 정합니다. 빈 경로는 쿠키를 끈다. */
        void setCookieTexturePath( string_view path );

    protected:
        /** @brief 위치 · 반경 · 방향과 원뿔의 코사인(`_params.yz`)을 씁니다. */
        void writeGPULightKindProperties( GPULight& outLight ) const override;

    private:
        PROPERTY( Category = "Light", DisplayName = "Radius", Min = 0.0, Tooltip = "Distance at which the light reaches zero", Units = m )
        float32 _radius{ 8.0f };
        PROPERTY( Category = "Cone", DisplayName = "Inner Cone Angle", Min = 0.0, Tooltip = "Half angle with no falloff", Meta = "Shape=Cone, ShapeRange=_radius" )
        Radians _innerConeAngle;
        PROPERTY( Category = "Cone", DisplayName = "Outer Cone Angle", Min = 0.0, Tooltip = "Half angle where the light reaches zero", Meta = "Shape=Cone, ShapeRange=_radius" )
        Radians _outerConeAngle;
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Shape", Tooltip = "Light source size for soft shadows and contact shadow length" )
        LightShadowSettings _shadowSettings{};
        PROPERTY( Category = "Light", DisplayName = "Cookie Texture", Tooltip = "Texture multiplied into the light color; it covers the outer cone, +U along the light's local +X" )
        AssetRef<Texture2D> _cookieTexturePath{};
        PROPERTY( Category = "Shadow", DisplayName = "Cast Shadow", Tooltip = "Render this light into one cell of the shadow atlas" )
        uint8                  _bCastShadow       : 1;
        [[maybe_unused]] uint8 _reservedSpotLight : 7;
    };
} // namespace sw
