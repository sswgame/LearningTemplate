/**
 * @file BossRaidEncounter.h
 * @brief 레이드 한 판의 규칙 — 공격대 넷(플레이어 + 동료 셋)과 보스 하나입니다. 엔진 시계 · 렌더를 모릅니다.
 * @details 무력화는 보스 `HealthStateMachine` 의 poise, 머리 · 등 · 부위 파괴 · 카운터는 `StrikeState`, 직업 게이지는 `AwakeningGauge`, 장판 판정은 `AreaShape::contains` 하나입니다.
 *          보스 체력이 `<Gimmick healthBelow>` 에 닿으면 기믹이 열리고(그동안 체력 피해는 없다), 실패하면 전멸입니다. 광폭화 시간이 지나면 피해가 배로 늘어납니다.
 *          평면은 XZ 이고 `float2` 의 y 가 z 입니다. 위에서 본 판이라 보스가 보는 쪽 앞 90 도가 머리, 뒤 90 도가 등입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BossRaidBuild;
    class BossRaidCatalog;
    class SkillTreeCatalog;
    struct BossRaidGateDef;
    struct BossRaidMechanicDef;
    struct BossRaidPatternDef;

    /** @brief 판의 단계입니다. */
    ENUM()
    enum class BossRaidPhase : uint8
    {
        Fight = 0,
        Gimmick,
        Cleared,
        Wiped,
    };

    /** @brief 기믹의 기둥입니다(위에서 본 방위). 번호는 판 상태(`_listOrder` · `_lastPillar`)가 쓴다. */
    ENUM()
    enum class BossRaidPillar : uint8
    {
        North = 0,
        East,
        South,
        West,
        Count
    };

    /** @brief 색 기믹이 대원에게 주는 색입니다. 같은 번호의 기둥이 그 색을 입는다. */
    ENUM()
    enum class BossRaidColor : uint8
    {
        Red = 0,
        Blue,
        Green,
        Count
    };

    /** @brief 플레이어(공격대 0 번)의 이번 걸음 명령입니다. */
    struct BossRaidCommand
    {
        static constexpr int32 kNoSlot = -1;

        float2 _move{ 0.0f, 0.0f };
        int32  _skillSlot{ kNoSlot };
        int32  _itemSlot{ kNoSlot }; ///< 0 물약, 1 섬광 수류탄(무력화), 2 폭탄(부위 파괴)
        bool   _bIdentity{ false };
        bool   _bSummon{ false };

        /** @brief 뒤에 온 명령 @p next 를 합칩니다. 이동은 새 값이고, 누름은 새로 눌린 것만 덮어 아직 쓰지 않은 앞 누름을 남깁니다. */
        void merge( const BossRaidCommand& next )
        {
            _move = next._move;
            if ( next._skillSlot != kNoSlot )
                _skillSlot = next._skillSlot;
            if ( next._itemSlot != kNoSlot )
                _itemSlot = next._itemSlot;
            _bIdentity = _bIdentity || next._bIdentity;
            _bSummon   = _bSummon || next._bSummon;
        }
        /** @brief 누름을 비웁니다. 이동은 다음 명령까지 남습니다. */
        void clearPresses()
        {
            _skillSlot = kNoSlot;
            _itemSlot  = kNoSlot;
            _bIdentity = false;
            _bSummon   = false;
        }
    };

    /** @brief 갈래 · 보석 · 각인을 반영한 스킬 하나의 수치입니다. */
    REFLECT()
    struct BossRaidSkillStats
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        float32 _damage{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _stagger{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _range{ 0.0f };
        PROPERTY( RuntimeState, Units = s )
        Duration _cooldown{};
        PROPERTY( RuntimeState )
        float32 _destruction{ 1.0f };
        PROPERTY( RuntimeState )
        bool _bCounter{ false };
    };

    /** @brief 공격대원 하나입니다. */
    REFLECT()
    struct BossRaidMember
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState )
        AwakeningGauge _identity{};
        PROPERTY( RuntimeState )
        vector<BossRaidSkillStats> _listSkill{};
        PROPERTY( RuntimeState )
        vector<Countdown> _listCooldown{};
        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        Countdown _reviveTimer{};
        PROPERTY( RuntimeState )
        float32 _damage{ 0.0f }; ///< 준 체력 피해(순위)
        PROPERTY( RuntimeState )
        float32 _stagger{ 0.0f }; ///< 준 무력화
        PROPERTY( RuntimeState )
        float32 _backScale{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _maxHealth{ 0.0f }; ///< 직업 체력에 각인을 반영한 값(읽은 뒤 `bind` 가 설정을 다시 건다)
        PROPERTY( RuntimeState )
        int32 _classIndex{ 0 };
        PROPERTY( RuntimeState )
        int32 _counters{ 0 };
        PROPERTY( RuntimeState )
        int32 _deaths{ 0 };
        PROPERTY( RuntimeState )
        int32 _color{ 0 };
    };

    /**
     * @class BossRaidEncounter
     * @brief 관문 한 번의 진행입니다. 상태는 반사 칸이고 카탈로그는 `bind` 로 다시 건다.
     */
    REFLECT()
    class SW_KIT_API BossRaidEncounter
    {
    public:
        REFLECT_BODY();

        static constexpr int32   kPartySize    = 4;
        static constexpr int32   kPillarCount  = static_cast<int32>( BossRaidPillar::Count );
        static constexpr int32   kOrderLength  = 3;
        static constexpr int32   kColorCount   = static_cast<int32>( BossRaidColor::Count );
        static constexpr float32 kArenaRadius  = 11.0f;
        static constexpr float32 kBossRadius   = 1.5f;
        static constexpr float32 kBossSpeed    = 2.0f; ///< 보스가 대상에게 다가가는 속력(m/s)
        static constexpr float32 kPillarRing   = 6.0f;
        static constexpr float32 kPillarRadius = 1.4f;
        static constexpr int32   kNoIndex      = -1;

        /**
         * @brief 관문 @p gateIndex 를 새로 엽니다. 직업 · 갈래 · 각인 · 보석은 @p build 를 따릅니다.
         * @return 관문 · 직업 · 스킬 트리가 데이터에 없거나 체력 설정이 범위 밖이면 false 입니다.
         */
        [[nodiscard]] bool start( const BossRaidCatalog& catalog, const SkillTreeCatalog& trees, const BossRaidBuild& build, int32 gateIndex, uint32 seed );
        /** @brief 상태를 읽은 뒤 데이터(체력 설정)를 다시 겁니다. 데이터와 상태가 맞지 않으면 false 입니다. */
        [[nodiscard]] bool bind( const BossRaidCatalog& catalog );

        /** @brief 걸음 하나입니다. @p bAutoPlay 면 플레이어도 동료처럼 스스로 움직입니다. */
        void update( float32 deltaTime, const BossRaidCommand& command, bool bAutoPlay );

        /**
         * @brief 공격대원 @p memberIndex 를 원격 사람이 맡아 @p command 를 따릅니다(동료 판단을 대신한다). 이동은 다음 명령까지 유지하고 누름은 다음 걸음 하나에만 씁니다.
         * @details 한 걸음 앞에 명령이 여럿 오면 누름을 모은다(`BossRaidCommand::merge`). 새 판(`start`)은 그 앞의 누름을 버린다. 0 번은 이 기계의 플레이어라 `update` 의 명령이 몬다. 맡은 자리는 판 상태가 아니라 저장하지 않는다(연결에 딸린 것이다).
         * @return @p memberIndex 가 1 이상 `kPartySize` 미만이 아니면 false 입니다.
         */
        [[nodiscard]] bool commandMember( int32 memberIndex, const BossRaidCommand& command );
        /** @brief 공격대원 @p memberIndex 를 동료 판단에 돌려줍니다(원격 사람이 떠났거나 자동 플레이를 켰다). */
        void releaseMember( int32 memberIndex );
        /** @brief 원격 사람이 맡은 공격대원 수입니다. */
        int32 countRemoteMembers() const;

        // ---- 읽기 ----
        BossRaidPhase                 getPhase() const { return _stage; }
        const vector<BossRaidMember>& getMembers() const { return _listMember; }
        const HealthStateMachine&     getBossHealth() const { return _bossHealth; }
        const BossRaidGateDef*        findGate() const;
        /** @brief 보스의 @p zone 부위가 부서졌으면 true 입니다(그림이 읽는다). */
        bool          isBossZoneBroken( HitZone zone ) const;
        const float2& getBossPosition() const { return _bossPosition; }
        const float2& getBossFacing() const { return _bossFacing; }
        bool          isEnraged() const { return _bEnraged; }
        float32       getElapsed() const { return _elapsed; }
        float32       getSummonRatio() const;
        int32         getCounterCount() const { return _counterCount; }
        int32         getStaggerCount() const { return _staggerCount; }
        int32         getPassedGimmickCount() const { return _gimmickIndex; }
        int32         getRevivesLeft() const { return _revivesLeft; }
        int32         getPotionCount() const { return _potionCount; }
        int32         getGrenadeCount() const { return _grenadeCount; }
        int32         getBombCount() const { return _bombCount; }
        int32         getBrokenPartCount() const;

        /** @brief 차오르는 장판이 있으면 그 패턴입니다. */
        const BossRaidPatternDef* findPattern() const;
        /** @brief 지금 치면 카운터가 되는 예고 구간이면 true 입니다(보스가 빛난다). */
        bool isCounterWindow() const;
        /** @brief 점 @p point 가 지금 장판 안인지 답합니다(그림도 이 판정을 씁니다). */
        bool isInPattern( const float2& point ) const;

        /** @brief 열린 기믹입니다. 없으면 nullptr 입니다. */
        const BossRaidMechanicDef* findGimmick() const;
        float32                    getGimmickRemaining() const { return _gimmickTimer.getRemaining(); }
        const float2&              getSafeSpot() const { return _safeSpot; }
        const vector<int32>&       getOrder() const { return _listOrder; }
        static float2              computePillarPosition( int32 index );
        /** @brief 공격대원 @p memberIndex 가 @p position 에서 @p move 로 @p seconds 동안 걸은 자리입니다(전장 끝과 보스 몸에서 막힌다). 규칙과 클라이언트의 자기 몸 예측이 함께 쓴다. */
        float2 computeMove( int32 memberIndex, const float2& position, const float2& move, float32 seconds ) const;
        /** @brief 관문이 도는 중(전투 · 기믹)이고 공격대원 @p memberIndex 가 서 있어 걸을 수 있으면 true 입니다. */
        bool canMove( int32 memberIndex ) const;

        /** @brief 피해 순위(1 부터)입니다. */
        int32 computeDamageRank( int32 memberIndex ) const;
        /** @brief 최우수 선수(피해 + 무력화 · 카운터 가중)입니다. */
        int32 findMvpIndex() const;
        /** @brief 켜진 직업 게이지가 공격대가 받는 피해에 곱하는 값입니다(1 이면 보호 없음). */
        float32 computePartyGuard() const;
        int32   countAliveMembers() const;
        /** @brief 보스 부위들에 쌓인 피해의 합입니다. */
        float32 computePartDamage() const;

        // ---- 시나리오 · 확인용 ----
        /** @brief 판이 열린 뒤 흐른 시간을 바꿉니다(광폭화 앞으로 옮긴다). */
        void setElapsed( float32 seconds ) { _elapsed = seconds; }
        void fillSummonGauge();
        /** @brief 공격대원 @p index 를 다치게 합니다. 전투 중이 아니거나 이미 쓰러졌으면 false 입니다. */
        [[nodiscard]] bool hurtMember( int32 index, float32 damage );
        /** @brief 보스 체력을 기믹 @p gimmickID 의 선으로 깎아 다음 걸음에 열리게 합니다(사이의 기믹은 건너뛴다). 이미 지난 기믹이면 false 입니다. */
        [[nodiscard]] bool openGimmick( const hashed_string& gimmickID );

    private:
        /** @brief 기믹 종류마다의 열기 · 봇의 목표 · 판정입니다(.cpp 의 줄 표). 종류를 더할 때는 `BossRaidMechanicType` 의 열거 줄과 그 표의 줄 하나를 더합니다(HUD 문구는 뷰가 적는다). */
        struct GimmickOps;

        void            damageMember( BossRaidMember& member, float32 damage );
        void            updateMembers( float32 deltaTime, const BossRaidCommand& command, bool bAutoPlay );
        BossRaidCommand makeBotCommand( int32 index ) const;
        /** @brief 원격 사람의 명령을 꺼내고 누름을 비웁니다(이동은 남긴다). */
        BossRaidCommand takeRemoteCommand( int32 index );
        /** @brief 읽은 상태의 번호 칸(패턴 · 기믹 · 대상 · 순서 · 색)이 데이터 안을 가리키면 true 입니다. `bind` 가 관문 · 공격대를 본 뒤에 부릅니다. */
        bool    hasValidIndices() const;
        void    applyCommand( int32 index, const BossRaidCommand& command, float32 deltaTime );
        void    useSkill( int32 index, int32 slot );
        void    useItem( int32 index, int32 slot );
        void    useSummon( int32 index );
        void    strikeBoss( int32 index, float32 damage, float32 stagger, float32 destruction, float32 partDamage, bool bCounterSkill );
        float32 clampToGimmickLine( float32 damage ) const;
        void    updateBoss( float32 deltaTime );
        void    startPattern();
        void    hitPattern();
        void    cancelPattern();
        void    startGimmick();
        void    updateGimmick( float32 deltaTime );
        void    finishGimmick( bool bPassed );
        void    failRaid();
        HitZone findZone( const float2& point ) const;
        bool    isPartBroken( const hashed_string& partName ) const;
        int32   findPillar( const float2& point ) const;

    private:
        const BossRaidCatalog* _pCatalog{ nullptr };
        PROPERTY( NoSave )
        array<BossRaidCommand, kPartySize> _arrRemoteCommand{}; ///< 원격 사람이 맡은 공격대원의 명령(`commandMember`)
        PROPERTY( NoSave )
        uint32 _remoteMask{ 0 }; ///< 비트 = 원격 사람이 맡은 공격대원 번호. 연결에 딸린 것이라 저장하지 않는다 — 다음 명령이 다시 켠다

        PROPERTY( RuntimeState )
        vector<BossRaidMember> _listMember{};
        PROPERTY( RuntimeState )
        HealthStateMachine _bossHealth{};
        PROPERTY( RuntimeState )
        StrikeState _bossStrike{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        float2 _bossPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _bossFacing{ 0.0f, 1.0f };
        PROPERTY( RuntimeState )
        float2 _patternOrigin{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _patternForward{ 0.0f, 1.0f };
        PROPERTY( RuntimeState )
        float2 _safeSpot{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        vector<int32> _listOrder{};
        PROPERTY( RuntimeState )
        Countdown _windup{};
        PROPERTY( RuntimeState )
        Countdown _interval{};
        PROPERTY( RuntimeState )
        Countdown _gimmickTimer{};
        PROPERTY( RuntimeState )
        float32 _summonGauge{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _gateIndex{ 0 };
        PROPERTY( RuntimeState )
        int32 _patternIndex{ kNoIndex };
        PROPERTY( RuntimeState )
        int32 _patternCursor{ 0 };
        PROPERTY( RuntimeState )
        int32 _targetIndex{ 0 };
        PROPERTY( RuntimeState )
        int32 _gimmickIndex{ 0 };
        PROPERTY( RuntimeState )
        int32 _orderStep{ 0 };
        PROPERTY( RuntimeState )
        int32 _lastPillar{ kNoIndex };
        PROPERTY( RuntimeState )
        int32 _revivesLeft{ 0 };
        PROPERTY( RuntimeState )
        int32 _potionCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _grenadeCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _bombCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _counterCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _staggerCount{ 0 };
        PROPERTY( RuntimeState )
        bool _bEnraged{ false };
        PROPERTY( RuntimeState )
        BossRaidPhase _stage{ BossRaidPhase::Fight };
    };
} // namespace sw
