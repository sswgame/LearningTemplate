/**
 * @file SignificanceSourceComponent.h
 * @brief 중요도 거리를 재는 자리입니다 — 플레이어의 몸에 붙입니다(언리얼 Significance Manager 에 넘기는 시점 목록 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    REFLECT( Category = "Performance", DisplayName = "Significance Source", Tooltip = "Significance distances are measured from this object (put it on player pawns)" )
    class SW_API SignificanceSourceComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SignificanceSourceComponent );

        explicit SignificanceSourceComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~SignificanceSourceComponent() override = default;
    };
} // namespace sw
