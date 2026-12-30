/**
 * @file LaneBattleMatch.h
 * @brief 공격로 대전(MOBA) 한 판의 규칙입니다. 밴픽 → 전투(웨이브 · 포탑 · 정글 · 본진), 챔피언 성장 · 상점 · 시야 · 부활 · 귀환 · 봇을 고정 걸음으로 흘립니다.
 * @details 입력은 `LaneCommand` 하나뿐이고 판이 검사합니다(서버 정본). 받은 명령은 걸음 번호와 함께 기록하므로, 같은 씨앗 · 같은 기록을 다시 흘리면
 *          같은 판이 됩니다(결정적 시뮬레이션 · 리플레이 · 상태 저장). 화면과 몸은 게임이 맡습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/FogOfWar.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Match/DraftState.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 유닛의 종류입니다. */
    ENUM()
    enum class LaneUnitType : uint8
    {
        Champion = 0,
        Minion,
        Turret,
        Nexus,
        Monster,
        Ward,
    };

    /** @brief 명령의 종류입니다. 값은 `LaneCommandInfo` 의 칸 차례(몸, 챔피언, 아이템)입니다. */
    ENUM( Data = "LaneCommandInfo" )
    enum class LaneCommandType : uint8
    {
        Draft      ENUMERATOR( Data = { false, true, false } ) = 0, ///< `_id` 를 금지하거나 고른다
        DraftSwap  ENUMERATOR( Data = { false, false, false } ),    ///< 같은 팀 자리 `_slot` 과 `_value` 를 바꾼다
        Move       ENUMERATOR( Data = { true, false, false } ),     ///< `_point` 로 걷는다
        Attack     ENUMERATOR( Data = { true, false, false } ),     ///< 유닛 `_value` 를 친다
        Cast       ENUMERATOR( Data = { true, false, false } ),     ///< 어빌리티 `_slot`(0~3 QWER, 4 소환 주문, 5 와드)을 `_point` · 유닛 `_value` 에 쓴다
        LearnSkill ENUMERATOR( Data = { false, false, false } ),
        Buy        ENUMERATOR( Data = { false, false, true } ), ///< 아이템 `_id`
        Sell       ENUMERATOR( Data = { false, false, true } ),
        Recall     ENUMERATOR( Data = { true, false, false } ),
        SetBot     ENUMERATOR( Data = { false, false, false } ), ///< `_value` 1 이면 이 챔피언을 봇이 몬다
        Guard      ENUMERATOR( Data = { true, false, false } ),  ///< 가드 · 패리(`<Defense>`). 판정은 판(서버)이 한다
        Count,
    };

    /** @brief 명령 종류 하나의 성질입니다. 종류가 하는 일은 `LaneBattleMatch::apply` 에 있다. */
    struct SW_KIT_API LaneCommandInfo
    {
        bool _bUsesBody{ false };      ///< 몸을 쓰는 명령이다(굳은 동안에는 받지 않는다)
        bool _bNamesChampion{ false }; ///< `_id` 가 챔피언이다(전송은 카탈로그 번호로 보낸다)
        bool _bNamesItem{ false };     ///< `_id` 가 아이템이다

        static const LaneCommandInfo& get( LaneCommandType type );
    };

    /** @brief 챔피언 하나가 내는 명령입니다. */
    struct LaneCommand
    {
        LaneCommandType _type{ LaneCommandType::Move };
        int32           _champion{ 0 }; ///< 챔피언 번호(팀 0 이 앞)
        int32           _slot{ 0 };
        int32           _value{ 0 };
        float2          _point{};
        hashed_string   _id{};
        uint32          _step{ 0 }; ///< 판이 받으며 적는다
    };

    /** @brief "없음"을 뜻하는 유닛 · 챔피언 · 배치 번호입니다. */
    inline constexpr int32 kNoLaneIndex = -1;

    /** @brief 판 위의 유닛 하나입니다. */
    struct LaneUnit
    {
        float2       _position{};
        float2       _home{}; ///< 몬스터의 자리
        float32      _health{ 0.0f };
        float32      _maxHealth{ 0.0f };
        Duration     _attackCooldown{};
        float32      _lifetime{ 0.0f };       ///< 와드의 남은 시간
        int32        _team{ 0 };              ///< 0 · 1, 몬스터는 2
        int32        _target{ kNoLaneIndex }; ///< 치는 유닛
        int32        _place{ kNoLaneIndex };  ///< 배치 줄(포탑 · 본진 · 캠프)
        int32        _lane{ kNoLaneIndex };   ///< 미니언의 공격로
        int32        _pathIndex{ 0 };         ///< 미니언이 가는 공격로 점
        int32        _champion{ kNoLaneIndex };
        LaneUnitType _type{ LaneUnitType::Minion };

        const LaneUnitDef* _pDef{ nullptr }; ///< 챔피언이 아닌 유닛의 수치(카탈로그가 갖는다)

        bool isAlive() const { return _health > 0.0f; }
    };

    /** @brief 챔피언의 성장 · 지갑 · 입력 상태입니다. 몸은 `getUnit( _unit )` 입니다. */
    struct LaneChampion
    {
        static constexpr int32   kCooldownSlots = 6;  ///< QWER · 소환 주문 · 와드
        static constexpr int32   kSkillSlots    = 4;  ///< QWER
        static constexpr int32   kMaxChampions  = 10; ///< 팀 5 명까지(`teamSize` 의 상한)
        static constexpr float32 kNeverTime     = -100.0f;

        const LaneChampionDef* _pDef{ nullptr };
        ItemStackList          _items{};
        float2                 _destination{};
        Duration               _cooldown[kCooldownSlots]{};
        float32                _respawn{ 0.0f };
        float32                _recall{ 0.0f }; ///< 귀환까지 남은 시간(0 이면 귀환 중이 아니다)
        float32                _gold{ 0.0f };
        float32                _lastDamaged[kMaxChampions]{}; ///< 챔피언마다 마지막으로 피해를 받은 시각(도움 판정)
        float32                _aggro{ kNeverTime };          ///< 마지막으로 적 챔피언을 친 시각(포탑 어그로)
        int32                  _rank[kSkillSlots]{};
        int32                  _unit{ kNoLaneIndex };
        int32                  _team{ 0 };
        LevelProgress          _progress{};
        DefenseState           _defense{};
        float32                _guard{ 0.0f }; ///< 가드를 더 유지하는 시간(0 이면 가드 중이 아니다)
        float32                _stun{ 0.0f };  ///< 패리당해 굳은 남은 시간
        Duration               _guardCooldown{};
        int32                  _parryCount{ 0 };
        int32                  _kills{ 0 };
        int32                  _deaths{ 0 };
        int32                  _assists{ 0 };
        int32                  _lastHits{ 0 };
        int32                  _streak{ 0 }; ///< 죽지 않고 이어 간 처치 수(현상금)
        bool                   _bMoving{ false };
        bool                   _bBot{ true };
    };

    /** @brief 판의 단계입니다. */
    ENUM()
    enum class LanePhase : uint8
    {
        Draft = 0,
        Battle,
        Ended,
    };

    /**
     * @class LaneBattleMatch
     * @brief 판 하나입니다. 카탈로그는 빌려 쓰며 판보다 오래 살아야 합니다.
     */
    class SW_KIT_API LaneBattleMatch
    {
    public:
        /** @brief 어빌리티가 바닥에 닿는 자리입니다. 판정과 범위 표시가 같은 값을 씁니다. */
        struct AreaFootprint
        {
            AreaShape _shape{};
            float2    _center{};
            float2    _forward{ 0.0f, 1.0f }; ///< 모양의 앞(+Z)이 향하는 쪽
        };

        static constexpr float32 kStep      = 0.05f;
        static constexpr float32 kCellSize  = 2.0f; ///< 안개 격자 한 칸(m)
        static constexpr int32   kMaxSkill  = 5;
        static constexpr int32   kMaxItems  = 6;
        static constexpr int32   kNoWinner  = -1;
        static constexpr int32   kTeamCount = 2;
        static constexpr int32   kCastSpell = 4;
        static constexpr int32   kCastWard  = 5;

        /** @brief 카탈로그와 씨앗으로 밴픽부터 엽니다. 밴픽 규칙이 틀리면 false 입니다. */
        [[nodiscard]] bool initialize( const LaneBattleCatalog& catalog, uint32 seed );
        /** @brief 연 판을 같은 카탈로그 · 씨앗으로 처음부터 다시 엽니다. 명령 기록과 걸음도 비웁니다. */
        [[nodiscard]] bool restart() { return initialize( *_pCatalog, _seed ); }
        /** @brief 고정 걸음 하나를 흘립니다. */
        void step();
        /** @brief 같은 씨앗으로 다시 열어 기록한 명령을 그 걸음에 넣으며 @p stepCount 걸음까지 흘립니다(리플레이 · 상태 읽기). 명령이 거절되면 false 입니다. */
        [[nodiscard]] bool replay( const LaneBattleCatalog& catalog, uint32 seed, const vector<LaneCommand>& listCommand, uint32 stepCount );
        /** @brief 명령을 검사해 적용하고, 받았으면 기록합니다. 지금 할 수 없는 명령이면 false 입니다. */
        [[nodiscard]] bool submit( const LaneCommand& command );

        const LaneBattleCatalog*    getCatalog() const { return _pCatalog; }
        LanePhase                   getPhase() const { return _phase; }
        const DraftState&           getDraft() const { return _draft; }
        int32                       getWinner() const { return _winner; }
        uint32                      getStepCount() const { return _stepCount; }
        uint32                      getSeed() const { return _seed; }
        const vector<LaneUnit>&     getUnits() const { return _listUnit; }
        const vector<LaneChampion>& getChampions() const { return _listChampion; }
        const vector<LaneCommand>&  getCommandLog() const { return _listLog; }
        /** @brief 어빌리티 @p ability 를 @p origin 에서 @p point 로 겨눌 때의 바닥 모양입니다(피해 판정 · 범위 표시 공용). */
        static AreaFootprint makeFootprint( const LaneAbilityDef& ability, const float2& origin, const float2& point );
        /** @brief 지점 겨눔이 사거리 밖이면 같은 방향의 사거리 끝으로 당깁니다. 판은 사거리 밖의 지점을 거절하므로 조작 쪽이 먼저 당깁니다. */
        static float2 clampCastPoint( const LaneAbilityDef& ability, const float2& origin, const float2& point );
        /** @brief 팀 @p team 이 유닛 @p unit 을 보고 있으면 true 입니다(안개 · 수풀 · 와드). */
        bool isVisible( int32 team, int32 unit ) const;
        /** @brief 챔피언 @p champion 이 아이템 @p item 을 살 때 치를 값입니다(가진 재료만큼 싸다). 없는 아이템이면 -1 입니다. */
        int32 computePrice( int32 champion, const hashed_string& item ) const;
        /** @brief 판 상태의 해시입니다. 리플레이가 같은 판인지 견줍니다. */
        uint64 computeStateHash() const;
        /** @brief 챔피언 @p champion 의 어빌리티 칸 @p slot 의 정의입니다. 없으면 nullptr 입니다. */
        const LaneAbilityDef* findAbility( int32 champion, int32 slot ) const;

        // 개발 명령(`lanebattle.*`)이 판을 정해진 모양으로 세우는 입구다. 명령 기록에 남지 않으므로 쓴 판은 리플레이 · 저장 복원과 맞지 않는다.
        /** @brief 모든 봇을 세우고(걷기 · 공격 대상도 비운다) 다음 미니언 웨이브를 막습니다. 전투 중이 아니면 false 입니다. */
        [[nodiscard]] bool holdBots();
        /** @brief 다음 걸음에 양 팀의 미니언 웨이브를 하나 냅니다. 그 뒤 웨이브는 다시 막힙니다. */
        [[nodiscard]] bool spawnWave();
        /** @brief 살아 있는 유닛 @p unit 을 @p position 에 세우고 시야를 다시 칠합니다. 건물이거나 판 밖이면 false 입니다. */
        [[nodiscard]] bool placeUnit( int32 unit, const float2& position );
        /** @brief 유닛 @p attacker 가 @p target 에 준 피해로 적용합니다(가드 · 처치 보상 · 포탑 어그로가 그대로 돈다). 칠 수 없는 대상이면 false 입니다. */
        [[nodiscard]] bool applyDamage( int32 target, float32 amount, int32 attacker );
        /** @brief 챔피언 @p champion 의 골드를 @p gold 로 맞춥니다. */
        [[nodiscard]] bool setGold( int32 champion, int32 gold );

    private:
        [[nodiscard]] bool apply( const LaneCommand& command );
        [[nodiscard]] bool applyCast( LaneChampion& champion, const LaneCommand& command );
        void               startBattle();
        int32              addUnit( const LaneUnit& unit );
        /** @brief 유닛을 세웁니다. @p def 는 카탈로그에 있는 이름입니다(카탈로그 읽기가 캠프의 모르는 이름을 거른다). */
        int32   spawnUnit( LaneUnitType type, const hashed_string& def, int32 team, const float2& position );
        float2  findSpawn( int32 team ) const;
        float32 computeAttack( const LaneUnit& unit ) const;
        float32 computeMaxHealth( const LaneChampion& champion ) const;
        void    stepDraft();
        void    stepChampion( int32 index );
        void    stepBot( int32 index );
        void    stepUnit( int32 index );
        void    stepWaves();
        void    moveToward( LaneUnit& unit, const float2& goal, float32 speed );
        /** @brief 사거리 안이면 때리고, 아니면 @p bChase 일 때 다가갑니다. */
        void attackOrChase( int32 attacker, int32 target, bool bChase );
        void damage( int32 target, float32 amount, int32 attacker );
        /** @brief 가드 중인 @p victim 이 받는 피해를 방어 판정(`DefenseState`)으로 줄입니다. 패리하면 @p attacker 가 굳고 0 입니다. */
        float32 resolveGuard( LaneChampion& victim, int32 attacker, float32 amount );
        void    kill( int32 target, int32 attacker );
        void    addExperience( LaneChampion& champion, int32 amount );
        int32   findNearestEnemy( int32 unit, float32 range, bool bNeedSight ) const;
        bool    canDamage( int32 attackerTeam, int32 target ) const;
        bool    isUnitID( int32 unit ) const { return 0 <= unit && unit < static_cast<int32>( _listUnit.size() ); }
        void    rebuildVision();
        int2    computeCell( const float2& position ) const;
        int32   findBrush( const float2& position ) const;
        /** @brief 챔피언 최대 체력을 다시 셉니다. 살아 있으면 오른 만큼 채우고 내리면 자릅니다. */
        void    refreshMaxHealth( const LaneChampion& champion );
        float32 getTime() const { return static_cast<float32>( _stepCount ) * kStep; }

    private:
        /** @brief 공격로 하나입니다. 점은 팀 0 쪽부터입니다. */
        struct Lane
        {
            hashed_string  _id{};
            vector<float2> _listPoint{};
        };

        vector<LaneUnit>         _listUnit{};
        vector<LaneChampion>     _listChampion{};
        vector<LaneCommand>      _listLog{};
        vector<Lane>             _listLane{};      ///< 배치 줄에 나온 차례(`initialize` 가 카탈로그에서 모은다)
        vector<float32>          _listCampTimer{}; ///< 배치 줄마다 몬스터가 다시 나오기까지
        vector<uint8>            _listCampAlive{}; ///< 배치 줄마다 몬스터가 서 있다
        DraftState               _draft{};
        ExperienceCurve          _experienceCurve{};
        FogOfWar                 _vision{};
        const LaneBattleCatalog* _pCatalog{ nullptr };
        DeterministicRandom32    _random{};
        float32                  _waveTimer{ 0.0f };
        uint32                   _seed{ 1 };
        uint32                   _stepCount{ 0 };
        int32                    _winner{ kNoWinner };
        LanePhase                _phase{ LanePhase::Draft };
        bool                     _bWaveHeld{ false }; ///< 개발 명령이 웨이브를 막았다
    };
} // namespace sw
