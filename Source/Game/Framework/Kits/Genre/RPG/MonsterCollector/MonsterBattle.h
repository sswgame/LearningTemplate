/**
 * @file MonsterBattle.h
 * @brief 몬스터 1:1 라운드 전투입니다. 우선도, 스피드 순서로 행동하고(기반 TurnOrder 라운드제), 피해 공식(레벨, 공격과 방어, 위력, 자속 1.5, 상성, 급소, 난수 0.85~1),
 *        명중, 상태이상(독, 맹독, 화상, 마비, 수면, 얼음), 능력 변화 단계(−6..+6), 날씨, 교체, 포획(흔들림), 도망, 경험치와 노력치 지급을 다룹니다.
 * @details 모든 난수는 시드 하나로 만든 `GameRandom` 에서 나온다. 시드와 명령이 같으면 같은 전투가 된다(리플레이, 테스트, 넷 턴 릴레이).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterInstance.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ElementChart;

    /** @brief 한 라운드의 행동 종류입니다. */
    ENUM()
    enum class MonsterActionKind : uint8
    {
        None = 0,
        Move,   ///< `_index` 는 기술 슬롯
        Switch, ///< `_index` 는 파티 인덱스
        Ball,   ///< 야생전에서만 쓸 수 있고 `_ballMultiplier` 가 볼 배율이다
        Run     ///< 야생전에서만 쓸 수 있다
    };

    /** @brief 한 라운드의 행동입니다. 전투 편의 상태 칸(`MonsterBattle::TeamState::_action`)으로 실린다. */
    REFLECT()
    struct MonsterAction
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _ballMultiplier{ 1.0f };
        PROPERTY()
        int32 _index{ 0 };
        PROPERTY()
        MonsterActionKind _kind{ MonsterActionKind::None };

        static MonsterAction makeMove( int32 slot ) { return MonsterAction{ 1.0f, slot, MonsterActionKind::Move }; }
        static MonsterAction makeSwitch( int32 partyIndex ) { return MonsterAction{ 1.0f, partyIndex, MonsterActionKind::Switch }; }
        static MonsterAction makeBall( float32 ballMultiplier ) { return MonsterAction{ ballMultiplier, 0, MonsterActionKind::Ball }; }
        static MonsterAction makeRun() { return MonsterAction{ 1.0f, 0, MonsterActionKind::Run }; }
    };
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
    /** @brief 포획 판정 결과입니다. */
    struct MonsterCaptureResult
    {
        int32 _catchValue{ 0 };  ///< 보정 포획률 a(255 이상이면 반드시 잡힌다)
        int32 _shakeChance{ 0 }; ///< 흔들림 한 번의 기준 b(0..65535 와 비교한다)
        int32 _shakes{ 0 };      ///< 흔들린 횟수(0..3, 화면 연출에 쓴다)
        bool  _bCaught{ false };
    };
} // namespace sw

namespace sw
{
    /** @brief `MonsterBattleEvent` 의 종류입니다(`MonsterBattleEvent::Kind`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class MonsterBattleEventKind : uint8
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
        Count
    };

    /** @brief 전투에서 일어난 일입니다. */
    struct MonsterBattleEvent
    {
        using Kind = MonsterBattleEventKind; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `MonsterBattleEventKind` 이다
        hashed_string _id{};                 ///< 기술, 종, 날씨의 id
        float32       _multiplier{ 1.0f };
        int32         _team{ 0 };
        int32         _value{ 0 };
        Kind          _kind{ Kind::MoveUsed };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MonsterBattle
     * @brief 두 편(0은 플레이어, 1은 상대)의 파티를 복사해서 가지고 싸웁니다. 전투가 끝나면 `getParty` 로 HP, PP, 경험치를 돌려받습니다.
     * @details 한 라운드는 양쪽이 `setAction` 을 호출한 뒤 `resolveRound` 를 호출하는 순서다. 교체, 볼, 도망은 기술보다 먼저 처리하고(우선도 +7), 기술끼리는 우선도, 스피드(능력 변화와 마비 반영), 시드 난수 순으로 정한다.
     *          쓰러진 개체의 남은 행동은 버린다. 라운드 끝에 날씨 피해, 상태이상 피해, 날씨 턴 감소 순서로 처리한다.
     */
    REFLECT()
    class SW_KIT_API MonsterBattle
    {
    public:
        REFLECT_BODY();

        // 두 편은 판의 int32 팀 번호다(`TeamAttitude.h`, 언리얼 Lyra 의 int32 TeamId 자리). 편마다 칸이 있어 팀 없음은 받지 않는다.
        static constexpr int32 kPlayerTeam      = 0;
        static constexpr int32 kFoeTeam         = 1;
        static constexpr int32 kTeamCount       = 2;
        static constexpr int32 kMinStage        = -6;
        static constexpr int32 kMaxStage        = 6;
        static constexpr int32 kNonMovePriority = 7;  ///< 교체, 볼, 도망의 우선도
        static constexpr int32 kEndlessWeather  = -1; ///< 끝나지 않는 날씨의 남은 턴(`getWeatherTurns`)

        MonsterBattle();

        /** @brief 카탈로그와 상성표를 빌립니다(이 전투보다 오래 살아야 합니다). */
        void initialize( const MonsterCollectorCatalog& catalog, const ElementChart& chart, uint32 seed );
        /** @brief 양쪽 파티로 전투를 시작합니다. 맨 앞의 싸울 수 있는 개체가 나섭니다. @p bWild 가 true 면 볼과 도망을 쓸 수 있는 야생전입니다. */
        void start( const vector<MonsterInstance>& listPlayer, const vector<MonsterInstance>& listFoe, bool bWild );
        /** @brief 날씨를 설정합니다. @p turns 가 0 이하면 끝없이 지속되며(필드 날씨), id 가 비어 있으면 날씨를 없앱니다. 모르는 id 는 오류를 남기고 지금 날씨를 그대로 둡니다. */
        void setWeather( const hashed_string& weatherID, int32 turns );
        /** @brief 이번 라운드 행동을 정합니다. 쓸 수 없는 행동(시작 전, 없는 슬롯, 기절한 개체, 트레이너전의 볼)이면 false 를 반환합니다. */
        [[nodiscard]] bool setAction( int32 team, const MonsterAction& action );
        /** @brief 라운드를 처리합니다. 행동을 정하지 않은 쪽은 아무것도 하지 않습니다. `start` 전이거나 끝난 전투이면 아무 일도 없습니다. */
        void resolveRound();
        /** @brief 쓰러진 자리를 @p partyIndex 의 개체로 채웁니다(`needsSwitch` 가 true 일 때 호출합니다). */
        [[nodiscard]] bool switchFainted( int32 team, int32 partyIndex );
        void               pollEvents( vector<MonsterBattleEvent>& outListEvent );
        /**
         * @brief 양쪽(개체, 능력 변화, 정한 행동, 나선 개체, 교체 대기), 난수, 잡은 개체, 날씨, 도망 횟수, 결과, 야생 여부(리플렉션 상태 칸)와 턴 순서(손 본문)를 씁니다. 카탈로그와 상성표는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 모르는 종, 기술, 성격, 날씨이거나 값이 범위 밖이거나(쓸 수 없는 행동, 교체할 개체가 없는 교체 대기 등) 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 피해 공식입니다. 단계마다 내림하고, 상성이 0이 아니면 최소 1 입니다. 수치는 카탈로그의 @p rules(`<Rules>`)다. */
        static int32 computeDamage( const MonsterBattleRules& rules, const MonsterDamageInput& input );
        /**
         * @brief 3, 4세대 포획 공식입니다. a = ⌊(3M − 2H) × 포획률 × 볼 / 3M⌋ × 상태(수면과 얼음은 2, 마비, 독, 화상은 1.5),
         *        b = ⌊(R − 1) × √√R / √√⌊R × 255 / a⌋⌋ 이고(R = 65536), 0..R−1 을 네 번 굴려 모두 b 미만이면 잡힙니다. 수치는 카탈로그의 @p rules 다(적은 값은 초기값).
         */
        static MonsterCaptureResult computeCapture( const MonsterBattleRules& rules, int32 maxHP, int32 hp, int32 catchRate, float32 ballMultiplier, MonsterStatus status, GameRandom& random );
        /** @brief 능력 변화 단계의 배율입니다. +n 은 (2+n)/2, −n 은 2/(2+n) 입니다. */
        static float32 computeStageMultiplier( const MonsterBattleRules& rules, int32 stage );
        /** @brief 급소 단계의 확률 분모입니다(`MonsterBattleRules::_listCritDivisor`). 표를 넘는 단계는 1 입니다. */
        static int32 computeCriticalDivisor( const MonsterBattleRules& rules, int32 critStage );

        /** @brief 공격 타입이 방어 개체에 주는 상성 배율입니다(복합 타입은 곱합니다). */
        float32 computeTypeMultiplier( const hashed_string& moveType, const MonsterInstance& defender ) const;
        /**
         * @brief 기대 피해(난수 평균, 급소 없음, 명중률 곱)입니다. 트레이너 AI 가 씁니다.
         * @param attackerTeam 능력 변화를 반영할 편(−1이면 변화 없음, 아직 나오지 않은 개체). @p defenderTeam 도 같다.
         */
        float32 computeExpectedDamage( int32 attackerTeam, const MonsterInstance& attacker, const hashed_string& moveID, int32 defenderTeam,
                                       const MonsterInstance& defender ) const;
        /** @brief 지금 나선 개체의 실효 스피드입니다(능력 변화와 마비 반영). */
        float32 computeEffectiveSpeed( int32 team ) const;

        MatchResult                    getResult() const { return _result; }
        bool                           isWild() const { return _bWild; }
        int32                          getRound() const { return _turnOrder.getRound(); }
        int32                          getActiveIndex( int32 team ) const { return _arrTeam[team]._activeIndex; }
        const MonsterInstance&         getActive( int32 team ) const;
        const vector<MonsterInstance>& getParty( int32 team ) const { return _arrTeam[team]._listMonster; }
        int32                          getStage( int32 team, MonsterStat stat ) const { return _arrTeam[team]._arrStage[static_cast<size_t>( stat )]; }
        bool                           needsSwitch( int32 team ) const { return _arrTeam[team]._bNeedsSwitch; }
        const hashed_string&           getWeather() const { return _weatherID; }
        int32                          getWeatherTurns() const { return _weatherTurns; }
        const MonsterInstance&         getCaptured() const { return _captured; }
        /** @brief 잡아서 끝난 전투이면 true 입니다(결과는 Win). */
        bool                           isCaptured() const { return _captured._speciesID.empty() == false; }
        const MonsterCollectorCatalog* getCatalog() const { return _pCatalog; }
        const ElementChart*            getChart() const { return _pChart; }

        /** @brief 한 편의 상태입니다(리플렉션 상태 칸 `_arrTeam` 의 원소 — 개체의 카탈로그 검사와 나선 개체 · 교체 대기는 전투의 손 본문이 본다). */
        REFLECT()
        struct TeamState
        {
            REFLECT_BODY();

            PROPERTY()
            vector<MonsterInstance> _listMonster{};
            PROPERTY( Min = MonsterBattle::kMinStage, Max = MonsterBattle::kMaxStage )
            int32 _arrStage[kMonsterStatCount]{ 0, 0, 0, 0, 0, 0 };
            PROPERTY()
            MonsterAction _action{};
            PROPERTY()
            int32 _activeIndex{ 0 };
            PROPERTY()
            bool _bNeedsSwitch{ false }; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
        };

    private:
        /** @brief 카탈로그의 전투 규칙입니다. 카탈로그를 빌리기 전이면 초기값입니다. */
        const MonsterBattleRules& getRules() const;
        /** @brief 시작한 전투가 끝나지 않았는지입니다. 양쪽에 개체가 있어야 나선 개체를 쓸 수 있습니다(`start` 전에는 양쪽이 비어 있다). */
        [[nodiscard]] bool isInProgress() const;
        /** @brief 이 행동을 지금 쓸 수 있는지입니다. `setAction` 과 읽은 상태가 같은 규칙을 씁니다 — 읽은 슬롯이 범위 밖이면 라운드가 배열을 넘어 읽는다. */
        [[nodiscard]] bool canUseAction( int32 team, const MonsterAction& action ) const;
        /** @brief 읽은 한 편의 나선 개체와 교체 대기가 맞는지입니다. */
        [[nodiscard]] bool isTeamStateValid( int32 team ) const;
        MonsterInstance&   getActiveMutable( int32 team ) { return _arrTeam[team]._listMonster[static_cast<size_t>( _arrTeam[team]._activeIndex )]; }
        void               pushEvent( MonsterBattleEvent::Kind kind, int32 team, int32 value = 0, const hashed_string& id = hashed_string{}, float32 multiplier = 1.0f );
        void               executeAction( int32 team );
        void               executeMove( int32 team, int32 slot );
        void               executeBall( float32 ballMultiplier );
        void               executeRun();
        void               switchTo( int32 team, int32 partyIndex );
        /** @brief 행동 전 상태이상(수면, 얼음, 마비)을 처리합니다. 행동할 수 있으면 true 를 반환합니다. */
        [[nodiscard]] bool resolveStatusBeforeAct( int32 team );
        void               applyStatus( int32 targetTeam, MonsterStatus status );
        void               applyStatChange( int32 targetTeam, MonsterStat stat, int32 stages );
        void               applyDamage( int32 team, int32 amount, MonsterBattleEvent::Kind kind, const hashed_string& id );
        void               handleFaint( int32 team );
        void               awardExp( const MonsterInstance& defeated );
        void               applyEndOfRound();
        int32              computeStatWithStage( int32 team, const MonsterInstance& monster, MonsterStat stat, bool bCritical, bool bAttacker ) const;
        float32            computeWeatherMultiplier( const hashed_string& moveType ) const;
        optional<int32>    findFirstUsable( int32 team ) const;
        void               setResult( MatchResult result );

    private:
        PROPERTY( RuntimeState )
        TeamState    _arrTeam[kTeamCount]{};
        SW_TRANSIENT NotificationBuffer<MonsterBattleEvent> _eventBuffer;
        SW_CODEC_STATE TurnOrder                            _turnOrder; ///< 칸 사이 손 검사가 있는 반사 형식이라 손 본문이 싣는다
        PROPERTY( RuntimeState )
        GameRandom _random{};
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
        MatchResult _result{ MatchResult::Ongoing };
        PROPERTY( RuntimeState )
        bool _bWild{ SW_FALSE }; ///< NOLINT(sw-bool-flag): 참조(`bool&`)로 넘긴다
    };
} // namespace sw
