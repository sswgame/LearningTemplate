/**
 * @file RuinTrialEncounter.h
 * @brief 폐허 시련 한 판의 규칙입니다(엔진 시계 · 렌더를 모른다). 수평면(x, z) 위에서 플레이어 · 적 · 거인 · 분신 · 조력자를 결정적으로 돌립니다.
 * @details 빌린 것: 다크 소울(무게 구르기 · 말뚝 · 혈흔 · 바닥 메시지 · 소환 · 침입), 엘든 링(가드 카운터 · 마상 전투),
 *          세키로(무너뜨리고 치명타 · 회생 · 찌르기를 파고들어 밟고 쓸기를 뛰어넘는 되받기), 검은 신화 오공(변신 · 분신 · 상대 정지), 고스트 오브 쓰시마(일기토 · 자세 · 공포 도주 · 바람 길 안내).
 * shortcut: 메시지 · 혈흔 · 소환 · 침입은 한 판 안의 로컬 AI 다(비동기 온라인 교환 없음). 온라인 서버 키트를 붙일 때 올린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/DeathDrop.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RuinTrialCatalog;
    struct RuinTrialFoeDef;

    /** @brief 판의 단계입니다. */
    ENUM()
    enum class RuinTrialPhase : uint8
    {
        Explore = 0,
        Cleared,
        Failed,
    };

    /** @brief 일기토의 신호입니다. 표시 이름은 화면의 안내 글이다(`LocalizedText::makeEnumKey`). 신호가 하는 일은 `RuinTrialEncounter::updateStandoff` 에 있다. */
    ENUM()
    enum class RuinTrialCue : uint8
    {
        None   ENUMERATOR( Hidden ) = 0,                                  ///< 일기토 중이 아니다
        Ready  ENUMERATOR( DisplayName = "Sheathe your blade and wait" ), ///< 칼을 거두고 기다린다
        Feint  ENUMERATOR( DisplayName = "Feint" ),                       ///< 헛동작(베면 진다)
        Strike ENUMERATOR( DisplayName = "Now!" ),                        ///< 지금 베면 이긴다
    };

    /** @brief 이번 걸음의 명령입니다. 누름(`_b...`)은 한 걸음에만 씁니다. */
    struct RuinTrialCommand
    {
        float2 _move{ 0.0f, 0.0f };
        bool   _bAttack{ false };
        bool   _bRoll{ false };
        bool   _bJump{ false };
        bool   _bGuardPress{ false };
        bool   _bGuardHeld{ false };
        bool   _bMount{ false };
        bool   _bInteract{ false }; ///< 소환 표식 · 올라타기 · 내리기
        bool   _bStance{ false };
        bool   _bTransform{ false };
        bool   _bClone{ false };
        bool   _bImmobilize{ false };
        bool   _bStandoff{ false }; ///< 처음 누르면 일기토를 걸고, 다시 누르면 벤다
        bool   _bMessage{ false };
        bool   _bPhrase{ false };
        bool   _bWord{ false };
        bool   _bFlask{ false };
    };

    /** @brief 적 하나의 상태입니다(정의는 카탈로그의 같은 번호). */
    REFLECT()
    struct RuinTrialFoeState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        Countdown _windup{};
        PROPERTY( RuntimeState )
        Countdown _interval{};
        PROPERTY( RuntimeState )
        Countdown _flee{};
        PROPERTY( RuntimeState )
        uint32 _attackCount{ 0 }; ///< 끝낸 공격 수(다음 공격의 차례 `RuinTrialFoeDef::_listAttack`)
        PROPERTY( RuntimeState )
        bool _bActive{ true };
    };

    /** @brief 분신 또는 소환된 조력자입니다. */
    REFLECT()
    struct RuinTrialPhantom
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        Countdown _life{};
        PROPERTY( RuntimeState )
        Countdown _interval{};
        PROPERTY( RuntimeState )
        bool _bClone{ false };
    };

    /** @brief 바닥 메시지 하나입니다(문구 + 낱말 번호). */
    REFLECT()
    struct RuinTrialMessage
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        int32 _phrase{ 0 };
        PROPERTY( RuntimeState )
        int32 _word{ 0 };
    };

    /** @brief 진행 기록(시나리오 · HUD 가 읽는 횟수)입니다. */
    REFLECT()
    struct RuinTrialStats
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        int32 _kills{ 0 };
        PROPERTY( RuntimeState )
        int32 _rolls{ 0 };
        PROPERTY( RuntimeState )
        int32 _parries{ 0 };
        PROPERTY( RuntimeState )
        int32 _guardCounters{ 0 };
        PROPERTY( RuntimeState )
        int32 _counters{ 0 }; ///< 되받은 위험 공격
        PROPERTY( RuntimeState )
        int32 _criticals{ 0 };
        PROPERTY( RuntimeState )
        int32 _climbs{ 0 };
        PROPERTY( RuntimeState )
        int32 _deaths{ 0 };
        PROPERTY( RuntimeState )
        int32 _revives{ 0 };
        PROPERTY( RuntimeState )
        int32 _recoveries{ 0 }; ///< 되찾은 혈흔
        PROPERTY( RuntimeState )
        int32 _summons{ 0 };
        PROPERTY( RuntimeState )
        int32 _invasions{ 0 };
        PROPERTY( RuntimeState )
        int32 _standoffWins{ 0 };
        PROPERTY( RuntimeState )
        int32 _terrified{ 0 };
        PROPERTY( RuntimeState )
        int32 _dismounts{ 0 };
    };

    /**
     * @class RuinTrialEncounter
     * @brief 말뚝에서 시작해 적을 지나 거인을 쓰러뜨리는 한 판입니다.
     */
    REFLECT()
    class SW_KIT_API RuinTrialEncounter
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kNoFoe = -1; ///< 일기토 상대가 없다

        /** @brief @p gearIndex 장비로 판을 엽니다. 데이터가 맞지 않거나 @p seed 가 0 이면 false 입니다. */
        [[nodiscard]] bool start( const RuinTrialCatalog& catalog, int32 gearIndex, uint32 seed );
        /** @brief 읽어 온 상태를 @p catalog 에 다시 잇습니다. 모양이 맞지 않으면 false 입니다. */
        [[nodiscard]] bool bind( const RuinTrialCatalog& catalog );
        void               update( GameSeconds frameTime, const RuinTrialCommand& command );
        /** @brief 자동 플레이의 명령입니다(가까운 적에게 걸어가 친다, 예고를 보면 구른다). */
        RuinTrialCommand makeBotCommand() const;

        // ---- 시나리오 · 테스트가 자리를 잡는 함수(판정은 평소 규칙 그대로) ----
        void setPacified( bool bPacified ) { _bPacified = bPacified; }
        void placePlayer( const float2& point ) { _position = point; }
        /** @brief 거인의 앞(0) · 뒤(1) 사거리 안에 세웁니다. */
        void placeByBoss( bool bBehind );
        /** @brief @p foeIndex 적의 무기 사거리 안에 세웁니다. 번호가 밖이면 아무것도 하지 않습니다. */
        void placeByFoe( int32 foeIndex );
        /** @brief 거인 체력을 최대의 @p ratio 로 깎습니다. */
        void weakenBoss( float32 ratio );
        /** @brief 플레이어가 @p damage 를 맞습니다(구르기 · 방어 판정 없이). */
        void hurtPlayer( float32 damage );
        void fillFocus();

        // ---- 읽기 ----
        RuinTrialPhase                   getPhase() const { return _phase; }
        RuinTrialCue                     getCue() const { return _cue; }
        const RuinTrialStats&            getStats() const { return _stats; }
        const HealthStateMachine&        getPlayerHealth() const { return _player; }
        const HealthStateMachine&        getBossHealth() const { return _boss; }
        const RegenGauge&                getStamina() const { return _staminaGauge; }
        const vector<RuinTrialFoeState>& getFoes() const { return _listFoe; }
        const vector<RuinTrialPhantom>&  getPhantoms() const { return _listPhantom; }
        const vector<RuinTrialMessage>&  getMessages() const { return _listMessage; }
        const vector<float2>&            getGhostTrail() const { return _listGhost; }
        const float2&                    getPosition() const { return _position; }
        const float2&                    getBossPosition() const { return _bossPosition; }
        const float2&                    getStainPosition() const { return _stain._position; }
        float32                          getFocus() const { return _focus; }
        int32                            getAsh() const { return _ash; }
        int32                            getFlasks() const { return _flasks; }
        int32                            getStance() const { return _stance; }
        int32                            getPhrase() const { return _phrase; }
        int32                            getWord() const { return _word; }
        int32                            countClones() const;
        bool                             hasStain() const { return _stain._bActive == SW_TRUE; }
        bool                             isMounted() const { return _bMounted; }
        bool                             isClimbing() const { return _bClimbing; }
        bool                             isTransformed() const { return _transformTimer.isActive(); }
        bool                             isBossImmobilized() const { return _immobilizeTimer.isActive(); }
        bool                             isBossWindingUp() const { return _bossWindup.isActive(); }
        /** @brief 거인의 일격이 닿기까지 남은 초입니다. 예고 중이 아니면 0 입니다. */
        float32 getBossWindup() const { return _bossWindup.getRemaining(); }
        /** @brief 지금 플레이어를 노리고 예고 중인 위험 공격의 되받는 움직임입니다(거인 먼저, 없으면 None). 화면이 경고를 띄웁니다. */
        CounterMove findCounterMove() const;
        /** @brief 뛰어오른 높이(m)입니다. 땅이면 0 입니다. */
        float32 getJumpHeight() const;
        /** @brief 다음 목표(가장 가까운 살아 있는 적, 없으면 거인)로 가는 방향입니다(바람 길 안내). */
        float2 computeWind() const;

    private:
        void updatePlayer( GameSeconds frameTime, const RuinTrialCommand& command );
        void updateArts( const RuinTrialCommand& command );
        void updateStandoff( GameSeconds frameTime, const RuinTrialCommand& command );
        void updateFoes( GameSeconds frameTime );
        void updateBoss( GameSeconds frameTime );
        void updatePhantoms( GameSeconds frameTime );
        void startRoll( const float2& move );
        void resolveAttack();
        /** @brief 거인(@p foeIndex 가 -1) 또는 적에게 피해 하나를 줍니다. */
        void strike( int32 foeIndex, float32 damage, float32 poise );
        /** @brief 거인(-1) 또는 적 @p foeIndex 의 예고가 끝난 공격이 플레이어에게 닿습니다. */
        void strikePlayer( int32 foeIndex );
        void applyPlayerDamage( float32 damage );
        void die();
        void killFoe( int32 foeIndex );
        void terrify( const float2& center );
        void respawn();
        void resetFoes();
        /** @brief 사거리 안의 가장 가까운 대상입니다. -1 은 거인, 없으면 -2 입니다. */
        int32 findTarget( float32 reach ) const;
        /** @brief 거인(-1) 또는 적 @p foeIndex 의 이번 공격을 되받는 움직임입니다(평범한 공격이면 None). */
        CounterMove findAttackCounter( int32 foeIndex ) const;
        /** @brief @p attacker 의 공격 앞에서 플레이어가 지금 하는 되받는 움직임입니다. */
        CounterMove            findPlayerMove( const float2& attacker ) const;
        const RuinTrialFoeDef& findFoeDef( int32 index ) const;

    private:
        const RuinTrialCatalog* _pCatalog{ nullptr };

        PROPERTY( RuntimeState )
        HealthStateMachine _player{};
        PROPERTY( RuntimeState )
        HealthStateMachine _boss{};
        PROPERTY( RuntimeState )
        RegenGauge _staminaGauge{};
        PROPERTY( RuntimeState )
        DefenseState _defense{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        RuinTrialStats _stats{};
        PROPERTY( RuntimeState )
        vector<RuinTrialFoeState> _listFoe{};
        PROPERTY( RuntimeState )
        vector<RuinTrialPhantom> _listPhantom{};
        PROPERTY( RuntimeState )
        vector<RuinTrialMessage> _listMessage{};
        PROPERTY( RuntimeState )
        vector<float2> _listTrail{}; ///< 최근 지나온 자리(죽으면 혈흔의 잔상이 된다)
        PROPERTY( RuntimeState )
        vector<float2> _listGhost{};
        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _facing{ 1.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _rollStep{ 0.0f, 0.0f }; ///< 구르는 속도
        PROPERTY( RuntimeState )
        float2 _rollOrigin{ 0.0f, 0.0f }; ///< 구르기를 시작한 자리(공격자를 지나쳐도 파고든 방향을 안다)
        PROPERTY( RuntimeState )
        float2 _bossPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _bossFacing{ -1.0f, 0.0f };
        PROPERTY( RuntimeState )
        DeathDrop _stain{}; ///< 죽은 자리에 남긴 재(혈흔)
        PROPERTY( RuntimeState )
        Countdown _rollTimer{};
        PROPERTY( RuntimeState )
        Countdown _jumpTimer{};
        PROPERTY( RuntimeState )
        Countdown _swingTimer{};
        PROPERTY( RuntimeState )
        Countdown _recoveryTimer{};
        PROPERTY( RuntimeState )
        Countdown _counterTimer{};
        PROPERTY( RuntimeState )
        Countdown _bossWindup{};
        PROPERTY( RuntimeState )
        Countdown _bossInterval{};
        PROPERTY( RuntimeState )
        Countdown _shakeTimer{};
        PROPERTY( RuntimeState )
        Countdown _transformTimer{};
        PROPERTY( RuntimeState )
        Countdown _immobilizeTimer{};
        PROPERTY( RuntimeState )
        Countdown _standoffTimer{};
        PROPERTY( RuntimeState )
        Countdown _trailTimer{};
        PROPERTY( RuntimeState )
        float32 _immobilizeDamage{ 0.0f };
        PROPERTY( RuntimeState )
        uint32 _bossAttackCount{ 0 }; ///< 거인이 끝낸 공격 수(다음 공격의 차례)
        PROPERTY( RuntimeState )
        float32 _focus{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _ash{ 0 };
        PROPERTY( RuntimeState )
        int32 _flasks{ 0 };
        PROPERTY( RuntimeState )
        int32 _revivesLeft{ 0 };
        PROPERTY( RuntimeState )
        int32 _gear{ 0 };
        PROPERTY( RuntimeState )
        int32 _stance{ 0 };
        PROPERTY( RuntimeState )
        int32 _phrase{ 0 };
        PROPERTY( RuntimeState )
        int32 _word{ 0 };
        PROPERTY( RuntimeState )
        int32 _standoffFoe{ kNoFoe };
        PROPERTY( RuntimeState )
        int32 _feintsLeft{ 0 };
        PROPERTY( RuntimeState )
        bool _bMounted{ false };
        PROPERTY( RuntimeState )
        bool _bClimbing{ false };
        PROPERTY( RuntimeState )
        bool _bGuarding{ false };
        PROPERTY( RuntimeState )
        bool _bCharging{ false }; ///< 지금 휘두르는 공격이 말을 달리며 시작됐다
        PROPERTY( RuntimeState )
        bool _bInvaded{ false };
        PROPERTY( RuntimeState )
        bool _bPacified{ false };
        PROPERTY( RuntimeState )
        RuinTrialPhase _phase{ RuinTrialPhase::Explore };
        PROPERTY( RuntimeState )
        RuinTrialCue _cue{ RuinTrialCue::None };
    };
} // namespace sw
