/**
 * @file RectLightComponent.h
 * @brief 사각형 면광원 하나입니다. 위치 · 방향 · 크기 · 양면 여부 · 감쇠 반경을 선언으로 다룹니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Visual/Component/LightComponent.h"

namespace sw
{
    /**
     * @class RectLightComponent
     * @brief 로컬 XY 평면의 사각형(너비 X · 높이 Y)이 로컬 앞(+Z)으로 내는 빛입니다. 언리얼 `URectLightComponent` 의 자리입니다.
     * @details 조명 식은 사각형 위의 GGX 반사 · 램버트 확산 적분을 LTC(Heitz 외 2016)로 푼다(`lighting.hlsli LightData::evaluateRectLight`, 표는 `LTCTable`).
     *          세기는 사각형이 아주 작을 때 같은 세기의 점광(역제곱)이 빛 정면에 주는 조도와 같도록 면적으로 나눈 복사 휘도다. 그래서 크기를 바꿔도 전체 빛의 양이 그대로다.
     *          감쇠 반경은 그리드 컬링의 끝이다. 반경 안은 역제곱 그대로이고 끝에서만 0 으로 내려간다(언리얼 Rect Light 의 Attenuation Radius 와 같은 창 함수).
     * @note 언리얼 Rect Light 와 견준 범위: 그림자 · 반문(Barn Door) · 소스 텍스처 · 빛 프로브 베이크 · 볼륨 안개 산란은 아직 없다.
     *       그림자는 `EngineConfig::_render._bRectLightShadows` 자리만 있고 켜면 오류를 남긴다. PBR 조명 고리(포워드 · 디퍼드, 웹 포함)만 받고 셀 셰이딩(toon.hlsl)은 받지 않는다.
     *       받는 처리는 처리 표(`LightKindTable` 의 Rect 줄 — Lit 하나)가 정하고, 거르는 곳은 모두 그 표를 읽는다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Rect Light", Tooltip = "Rectangular area light that emits from one or both faces", Meta = "Icon=LightSpot, IconColor=Light, Billboard" )
    class SW_API RectLightComponent : public LightComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 사각형 한 변의 하한(m)입니다. 0 이면 면적으로 나누는 세기가 터진다. */
        static constexpr float32 kMinSourceSize = 0.01f;

        /** @brief 기본 면광원 값으로 만듭니다. */
        RectLightComponent();
        /** @brief 기본 소멸자입니다. */
        ~RectLightComponent() override = default;

        /** @brief 사각형 너비(로컬 X, m)입니다. */
        float32 getSourceWidth() const { return _sourceWidth; }
        /** @brief 사각형 너비를 설정합니다. `kMinSourceSize` 아래는 자릅니다. */
        void setSourceWidth( float32 width );
        /** @brief 사각형 높이(로컬 Y, m)입니다. */
        float32 getSourceHeight() const { return _sourceHeight; }
        /** @brief 사각형 높이를 설정합니다. `kMinSourceSize` 아래는 자릅니다. */
        void setSourceHeight( float32 height );

        /** @brief 빛이 닿는 반경(m, 사각형에서 잰 거리)입니다. 이 밖은 0 입니다. */
        float32 getRadius() const { return _radius; }
        /** @brief 반경을 설정합니다. */
        void setRadius( float32 radius );

        /** @brief 앞뒤 두 면이 모두 빛을 내면 true 입니다. 거짓이면 로컬 앞(+Z) 쪽만 비춘다. */
        bool isTwoSided() const { return _bTwoSided == SW_TRUE; }
        /** @brief 양면 여부를 설정합니다. */
        void setTwoSided( bool bTwoSided );

        /** @brief 빛이 나가는 면의 노멀(정규화)입니다. 로컬 앞(+Z)을 월드 회전으로 돌린 것이다(스폿과 같은 규약). */
        float3 getLightDirection() const;

    protected:
        /** @brief 중심 · 경계 구 반경 · 노멀 · 너비 축 · 반 크기 · 양면 여부를 씁니다(binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_RECT 배치). LTC 표 자리(`_params.w`)는 모으는 쪽이 채운다. */
        void writeGPULightKindProperties( GPULight& outLight ) const override;

    private:
        PROPERTY( Category = "Light", DisplayName = "Source Width", Min = 0.01, Tooltip = "Width of the emitting rectangle along local X", Units = m, Meta = "Shape=Rect, ShapeRange=_sourceHeight" )
        float32 _sourceWidth{ 1.0f };
        PROPERTY( Category = "Light", DisplayName = "Source Height", Min = 0.01, Tooltip = "Height of the emitting rectangle along local Y", Units = m )
        float32 _sourceHeight{ 1.0f };
        PROPERTY( Category = "Light", DisplayName = "Radius", Min = 0.0, Tooltip = "Distance from the rectangle at which the light reaches zero", Units = m )
        float32 _radius{ 8.0f };
        PROPERTY( Category = "Light", DisplayName = "Two Sided", Tooltip = "Emit from the back face as well" )
        uint8                  _bTwoSided         : 1;
        [[maybe_unused]] uint8 _reservedRectLight : 7;
    };
} // namespace sw
