/**
 * @file SoccerMatch.h
 * @brief 축구 5대5 한 판의 규칙입니다. 벽으로 둘러싼 경기장에서 두 팀이 드리블 · 패스 · 슛 · 태클 · 골키퍼로 겨룹니다.
 * @details 공은 벽과 지붕에 튕겨 늘 산 공이다 — 스로인 · 코너 · 오프사이드가 없다. 죽은 공은 골 · 뒤에서 한 태클의 반칙 · 구간 끝뿐이고, 잠깐 뒤 킥오프나 프리킥으로 잇는다.
 *          정규 구간이 동점으로 끝나면 연장이고, 연장은 먼저 넣은 쪽이 이긴다. 아무도 못 넣으면 비긴다.
 *          공의 앞날은 공을 새로 찼거나 몸에 맞아 꺾였을 때만 세고, 누가 어디서 먼저 닿는지는 그 길 위에서 셈한다(경기장이 바뀌지 않아 벽에 튕긴 뒤도 같은 길이다).
 *          고정 걸음과 시드 난수만 쓰므로 같은 입력이면 같은 판이다. 봇도 사람과 같은 입력(`SoccerInput`)을 낸다. 골키퍼는 늘 봇이다.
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
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/SoccerCatalog.h"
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
    struct SoccerStepTag;
    /** @brief 축구 판의 고정 걸음 수입니다. */
    using SoccerStepCount = StepCount<SoccerStepTag>;

    struct SportsTeamDef;

    /** @brief 참가자 한 명의 입력입니다. 눌림(`Pressed`)은 다음 걸음 하나에만 반영합니다. */
    REFLECT()
    struct SoccerInput
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _moveX{ 0.0f }; ///< -1 .. 1. 슛을 떼는 순간에는 골문 안 좌우의 겨눔이다
        PROPERTY()
        float32 _moveZ{ 0.0f };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bShootPressed{ SW_FALSE }; ///< 슛을 누르기 시작한다(공이 있을 때만)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bShootHeld{ SW_FALSE }; ///< 떼는 순간 찬다. 오래 누를수록 세고 높다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCurlHeld{ SW_FALSE }; ///< 슛을 떼는 순간 누르고 있으면 감아 찬다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bPassPressed{ SW_FALSE }; ///< 공이 있으면 패스하고, 없으면 태클한다
    };

    /** @brief 판에서 일어난 일의 종류입니다. 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class SoccerEventType : uint8
    {
        ShotTaken = 0,
        Scored, ///< 자책골이면 선수가 없다
        Passed,
        Stolen,  ///< 태클로 빼앗았거나 패스를 가로챘다
        Saved,   ///< 골키퍼가 슛을 잡았거나 쳐 냈다
        Blocked, ///< 슛이 상대의 몸에 맞았다
        Foul,
        PeriodEnded, ///< 선수도 쪽도 없다
        Count,
    };

    /** @brief 판에서 일어난 일 하나입니다. */
    struct SoccerEvent
    {
        optional<int32> _player{};
        optional<int32> _side{}; ///< 한 쪽. 골이면 점수를 얻은 쪽이다
        SoccerEventType _type{ SoccerEventType::ShotTaken };
    };

    /** @brief 선수 한 명의 상태입니다. 번호는 안방 팀 0 .. 4, 원정 팀 5 .. 9 이고 팀마다 첫 번호가 골키퍼다. */
    REFLECT()
    struct SoccerPlayer
    {
        REFLECT_BODY();

        PROPERTY()
        FieldPlayer _body{};
        PROPERTY()
        FieldOrder _order{}; ///< 마지막 생각에서 받은 할 일
        PROPERTY()
        SoccerInput _botInput{}; ///< 마지막 생각에서 정한 단추(이동은 할 일에서 낸다)
        PROPERTY()
        Countdown _thinkTimer{};
        PROPERTY()
        Countdown _tackleCooldown{};
        PROPERTY()
        Countdown _recoverTimer{}; ///< 헛친 태클 뒤 서지 못하는 동안
        PROPERTY()
        float32 _botHoldTime{ 0.0f }; ///< 봇이 슛을 누르고 있을 시간(초)
        PROPERTY( Min = -1.0, Max = 1.0 )
        float32 _botAim{ 0.0f }; ///< 봇이 슛을 뗄 때의 겨눔(`SoccerInput::_moveX`)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bBotCurl{ SW_FALSE };
    };

    /**
     * @class SoccerMatch
     * @brief 한 판입니다. 점수와 끝은 안의 `MatchState`(팀 둘, 팀마다 참가자 하나)가 가지고 있습니다.
     */
    REFLECT()
    class SW_KIT_API SoccerMatch
    {
    public:
        static constexpr int32 kTeamSize    = SoccerCatalog::kTeamSize;
        static constexpr int32 kPlayerCount = kTeamSize * SportsSide::kCount;
        static constexpr int32 kNoPlayer    = constant::InvalidIndex::kInt32; ///< 상태 바이트 칸의 "없음"

        static constexpr const utf8* kSpeedStat  = "speed";
        static constexpr const utf8* kShotStat   = "shooting";
        static constexpr const utf8* kPassStat   = "passing";
        static constexpr const utf8* kTackleStat = "tackling";
        static constexpr const utf8* kKeeperStat = "keeping";
        /** @brief 선수마다 있어야 하는 능력치입니다(`SportsTeamCatalog::validateTeam`). 팀 표의 첫 줄이 골키퍼다. */
        static constexpr const utf8* kArrStatName[] = { kSpeedStat, kShotStat, kPassStat, kTackleStat, kKeeperStat };

        REFLECT_BODY();

        SoccerMatch();

        /**
         * @brief 두 팀의 판을 준비합니다. 능력치는 `SportsTeamCatalog::validateTeam` 을 지난 팀이어야 합니다.
         * @param catalog 규칙 · 경기장 · 수치. 빌려 쓰므로 판보다 오래 살아야 합니다.
         * @param bot 봇 난이도. @p catalog 안의 줄입니다.
         */
        void initialize( const SoccerCatalog& catalog, const SoccerBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed );
        /** @brief 안방 팀의 킥오프로 시작합니다. */
        void start();
        /** @brief 프레임 시간을 고정 걸음으로 나눠 진행합니다. */
        void update( GameSeconds frameTime );

        /** @brief 쪽 @p side 의 조작 선수를 사람이 모는지 정합니다. 아니면 봇이 몬다. */
        void setHuman( int32 side, bool bHuman );
        bool isHuman( int32 side ) const { return _arrHuman[side] == SW_TRUE; }
        /** @brief 참이면 봇이 아무것도 누르지 않고 제자리에 섭니다. */
        void setBotsHeld( bool bHeld ) { _bBotsHeld = bHeld ? SW_TRUE : SW_FALSE; }
        /** @brief 쪽 @p side 를 모는 참가자의 입력입니다. 눌림은 다음 걸음까지 모읍니다. */
        void setInput( int32 side, const SoccerInput& input );

        const vector<SoccerPlayer>& getPlayers() const { return _listPlayer; }
        const BallState&            getBall() const { return _ball; }
        const MatchState&           getMatch() const { return _match; }
        const PeriodClock&          getClock() const { return _clock; }
        bool                        isOver() const { return _match.getPhase() == MatchPhase::Ended; }
        /** @brief 공을 든 선수입니다. */
        optional<int32> findCarrier() const { return _carrier != kNoPlayer ? optional<int32>{ _carrier } : nullopt; }
        /** @brief 쪽 @p side 의 사람이 지금 모는 선수입니다. 골키퍼는 아니다. */
        int32 getActivePlayer( int32 side ) const { return _listActive[side]; }
        bool  isDeadBall() const { return _deadBallTimer.isActive(); }
        /** @brief 슛의 세기(0 .. 1)입니다. 누르지 않았으면 0 입니다. */
        float32 getShotCharge() const;
        /** @brief 선수 @p player 에게서 노리는 골까지의 땅 위 거리입니다. */
        float32 computeGoalDistance( int32 player ) const;
        void    pollEvents( vector<SoccerEvent>& outListEvent );

        /**
         * @brief 리플렉션 상태 칸을 쓰고, 읽을 때 선수 · 참가자 수가 이 판과 맞는지 봅니다. 규칙 · 능력치 · 경기장은 저장하지 않으므로 같은 카탈로그와 팀으로 `initialize` 한 판에 읽습니다.
         */
        SW_DECLARE_STATE_IO();

        static int32 getSide( int32 player ) { return player / kTeamSize; }
        static bool  isKeeper( int32 player ) { return player % kTeamSize == 0; }

    private:
        /** @brief 경기 전에 읽어 둔 선수의 능력치(0 .. 1)입니다. */
        struct Skill
        {
            float32 _speed{ 0.0f };
            float32 _shot{ 0.0f };
            float32 _pass{ 0.0f };
            float32 _tackle{ 0.0f };
            float32 _keeper{ 0.0f };
        };

        /** @brief 선수가 임자 없는 공을 만나는 곳과 그때까지의 시간입니다. */
        struct Arrival
        {
            float3  _position{};
            float32 _seconds{ 0.0f };
        };

        void step();
        /** @brief 산 공의 한 걸음입니다. 단추 → 공 → 시계 차례다. */
        void stepLiveBall( const array<SoccerInput, kPlayerCount>& arrInput, StepSeconds stepTime );

        // ---- 생각 ----
        /** @brief 생각할 때가 된 선수에게 할 일과 단추를 새로 정합니다. */
        void updateThinking( StepSeconds stepTime );
        /** @brief 필드 선수 @p player 의 할 일을 팀에서 나눠 받습니다. */
        void assignOrder( int32 player );
        /** @brief 골키퍼 @p player 가 설 자리입니다. 날아오는 슛의 길 위, 나가서 잡을 공, 공과 골 사이의 차례로 고른다. */
        void assignKeeperOrder( int32 player );
        /** @brief 앞날의 길이 쪽 @p side 의 골키퍼 앞 선을 지나는 자리입니다. 지나지 않으면 없다. */
        optional<float3> findShotCrossing( int32 side ) const;
        void             thinkWithBall( int32 player );
        void             thinkWithoutBall( int32 player );
        /** @brief 선수 @p player 가 이번 걸음에 누른 것입니다. 사람이 모는 선수면 그 참가자의 입력이다. */
        SoccerInput makeInput( int32 player ) const;
        /** @brief 사람이 모는 선수를 공에 가장 먼저 닿을 편으로 바꿉니다. */
        void updateActivePlayers();

        // ---- 공의 앞날 ----
        /** @brief 임자 없는 공이 갈 길을 앞서 셉니다. 공을 새로 찼거나 꺾였거나 센 길이 끝났을 때만 부른다. */
        void refreshPath();
        /** @brief 임자 없는 공에 선수 @p player 가 가장 먼저 닿는 곳입니다. */
        Arrival computeArrival( int32 player ) const;
        /** @brief 쪽 @p side 의 필드 선수 가운데 가장 먼저 닿는 곳입니다. */
        Arrival computeFirstArrival( int32 side ) const;

        // ---- 몸 ----
        void    movePlayers( const array<SoccerInput, kPlayerCount>& arrInput, StepSeconds stepTime );
        float32 computeMaxSpeed( int32 player ) const;

        // ---- 공 다루기 ----
        void applyCarrierAction( int32 player, const SoccerInput& input );
        /** @brief 공을 든 상대에게 태클합니다. 빼앗기 · 헛치기 · 반칙 가운데 하나다. */
        void tackle( int32 player );
        void shoot( int32 player, const SoccerInput& input );
        /** @brief 편 @p target 이 달려갈 앞으로 공을 굴립니다. */
        void rollPass( int32 player, int32 target );
        /** @brief 공을 @p state 로 찹니다. 앞날의 길을 새로 센다. */
        void launchBall( int32 player, const BallState& state );
        void gainBall( int32 player );
        void updateHeldBall( StepSeconds stepTime );
        /** @brief 든 공을 발 앞에 놓습니다. 골라인을 넘어 들고 갈 수 없게 경기장 안으로 자른다. */
        void placeHeldBall();
        void updateLooseBall( StepSeconds stepTime );
        /** @brief 이번 걸음에 공이 쪽 @p side 가 노리는 골라인을 온전히 넘었으면 true 입니다. */
        bool isGoalScored( int32 side, const float3& previous ) const;
        /** @brief 손이 닿는 골키퍼가 공을 잡거나 쳐 냅니다. 건드렸으면 true 입니다. */
        bool tryKeeperTouch();
        /** @brief 발로 잡을 수 있는 공을 가장 가까운 한 명이 잡습니다. */
        void controlLooseBall();
        /** @brief 잡기에는 빠르거나 높은 공을 몸으로 튕깁니다. */
        void deflectLooseBall();

        // ---- 판의 흐름 ----
        void score( int32 side );
        /** @brief 공을 죽입니다. @p freeKicker 가 있으면 그 선수의 자리에서 프리킥, 없으면 쪽 @p nextSide 의 킥오프로 잇는다. */
        void startDeadBall( int32 nextSide, optional<int32> freeKicker );
        void restartPlay();
        /** @brief 모두 킥오프 자리에 세웁니다. 공을 받을 선수를 돌려줍니다. */
        int32 placeKickOff();
        /** @brief 프리킥 자리에서 상대를 물립니다. 공을 받을 선수를 돌려줍니다. */
        int32 placeFreeKick();
        /** @brief 시간이 다 된 구간을 닫습니다. 다음 구간 · 연장 · 끝 가운데 하나다. */
        void finishPeriod();
        void pushEvent( SoccerEventType type, optional<int32> player, optional<int32> side );

        /** @brief 산 공인데 든 선수가 없으면 true 입니다. 이때만 앞날의 길(`_listPath`)이 있다. */
        bool isLooseBall() const { return _carrier == kNoPlayer && isDeadBall() == false; }
        /** @brief 방금 찬 선수라 아직 제 공을 건드리지 못하면 true 입니다. */
        bool isJustKickedBy( int32 player ) const { return player == _lastTouch && _kickTimer.isActive(); }
        /** @brief 선수 @p player 가 태클할 상대가 공을 들었으면 true 입니다. 골키퍼는 태클하지도 당하지도 않는다. */
        bool canTackleCarrier( int32 player ) const { return _carrier != kNoPlayer && getSide( _carrier ) != getSide( player ) && isKeeper( _carrier ) == false && isKeeper( player ) == false; }
        /** @brief 쪽 @p side 가 공격하는 쪽입니다. +Z 면 1, -Z 면 -1 이다. */
        static float32 getAttackSign( int32 side ) { return side == SportsSide::kHome ? 1.0f : -1.0f; }
        static int32   getKeeper( int32 side ) { return side * kTeamSize; }
        static int32   getFirstField( int32 side ) { return side * kTeamSize + 1; }
        /** @brief 공격 방향 좌표의 자리 @p spot 을 경기장 자리로 옮깁니다. */
        static float3 toField( int32 side, const float2& spot ) { return float3::fromHorizontal( spot * getAttackSign( side ) ); }
        /** @brief 쪽 @p side 가 노리는 골의 바닥 가운데입니다. */
        float3      getTargetGoal( int32 side ) const { return float3::UnitZ * ( getAttackSign( side ) * _pCatalog->getField()._halfLength ); }
        float3      getOwnGoal( int32 side ) const { return -getTargetGoal( side ); }
        GameSeconds getChargeTime() const { return _stepCount.getElapsedSince( _chargeStartStep, _timestep.getStep() ); }
        /** @brief 가장 가까운 상대 필드 선수까지의 거리입니다. */
        float32 computeOpenness( int32 player ) const;

    private:
        const SoccerCatalog* _pCatalog; ///< 빌린 규칙. `initialize` 뒤에는 늘 있다
        const SoccerBotDef*  _pBot;     ///< `_pCatalog` 안의 난이도 줄
        PROPERTY( NoSave )
        BallShapeWorld _world; ///< 경기장에서 지은 도형
        PROPERTY( NoSave )
        FieldBounds _bounds; ///< 선수와 든 공이 있을 수 있는 땅
        PROPERTY( NoSave )
        vector<Skill> _listSkill; ///< 선수 번호 순서
        PROPERTY( NoSave )
        vector<FieldOrder> _listOrder; ///< 할 일 나누기의 답(버퍼를 다시 쓴다)
        PROPERTY( NoSave )
        NotificationBuffer<SoccerEvent> _eventBuffer;
        PROPERTY( NoSave )
        array<uint8, SportsSide::kCount> _arrHuman;
        PROPERTY( NoSave )
        uint8 _bBotsHeld;

        PROPERTY( RuntimeState )
        FixedTimestep _timestep{};
        PROPERTY( RuntimeState )
        SoccerStepCount _stepCount{};
        PROPERTY( RuntimeState )
        SoccerStepCount _chargeStartStep{}; ///< 슛을 누르기 시작한 걸음. `_bCharging` 일 때만 뜻이 있다
        PROPERTY( RuntimeState )
        SoccerStepCount _pathStartStep{}; ///< `_listPath` 를 센 걸음
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        MatchState _match{};
        PROPERTY( RuntimeState )
        PeriodClock _clock{};
        PROPERTY( RuntimeState )
        BallState _ball{};
        PROPERTY( RuntimeState )
        vector<SoccerPlayer> _listPlayer{};
        PROPERTY( RuntimeState )
        vector<SoccerInput> _listInput{}; ///< 쪽마다 하나(`SportsSide`)
        PROPERTY( RuntimeState )
        vector<int32> _listActive{}; ///< 쪽마다 사람이 모는 선수
        PROPERTY( RuntimeState )
        vector<float3> _listPath{}; ///< 임자 없는 공이 걸음마다 있을 자리. 다시 세면 저장 전과 끝이 달라져 싣는다
        PROPERTY( RuntimeState )
        Countdown _deadBallTimer{};
        PROPERTY( RuntimeState )
        Countdown _kickTimer{}; ///< 도는 동안 `_lastTouch` 는 공을 잡지 못한다
        PROPERTY( RuntimeState )
        Countdown _keeperHoldTimer{};
        PROPERTY( RuntimeState )
        float3 _freeKickPosition{}; ///< `_freeKicker` 가 있을 때만 뜻이 있다
        PROPERTY( RuntimeState, Min = -1, Max = 9 )
        int32 _freeKicker{ kNoPlayer };
        PROPERTY( RuntimeState, Min = -1, Max = 9 )
        int32 _carrier{ kNoPlayer };
        PROPERTY( RuntimeState, Min = 0, Max = 9 )
        int32 _lastTouch{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        int32 _attackSide{ SportsSide::kHome }; ///< 공을 마지막으로 가진 쪽. 죽은 공이면 다음에 공을 받을 쪽이다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bShotLive{ SW_FALSE }; ///< 슛이 아직 누구에게도 닿지 않았다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bPassLive{ SW_FALSE }; ///< 패스가 아직 누구에게도 닿지 않았다. 상대는 발에 걸려야 가로챈다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bCharging{ SW_FALSE }; ///< 든 선수가 슛을 누르고 있다
    };
} // namespace sw
