/**
 * @file StealthDisguiseComponent.h
 * @brief 적의 옷 · 가면으로 섞이는 변장입니다(히트맨 · 고스트 오브 쓰시마의 사무라이 갑옷). 가까이에서는 들통납니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class StealthDisguiseComponent
     * @brief `_asTeam` 팀의 관찰자에게는 `_seeThroughRange` 밖에서 동료로 보입니다. 컴포넌트를 끄면 변장이 벗겨진 것입니다.
     */
    REFLECT( Category = "Stealth", DisplayName = "Stealth Disguise", Tooltip = "Passes as a member of a team unless seen up close" )
    class SW_GAME_API StealthDisguiseComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit StealthDisguiseComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~StealthDisguiseComponent() override = default;

        /** @brief @p team 의 관찰자가 @p distance 거리에서 속는지 답합니다. */
        bool isFooled( uint8 team, float32 distance ) const { return isActiveInHierarchy() && _asTeam == team && distance > _seeThroughRange; }

    private:
        PROPERTY( Category = "Disguise", DisplayName = "As Team", Min = 0, Max = 3 )
        int32 _asTeam{ 1 };
        PROPERTY( Category = "Disguise", DisplayName = "See Through Range", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _seeThroughRange{ 2.5f };
    };
} // namespace sw
