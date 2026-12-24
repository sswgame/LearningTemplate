/**
 * @file AwakeningGauge.h
 * @brief 각성 게이지입니다. 때리고 맞으면 차고, 가득 차면 각성해 정해진 시간 동안 피해가 늘어납니다(던전앤파이터 각성 · 건즈 · 캡슐파이터 변신의 자리).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 게이지 규칙입니다. `_capacity` 가 0 이면 그 게임은 각성을 쓰지 않습니다. */
    REFLECT()
    struct SW_GAME_API AwakeningRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _capacity{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _gainPerHitDealt{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Gauge per point of damage taken" )
        float32 _gainPerDamageTaken{ 0.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _duration{};
        PROPERTY( Min = 1.0, Tooltip = "Damage multiplier while awakened" )
        float32 _damageScale{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 게이지 상태입니다. 각성 중에는 차지 않고, 각성하면 게이지가 비워집니다. */
    REFLECT()
    class SW_GAME_API AwakeningGauge
    {
    public:
        REFLECT_BODY();

        void reset()
        {
            _value = 0.0f;
            _left.clear();
        }
        void update( GameSeconds frameTime ) { (void)_left.update( frameTime ); }
        void addHits( const AwakeningRules& rules, int32 hitCount ) { add( rules, rules._gainPerHitDealt * static_cast<float32>( hitCount ) ); }
        void addDamageTaken( const AwakeningRules& rules, int32 damage ) { add( rules, rules._gainPerDamageTaken * static_cast<float32>( damage ) ); }
        /** @brief 게이지가 가득이면 비우고 각성을 시작해 true 입니다. */
        [[nodiscard]] bool tryActivate( const AwakeningRules& rules )
        {
            const bool bReady = isReady( rules );
            if ( bReady )
            {
                _value = 0.0f;
                _left.start( rules._duration );
            }
            return bReady;
        }

        bool    isReady( const AwakeningRules& rules ) const { return rules._capacity > 0.0f && _value >= rules._capacity && isActive() == false; }
        bool    isActive() const { return _left.isActive(); }
        float32 getFill( const AwakeningRules& rules ) const { return rules._capacity > 0.0f ? _value / rules._capacity : 0.0f; }
        float32 getDamageScale( const AwakeningRules& rules ) const { return isActive() ? rules._damageScale : 1.0f; }

    private:
        void add( const AwakeningRules& rules, float32 amount )
        {
            if ( isActive() == false )
                _value = MathUtil::min( rules._capacity, _value + amount );
        }

    private:
        PROPERTY( Min = 0.0 )
        float32 _value{ 0.0f };
        PROPERTY()
        Countdown _left{};
    };
} // namespace sw
