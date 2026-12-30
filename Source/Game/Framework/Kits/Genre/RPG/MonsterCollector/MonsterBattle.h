/**
 * @file MonsterBattle.h
 * @brief 몬스터 라운드 전투(1:1 · 2:2)입니다. 우선도, 스피드 순서로 행동하고(기반 TurnOrder 라운드제), 피해 공식(레벨, 공격과 방어, 위력, 자속 1.5, 상성, 급소, 난수 0.85~1),
 *        명중, 상태이상(독, 맹독, 화상, 마비, 수면, 얼음), 능력 변화 단계(−6..+6), 날씨, 교체, 포획(흔들림), 도망, 경험치와 노력치 지급을 다룹니다.
 * @details 모든 난수는 시드 하나로 만든 `DeterministicRandom32` 에서 나온다. 시드와 명령이 같으면 같은 전투가 된다(리플레이, 테스트, 넷 턴 릴레이).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterInstance.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"
#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ElementChart;

    /** @brief 한 라운드의 행동 종류입니다. 종류마다의 사용 조건 · 실행은 `MonsterBattle::ActionOps` 의 줄 하나입니다. */
    ENUM()
    enum class MonsterActionType : uint8
    {
        None = 0,
        Move,   ///< `_index` 는 기술 슬롯
        Switch, ///< `_index` 는 파티 인덱스
        Ball,   ///< 야생전에서만 쓸 수 있고 `_ballMultiplier` 가 볼 배율이다
        Run,    ///< 야생전에서만 쓸 수 있다
        Count,
    };

    /** @brief 한 라운드의 행동입니다. 전투 자리의 상태 칸(`MonsterBattle::PositionState::_action`)으로 실린다. */
    REFLECT()
    struct MonsterAction
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _ballMultiplier{ 1.0f };
        PROPERTY()
        int32 _index{ 0 };
        PROPERTY()
        MonsterActionType _type{ MonsterActionType::None };
        PROPERTY()
        int32 _targetSlot{ 0 }; ///< 기술이 노리는 상대 편의 자리(2:2 에서만 1 이 있다)

        static MonsterAction makeMove( int32 slot, int32 targetSlot = 0 ) { return MonsterAction{ 1.0f, slot, MonsterActionType::Move, targetSlot }; }
        static MonsterAction makeSwitch( int32 partyIndex ) { return MonsterAction{ 1.0f, partyIndex, MonsterActionType::Switch, 0 }; }
        static MonsterAction makeBall( float32 ballMultiplier ) { return MonsterAction{ ballMultiplier, 0, MonsterActionType::Ball, 0 }; }
        static MonsterAction makeRun() { return MonsterAction{ 1.0f, 0, MonsterActionType::Run, 0 }; }
    };

    /** @brief 피해 공식의 입력 하나입니다(능력 변화와 성격은 이미 반영한 실수치입니다). */
    struct MonsterDamageInput
    {
        float32 _typeMultiplier{ 1.0f };
        float32 _weatherMultiplier{ 1.0f };
        int32   _level{ 1 };
        int32   _attack{ 1 };
        int32   _defense{ 1 };
        int32   _power{ 0 };
        int32   _randomPercent{ 100 }; ///< 85..100
        bool    _bStab{ false };
        bool    _bCritical{ false };
        bool    _bBurned{ false }; ///< 화상이고 물리 기술이면 절반이 된다
    };

    /** @brief `MonsterBattleEvent` 의 종류입니다(`MonsterBattleEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class MonsterBattleEventType : uint8
    {
        MoveUsed = 0,
        NoPp,
        Missed,
        Immune, ///< 상성이 0배다
        Damage, ///< `_value` 는 피해, `_multiplier` 는 상성
        Critical,
        StatusApplied,  ///< `_value` 는 MonsterStatus
        StatusDamage,   ///< 독, 맹독, 화상의 턴 끝 피해
        StatChanged,    ///< `_value` 는 실제로 바뀐 단계(0이면 더 바뀌지 않는다), `_id` 는 능력치 이름
        FullyParalyzed, ///< 몸이 저려 움직일 수 없다
        Asleep,
        Woke,
        Frozen,
        Thawed,
        WeatherStarted,
        WeatherDamage,
        WeatherEnded,
        Switched, ///< `_value` 는 파티 인덱스
        Fainted,
        ExpGained, ///< `_value` 는 경험치
        LevelUp,   ///< `_value` 는 새 레벨
        LearnedMove,
        MoveLearnBlocked,
        CaptureShake, ///< `_value` 는 몇 번째 흔들림인지
        Captured,
        BrokeFree,
        Escaped,
        EscapeFailed,
        TraitTriggered, ///< `_id` 는 특성 · 지닌 물건, `_value` 는 회복량
        Count,
    };

    /** @brief 전투에서 일어난 일입니다. */
    struct MonsterBattleEvent
    {
        using Type = MonsterBattleEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `MonsterBattleEventType` 이다
        hashed_string _id{};                 ///< 기술, 종, 날씨의 id
        float32       _multiplier{ 1.0f };
        int32         _position{ 0 }; ///< 전투 자리(`MonsterBattle::computePosition`). 편은 `computeTeam` 다
        int32         _value{ 0 };
        int32         _partyIndex{ 0 }; ///< 성장 사건(`LevelUp` · `LearnedMove` · `MoveLearnBlocked`)의 개체. 자리는 같은 라운드에 빌 수 있다
        Type          _type{ Type::MoveUsed };
    };

    /**
     * @class MonsterBattle
     * @brief 두 편(0은 플레이어, 1은 상대)의 파티를 복사해서 가지고 싸웁니다. 전투가 끝나면 `getParty` 로 HP, PP, 경험치를 돌려받습니다.
     * @details 개체가 서는 곳은 "자리"(`computePosition( 편, 편 안의 순서 )`)다. 첫 자리는 편 번호와 같아서 1:1 전투는 `kPlayerTeam` · `kEnemyTeam` 을 그대로 자리로 쓴다.
     *          2:2(트레이너전)는 편마다 두 자리를 쓰고, 채울 개체가 없는 자리는 비운다(나선 개체 −1). 한 라운드는 양쪽이 `setAction` 을 호출한 뒤 `resolveRound` 를 호출하는 순서다. 교체, 볼, 도망은 기술보다 먼저 처리하고(우선도 +7), 기술끼리는 우선도, 스피드(능력 변화와 마비 반영), 시드 난수 순으로 정한다.
     *          쓰러진 개체의 남은 행동은 버린다. 라운드 끝에 날씨 피해, 상태이상 피해, 날씨 턴 감소 순서로 처리한다.
     */
    REFLECT( Abstract )
    class SW_KIT_API MonsterBattle
    {
    public:
        /** @brief 포획 판정 결과입니다. */
        struct CaptureResult
        {
            int32 _catchValue{ 0 };  ///< 보정 포획률 a(255 이상이면 반드시 잡힌다)
            int32 _shakeChance{ 0 }; ///< 흔들림 한 번의 기준 b(0..65535 와 비교한다)
            int32 _shakes{ 0 };      ///< 흔들린 횟수(0..3, 화면 연출에 쓴다)
            bool  _bCaught{ false };
        };

        REFLECT_BODY();

        // 두 편은 판의 int32 팀 번호다(`TeamAttitude.h` 의 `kPlayerTeam` · `kEnemyTeam`). 편마다 칸이 있어 팀 없음은 받지 않는다.
        static constexpr int32 kTeamCount       = 2;
        static constexpr int32 kMaxSlotCount    = 2; ///< 편마다 나서는 자리의 최대(2:2)
        static constexpr int32 kPositionCount   = kTeamCount * kMaxSlotCount;
        static constexpr int32 kMinStage        = -6;
        static constexpr int32 kMaxStage        = 6;
        static constexpr int32 kNonMovePriority = 7;  ///< 교체, 볼, 도망의 우선도
        static constexpr int32 kEndlessWeather  = -1; ///< 끝나지 않는 날씨의 남은 턴(`_weatherTurns`)

        /** @brief 카탈로그와 상성표를 빌립니다(이 전투보다 오래 살아야 합니다). 카탈로그 없는 전투가 형식으로 없으므로 기본 생성자가 없고 메서드가 널을 검사하지 않는다(`REFLECT( Abstract )` — 빌린 참조를 리플렉션이 만들지 않는다). */
        MonsterBattle( const MonsterCollectorCatalog& catalog, const ElementChart& chart, uint32 seed );
        static constexpr int32 computePosition( int32 team, int32 slot ) { return slot * kTeamCount + team; }
        static constexpr int32 computeTeam( int32 position ) { return position % kTeamCount; }

        /** @brief 양쪽 파티로 전투를 시작합니다. 앞에서부터 싸울 수 있는 개체가 나섭니다. @p bWild 가 true 면 볼과 도망을 쓸 수 있는 야생전이고, @p slotCount 2 는 2:2 입니다(1 ~ `kMaxSlotCount` 로 자릅니다). */
        void start( const vector<MonsterInstance>& listPlayer, const vector<MonsterInstance>& listFoe, bool bWild, int32 slotCount = 1 );
        /** @brief 이번 라운드 행동을 정합니다. 쓸 수 없는 행동(시작 전, 없는 슬롯, 기절한 개체, 트레이너전의 볼)이면 false 를 반환합니다. */
        [[nodiscard]] bool setAction( int32 position, const MonsterAction& action );
        /** @brief 라운드를 처리합니다. 행동을 정하지 않은 쪽은 아무것도 하지 않습니다. `start` 전이거나 끝난 전투이면 아무 일도 없습니다. */
        void resolveRound();
        /** @brief 쓰러진 자리를 @p partyIndex 의 개체로 채웁니다(`needsSwitch` 가 true 일 때 호출합니다). */
        [[nodiscard]] bool switchFainted( int32 position, int32 partyIndex );
        void               pollEvents( vector<MonsterBattleEvent>& outListEvent );
        /**
         * @brief 양쪽(개체, 능력 변화, 정한 행동, 나선 개체, 교체 대기), 난수, 잡은 개체, 날씨, 도망 횟수, 결과, 야생 여부(리플렉션 상태 칸)와 턴 순서(손 본문)를 씁니다. 카탈로그와 상성표는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 모르는 종, 기술, 성격, 날씨이거나 값이 범위 밖이거나(쓸 수 없는 행동, 교체할 개체가 없는 교체 대기 등) 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

        /**
         * @brief 3, 4세대 포획 공식입니다. a = ⌊(3M − 2H) × 포획률 × 볼 / 3M⌋ × 상태(수면과 얼음은 2, 마비, 독, 화상은 1.5),
         *        b = ⌊(R − 1) × √√R / √√⌊R × 255 / a⌋⌋ 이고(R = 65536), 0..R−1 을 네 번 굴려 모두 b 미만이면 잡힙니다. 수치는 카탈로그의 @p rules 다(적은 값은 초기값).
         */
        static CaptureResult computeCapture( const MonsterBattleRules& rules, int32 maxHP, int32 hp, int32 catchRate, float32 ballMultiplier, MonsterStatus status, DeterministicRandom32& random );

        /**
         * @brief 기대 피해(난수 평균, 급소 없음, 명중률 곱)입니다. 트레이너 AI 가 씁니다.
         * @param attackerPosition 능력 변화를 반영할 자리(−1이면 변화 없음, 아직 나오지 않은 개체). @p defenderPosition 도 같다.
         */
        float32 computeExpectedDamage( int32 attackerPosition, const MonsterInstance& attacker, const hashed_string& moveID, int32 defenderPosition,
                                       const MonsterInstance& defender ) const;

        MatchResult                    getResult() const { return _result; }
        bool                           isWild() const { return _bWild == SW_TRUE; }
        int32                          getSlotCount() const { return _slotCount; }
        int32                          getActiveIndex( int32 position ) const { return _arrPosition[position]._activeIndex; }
        const MonsterInstance&         getActive( int32 position ) const;
        const vector<MonsterInstance>& getParty( int32 team ) const { return _arrTeam[team]._listMonster; }
        int32                          getStage( int32 position, MonsterStat stat ) const { return _arrPosition[position]._arrStage[static_cast<size_t>( stat )]; }
        bool                           needsSwitch( int32 position ) const { return _arrPosition[position]._bNeedsSwitch; }
        /** @brief 그 자리에 쓰러지지 않은 개체가 서 있으면 true 입니다. */
        bool isStanding( int32 position ) const;
        /** @brief 이 편에서 개체가 서 있는 자리의 수입니다. */
        int32 countStanding( int32 team ) const;
        /** @brief 이 편에서 쓰러진 자리를 채우기를 기다리는 첫 자리입니다. */
        optional<int32> findSwitchPosition( int32 team ) const;
        /** @brief 이 편에서 이번 라운드 행동을 아직 정하지 않은 첫 자리입니다. 2:2 는 자리마다 명령을 하나씩 받습니다. */
        optional<int32>        findCommandPosition( int32 team ) const;
        const MonsterInstance& getCaptured() const { return _captured; }
        /** @brief 잡아서 끝난 전투이면 true 입니다(결과는 Win). */
        bool isCaptured() const { return _captured._speciesID.empty() == false; }

        /** @brief 한 편의 파티입니다(리플렉션 상태 칸 `_arrTeam` 의 원소 — 개체의 카탈로그 검사는 전투의 손 본문이 본다). */
        REFLECT()
        struct TeamState
        {
            REFLECT_BODY();

            PROPERTY()
            vector<MonsterInstance> _listMonster{};
        };

        /** @brief 자리 하나의 상태입니다(리플렉션 상태 칸 `_arrPosition` 의 원소 — 나선 개체 · 교체 대기는 전투의 손 본문이 본다). */
        REFLECT()
        struct PositionState
        {
            REFLECT_BODY();

            PROPERTY( Min = MonsterBattle::kMinStage, Max = MonsterBattle::kMaxStage )
            int32 _arrStage[kMonsterStatCount]{ 0, 0, 0, 0, 0, 0 };
            PROPERTY()
            MonsterAction _action{};
            PROPERTY( Min = -1 )
            int32 _activeIndex{ constant::InvalidIndex::kInt32 }; ///< 파티 인덱스. 빈 자리는 `InvalidIndex`
            PROPERTY()
            bool _bNeedsSwitch{ false }; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
        };

    private:
        /** @brief 날씨를 설정합니다. @p turns 가 0 이하면 끝없이 지속되며(필드 날씨), id 가 비어 있으면 날씨를 없앱니다. 모르는 id 는 오류를 남기고 지금 날씨를 그대로 둡니다. */
        FUNCTION( TestCallable )
        void setWeather( const hashed_string& weatherID, int32 turns );
        /** @brief 피해 공식입니다. 단계마다 내림하고, 상성이 0이 아니면 최소 1 입니다. 수치는 카탈로그의 @p rules(`<Rules>`)다. */
        FUNCTION( TestCallable )
        static int32 computeDamage( const MonsterBattleRules& rules, const MonsterDamageInput& input );
        /** @brief 능력 변화 단계의 배율입니다. +n 은 (2+n)/2, −n 은 2/(2+n) 입니다. */
        FUNCTION( TestCallable )
        static float32 computeStageMultiplier( const MonsterBattleRules& rules, int32 stage );
        /** @brief 급소 단계의 확률 분모입니다(`MonsterBattleRules::_listCritDivisor`). 표를 넘는 단계는 1 입니다. */
        FUNCTION( TestCallable )
        static int32 computeCriticalDivisor( const MonsterBattleRules& rules, int32 critStage );
        /** @brief 공격 타입이 방어 개체에 주는 상성 배율입니다(복합 타입은 곱합니다). */
        FUNCTION( TestCallable )
        float32 computeTypeMultiplier( const hashed_string& moveType, const MonsterInstance& defender ) const;
        /** @brief 그 자리에 선 개체의 실효 스피드입니다(능력 변화와 마비 반영). */
        FUNCTION( TestCallable )
        float32 computeEffectiveSpeed( int32 position ) const;

    private:
        struct ActionOps; ///< 행동 종류(`MonsterActionType`)마다의 사용 조건 · 실행 줄(.cpp)

        /** @brief 카탈로그의 전투 규칙입니다. */
        const MonsterBattleRules& getRules() const;
        /** @brief 시작한 전투가 끝나지 않았는지입니다. 양쪽에 개체가 있어야 나선 개체를 쓸 수 있습니다(`start` 전에는 양쪽이 비어 있다). */
        [[nodiscard]] bool isInProgress() const;
        /** @brief 이 행동을 지금 쓸 수 있는지입니다. `setAction` 과 읽은 상태가 같은 규칙을 씁니다 — 읽은 슬롯이 범위 밖이면 라운드가 배열을 넘어 읽는다. */
        [[nodiscard]] bool canUseAction( int32 position, const MonsterAction& action ) const;
        /** @brief 읽은 한 자리의 나선 개체와 교체 대기가 맞는지입니다. */
        [[nodiscard]] bool isPositionStateValid( int32 position ) const;
        bool               isPositionUsed( int32 position ) const { return 0 <= position && position < kTeamCount * _slotCount; }
        MonsterInstance&   getActiveMutable( int32 position ) { return _arrTeam[computeTeam( position )]._listMonster[static_cast<size_t>( _arrPosition[position]._activeIndex )]; }
        void               pushEvent( MonsterBattleEvent::Type type, int32 position, int32 value = 0, const hashed_string& id = hashed_string{}, float32 multiplier = 1.0f );
        void               executeAction( int32 position );
        void               executeMove( int32 position, const MonsterAction& action );
        void               executeBall( float32 ballMultiplier );
        void               executeRun();
        void               switchTo( int32 position, int32 partyIndex );
        /** @brief 행동 전 상태이상(수면, 얼음, 마비)을 처리합니다. 행동할 수 있으면 true 를 반환합니다. */
        [[nodiscard]] bool resolveStatusBeforeAct( int32 position );
        void               applyStatus( int32 targetPosition, MonsterStatus status );
        void               applyStatChange( int32 targetPosition, MonsterStat stat, int32 stages );
        void               applyDamage( int32 position, int32 amount, MonsterBattleEvent::Type type, const hashed_string& id, float32 multiplier = 1.0f );
        /** @brief 개체의 특성 · 지닌 물건 가운데 @p effect 이고 타입이 @p type 에 맞는(타입이 빈 것은 모두) 첫 정의입니다. 없으면 nullptr 입니다. */
        const MonsterTraitDef* findActiveTrait( const MonsterInstance& monster, MonsterTraitEffect effect, const hashed_string& type ) const;
        /** @brief 특성을 반영한 기술 위력입니다. 실제 피해와 AI 의 기대 피해가 함께 씁니다. */
        int32           computePower( const MonsterInstance& attacker, const MonsterMoveDef& move ) const;
        void            applyEnterTrait( int32 position );
        void            healByTrait( int32 position, const MonsterTraitDef& trait );
        void            handleFaint( int32 position );
        void            awardXP( int32 position, const MonsterInstance& defeated );
        void            applyEndOfRound();
        int32           computeStatWithStage( int32 position, const MonsterInstance& monster, MonsterStat stat, bool bCritical, bool bAttacker ) const;
        float32         computeWeatherMultiplier( const hashed_string& moveType ) const;
        optional<int32> findFirstUsable( int32 team ) const;
        /** @brief @p partyIndex 가 팀 안의 쓰러지지 않았고 어느 자리에도 서 있지 않은 개체인지입니다(교체 대상 검사). */
        bool  isSwitchTarget( int32 team, int32 partyIndex ) const;
        int32 countSwitchTargets( int32 team ) const;

    private:
        PROPERTY( RuntimeState )
        TeamState _arrTeam[kTeamCount]{};
        PROPERTY( RuntimeState )
        PositionState _arrPosition[kPositionCount]{};
        PROPERTY( NoSave )
        NotificationBuffer<MonsterBattleEvent> _eventBuffer;
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState, Min = 1, Max = MonsterBattle::kMaxSlotCount )
        int32 _slotCount{ 1 };
        PROPERTY( RuntimeState )
        MonsterInstance _captured{};
        PROPERTY( RuntimeState )
        hashed_string                  _weatherID{};
        const MonsterCollectorCatalog* _pCatalog;
        const ElementChart*            _pChart;
        PROPERTY( RuntimeState )
        int32 _weatherTurns{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _escapeAttempts{ 0 };
        PROPERTY( RuntimeState )
        TurnOrder _turnOrder{};
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
        PROPERTY( RuntimeState )
        uint8 _bWild : 1;
    };
} // namespace sw
