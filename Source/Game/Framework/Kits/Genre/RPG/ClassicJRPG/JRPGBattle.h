/**
 * @file JRPGBattle.h
 * @brief 클래식 JRPG 전투입니다. 라운드제 턴 순서(기반 TurnOrder), 명령 선택과 실행, 타이밍 공격과 타이밍 방어(기반 TimingJudge, 씨 오브 스타즈),
 *        적 시전과 잠금(lock) 깨기, 콤보 포인트 합동기, 방어, 도망 확률, 무협 옵션(내공과 초식 숙련), 승리 보상 분배를 다룹니다.
 * @details 모든 난수는 시드 하나로 만든 `DeterministicRandom32` 이 만든다. 시드, 명령, 타이밍 입력이 같으면 같은 전투가 된다.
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

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"
#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"
#include "Game/Framework/Runtime/World/Encounter/StepEncounterCounter.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /**
     * @class JRPGRandomEncounter
     * @brief 걸음을 세어 조우를 정합니다. 시드와 걸음이 같으면 같은 걸음에서 같은 무리를 만납니다.
     * @details 지역이 `stepsMax` 를 적었으면 걸은 거리로 정하고(`StepEncounterMode::Range`), 아니면 걸음마다 `rate` 확률이다(`Chance`).
     */
    REFLECT( DevReflect )
    class SW_KIT_API JRPGRandomEncounter
    {
    public:
        REFLECT_BODY( DevReflect );

        static constexpr int32 kNoEncounterYet = StepEncounterCounter::kNoEncounterYet;

        /** @brief 카탈로그를 빌려(걷는 쪽보다 오래 살아야 합니다) 시드로 시작합니다. 카탈로그 없는 걸음이 형식으로 없으므로 기본 생성자가 없다. */
        JRPGRandomEncounter( const JRPGCatalog& catalog, uint32 seed );

        /** @brief @p areaID 에서 한 걸음 걷습니다. 조우하면 그 무리를 반환하고, 아니면 nullptr 을 반환합니다(모르는 지역이나 무리가 없는 지역도 nullptr 입니다). */
        const JRPGEncounterGroup* step( const hashed_string& areaID );
        /** @brief 유예를 처음부터 다시 셉니다(마을에서 나왔을 때나 성수를 썼을 때 호출합니다). */
        void restartGrace() { _counter.markEncounter(); }
        /**
         * @brief 난수, 조우 뒤 걸음, 총 걸음을 씁니다. 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        DeterministicRandom32 _random;
        const JRPGCatalog*    _pCatalog;
        uint32                _seed; ///< 걸은 거리 조우가 걸음 수를 뽑는 씨앗. 주인이 같은 씨앗으로 다시 만들므로 싣지 않는다
        PROPERTY( NoSave )
        StepEncounterCounter _counter; ///< 기반 걸음 조우 셈(판정은 `StepEncounterCounter::roll`). 테스트가 반사 칸으로 읽는다
    };

    class Archive;
    class ElementChart;
    class JRPGCatalog;
    class JRPGParty;
    class TimingJudge;

    /** @brief 멤버 명령 종류입니다. */
    ENUM()
    enum class JRPGCommandType : uint8
    {
        None = 0,
        Attack, ///< `_target` 은 적 인덱스
        Spell,  ///< `_id` 는 주문, 특기, 초식이고 `_target` 은 적 인덱스(피해) 또는 멤버 인덱스(회복과 부활)
        Combo,  ///< `_id` 는 합동기이며 참여 멤버의 이번 라운드 행동을 함께 쓴다
        Defend, ///< 먼저 움직이고 이번 라운드에 받는 피해를 줄인다
        Shot,   ///< 부스트 점수 1 을 써 `_target` 적을 조준 사격한다. 조준 타이밍이 맞으면 급소다
    };

    /** @brief 멤버 하나의 이번 라운드 명령입니다. */
    REFLECT()
    struct JRPGCommand
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        int32 _target{ 0 };
        PROPERTY()
        JRPGCommandType _type{ JRPGCommandType::None };
        PROPERTY( Min = 0 )
        int32 _boost{ 0 }; ///< 이번 행동에 쓰는 부스트 점수(기본 공격은 타수, 피해 주문은 위력이 는다)

        static JRPGCommand makeAttack( int32 enemyIndex ) { return JRPGCommand{ hashed_string{}, enemyIndex, JRPGCommandType::Attack }; }
        static JRPGCommand makeSpell( const hashed_string& spellID, int32 target ) { return JRPGCommand{ spellID, target, JRPGCommandType::Spell }; }
        static JRPGCommand makeCombo( const hashed_string& comboID, int32 enemyIndex ) { return JRPGCommand{ comboID, enemyIndex, JRPGCommandType::Combo }; }
        static JRPGCommand makeDefend() { return JRPGCommand{ hashed_string{}, 0, JRPGCommandType::Defend }; }
        static JRPGCommand makeShot( int32 enemyIndex ) { return JRPGCommand{ hashed_string{}, enemyIndex, JRPGCommandType::Shot }; }
    };

    /** @brief 타이밍 입력을 묻는 때입니다. */
    ENUM()
    enum class JRPGTimingType : uint8
    {
        Attack = 0, ///< 멤버가 기본 공격을 휘두를 때이며, 맞으면 추가 타격이 들어간다
        Block,      ///< 멤버가 맞을 때이며, 맞으면 피해가 줄어든다
        Aim,        ///< 조준 사격이며, 맞으면 급소 배율이 붙는다
    };

    /** @brief 연속 공격 한 타를 받는 방법입니다. */
    ENUM()
    enum class JRPGDefenseResponse : uint8
    {
        Parry = 0, ///< 좁은 창, 맞으면 피해가 없고 반격 조건이 된다
        Dodge,     ///< 넓은 창(`_dodgeWindowScale`), 피해만 없다
        Jump,      ///< 바닥을 쓰는 공격을 넘는다(반격 조건)
    };

    /**
     * @class IJRPGTimingInput
     * @brief 전투가 타이밍 순간마다 "목표 시각에서 얼마나 어긋나게 눌렀는가"를 묻는 인터페이스입니다. 실제 게임은 연출을 멈추고 입력을 기다린 결과를 반환하고, 테스트와 AI 는 정해 둔 값을 반환합니다.
     */
    class IJRPGTimingInput
    {
    public:
        IJRPGTimingInput()          = default;
        virtual ~IJRPGTimingInput() = default;

        IJRPGTimingInput( const IJRPGTimingInput& )            = default;
        IJRPGTimingInput& operator=( const IJRPGTimingInput& ) = default;

        /** @brief 눌렀으면 어긋난 시간(초, 음수면 일찍 누른 것)을 @p outOffset 에 두고 true 를 반환하며, 누르지 않았으면 false 를 반환합니다. */
        [[nodiscard]] virtual bool tryGetPressOffset( JRPGTimingType type, int32 memberIndex, float32& outOffset ) const = 0;
        /** @brief 연속 공격의 @p hitIndex 번째 타를 무엇으로 언제 받았는지입니다. 받지 않았으면 false(기본). */
        [[nodiscard]] virtual bool tryGetHitResponse( int32 /*hitIndex*/, JRPGDefenseResponse& /*outResponse*/, float32& /*outOffset*/ ) const { return false; }
    };

    /** @brief 전투 규칙의 수치입니다. 디렉터가 씬 데이터로 정합니다(`JRPGGameModeComponent::_battleSettings`). */
    REFLECT()
    struct SW_KIT_API JRPGBattleRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _timedHitBonus{ 0.5f }; ///< 타이밍 공격에서 추가 타격이 주는 피해 비율
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _timedBlockReduction{ 0.5f }; ///< 타이밍 방어에서 받는 피해에서 빼는 비율
        PROPERTY( Min = 1.0 )
        float32 _dodgeWindowScale{ 1.6f }; ///< 연속 공격 회피 창은 패리 창의 이 배다
        PROPERTY( Min = 0.0 )
        float32 _counterMultiplier{ 1.5f }; ///< 연속 공격을 다 받아낸 반격의 피해 배율
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _defendReduction{ 0.5f }; ///< 방어 명령에서 받는 피해에서 빼는 비율
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _fleeBase{ 0.5f };
        PROPERTY( Min = 0.0 )
        float32 _fleePerAgility{ 0.02f }; ///< 평균 민첩 차이 1마다 늘어나는 도망 확률
        PROPERTY( Min = 0.0 )
        float32 _fleePerAttempt{ 0.1f }; ///< 실패할 때마다 오르는 도망 확률
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _fleeChanceMin{ 0.05f }; ///< 도망 확률의 하한
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _fleeChanceMax{ 0.95f }; ///< 도망 확률의 상한
        PROPERTY( Min = 0 )
        int32 _physicalVarianceMin{ 875 }; ///< 물리 피해 흔들림의 하한(1000 분율)
        PROPERTY( Min = 0 )
        int32 _physicalVarianceMax{ 1125 }; ///< 물리 피해 흔들림의 상한(1000 분율)
        PROPERTY( Min = 0 )
        int32 _skillVarianceMin{ 900 }; ///< 주문 · 합체기 피해 흔들림의 하한(1000 분율)
        PROPERTY( Min = 0 )
        int32 _skillVarianceMax{ 1100 }; ///< 주문 · 합체기 피해 흔들림의 상한(1000 분율)
        PROPERTY( Min = 0 )
        int32 _comboPerHit{ 1 }; ///< 기본 공격 한 타마다 얻는 콤보 포인트
        PROPERTY( Min = 0 )
        int32 _comboMax{ 9 };
        PROPERTY( Min = 0 )
        int32 _innerPerAttack{ 10 }; ///< 무협 옵션에서 기본 공격 한 타마다 얻는 내공
        PROPERTY( Min = 0 )
        int32 _innerPerHitTaken{ 5 };
        PROPERTY( Min = 0 )
        int32 _boostMax{ 0 }; ///< 한 행동에 쓰는 부스트 점수의 상한(0 은 부스트 · 조준 사격 없음)
        PROPERTY( Min = 0 )
        int32 _boostPointMax{ 5 }; ///< 멤버가 모을 수 있는 점수
        PROPERTY( Min = 0.0 )
        float32 _boostSpellBonus{ 0.5f }; ///< 피해 주문에 쓴 점수 하나마다 위력이 느는 비율
        PROPERTY( Min = 0.0 )
        float32 _shotRatio{ 0.6f }; ///< 조준 사격의 공격력 비율
        PROPERTY( DefaultName )
        hashed_string _shotDamageType{ "Shot" }; ///< 조준 사격의 피해 유형(상성표 `ElementChart` 의 공격 쪽 · 적의 잠금이 보는 이름). 규칙이 없는 유형은 1 배다
        PROPERTY( Min = 1 )
        int32 _breakTurns{ 1 }; ///< 실드가 깨진 적이 쉬는 제 차례 수
        PROPERTY( Min = 1.0 )
        float32 _brokenMultiplier{ 2.0f }; ///< 브레이크된 적이 받는 피해 배율
        PROPERTY( Min = 0 )
        int32 _gaugeMax{ 0 }; ///< 궁극기 게이지의 최대(0 은 궁극기 없음)
        PROPERTY( Min = 0 )
        int32 _gaugePerHit{ 25 }; ///< 때리거나 맞을 때마다 차는 게이지
        PROPERTY( Min = 0.0 )
        float32 _ultimateMultiplier{ 3.0f }; ///< 궁극기의 피해 배율
        PROPERTY()
        bool _bWuxia{ false }; ///< 무협 옵션이다(내공 게이지와 초식 내공 비용을 쓴다) NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
    };

    /** @brief 전투 중 적 하나입니다. */
    REFLECT()
    struct JRPGEnemyState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _enemyID{};
        PROPERTY()
        vector<hashed_string> _listLock{}; ///< 남은 잠금
        PROPERTY( Min = 0 )
        int32 _hp{ 1 };
        PROPERTY( Min = 0 )
        int32 _castTurnsLeft{ 0 }; ///< 0이면 시전 중이 아니다
        PROPERTY( Min = 0 )
        int32 _lockTotal{ 0 };
        PROPERTY( Min = 0 )
        int32 _turnsTaken{ 0 };
        PROPERTY( Min = 0 )
        int32 _shield{ 0 };
        PROPERTY( Min = 0 )
        int32 _brokenTurns{ 0 }; ///< 0 이 아니면 브레이크 상태다
        PROPERTY()
        vector<hashed_string> _listRevealed{}; ///< 때려서 드러난 약점

        bool isAlive() const { return _hp > 0; }
        bool isCasting() const { return _castTurnsLeft > 0; }
    };

    /** @brief `JRPGBattleEvent` 의 종류입니다(`JRPGBattleEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class JRPGBattleEventType : uint8
    {
        Attack = 0,
        TimedHit, ///< 타이밍 공격에 성공했다(다음 Damage 가 추가 타격이 된다)
        Damage,   ///< `_value` 는 피해
        TimedBlock,
        Defending,
        SpellCast,
        Healed,
        Revived,
        NotEnoughMP,
        NotEnoughInner,
        CannotUse,   ///< 배우지 않은 주문이거나 열리지 않은 초식이다
        CastStarted, ///< `_value` 는 잠금 수
        LockBroken,  ///< `_id` 는 깬 유형, `_value` 는 남은 잠금
        CastCancelled,
        CastReleased, ///< `_value` 는 위력(깬 잠금만큼 줄었다)
        ComboPoints,  ///< `_value` 는 지금 콤보 포인트
        ComboUsed,
        ProficiencyGained,
        Defeated,
        FleeFailed,
        Fled,             ///< 승부(승리 · 패배)는 `getResult` 가 말한다
        Parried,          ///< 연속 공격 한 타를 패리했다
        Dodged,           ///< 연속 공격 한 타를 피했다
        Jumped,           ///< 바닥 공격을 뛰어넘었다
        CounterAttack,    ///< 다 받아낸 멤버가 반격한다(다음 Damage 가 반격 피해)
        WeaknessRevealed, ///< `_id` 는 드러난 약점 유형
        Broken,           ///< 적의 실드가 깨졌다
        Recovered,        ///< 브레이크가 풀렸다
        Shot,             ///< 조준 사격
        Ultimate,         ///< 궁극기(차례를 쓰지 않는다)
        Count,
    };

    /** @brief 전투에서 일어난 일입니다. `_combatantTeam` 이 `kEnemyTeam` 이면 `_combatant` 는 적 인덱스이고, 아니면 멤버 인덱스입니다(대상은 반대편입니다). */
    struct JRPGBattleEvent
    {
        using Type = JRPGBattleEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `JRPGBattleEventType` 이다
        hashed_string   _id{};
        optional<int32> _combatant{}; ///< 없으면 전투 전체의 일(도주 · 승패 · 콤보 포인트)
        optional<int32> _target{};    ///< 없으면 대상이 없는 일
        int32           _value{ 0 };
        Type            _type{ Type::Attack };
        int32           _combatantTeam{ kPlayerTeam };
    };

    /**
     * @class JRPGBattle
     * @brief 전투 하나를 진행합니다. 파티는 빌려 쓰므로 HP, MP, 내공, 숙련이 그대로 남고, 적은 전투가 만들어 가지고 있습니다.
     * @details 한 라운드는 멤버마다 `setCommand` 를 호출한 뒤 `resolveRound` 를 호출하는 순서다. 행동 순서는 우선도(방어가 +1), 민첩, 시드 난수 순으로 정한다.
     *          피해(DQ 식)는 (공격력 / 2 − 방어력 / 4) × 0.875..1.125 이고, 1 미만이면 0 또는 1이다. 주문은 위력 × (100 + 지능) / 100 × 0.9..1.1 이다.
     *          시전하는 적은 `castEvery` 번째 차례마다 시전을 시작하고 `castTurns` 차례 뒤에 터뜨린다. 그 사이 잠금과 같은 유형으로 맞히면 하나씩 깨지고,
     *          모두 깨면 시전이 취소된다. 깬 만큼 위력이 (남은 수 + 1) / (전체 + 1) 로 줄어든다.
     */
    REFLECT( Abstract )
    class SW_KIT_API JRPGBattle
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kEnemyCombatantBase = 100; ///< TurnOrder 의 적 번호는 이 값에 적 인덱스를 더한 값이다
        static constexpr int32 kDefendPriority     = 1;
        static constexpr int32 kShotCost           = 1; ///< 조준 사격 한 번의 부스트 점수

        /** @brief 카탈로그와 판정 창을 빌립니다(전투보다 오래 살아야 합니다). 타이밍을 쓰지 않는 판은 창이 없는 판정을 줍니다 — 타이밍은 항상 실패합니다. 카탈로그 없는 전투가 형식으로 없으므로 기본 생성자가 없다. */
        JRPGBattle( const JRPGCatalog& catalog, const ElementChart& chart, const TimingJudge& judge, const JRPGBattleRules& settings, uint32 seed );
        /** @brief 타이밍 누름을 답할 곳을 빌립니다. nullptr 은 이 라운드에 누르지 않았다는 뜻입니다. */
        void setTimingInput( const IJRPGTimingInput* pTimingInput ) { _pTimingInput = pTimingInput; }
        /** @brief 파티와 적 목록으로 전투를 시작합니다. 모르는 적이 있거나 적이 없거나 싸울 멤버가 없으면 시작하지 않고 false 를 반환합니다(그 전투의 명령과 라운드는 거절됩니다). */
        [[nodiscard]] bool start( JRPGParty& party, const vector<hashed_string>& listEnemyID );
        /** @brief 멤버의 이번 라운드 명령을 정합니다. 쓸 수 없는 명령(쓰러진 멤버, 모르는 주문, 없는 멤버를 고른 회복과 부활, 포인트 부족, 참여 멤버가 쓰러진 합동기)이면 false 를 반환합니다. */
        [[nodiscard]] bool setCommand( int32 memberIndex, const JRPGCommand& command );
        void               resolveRound();
        /** @brief 게이지가 찬 멤버가 차례를 기다리지 않고 @p enemyIndex 번 적(쓰러졌으면 산 첫 적)에게 궁극기를 씁니다. 게이지가 모자라거나 진행 중이 아니면 false 입니다. */
        [[nodiscard]] bool useUltimate( int32 memberIndex, int32 enemyIndex );
        /** @brief 멤버가 모은 부스트 점수입니다. */
        int32 getBoostPoint( int32 memberIndex ) const;
        /** @brief 멤버가 모은 직업 고유 자원입니다(`JRPGClassDef::_resourceMax`). */
        int32 getResource( int32 memberIndex ) const;
        /**
         * @brief 도망칩니다. 성공하면 전투가 끝나고(Fled), 실패하면 이번 라운드의 멤버 명령을 모두 버리고 적만 행동합니다. 보스가 있으면 항상 실패합니다.
         * @return 도망쳤으면 true 입니다.
         */
        [[nodiscard]] bool tryFlee();
        void               pollEvents( vector<JRPGBattleEvent>& outListEvent );
        /**
         * @brief 적, 이번 라운드 명령, 방어, 보상, 콤보, 라운드, 도망 횟수, 결과, 난수(리플렉션 상태 칸)와 턴 순서(손 본문)를 씁니다. 파티, 카탈로그, 판정, 타이밍 입력, 설정은 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 모르는 적이거나, 명령 수가 연결한 파티의 멤버 수와 다르거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         *        시작 전 전투는 파티를 연결하지 않아도 됩니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 전투가 빌려 쓸 파티를 연결합니다. 새 전투에 `readState` 하기 전에 호출해야 합니다(파티는 `JRPGParty::readState` 로 따로 읽습니다). `start` 도 파티를 연결합니다. */
        void linkParty( JRPGParty& party ) { _pParty = &party; }

        MatchResult                   getResult() const { return _result; }
        const vector<JRPGEnemyState>& getEnemies() const { return _listEnemy; }
        /** @brief 멤버 인덱스마다의 이번 라운드 명령입니다. */
        const vector<JRPGCommand>& getCommands() const { return _listCommand; }
        int32                      getRound() const { return _round; }
        int32                      getComboPoints() const { return _comboPoints; }
        int64                      getRewardXP() const { return _rewardExp; }
        int64                      getRewardGold() const { return _rewardGold; }

    private:
        void pushEvent( JRPGBattleEvent::Type type, int32 combatantTeam, optional<int32> combatant, optional<int32> target, int32 value = 0, const hashed_string& id = hashed_string{} );
        /** @brief 시작한 전투가 끝나지 않았고 표들이 파티와 맞는지입니다. 실패한 `start`, `start` 없는 전투, 시작 뒤 달라진 파티를 진행하지 않습니다(빈 적 목록이 승리가 되고, 멤버 인덱스가 표를 넘는다). */
        [[nodiscard]] bool isInProgress() const;
        /** @brief 읽은 적 하나가 카탈로그의 정의 안에 있는지입니다. */
        [[nodiscard]] bool isEnemyStateValid( const JRPGEnemyState& enemy ) const;
        /** @brief 읽은 명령 하나가 가리키는 정의가 있는지입니다. */
        [[nodiscard]] bool isCommandStateValid( const JRPGCommand& command ) const;
        void               syncCombatant();
        void               executeMember( int32 memberIndex );
        void               executeAttack( int32 memberIndex, int32 enemyIndex );
        void               executeSpell( int32 memberIndex, const JRPGCommand& command );
        void               executeCombo( int32 memberIndex, const JRPGCommand& command );
        void               executeEnemy( int32 enemyIndex );
        void               executeShot( int32 memberIndex, int32 enemyIndex );
        /** @brief 약점 타격 하나가 실드를 깎고, 다 깎이면 브레이크합니다(시전도 끊긴다). */
        void breakShield( int32 memberIndex, int32 enemyIndex );
        void addBoostPoint( int32 memberIndex, int32 amount );
        void addGauge( int32 memberIndex );
        void addResource( int32 memberIndex, int32 amount );
        /** @brief 실드가 깨져 있는 적의 번호입니다. */
        vector<int32> collectBrokenEnemies() const;
        /** @brief 방금 행동한 멤버가 새로 브레이크한 적에게 추가 공격 패시브(`JRPGPassiveEffect::FollowUp`)를 냅니다. 궁극기 · 반격의 브레이크는 세지 않는다. */
        void executeFollowUp( int32 memberIndex, const vector<int32>& listBrokenBefore );
        /** @brief 적에게 피해를 주고 잠금을 깹니다. 유형이 약점이면 배율을 곱합니다. */
        void hitEnemy( int32 memberIndex, int32 enemyIndex, int32 damage, const vector<hashed_string>& listDamageType );
        /** @brief 전체면 산 적 모두, 아니면 @p preferred(쓰러졌으면 산 첫 적)에게 편차를 굴린 피해를 줍니다. */
        void hitTargets( int32 memberIndex, JRPGTargetType targetType, int32 preferred, int32 base, const vector<hashed_string>& listDamageType );
        /** @brief 합동기 참여자의 멤버 번호를 모읍니다. 없거나 쓰러진 참여자가 있으면 false 입니다. */
        [[nodiscard]] bool collectLivingParticipants( const JRPGComboDef& combo, vector<int32>& outListParticipant ) const;
        /** @brief @p bAllowTimedBlock 이 false 면 막기 타이밍 누름을 보지 않습니다(연속 공격은 타마다 따로 받는다). */
        void hitMember( int32 enemyIndex, int32 memberIndex, int32 damage, bool bAllowTimedBlock = true );
        /** @brief 연속 공격을 타마다 받고, 모두 패리 · 점프했으면 반격합니다. */
        void executeEnemyCombo( int32 enemyIndex, int32 memberIndex, const JRPGEnemyDef& enemy );
        /** @brief @p hit 를 이번 누름이 받아냈으면 그 알림 종류입니다. */
        [[nodiscard]] optional<JRPGBattleEventType> findHitDefense( int32 memberIndex, const JRPGEnemyHit& hit, int32 hitIndex ) const;
        /** @brief 멤버의 기본 공격 피해 유형을 @p outListType 에 담고 @p enemyIndex 번 적에게 줄 피해를 굴립니다. */
        int32 rollAttackDamage( int32 memberIndex, int32 enemyIndex, vector<hashed_string>& outListType );
        void  addComboPoints( int32 amount );
        void  addInnerEnergy( int32 memberIndex, int32 amount );
        bool  isTimed( JRPGTimingType type, int32 memberIndex ) const;
        /** @brief @p preferred 가 살아 있으면 그것, 아니면 살아 있는 첫 적입니다. 모두 쓰러졌으면 비어 있습니다. */
        optional<int32> findLivingEnemy( int32 preferred ) const;
        void            finishIfDecided();
        /** @brief 멤버의 궁극기 게이지입니다. */
        FUNCTION( TestCallable )
        int32 getGauge( int32 memberIndex ) const;
        /** @brief DQ 식 물리 피해를 계산합니다. */
        FUNCTION( TestCallable )
        static int32 computePhysicalDamage( const JRPGBattleRules& settings, int32 attack, int32 defense, DeterministicRandom32& random );
        /** @brief 지금 도망칠 확률을 반환합니다(0.05..0.95이며, 보스가 있으면 0입니다). */
        FUNCTION( TestCallable )
        float32 computeFleeChance() const;

    private:
        PROPERTY( RuntimeState )
        vector<JRPGEnemyState> _listEnemy{};
        PROPERTY( RuntimeState )
        vector<JRPGCommand> _listCommand{}; ///< 멤버 인덱스마다의 명령
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        vector<uint8> _listDefending{}; ///< 이번 라운드에 방어 중인지(멤버 인덱스마다)
        PROPERTY( RuntimeState, Min = 0 )
        vector<int32> _listBoostPoint{}; ///< 멤버 인덱스마다 모은 부스트 점수
        PROPERTY( RuntimeState, Min = 0 )
        vector<int32> _listGauge{}; ///< 멤버 인덱스마다의 궁극기 게이지
        PROPERTY( RuntimeState, Min = 0 )
        vector<int32> _listResource{}; ///< 멤버 인덱스마다의 직업 고유 자원
        PROPERTY( NoSave )
        NotificationBuffer<JRPGBattleEvent> _eventBuffer;
        PROPERTY( NoSave )
        JRPGBattleRules         _settings; ///< 만들 때 받은 설정이다
        const JRPGCatalog*      _pCatalog;
        const ElementChart*     _pChart;
        const TimingJudge*      _pJudge;
        const IJRPGTimingInput* _pTimingInput;
        JRPGParty*              _pParty;
        PROPERTY( RuntimeState, Min = 0 )
        int64 _rewardExp{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int64 _rewardGold{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _comboPoints{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _round{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _fleeAttempts{ 0 };
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        TurnOrder _turnOrder{};
    };
} // namespace sw
