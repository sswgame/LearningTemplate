/**
 * @file PaintColorComponent.h
 * @brief 숨바꼭질의 몸 · 벽 · 소품이 가진 색 하나입니다. 같은 오브젝트의 메시에 칠합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PaintColorComponent
     * @brief 스포이트가 읽고 칠하기가 쓰는 색입니다. 메시 머티리얼의 `_baseColor` 를 덮어씁니다.
     * @details 언리얼 `UMaterialInstanceDynamic::SetVectorParameterValue` 를 게임 규칙이 부르는 자리입니다. 머티리얼이 늦게 읽혀도 되게 판이 프레임마다 `applyColor` 를 부릅니다.
     */
    REFLECT( Category = "Match", DisplayName = "Paint Color", Tooltip = "Color of a hide and seek body, surface or prop; painted on the mesh of the same object" )
    class SW_GAME_API PaintColorComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PaintColorComponent( GameObject& owner );
        ~PaintColorComponent() override = default;

        const float3& getColor() const { return _color; }
        void          setColor( const float3& color ) { _color = color; }
        /** @brief 메시에 색을 겁니다. 머티리얼이 아직 없으면 아무것도 하지 않습니다. */
        void applyColor();

        FUNCTION( Watch = "Paint.Red", Tooltip = "Red of the paint color on target" )
        float32 getRed() const { return _color._x; }

    private:
        PROPERTY( Category = "Paint", DisplayName = "Color", Tooltip = "sRGB color" )
        float3 _color{ 1.0f, 1.0f, 1.0f };
    };
} // namespace sw
