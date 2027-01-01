/**
 * @file BaseballMatch.h
 * @brief 야구 3이닝 한 판의 규칙입니다. 투구 · 타격 · 수비 · 주루를 한 타석씩 돌리고 볼카운트 · 아웃 · 이닝 · 콜드 · 연장을 셉니다.
 * @details 투구와 타구는 공의 물리(`BallDef::step`)로 날고, 제구 · 타이밍은 겨눈 곳과 때린 순간만 흔든다. 스트라이크 · 페어 · 홈런 · 아웃은 공과 몸의 자리로 판정한다.
 *          수비가 공을 쫓고 던지는 일과 주자가 안전할 때 뛰는 일은 두 팀 모두 저절로 한다. 사람과 봇이 고르는 것은 투구 · 타격 · 도루 · 추가 진루 · 던질 베이스다.
 *          이닝에는 시간이 없어 `PeriodClock` 을 쓰지 않는다. 고정 걸음과 시드 난수만 쓰므로 같은 입력이면 같은 판이다. 봇도 사람과 같은 입력(`BaseballInput`)을 낸다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Sports/Baseball/BaseballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallShapeWorld.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsSide.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/TeamBrain.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BaseballStepTag;
    /** @brief 야구 판의 고정 걸음 수입니다. */
    using BaseballStepCount = StepCount<BaseballStepTag>;

    struct SportsTeamDef;

    /** @brief 참가자 한 명의 입력입니다. 뜻은 공격인지 수비인지에 따라 갈립니다. 눌림(`Pressed`)은 다음 걸음 하나에만 반영합니다. */
    REFLECT()
    struct BaseballInput
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _moveX{ 0.0f }; ///< -1 .. 1. 투수는 겨눌 자리, 수비는 던질 베이스의 쪽
        PROPERTY()
        float32 _moveZ{ 0.0f }; ///< 투수는 겨눌 높이, 타자는 띄울 높이
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bActionPressed{ SW_FALSE }; ///< 투수는 투구를 시작하고, 타자는 휘두른다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bActionHeld{ SW_FALSE }; ///< 투수가 떼는 순간 던진다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bSpecialPressed{ SW_FALSE }; ///< 투수는 구종을 바꾸고, 공격은 도루(투구 전) · 한 베이스 더(타구 뒤)를 시킨다
    };

    /** @brief 타석이 지금 어디까지 왔는지입니다. */
    ENUM()
    enum class BaseballPhase : uint8
    {
        PitchSelect = 0, ///< 투수가 고른다. 도루를 걸 수 있다
        Windup,          ///< 투수가 누르고 있다
        PitchFlight,     ///< 투구가 난다. 타자가 휘두를 수 있다
        Play,            ///< 공이 살아 있다. 주자가 뛰고 아웃이 난다
        DeadBall,        ///< 주자가 제 베이스로 가고 다음 투구를 기다린다
        Count,
    };

    /** @brief 판에서 일어난 일의 종류입니다. 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class BaseballEventType : uint8
    {
        PitchThrown = 0, ///< 수비의 일. `_value` 는 구종 번호이다
        StrikeCalled,    ///< 수비의 일
        BallCalled,      ///< 공격의 일
        BallHit,         ///< 공격의 일
        FoulBall,        ///< 공격의 일
        HomeRun,         ///< 공격의 일. `_value` 는 들어온 점수이다
        BaseOnBalls,     ///< 공격의 일
        BaseStolen,      ///< 공격의 일. 도루를 시작했다
        Thrown,          ///< 수비의 일
        StruckOut,       ///< 수비의 일
        CaughtOut,       ///< 수비의 일
        ForcedOut,       ///< 수비의 일
        TaggedOut,       ///< 수비의 일
        RunScored,       ///< 공격의 일. `_value` 는 점수이다
        SideChanged,     ///< 공격하던 쪽의 일. `_value` 는 이닝(0 부터)이다
        Count,
    };

    /** @brief 판에서 일어난 일 하나입니다. */
    struct BaseballEvent
    {
        int32             _side{ SportsSide::kHome };
        int32             _value{ 0 };
        BaseballEventType _type{ BaseballEventType::PitchThrown };
    };

    /** @brief 수비 한 명입니다. 번호는 팀 표의 줄이고, 자리는 `<Spot>` 의 같은 번호다. */
    REFLECT()
    struct BaseballDefender
    {
        REFLECT_BODY();

        PROPERTY()
        FieldPlayer _body{};
        PROPERTY()
        FieldOrder _order{}; ///< 마지막 생각에서 받은 할 일
        PROPERTY()
        Countdown _thinkTimer{};
    };

    /** @brief 베이스를 도는 주자 한 명입니다. 자리는 홈 0, 1 · 2 · 3루, 다시 홈 4 로 잰다. */
    REFLECT()
    struct BaseballRunner
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 8 )
        int32 _batter{ 0 }; ///< 공격 팀의 선수 번호
        PROPERTY( Min = 0, Max = 3 )
        int32 _origin{ 0 }; ///< 투구 전에 있던 베이스
        PROPERTY( Min = 0, Max = 4 )
        int32 _target{ 0 }; ///< 가고 있거나 선 베이스
        PROPERTY( Min = 0.0, Max = 4.0 )
        float32 _run{ 0.0f };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bForced{ SW_FALSE }; ///< 뒤 주자에게 밀려 뛴다. 닿기 전에 베이스만 밟혀도 아웃이다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReturning{ SW_FALSE }; ///< 뜬공이 잡혀 `_origin` 으로 돌아간다. 베이스만 밟혀도 아웃이다

        bool isMoving() const { return _run < static_cast<float32>( _target ) || static_cast<float32>( _target ) < _run; }
    };

    /** @brief 봇이 이번 투구에 하려는 일입니다. 사람이 모는 쪽의 몫은 쓰이지 않는다(자동 플레이를 켜면 그때부터 쓴다). */
    REFLECT()
    struct BaseballBotPlan
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _pitchAim{};
        PROPERTY()
        float32 _holdTime{ 0.0f }; ///< 투구 단추를 누르고 있을 시간(초)
        PROPERTY()
        float32 _swingAim{ 0.0f };
        PROPERTY()
        float32 _swingStart{ 0.0f }; ///< 던진 뒤 휘두를 때까지(초)
        PROPERTY( Min = 0 )
        int32 _pitch{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bSwing{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bSteal{ SW_FALSE };
    };

    /**
     * @class BaseballMatch
     * @brief 한 판입니다. 점수와 끝은 안의 `MatchState`(팀 둘, 팀마다 참가자 하나)가 가지고 있습니다. 원정 팀이 초에, 안방 팀이 말에 공격한다.
     */
    REFLECT()
    class SW_KIT_API BaseballMatch
    {
    public:
        static constexpr int32 kTeamSize  = BaseballCatalog::kTeamSize;
        static constexpr int32 kPitcher   = 0; ///< `<Spot>` 과 팀 표의 첫 줄
        static constexpr int32 kCatcher   = 1;
        static constexpr int32 kFirstBase = 1;
        static constexpr int32 kHomePlate = 4;                              ///< 한 바퀴 돈 주자의 자리. 떠날 때의 홈은 0 이다
        static constexpr int32 kNoPlayer  = constant::InvalidIndex::kInt32; ///< 상태 바이트 칸의 "없음"

        static constexpr const utf8* kContactStat = "contact";
        static constexpr const utf8* kPowerStat   = "power";
        static constexpr const utf8* kSpeedStat   = "speed";
        static constexpr const utf8* kArmStat     = "arm";
        static constexpr const utf8* kControlStat = "control";
        /** @brief 선수마다 있어야 하는 능력치입니다(`SportsTeamCatalog::validateTeam`). */
        static constexpr const utf8* kArrStatName[] = { kContactStat, kPowerStat, kSpeedStat, kArmStat, kControlStat };

        REFLECT_BODY();

        BaseballMatch();

        /**
         * @brief 두 팀의 판을 준비합니다. 능력치는 `SportsTeamCatalog::validateTeam` 을 지난 팀이어야 합니다.
         * @param catalog 규칙 · 구장 · 수치. 빌려 쓰므로 판보다 오래 살아야 합니다.
         * @param bot 봇 난이도. @p catalog 안의 줄입니다.
         */
        void initialize( const BaseballCatalog& catalog, const BaseballBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed );
        /** @brief 원정 팀의 공격으로 시작합니다. */
        void start();
        /** @brief 프레임 시간을 고정 걸음으로 나눠 진행합니다. */
        void update( GameSeconds frameTime );

        /** @brief 쪽 @p side 를 사람이 모는지 정합니다. 아니면 봇이 몬다. */
        void setHuman( int32 side, bool bHuman );
        bool isHuman( int32 side ) const { return _arrHuman[side] == SW_TRUE; }
        /** @brief 참이면 봇이 아무것도 누르지 않습니다. 투구는 제한 시간에 저절로 나가고 수비 · 주루의 자동 몫은 그대로 돕니다. */
        void setBotsHeld( bool bHeld ) { _bBotsHeld = bHeld ? SW_TRUE : SW_FALSE; }
        /** @brief 쪽 @p side 를 모는 참가자의 입력입니다. 눌림은 다음 걸음까지 모읍니다. */
        void setInput( int32 side, const BaseballInput& input );

        BaseballPhase                   getPhase() const { return _phase; }
        const vector<BaseballDefender>& getDefenders() const { return _listDefender; }
        /** @brief 앞선 주자부터입니다. 타자는 공을 친 뒤에 맨 뒤로 들어온다. */
        const vector<BaseballRunner>& getRunners() const { return _listRunner; }
        const BallState&              getBall() const { return _ball; }
        const MatchState&             getMatch() const { return _match; }
        bool                          isOver() const { return _match.getPhase() == MatchPhase::Ended; }
        /** @brief 이닝입니다. 0 부터 센다. */
        int32 getInning() const { return _inning; }
        /** @brief 정규 이닝을 넘겼으면 true 입니다. */
        bool  isOvertime() const { return _inning >= _pCatalog->getRules()._inningCount; }
        int32 getBattingSide() const { return _bBottom == SW_TRUE ? SportsSide::kHome : SportsSide::kAway; }
        int32 getBallCount() const { return _ballCount; }
        int32 getStrikeCount() const { return _strikeCount; }
        int32 getOutCount() const { return _outCount; }
        /** @brief 지금 타석의 선수 번호(공격 팀)입니다. */
        int32 getBatter() const { return _listNextBatter[getBattingSide()]; }
        /** @brief 던질 구종의 번호입니다. */
        int32 getPitch() const { return _pitch; }
        /** @brief 날아오는 투구가 홈 베이스 위에서 지날 자리입니다. 투구가 날 때만 뜻이 있다. */
        const float3& getPitchTarget() const { return _pitchTarget; }
        /** @brief 이번 투구에 휘둘렀으면 true 입니다. */
        bool isSwingStarted() const { return _bSwingStarted == SW_TRUE; }
        /** @brief 도루를 걸어 두었으면 true 입니다. */
        bool isStealing() const { return _bStealing == SW_TRUE; }
        /** @brief 공을 쥔 수비입니다. */
        optional<int32> findCarrier() const { return _carrier != kNoPlayer ? optional<int32>{ _carrier } : nullopt; }
        /** @brief 투구를 누른 정도입니다. 1 이면 놓기에 가장 좋은 때이고, 누르지 않았으면 0 입니다. */
        float32 getPitchCharge() const;
        /** @brief 휘두를 때까지 온 정도입니다. 1 이면 누르기에 가장 좋은 때이고, 투구가 날지 않으면 0 입니다. */
        float32 getSwingCue() const;
        void    pollEvents( vector<BaseballEvent>& outListEvent );

        /**
         * @brief 리플렉션 상태 칸을 쓰고, 읽을 때 수와 번호가 이 판과 맞는지 봅니다. 규칙 · 능력치 · 구장은 저장하지 않으므로 같은 카탈로그와 팀으로 `initialize` 한 판에 읽습니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 경기 전에 읽어 둔 선수의 능력치(0 .. 1)입니다. */
        struct Skill
        {
            float32 _contact{ 0.0f };
            float32 _power{ 0.0f };
            float32 _speed{ 0.0f };
            float32 _arm{ 0.0f };
            float32 _control{ 0.0f };
        };

        void step();
        void enterPhase( BaseballPhase phase );
        // ---- 입력 ----
        /** @brief 쪽 @p side 가 이번 걸음에 누른 것입니다. 사람이 몰면 그 참가자의 입력이다. */
        BaseballInput makeInput( int32 side ) const;
        BaseballInput makePitchingInput() const;
        BaseballInput makeBattingInput() const;
        /** @brief 투구와 도루의 계획을 새로 세웁니다. */
        void planPitch();
        /** @brief 나간 투구를 보고 휘두를지와 때를 정합니다. */
        void planSwing();
        // ---- 투구 ----
        void startPitchSelect();
        void updatePitchSelect( const BaseballInput& pitching, const BaseballInput& batting, StepSeconds stepTime );
        void updateWindup( const BaseballInput& pitching, StepSeconds stepTime );
        /** @brief 누르고 있던 시간 @p holdTime(초)과 겨눈 자리 @p aim(존 절반의 비율, -1 .. 1)으로 던집니다. */
        void releasePitch( float32 holdTime, const float2& aim );
        /** @brief 투구가 홈 베이스 위에 닿을 때를 앞서 세어 `_arriveTime` 에 적습니다. */
        void updateArriveTime();
        void updatePitchFlight( const BaseballInput& batting, StepSeconds stepTime );
        // ---- 타석의 결과 ----
        /** @brief 휘두른 때와 공의 자리 @p platePoint 로 타구를 냅니다. 맞지 않았으면 false 입니다. */
        [[nodiscard]] bool tryHitBall( const float3& platePoint );
        void               catchPitch( bool bStrike );
        void               walkBatter();
        void               hitHomeRun();
        /** @brief 담장을 넘어간 공입니다. 주자마다 투구 전 베이스에서 @p baseCount 개를 받는다. */
        void awardBases( int32 baseCount );
        void addBatterRunner( bool bForced );
        // ---- 살아 있는 공 ----
        void startPlay();
        void updatePlay( const BaseballInput& pitching, const BaseballInput& batting, StepSeconds stepTime );
        /** @brief 공이 날아갈 길을 앞서 세고 가장 먼저 닿을 수 있는 자리를 고릅니다. 새로 쳤거나 튕겼을 때만 부른다. @p reaction 은 움직이기까지의 시간이다. */
        void planChase( Duration reaction );
        void updateLooseBall( StepSeconds stepTime );
        /** @brief 담장 밖으로 나간 공을 판정합니다. */
        void resolveOutOfBounds();
        /** @brief 지금 자리에서 타구의 페어를 정합니다. 파울이면 플레이를 끝내고 true 입니다. */
        [[nodiscard]] bool tryCallFoul();
        void               catchLooseBall();
        void               gainBall( int32 defender );
        void               updateHeldBall( const BaseballInput& pitching, StepSeconds stepTime );
        /** @brief 공을 쥔 수비가 밟거나 태그한 주자를 아웃시킵니다. 이닝이 끝났으면 true 입니다. */
        [[nodiscard]] bool retireRunners();
        /** @brief 던질 베이스입니다. 직접 밟으러 갈 곳은 `_carryPoint` 에 적는다. */
        optional<int32> chooseThrow( const BaseballInput& pitching );
        void            throwBall( int32 base );
        void            moveDefenders( StepSeconds stepTime );
        void            assignOrder( int32 defender );
        // ---- 주자 ----
        void startForcedRunners();
        /** @brief 베이스에 선 주자 가운데 뛸 만한 주자를 다음 베이스로 보냅니다. */
        void advanceRunners();
        /** @brief 앞이 비어 다음 베이스로 뛸 수 있으면 true 입니다. */
        bool canAdvance( int32 runner ) const;
        /** @brief 투구 전에 도루를 걸 수 있는 가장 앞의 주자입니다. 홈 도루는 없다. */
        optional<int32> findStealer() const;
        bool            hasMovingRunner() const;
        /** @brief 주자 @p runner 가 다음 베이스에 공보다 얼마나 먼저 닿는지(초)입니다. */
        float32 computeAdvanceMargin( int32 runner ) const;
        /** @brief 공이 베이스 @p base 까지 오는 데 걸리는 시간(초)입니다. */
        float32 computeBallTime( int32 base ) const;
        /** @brief 주자를 한 걸음 옮깁니다. 살아 있는 공이면 홈에 닿은 주자가 점수가 된다. 아직 뛰는 주자가 있으면 true 입니다. */
        bool    moveRunners( StepSeconds stepTime );
        float32 computeRunnerSpeed( const BaseballRunner& runner ) const;
        /** @brief 주자 @p runner 를 뺍니다. 뒤가 비어 앞 주자의 밀림이 풀린다. */
        void retireRunner( int32 runner, BaseballEventType type );
        // ---- 판의 흐름 ----
        void addOut( BaseballEventType type );
        bool isSideRetired() const { return _outCount >= _pCatalog->getRules()._outLimit; }
        void startDeadBall();
        void updateDeadBall( StepSeconds stepTime );
        void finishDeadBall();
        /** @brief 끝낼 때가 됐으면 판을 끝내고 true 입니다. */
        [[nodiscard]] bool tryFinishMatch();
        void               changeSides();
        void               pushEvent( BaseballEventType type, int32 side, int32 value );

        int32        getFieldingSide() const { return SportsSide::getOther( getBattingSide() ); }
        const Skill& getSkill( int32 side, int32 player ) const { return _listSkill[side * kTeamSize + player]; }
        float32      getPhaseTime() const { return _stepCount.getElapsedSince( _phaseStartStep, _timestep.getStep() ).count(); }
        float32      computeDefenderSpeed( int32 defender ) const;
        /** @brief 수비가 땅 자리 @p point 에 닿는 가장 짧은 시간(초)입니다. @p excluded 는 뺀다. */
        float32 computeReachTime( const float3& point, int32 excluded ) const;
        float32 computeThrowSpeed( int32 defender ) const;
        float3  getBasePoint( int32 base ) const { return _pCatalog->getField().computeBasePoint( static_cast<float32>( base ) ); }

    private:
        const BaseballCatalog* _pCatalog; ///< 빌린 규칙. `initialize` 뒤에는 늘 있다
        const BaseballBotDef*  _pBot;     ///< `_pCatalog` 안의 난이도 줄
        PROPERTY( NoSave )
        BallShapeWorld _world; ///< 구장에서 지은 도형
        PROPERTY( NoSave )
        vector<Skill> _listSkill; ///< 안방 팀 아홉, 원정 팀 아홉
        PROPERTY( NoSave )
        vector<float3> _listPath; ///< 앞서 센 공의 자리(버퍼를 다시 쓴다)
        PROPERTY( NoSave )
        vector<FieldOrder> _listOrder; ///< 할 일 나누기의 답(버퍼를 다시 쓴다)
        PROPERTY( NoSave )
        NotificationBuffer<BaseballEvent> _eventBuffer;
        PROPERTY( NoSave )
        array<uint8, SportsSide::kCount> _arrHuman;
        PROPERTY( NoSave )
        uint8 _bBotsHeld;

        PROPERTY( RuntimeState )
        FixedTimestep _timestep{};
        PROPERTY( RuntimeState )
        BaseballStepCount _stepCount{};
        PROPERTY( RuntimeState )
        BaseballStepCount _phaseStartStep{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        MatchState _match{};
        PROPERTY( RuntimeState )
        BallState _ball{};
        PROPERTY( RuntimeState )
        vector<BaseballDefender> _listDefender{};
        PROPERTY( RuntimeState )
        vector<BaseballRunner> _listRunner{};
        PROPERTY( RuntimeState )
        vector<BaseballInput> _listInput{}; ///< 쪽마다 하나(`SportsSide`)
        PROPERTY( RuntimeState )
        vector<int32> _listNextBatter{}; ///< 쪽마다 다음에 칠 선수
        PROPERTY( RuntimeState )
        BaseballBotPlan _botPlan{};
        PROPERTY( RuntimeState )
        BaseballPhase _phase{ BaseballPhase::DeadBall };
        PROPERTY( RuntimeState )
        Countdown _phaseTimer{}; ///< 투구 제한 시간 · 죽은 공의 시간
        PROPERTY( RuntimeState )
        Countdown _botTimer{}; ///< 봇 투수가 고르는 시간
        PROPERTY( RuntimeState )
        Countdown _throwTimer{}; ///< 쥔 공은 던지기까지, 임자 없는 공은 `_lastTouch` 가 다시 잡기까지
        PROPERTY( RuntimeState )
        Countdown _chaseTimer{}; ///< 공을 `_chasePoint` 에서 잡기까지
        PROPERTY( RuntimeState )
        Countdown _quietTimer{};
        PROPERTY( RuntimeState )
        float3 _chasePoint{}; ///< 임자 없는 공을 잡으러 갈 땅 자리
        PROPERTY( RuntimeState )
        float3 _carryPoint{}; ///< 공을 쥔 수비가 갈 땅 자리
        PROPERTY( RuntimeState )
        float3 _pitchTarget{};
        PROPERTY( RuntimeState )
        float32 _arriveTime{ 0.0f }; ///< 던진 뒤 홈 베이스 위에 닿기까지(초)
        PROPERTY( RuntimeState )
        float32 _swingOffset{ 0.0f }; ///< 휘두른 때가 어긋난 시간(초). 음수면 이르다
        PROPERTY( RuntimeState )
        float32 _swingAim{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _pitch{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _inning{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _ballCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _strikeCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _outCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _pendingScore{ 0 }; ///< 이 플레이에서 홈을 밟은 점수. 셋째 아웃이 포스 · 뜬공이면 지워진다
        PROPERTY( RuntimeState, Min = -1, Max = 8 )
        int32 _carrier{ kNoPlayer };
        PROPERTY( RuntimeState, Min = -1, Max = 8 )
        int32 _lastTouch{ kNoPlayer };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBottom{ SW_FALSE }; ///< 말(안방 팀의 공격)이다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bClockPitch{ SW_FALSE }; ///< 제한 시간이 다 돼 저절로 던지는 중이다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bStealing{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bSwingStarted{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRunPushed{ SW_FALSE }; ///< 한 베이스 더 뛰라고 시켰다. 가장 먼저 뛸 수 있게 된 주자가 쓴다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBatterDone{ SW_FALSE }; ///< 이 타석이 끝났다. 다음 투구는 다음 타자다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bOffBat{ SW_FALSE }; ///< 임자 없는 공이 타구다(송구가 아니다)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bAirborne{ SW_FALSE }; ///< 타구가 아직 아무것에도 닿지 않았다. 잡으면 뜬공 아웃이다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bFairKnown{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bCatchExpected{ SW_FALSE }; ///< 뜬공이 잡힐 것 같다. 주자는 베이스를 지킨다
    };
} // namespace sw
