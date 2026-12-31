/**
 * @file ReturningWeapon.h
 * @brief 던졌다가 불러들여 회수하는 무기(갓 오브 워 리바이어던 도끼 · 젤다 부메랑)의 규칙입니다. 씬을 모릅니다(대상은 부르는 쪽이 구로 넘긴다).
 * @details 날아가는 동안 처음 맞은 대상에 박히고, 불러들이면 손까지 곧게 돌아오며 길 위의 대상을 한 번씩 다시 때립니다(등 뒤 타격).
 *          돌아오는 마지막 순간에 다시 누르면(받기) 다음 던지기 피해가 늘어납니다. 탄(`ProjectileSimulation`)은 한 번 끝나면 사라지는 값이라 손 · 귀환 상태를 따로 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 무기가 있는 자리입니다. */
    ENUM()
    enum class ReturningWeaponPhase : uint8
    {
        Held = 0,
        Flying,
        Stuck,
        Returning,
    };

    /** @brief 회수 무기의 조절 값입니다. */
    REFLECT()
    struct SW_GAME_API ReturningWeaponRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _throwSpeed{ 20.0f };
        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _returnSpeed{ 24.0f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _range{ 12.0f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _radius{ 0.3f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _catchRadius{ 0.5f };
        PROPERTY( Min = 0.0 )
        float32 _throwDamage{ 30.0f };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "Pressing again this long before the weapon arrives is a perfect catch" )
        Duration _catchWindow{ Duration::fromSeconds( 0.25f ) };
        PROPERTY( Min = 0.0 )
        float32 _returnDamage{ 45.0f };
        PROPERTY( Min = 1.0, Tooltip = "Damage multiplier of the throw that follows a perfect catch" )
        float32 _perfectCatchScale{ 1.5f };
    };

    /** @class ReturningWeapon @brief 무기 하나의 상태입니다. */
    class SW_GAME_API ReturningWeapon
    {
    public:
        /** @brief 맞을 수 있는 대상 하나(구)입니다. */
        struct Target
        {
            float3  _position{};
            float32 _radius{ 0.5f };
            uint32  _id{ 0 };
        };

        /** @brief 걸음 하나에서 생긴 타격입니다. */
        struct Hit
        {
            float32 _damage{ 0.0f };
            uint32  _targetID{ 0 };
            bool    _bReturning{ false };
        };

        static constexpr utf8 kDamageType[] = "Weapon"; ///< 던진 무기가 장치에 주는 피해의 종류 이름

        ReturningWeapon();

        /** @brief 손에 있을 때만 @p origin 에서 @p direction(0 이 아니면 정규화한다) 쪽으로 던집니다. */
        [[nodiscard]] bool throwFrom( const float3& origin, const float3& direction );
        /**
         * @brief 회수 버튼입니다. 밖에 있으면 불러들이고, 돌아오는 중 손에 닿기 직전(`_catchWindow`)이면 완벽한 받기를 예약합니다.
         * @return 아무 일도 하지 않았으면(손에 있음 · 받기 창 밖) false 입니다.
         */
        [[nodiscard]] bool recall( const ReturningWeaponRules& rules, const float3& handPosition );
        /** @brief 시간을 @p deltaTime 만큼 흘려 날리고, 이번 걸음의 타격을 @p outListHit 에 더합니다. */
        void step( const ReturningWeaponRules& rules, GameSeconds deltaTime, const float3& handPosition, const vector<Target>& listTarget,
                   vector<Hit>& outListHit );

        ReturningWeaponPhase getPhase() const { return _phase; }
        const float3&        getPosition() const { return _position; }
        /** @brief 다음(또는 지금 날아가는) 던지기에 완벽한 받기 보너스가 있으면 true 입니다. */
        bool isCharged() const { return _bCharged != SW_FALSE; }

    private:
        void collectHits( const ReturningWeaponRules& rules, const float3& from, const float3& to, const vector<Target>& listTarget,
                          vector<Hit>& outListHit );

    private:
        vector<uint32>         _listHitID; ///< 이번 비행(가거나 오는 한 쪽)에서 이미 때린 대상
        float3                 _position;
        float3                 _direction;
        float32                _travelled;
        ReturningWeaponPhase   _phase;
        uint8                  _bCharged     : 1;
        uint8                  _bCatchPrimed : 1;
        [[maybe_unused]] uint8 _reserved     : 6;
    };
} // namespace sw
