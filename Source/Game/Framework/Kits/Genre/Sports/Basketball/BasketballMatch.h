/**
 * @file BasketballMatch.h
 * @brief 농구 3대3 하프코트 한 판의 규칙입니다. 두 팀이 림 하나를 두고 드리블 · 패스 · 슛 · 블록 · 스틸 · 리바운드로 겨룹니다.
 * @details 슛은 놓는 때 · 거리 · 수비로 겨눈 곳만 흔들고, 들어가는지는 공의 물리(`BallDef::step`)와 림 · 백보드가 정한다.
 *          골 · 공격 시간 위반 · 장외는 죽은 공이다. 잠깐 뒤 상대가 첫 자리에서 다시 시작한다. 먼저 제한 점수에 닿거나 시간이 다 됐을 때 앞선 팀이 이기고, 같으면 다음 득점이 끝낸다.
 *          고정 걸음과 시드 난수만 쓰므로 같은 입력이면 같은 판이다. 봇도 사람과 같은 입력(`BasketballInput`)을 낸다 — 봇만의 지름길이 없다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/array.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallShapeWorld.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/PeriodClock.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsSide.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/TeamBrain.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BasketballStepTag;
    /** @brief 농구 판의 고정 걸음 수입니다. */
    using BasketballStepCount = StepCount<BasketballStepTag>;

    struct SportsTeamDef;

    /** @brief 참가자 한 명의 입력입니다. 단추의 뜻은 공을 가졌는지에 따라 갈립니다. 눌림(`Pressed`)은 다음 걸음 하나에만 반영합니다. */
    REFLECT()
    struct BasketballInput
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _moveX{ 0.0f }; ///< -1 .. 1
        PROPERTY()
        float32 _moveZ{ 0.0f };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bShootPressed{ SW_FALSE }; ///< 공이 있으면 슛을 시작하고, 없으면 뛰어오른다(블록 · 리바운드)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bShootHeld{ SW_FALSE }; ///< 떼는 순간 던진다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bPassPressed{ SW_FALSE }; ///< 공이 있으면 패스하고, 없으면 공을 빼앗는다
    };

    /** @brief 판에서 일어난 일의 종류입니다. 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class BasketballEventType : uint8
    {
        ShotTaken = 0, ///< `_value` 는 들어가면 얻는 점수이다
        Scored,        ///< `_value` 는 점수이다
        Rebound,
        Passed,
        Stolen,
        Blocked,
        ShotClockExpired,
        OutOfBounds,
        PeriodEnded, ///< 선수가 없다
        Count,
    };

    /** @brief 판에서 일어난 일 하나입니다. */
    struct BasketballEvent
    {
        optional<int32>     _player{}; ///< 한 선수. 공을 잃은 일이면 잃은 쪽이다
        int32               _value{ 0 };
        BasketballEventType _type{ BasketballEventType::ShotTaken };
    };

    /** @brief 선수 한 명의 상태입니다. 번호는 안방 팀 0 .. 2, 원정 팀 3 .. 5 다. */
    REFLECT()
    struct BasketballPlayer
    {
        REFLECT_BODY();

        PROPERTY()
        FieldPlayer _body{};
        PROPERTY()
        FieldOrder _order{}; ///< 마지막 생각에서 받은 할 일
        PROPERTY()
        BasketballInput _botInput{}; ///< 마지막 생각에서 정한 단추(이동은 할 일에서 낸다)
        PROPERTY()
        Countdown _thinkTimer{};
        PROPERTY()
        Countdown _jumpTimer{}; ///< 떠 있는 동안 남은 시간
        PROPERTY()
        Countdown _defenseCooldown{};
        PROPERTY()
        float32 _botHoldTime{ 0.0f }; ///< 봇이 슛을 누르고 있을 시간(초)
    };

    /**
     * @class BasketballMatch
     * @brief 한 판입니다. 점수와 끝은 안의 `MatchState`(팀 둘, 팀마다 참가자 하나)가 가지고 있습니다.
     */
    REFLECT()
    class SW_KIT_API BasketballMatch
    {
    public:
        static constexpr int32 kTeamSize    = BasketballCatalog::kTeamSize;
        static constexpr int32 kPlayerCount = kTeamSize * SportsSide::kCount;
        static constexpr int32 kNoPlayer    = constant::InvalidIndex::kInt32; ///< 상태 바이트 칸의 "없음"

        static constexpr const utf8* kShootingStat = "shooting";
        static constexpr const utf8* kSpeedStat    = "speed";
        static constexpr const utf8* kHandlingStat = "handling";
        static constexpr const utf8* kDefenseStat  = "defense";
        static constexpr const utf8* kReboundStat  = "rebound";
        /** @brief 선수마다 있어야 하는 능력치입니다(`SportsTeamCatalog::validateTeam`). */
        static constexpr const utf8* kArrStatName[] = { kShootingStat, kSpeedStat, kHandlingStat, kDefenseStat, kReboundStat };

        REFLECT_BODY();

        BasketballMatch();

        /**
         * @brief 두 팀의 판을 준비합니다. 능력치는 `SportsTeamCatalog::validateTeam` 을 지난 팀이어야 합니다.
         * @param catalog 규칙 · 코트 · 수치. 빌려 쓰므로 판보다 오래 살아야 합니다.
         * @param bot 봇 난이도. @p catalog 안의 줄입니다.
         */
        void initialize( const BasketballCatalog& catalog, const BasketballBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed );
        /** @brief 안방 팀의 공으로 시작합니다. */
        void start();
        /** @brief 프레임 시간을 고정 걸음으로 나눠 진행합니다. */
        void update( GameSeconds frameTime );

        /** @brief 쪽 @p side 의 조작 선수를 사람이 모는지 정합니다. 아니면 봇이 몬다. */
        void setHuman( int32 side, bool bHuman );
        bool isHuman( int32 side ) const { return _arrHuman[side] == SW_TRUE; }
        /** @brief 참이면 봇이 아무것도 누르지 않고 제자리에 섭니다. */
        void setBotsHeld( bool bHeld ) { _bBotsHeld = bHeld ? SW_TRUE : SW_FALSE; }
        /** @brief 쪽 @p side 를 모는 참가자의 입력입니다. 눌림은 다음 걸음까지 모읍니다. */
        void setInput( int32 side, const BasketballInput& input );

        const vector<BasketballPlayer>& getPlayers() const { return _listPlayer; }
        const BallState&                getBall() const { return _ball; }
        const MatchState&               getMatch() const { return _match; }
        const PeriodClock&              getClock() const { return _clock; }
        bool                            isOver() const { return _match.getPhase() == MatchPhase::Ended; }
        /** @brief 공을 든 선수입니다. */
        optional<int32> findCarrier() const { return _carrier != kNoPlayer ? optional<int32>{ _carrier } : nullopt; }
        /** @brief 쪽 @p side 의 사람이 지금 모는 선수입니다. */
        int32   getActivePlayer( int32 side ) const { return _listActive[side]; }
        float32 getShotClock() const { return _shotClock.getRemaining(); }
        bool    isDeadBall() const { return _deadBallTimer.isActive(); }
        /** @brief 슛을 누른 정도입니다. 1 이면 놓기에 가장 좋은 때이고 넘으면 늦었다. 누르지 않았으면 0 입니다. */
        float32 getShotCharge() const;
        /** @brief 선수 @p player 가 뛰어오른 높이(m)입니다. */
        float32 computeJumpLift( int32 player ) const;

        /** @brief 지난 꺼냄 뒤의 사건입니다. 다음 호출까지 유효합니다. */
        [[nodiscard]] const vector<BasketballEvent>& takeEvents() { return _eventBuffer.takeAll(); }

        /**
         * @brief 리플렉션 상태 칸을 쓰고, 읽을 때 선수 · 참가자 수가 이 판과 맞는지 봅니다. 규칙 · 능력치 · 코트는 저장하지 않으므로 같은 카탈로그와 팀으로 `initialize` 한 판에 읽습니다.
         */
        SW_DECLARE_STATE_IO();

        static int32 getSide( int32 player ) { return player / kTeamSize; }

    private:
        /** @brief 경기 전에 읽어 둔 선수의 능력치(0 .. 1)입니다. */
        struct Skill
        {
            float32 _shooting{ 0.0f };
            float32 _speed{ 0.0f };
            float32 _handling{ 0.0f };
            float32 _defense{ 0.0f };
            float32 _rebound{ 0.0f };
        };

        void step();
        // ---- 생각 ----
        /** @brief 생각할 때가 된 선수에게 할 일과 단추를 새로 정합니다. */
        void updateThinking( StepSeconds stepTime );
        /** @brief 선수 @p player 의 할 일을 팀에서 나눠 받습니다. */
        void assignOrder( int32 player );
        void thinkWithBall( int32 player );
        /** @brief 가장 비어 있는 편입니다. */
        int32 findOpenTeammate( int32 player, float32& outOpenness ) const;
        void  thinkWithoutBall( int32 player );
        /** @brief 선수 @p player 가 이번 걸음에 누른 것입니다. 사람이 모는 선수면 그 참가자의 입력이다. */
        BasketballInput makeInput( int32 player ) const;
        /** @brief 사람이 모는 선수를 공에 맞춰 바꿉니다. */
        void updateActivePlayers();
        // ---- 몸 ----
        void    movePlayers( const array<BasketballInput, kPlayerCount>& arrInput, StepSeconds stepTime );
        float32 computeMaxSpeed( int32 player ) const;
        // ---- 공 다루기 ----
        void applyActions( int32 player, const BasketballInput& input );
        void applyCarrierAction( int32 player, const BasketballInput& input );
        void applyDefenderAction( int32 player, const BasketballInput& input );
        void shoot( int32 player );
        void pass( int32 player, const float3& direction );
        /** @brief 공을 @p state 로 날립니다. 떨어질 곳을 한 번 앞서 셉니다. */
        void launchBall( int32 player, const BallState& state );
        void gainBall( int32 player );
        void updateHeldBall();
        void updateLooseBall( StepSeconds stepTime );
        /** @brief 떠 있는 상대의 손에 걸린 슛을 쳐 냅니다. 쳐 냈으면 true 입니다. */
        bool tryBlockShot();
        /** @brief 손이 닿는 선수 가운데 가장 가까운 한 명이 공을 잡습니다. */
        void catchLooseBall();
        /** @brief 슛이 손을 떠나는 자리입니다. 림 바로 밑이면 손을 바깥으로 뺀다. */
        float3 computeReleasePoint( int32 player ) const;
        /** @brief 임자 없는 공이 손 높이로 내려오는 자리를 앞서 셉니다. 공을 새로 던졌거나 튕겼을 때만 부른다. */
        void refreshLandingPoint();
        // ---- 판의 흐름 ----
        void score( int32 side, int32 points );
        void startDeadBall( int32 nextSide );
        /** @brief 모두 자리에 세우고 쪽 @p side 의 첫 선수에게 공을 줍니다. */
        void restartPlay( int32 side );
        void updateClocks( StepSeconds stepTime );
        /** @brief 시간이 다 된 구간을 닫습니다. 다음 구간 · 연장 · 끝 가운데 하나다. */
        void finishPeriod();
        void pushEvent( BasketballEventType type, optional<int32> player, int32 value );

        float3      getRimGround() const;
        GameSeconds getChargeTime() const { return _stepCount.getElapsedSince( _chargeStartStep, _timer.getStep() ); }
        float32     computeRimDistance( int32 player ) const;
        /** @brief 림에서 선수 @p player 쪽을 보는 수평 방향입니다. 림 바로 밑이면 -Z 다. */
        float3 computeRimOutward( int32 player ) const;
        /** @brief 가장 가까운 상대까지의 거리와 그 상대의 번호입니다. */
        float32 findNearestOpponent( int32 player, int32& outOpponent ) const;
        /** @brief 방향 @p direction 에 가장 맞는 편입니다. */
        int32 findPassTarget( int32 player, const float3& direction ) const;

    private:
        const BasketballCatalog* _pCatalog; ///< 빌린 규칙. `initialize` 뒤에는 늘 있다
        const BasketballBotDef*  _pBot;     ///< `_pCatalog` 안의 난이도 줄
        PROPERTY( NoSave )
        BallShapeWorld _world; ///< 코트에서 지은 도형
        PROPERTY( NoSave )
        vector<Skill> _listSkill; ///< 선수 번호 순서
        PROPERTY( NoSave )
        vector<float3> _listPath; ///< 앞서 센 공의 자리(버퍼를 다시 쓴다)
        PROPERTY( NoSave )
        vector<FieldOrder> _listOrder; ///< 할 일 나누기의 답(버퍼를 다시 쓴다)
        PROPERTY( NoSave )
        NotificationBuffer<BasketballEvent> _eventBuffer;
        PROPERTY( NoSave )
        array<uint8, SportsSide::kCount> _arrHuman;
        PROPERTY( NoSave )
        uint8 _bBotsHeld;

        PROPERTY( RuntimeState )
        FixedStepTimer _timer{};
        PROPERTY( RuntimeState )
        BasketballStepCount _stepCount{};
        PROPERTY( RuntimeState )
        BasketballStepCount _chargeStartStep{}; ///< 슛을 누르기 시작한 걸음. `_bCharging` 일 때만 뜻이 있다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        MatchState _match{};
        PROPERTY( RuntimeState )
        PeriodClock _clock{};
        PROPERTY( RuntimeState )
        BallState _ball{};
        PROPERTY( RuntimeState )
        vector<BasketballPlayer> _listPlayer{};
        PROPERTY( RuntimeState )
        vector<BasketballInput> _listInput{}; ///< 쪽마다 하나(`SportsSide`)
        PROPERTY( RuntimeState )
        vector<int32> _listActive{}; ///< 쪽마다 사람이 모는 선수
        PROPERTY( RuntimeState )
        Countdown _shotClock{};
        PROPERTY( RuntimeState )
        Countdown _deadBallTimer{};
        PROPERTY( RuntimeState )
        Countdown _throwTimer{}; ///< 도는 동안 `_lastTouch` 는 공을 잡지 못한다
        PROPERTY( RuntimeState )
        float3 _landingPoint{}; ///< 임자 없는 공을 잡으러 갈 땅 자리
        PROPERTY( RuntimeState, Min = -1, Max = 5 )
        int32 _carrier{ kNoPlayer };
        PROPERTY( RuntimeState, Min = -1, Max = 5 )
        int32 _lastTouch{ kNoPlayer };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        int32 _attackSide{ SportsSide::kHome }; ///< 공격하는 쪽. 죽은 공이면 다음에 공을 받을 쪽이다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _shotScore{ 0 }; ///< 날아가는 슛이 들어가면 얻는 점수. 0 이면 슛이 아니다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bShotLive{ SW_FALSE }; ///< 슛이 림 아래로 내려오기 전이다. 블록만 된다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bPassLive{ SW_FALSE }; ///< 패스가 아직 바닥에 닿지 않았다. 상대는 손에 걸려야 가로챈다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bCharging{ SW_FALSE }; ///< 든 선수가 슛을 누르고 있다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bPeriodOver{ SW_FALSE }; ///< 시간은 다 됐고 날아가는 슛의 결과를 기다린다
    };
} // namespace sw
