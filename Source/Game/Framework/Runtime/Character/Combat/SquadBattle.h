/**
 * @file SquadBattle.h
 * @brief 수집형 분대전 규칙입니다(니케 · 붕괴 스타레일). 분대원 총(`WeaponState`)과 엄폐물(`SquadCover`), 조종 분대원 교체, 자동 · 수동 조준, 부위가 있는 보스, 버스트 연계를 한 상태로 돌립니다.
 * @details 정의(`SquadSetup`)는 부르는 쪽이 들고 상태만 여기 둔다. 탄도는 계산하지 않고 거리 하나(`_distance`)의 감쇠 · 스위트 구간(`ResolvedShot`)으로 피해를 냅니다.
 *          shortcut: 상태 바이트를 되읽으면 `WeaponState` 의 무기 · 탄 정의는 다시 묶어야 한다. 저장 · 복제하는 분대전이 생기면 `rebind` 를 둔다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Character/Combat/SquadBurst.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ElementChart;

    /** @brief 분대원 정의입니다. 쏘는 법(연사 · 산탄 · 저격 · 유탄)은 무기 표의 총이고, 여기는 분대전에만 있는 값입니다. */
    REFLECT()
    struct SW_GAME_API SquadMemberDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _weaponID{}; ///< 무기 표의 총
        PROPERTY()
        hashed_string _element{};
        PROPERTY()
        hashed_string _company{}; ///< 편성 보너스를 세는 소속
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
        PROPERTY( Min = 1, Max = 3 )
        int32 _burstStage{ 1 };
        PROPERTY( Min = 0.0, Units = s )
        Duration _chargeTime{}; ///< 0 보다 크면 차지 무기다(누른 채 모으고 다 차거나 떼면 나간다)
        PROPERTY( Min = 1.0 )
        float32 _chargeScale{ 2.0f }; ///< 다 모은 한 발의 배율
        PROPERTY( Min = 0 )
        int32 _pierceCount{ 0 }; ///< 조준한 부위를 뚫고 더 맞히는 부위 수
        PROPERTY( Min = 0.0 )
        float32 _blastScale{ 0.0f }; ///< 0 보다 크면 조준한 부위 밖의 모든 부위가 이 배율로 맞는다(유탄)
        PROPERTY( Min = 0.0 )
        float32 _followUpScale{ 0.0f }; ///< 부위가 깨질 때 잇는 추가 공격의 배율(스타레일의 추가 공격)
        PROPERTY( Min = 1 )
        int32 _coverHP{ 60 };
        PROPERTY( Min = 1 )
        int32 _memberHP{ 100 };
    };
} // namespace sw

namespace sw
{
    /** @brief 보스 부위 하나입니다. */
    REFLECT()
    struct SW_GAME_API SquadPartDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _element{}; ///< 방어 속성
        PROPERTY( Min = 1 )
        int32 _hp{ 100 };
        PROPERTY( Min = 0.0 )
        float32 _damageScale{ 1.0f }; ///< 코어 타격처럼 이 부위에 들어가는 배율
        PROPERTY( Min = 0.0 )
        float32 _attackShare{ 0.0f }; ///< 이 부위가 살아 있는 동안 보스 공격에 더하는 몫(부수면 약해진다)
        PROPERTY()
        bool _bCore{ false }; ///< 코어가 부서지면 이긴다 NOLINT(sw-bool-flag): 데이터 집합체다
    };
} // namespace sw

namespace sw
{
    /** @brief 분대전 한 판의 정의입니다. */
    REFLECT()
    struct SW_GAME_API SquadSetup
    {
        REFLECT_BODY();

        PROPERTY()
        vector<SquadMemberDef> _listMember{};
        PROPERTY()
        vector<SquadPartDef> _listPart{};
        PROPERTY( Min = 0 )
        int32 _bossAttack{ 10 }; ///< 한 번의 공격 = 이 값 × (1 + 산 부위의 `_attackShare` 합)
        PROPERTY( Min = 0.01, Units = s )
        Duration _bossAttackInterval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0.0, Units = m )
        float32 _distance{ 20.0f };
        PROPERTY( Min = 0.01, Units = s )
        Duration _fullBurstDuration{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 1.0 )
        float32 _fullBurstScale{ 1.5f };
        PROPERTY( Min = 0.0 )
        float32 _levelBonus{ 0.02f }; ///< 동기화한 레벨 1 위마다의 피해 증가율
        PROPERTY( Min = 0 )
        int32 _syncTopCount{ 3 }; ///< 동기화 장치가 따라가는 상위 인원
    };
} // namespace sw

namespace sw
{
    /** @brief 축복 · 층 난이도가 판에 얹는 배율입니다. */
    struct SquadModifiers
    {
        float32 _damageScale{ 1.0f };
        float32 _coverScale{ 1.0f };
        float32 _burstDurationScale{ 1.0f };
        float32 _bossHPScale{ 1.0f };
    };

    /** @brief 분대전의 결과입니다. */
    ENUM()
    enum class SquadResult : uint8
    {
        Ongoing = 0,
        Win,
        Lose
    };
} // namespace sw

namespace sw
{
    /** @brief 분대원 하나의 상태입니다. */
    REFLECT()
    struct SW_GAME_API SquadMemberState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        WeaponState _weapon{};
        PROPERTY( RuntimeState )
        SquadCover _cover{};
        PROPERTY( RuntimeState, Min = 0, Units = s )
        float32 _charge{ 0.0f };
        PROPERTY( RuntimeState )
        bool _bTriggerHeld{ false }; ///< 앞 걸음에 방아쇠를 눌렀나(반자동 총의 새로 누름) NOLINT(sw-bool-flag): 상태 칸 집합체다
    };
} // namespace sw

namespace sw
{
    /** @brief 분대전 상태입니다. */
    REFLECT()
    class SW_GAME_API SquadBattle
    {
    public:
        REFLECT_BODY();

        /** @brief 새 판을 엽니다. 분대 · 부위가 비었거나 무기 · 탄을 못 찾으면 false 이며 판이 없습니다. */
        [[nodiscard]] bool start( const SquadSetup& setup, const WeaponCatalog& weapons, const ProjectileCatalog& projectiles, const SquadModifiers& modifiers, uint32 seed );

        /**
         * @brief 한 걸음입니다. 조종 분대원은 @p bFire 를 누른 동안 엄폐에서 나와 쏘고(떼면 숨는다), 나머지는 스스로 쏩니다.
         * @param pChart 속성 배율 · 원소 반응 표. nullptr 이면 속성을 보지 않습니다. 부위에 붙은 속성에 다른 속성이 닿으면 반응 배율을 곱합니다.
         */
        void update( const SquadSetup& setup, const ElementChart* pChart, bool bFire, GameSeconds frameTime );

        /** @brief 다음 산 분대원을 조종합니다(전투 중 교체). */
        void switchControlled();
        /** @brief 자동 ↔ 수동 조준을 바꿉니다. */
        void toggleAimMode() { _bManualAim = _bManualAim == false; }
        /** @brief 수동 조준의 다음 산 부위를 고릅니다. */
        void cycleAim( const SquadSetup& setup );
        /** @brief 다음 버스트 단계를 맡은 산 분대원이 발동합니다. */
        [[nodiscard]] bool burst( const SquadSetup& setup );
        /** @brief 조종 분대원이 재장전합니다. */
        void reload();

        SquadResult getResult() const { return _result; }
        int32       getControlled() const { return _controlled; }
        bool        isManualAim() const { return _bManualAim; }
        bool        isFullBurst() const { return _burst.isFullBurst(); }
        int32       getBurstStage() const { return _burst.getStage(); }
        /** @brief 지금 쏘면 맞는 부위입니다. 산 부위가 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findAimedPart( const SquadSetup& setup ) const;
        int32                         getPartHP( int32 part ) const;
        int32                         countBrokenParts() const;
        int32                         computeBossAttack( const SquadSetup& setup ) const;
        /** @brief 이 판에서 보스에게 준 피해의 합입니다(협동 보스 순위의 점수). */
        int32 getTotalDamage() const { return _totalDamage; }
        /** @brief 이 판에서 일어난 원소 반응 수입니다. */
        int32 getReactionCount() const { return _reactionCount; }
        /** @brief 없는 번호면 nullptr 입니다. */
        const SquadMemberState* findMember( int32 member ) const;

    private:
        /** @brief 분대원이 한 걸음 동안 방아쇠를 다룹니다. */
        void updateMember( const SquadSetup& setup, const ElementChart* pChart, int32 member, bool bFire, GameSeconds frameTime );
        /** @brief 쏜 한 발의 알들을 부위에 넣습니다. */
        void applyShot( const SquadSetup& setup, const ElementChart* pChart, int32 member, int32 pelletCount, float32 scale );
        /** @brief @p part 에 피해를 넣고, 깨지면 추가 공격을 잇습니다. */
        void                          damagePart( const SquadSetup& setup, const ElementChart* pChart, int32 member, int32 part, float32 damage, bool bAllowFollowUp );
        void                          attackSquad( const SquadSetup& setup );
        int32                         getMemberCount() const { return static_cast<int32>( _listMember.size() ); }
        bool                          isMemberAlive( int32 member ) const { return _listMember[static_cast<size_t>( member )]._cover._memberHP > 0; }
        [[nodiscard]] optional<int32> findAliveMember( int32 first ) const;
        int32                         computeSyncedLevel( const SquadSetup& setup, int32 member ) const;

    private:
        PROPERTY( RuntimeState )
        vector<SquadMemberState> _listMember{};
        PROPERTY( RuntimeState )
        vector<int32> _listPartHP{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listPartAura{}; ///< 부위에 붙어 있는 속성
        PROPERTY( RuntimeState, Min = 0 )
        int32 _reactionCount{ 0 };
        PROPERTY( RuntimeState )
        SquadBurst _burst{};
        PROPERTY( RuntimeState )
        Countdown _attack{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _damageScale{ 1.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _burstDurationScale{ 1.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _controlled{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _aimPart{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _nextTarget{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _totalDamage{ 0 };
        PROPERTY( RuntimeState )
        bool _bManualAim{ false };
        PROPERTY( RuntimeState )
        SquadResult _result{ SquadResult::Ongoing };
    };
} // namespace sw
