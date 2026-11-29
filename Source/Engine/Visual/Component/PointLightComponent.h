/**
 * @file PointLightComponent.h
 * @brief 점광 하나입니다. 위치 · 색 · 세기 · 반경을 선언으로 다룹니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/Texture/Texture2DAssetKind.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Visual/Component/LightComponent.h"
#include "Engine/Visual/LightShadowSettings.h"

namespace sw
{
    class ValidationContext;

    /**
     * @class PointLightComponent
     * @brief 한 점에서 사방으로 퍼지는 빛입니다. 위치는 이 컴포넌트의 월드 트랜스폼에서 나옵니다.
     * @details 방향광과 달리 여러 개가 동시에 화면에 영향을 줍니다. 그래서 프레임마다 레지스트리에서
     *          모아 구조 버퍼 하나로 올리고, 포워드 · 디퍼드가 같은 버퍼를 같은 루프로 읽습니다
     *          (`GPULightBuffer` · `lighting.hlsli`).
     * @note 그림자는 켤 때만 드리웁니다(`_bCastShadow`, 기본 끔 — 언리얼 · 유니티의 점광 기본값과 같습니다). 그림자 아틀라스의 칸 여섯에
     *       면(+X −X +Y −Y +Z −Z)마다 90° 원근으로 그립니다(큐브맵 대신 2D 아틀라스 — 유니티 URP · Godot 과 같은 방식, `FrameShadowData`).
     *       칸이 모자라면 앞의 빛부터 받고 나머지는 그림자 없이 비춥니다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Point Light", Tooltip = "Omnidirectional light with a finite radius", Meta = "Icon=LightPoint, IconColor=Light, Billboard" )
    class SW_API PointLightComponent : public LightComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 기본 점광 값으로 만듭니다. */
        PointLightComponent();
        /** @brief 기본 소멸자입니다. */
        ~PointLightComponent() override = default;

        /** @brief 빛이 닿는 반경입니다. 이 밖은 0 이 되어 계산에서 빠집니다. */
        float32 getRadius() const { return _radius; }
        /** @brief 반경을 설정합니다. */
        void setRadius( float32 radius );

        /** @brief 그림자를 드리우면 true 입니다. */
        bool castsShadow() const override { return _bCastShadow == SW_TRUE; }
        /** @brief 그림자 사용 여부를 설정합니다. */
        void setCastShadow( bool bCastShadow );

        /** @brief 그림자 모양 값(원천 크기 · 접촉 그림자 길이)입니다. 점광은 늘 갖는다. */
        const LightShadowSettings* findShadowSettings() const override { return &_shadowSettings; }
        /** @brief 그림자 모양 값을 설정합니다. */
        void setShadowSettings( const LightShadowSettings& settings );

        /**
         * @brief 쿠키(빛에 곱하는 텍스처)의 경로입니다. 비면 쿠키가 없습니다.
         * @details 텍스처는 빛 로컬 방향의 옥타헤드럴 사상이다. 가운데가 로컬 +Z, +U 가 로컬 +X 쪽이다(lighting.hlsli LightExtension::samplePointCookie). 큐브맵 쿠키는 옥타헤드럴로 바꿔 넣는다.
         *          아틀라스 칸은 스폿 · 2D 빛 쿠키와 나눠 쓴다(`LightCookieAtlas`).
         */
        hashed_string getCookieTexturePath() const override { return _cookieTexturePath.key(); }
        /** @brief 쿠키 텍스처 경로를 정합니다. 빈 경로는 쿠키를 끈다. */
        void setCookieTexturePath( string_view path );

    protected:
        /** @brief 월드 위치와 반경(`_positionRadius`)을 씁니다. */
        void writeGPULightKindProperties( GPULight& outLight ) const override;

    private:
        /// @brief 기본 반경(m)입니다. 생성자와 검증 함수(`validateRadius`, `Engine/Visual/Dev/LightComponentValidation.cpp`)의 고침이 같은 값을 쓴다.
        static constexpr float32 kDefaultRadius{ 6.0f };

        PROPERTY( Category = "Light", DisplayName = "Radius", Min = 0.0, Tooltip = "Distance at which the light reaches zero", Units = m, Validate = validateRadius, Meta = "Shape=Sphere" )
        float32 _radius;
        PROPERTY( Category = "Shadow", DisplayName = "Shadow Shape", Tooltip = "Light source size for soft shadows and contact shadow length" )
        LightShadowSettings _shadowSettings;
        PROPERTY( Category = "Light", DisplayName = "Cookie Texture", Tooltip = "Octahedral texture multiplied into the light color; its center faces the light's local +Z" )
        AssetRef<Texture2D> _cookieTexturePath;
        PROPERTY( Category = "Shadow", DisplayName = "Cast Shadow", Tooltip = "Render this light into six cells of the shadow atlas" )
        uint8                  _bCastShadow        : 1;
        [[maybe_unused]] uint8 _reservedPointLight : 7;

        /** @brief 반경이 0 이면 빛이 아무것도 비추지 않는다는 경고를 적습니다(맵 검사). */
        void validateRadius( ValidationContext& context ) const;
    };
} // namespace sw
