/**
 * @file HeroRoster.h
 * @brief 경기 중 영웅 교체, 역할별 인원 제한, 영웅마다의 궁극기 게이지입니다(오버워치 역할 고정).
 * @details 자리(seat) 하나가 플레이어 하나입니다. 첫 고르기는 어디서나 되고, 바꾸기는 스폰 구역(또는 죽은 동안)에서만 됩니다.
 *          바꾸면 궁극기 게이지는 `_ultimateKeptOnSwap` 비율만 남습니다. 판정은 서버가 정본이고 클라이언트는 고를 영웅만 보냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 영웅 하나입니다. */
    REFLECT()
    struct SW_GAME_API HeroDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _role{};
        PROPERTY()
        AwakeningRules _ultimate{};
    };

    /** @brief 팀 하나에 둘 수 있는 역할별 인원입니다. 적지 않은 역할은 제한이 없습니다. */
    REFLECT()
    struct SW_GAME_API HeroRoleLimit
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _role{};
        PROPERTY( Min = 0 )
        int32 _max{ 1 };
    };

    /** @brief 역할 상성 한 줄입니다 — `_role` 영웅이 `_targetRole` 영웅에게 주는 피해의 배율. 적지 않은 짝은 1 입니다. */
    REFLECT()
    struct SW_GAME_API HeroRoleDamage
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _role{};
        PROPERTY( Required )
        hashed_string _targetRole{};
        PROPERTY( Required, Min = 0.0 )
        float32 _damageScale{ 1.0f };
    };

    /** @brief 로스터 규칙입니다. */
    REFLECT()
    struct SW_GAME_API HeroRosterRules
    {
        REFLECT_BODY();

        PROPERTY()
        vector<HeroDef> _listHero{};
        PROPERTY()
        vector<HeroRoleLimit> _listRoleLimit{};
        PROPERTY( Tooltip = "Damage scale between hero roles; pairs left out deal plain damage" )
        vector<HeroRoleDamage> _listRoleDamage{};
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _ultimateKeptOnSwap{ 0.3f };
        PROPERTY( Tooltip = "One of each hero per team" )
        bool _bUniqueHero{ true };

        const HeroDef* findHero( const hashed_string& id ) const;
    };

    /** @brief 고르기의 결과입니다. */
    ENUM()
    enum class HeroPickResult : uint8
    {
        Ok = 0,
        UnknownSeat,
        UnknownHero,
        NotInSpawn, ///< 이미 영웅이 있고 스폰 구역 밖이다
        RoleFull,
        HeroTaken,
    };

    /** @brief 플레이어 한 명의 자리입니다. */
    REFLECT()
    struct SW_GAME_API HeroSeat
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _hero{};
        PROPERTY( RuntimeState )
        AwakeningGauge _ultimate{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _team{ 0 };
    };

    /** @brief 자리 목록과 그 판정입니다. */
    REFLECT()
    class SW_GAME_API HeroRoster
    {
    public:
        REFLECT_BODY();

        void clear() { _listSeat.clear(); }
        /** @brief 팀 @p team 의 빈 자리를 더하고 번호를 돌려줍니다. */
        int32 addSeat( int32 team );
        /** @brief 자리 @p seatIndex 가 @p hero 를 고르거나 바꿉니다. 거절하면 상태는 그대로입니다. */
        HeroPickResult pick( const HeroRosterRules& rules, int32 seatIndex, const hashed_string& hero, bool bInSpawn );
        /** @brief 모든 자리의 궁극기에 시간 몫을 채웁니다. */
        void update( const HeroRosterRules& rules, GameSeconds frameTime );
        void addHits( const HeroRosterRules& rules, int32 seatIndex, int32 hitCount );
        /** @brief 게이지가 가득이면 쓰고 true 입니다. */
        [[nodiscard]] bool tryUseUltimate( const HeroRosterRules& rules, int32 seatIndex );

        int32           getSeatCount() const { return static_cast<int32>( _listSeat.size() ); }
        const HeroSeat* findSeat( int32 seatIndex ) const;
        /** @brief 게이지 채움(0..1)입니다. 자리 · 영웅이 없으면 0 입니다. */
        float32 getUltimateFill( const HeroRosterRules& rules, int32 seatIndex ) const;
        /** @brief @p attackerSeat 의 영웅이 @p targetSeat 의 영웅에게 주는 피해의 상성 배율입니다. 같은 팀이거나 어느 쪽이든 영웅이 없으면 빈 값입니다(때릴 수 없다). */
        optional<float32> findDamageScale( const HeroRosterRules& rules, int32 attackerSeat, int32 targetSeat ) const;

    private:
        bool isValidSeat( int32 seatIndex ) const { return 0 <= seatIndex && seatIndex < getSeatCount(); }

    private:
        PROPERTY( RuntimeState )
        vector<HeroSeat> _listSeat{};
    };
} // namespace sw
