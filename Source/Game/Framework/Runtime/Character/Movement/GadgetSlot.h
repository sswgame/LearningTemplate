/**
 * @file GadgetSlot.h
 * @brief 갈아 끼우는 능력 장치(아스트로 봇의 분사 점프 · 늘어나는 팔)입니다. 한 번에 하나를 끼우고, 분사는 연료, 팔은 재사용 대기로 제한합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    ENUM()
    enum class GadgetType : uint8
    {
        None = 0,
        Jet,
        ExtendArm,
    };

    /** @brief 장치 조절 값입니다. */
    REFLECT()
    struct SW_GAME_API GadgetRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s, Tooltip = "Jet fuel on a full tank" )
        Duration _jetFuel{ Duration::fromSeconds( 1.2f ) };
        PROPERTY( Min = 0.0, Units = "m/s" )
        float32 _jetLiftSpeed{ 4.0f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _armReach{ 6.0f };
        PROPERTY( Min = 0.0 )
        float32 _armDamage{ 20.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _armCooldown{ Duration::fromSeconds( 0.5f ) };
    };

    /** @class GadgetSlot @brief 끼운 장치 하나의 상태입니다. */
    class SW_GAME_API GadgetSlot
    {
    public:
        GadgetSlot();

        /** @brief 장치를 갈아 끼웁니다. 새 장치는 연료가 가득이고 대기가 없습니다. */
        void equip( GadgetType type, const GadgetRules& rules );
        /** @brief 한 걸음 진행합니다. 분사를 누른 채 연료가 있으면 올라갈 속도(m/s)를, 아니면 0 을 돌려줍니다. 누르지 않고 땅에 닿아 있으면 연료가 찹니다. */
        float32 updateJet( const GadgetRules& rules, GameSeconds deltaTime, bool bHeld, bool bGrounded );
        /** @brief 팔을 뻗습니다. 팔이 아니거나 대기 중이거나 @p distance 가 닿지 않으면 false 입니다. */
        [[nodiscard]] bool punch( const GadgetRules& rules, float32 distance );

        GadgetType getType() const { return _type; }
        float32    getFuel() const { return _fuel; }

    private:
        Countdown  _armCooldown;
        float32    _fuel;
        GadgetType _type;
    };
} // namespace sw
