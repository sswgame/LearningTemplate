/**
 * @file MinimapMarkerComponent.h
 * @brief 미니맵에 점으로 보일 오브젝트의 표시입니다(색 · 크기 · 범위 밖에서 가장자리에 붙는지).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MinimapMarkerComponent
     * @brief 씬의 미니맵 표시 목록(`ComponentRegistry`)에 오릅니다. 그리는 쪽은 `MinimapComponent` 입니다.
     */
    REFLECT( Category = "UI", DisplayName = "Minimap Marker", Tooltip = "Shows this object as a dot on the minimap" )
    class SW_GAME_API MinimapMarkerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( MinimapMarkerComponent );

        explicit MinimapMarkerComponent( GameObject& owner )
            : Component{ owner }
            , _bClampToEdge{ SW_FALSE }
        {
        }
        ~MinimapMarkerComponent() override = default;

        /** @brief 코드가 세운 표시(핑)의 색 · 가장자리 붙임을 정합니다. */
        void setStyle( const float4& color, bool bClampToEdge )
        {
            _color        = color;
            _bClampToEdge = bClampToEdge ? SW_TRUE : SW_FALSE;
        }

        const float4& getColor() const { return _color; }
        float32       getSize() const { return _size; }
        bool          isClampedToEdge() const { return _bClampToEdge; }

    private:
        PROPERTY( Color, Category = "Minimap", DisplayName = "Color" )
        float4 _color{ 1.0f, 0.82f, 0.25f, 1.0f };
        PROPERTY( Category = "Minimap", DisplayName = "Size", Min = 1.0, Meta = "Units=ui" )
        float32 _size{ 8.0f };
        PROPERTY( Category = "Minimap", DisplayName = "Clamp To Edge", Tooltip = "Out of range it stays on the edge (objective); off: it disappears" )
        uint8 _bClampToEdge : 1;
    };
} // namespace sw
