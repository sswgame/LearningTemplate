/**
 * @file GolfMatch.h
 * @brief 골프 스트로크 한 판의 규칙입니다. 두 사람이 홀마다 번갈아 치고, 모든 홀의 타수를 더해 적은 쪽이 이깁니다.
 * @details 한 샷은 겨누기(방향 · 클럽 · 회전) → 누르고 있기(세기) → 뗀 뒤 맞는 때에 다시 누르기(때)다. 때가 어긋난 만큼 방향이 돌고, 창을 벗어나면 세기도 준다.
 *          날아가고 구르는 것은 공의 물리(`BallDef::step`)와 땅(`GolfCourse`)이 정한다. 물 · 경계 밖은 벌타를 받고 친 자리로 돌아간다.
 *          구멍에서 먼 쪽이 먼저 친다(`TurnOrder`). 차례가 오면 알맞은 샷을 몇 걸음에 나눠 찾아 봇이 치고 사람에게는 추천으로 보인다.
 *          타수는 적을수록 좋아 `MatchState` 의 점수 칸(많을수록 이긴다)에 넣지 않고, 남은 홀로 뒤집을 수 없으면 이긴 팀만 알린다.
 *          고정 걸음과 시드 난수만 쓰므로 같은 입력이면 같은 판이다. 봇도 사람과 같은 입력(`GolfInput`)을 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCourse.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsSide.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"
#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GolfStepTag;
    /** @brief 골프 판의 고정 걸음 수입니다. */
    using GolfStepCount = StepCount<GolfStepTag>;

    class GolfCatalog;
    struct GolfBotDef;
    struct SportsTeamDef;

    /** @brief 참가자 한 명의 입력입니다. 눌림(`Pressed`)은 다음 걸음 하나에만 반영합니다. */
    REFLECT()
    struct GolfInput
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _turn{ 0.0f }; ///< -1 .. 1. 오른쪽이 양수다
        PROPERTY()
        float32 _curve{ 0.0f }; ///< 옆 회전을 옮기는 쪽
        PROPERTY()
        float32 _lift{ 0.0f }; ///< 뒤 회전을 옮기는 쪽
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bSwingPressed{ SW_FALSE }; ///< 겨누는 중이면 세기를 모으기 시작하고, 내려치는 중이면 맞힌다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bSwingHeld{ SW_FALSE }; ///< 떼는 순간 세기가 정해진다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bClubPressed{ SW_FALSE }; ///< 다음 클럽
    };

    /** @brief 샷 하나가 지나는 단계입니다. */
    ENUM()
    enum class GolfPhase : uint8
    {
        Aiming = 0,
        Charging, ///< 누르고 있는 동안 세기가 찬다
        Impact,   ///< 클럽이 내려온다. 맞는 때를 기다린다
        BallMoving,
        Settling, ///< 공이 멈췄다. 다음 차례를 기다린다
        Count,
    };

    /** @brief 판에서 일어난 일의 종류입니다. 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class GolfEventType : uint8
    {
        ShotTaken = 0,
        ShotMissed,    ///< 맞는 때를 크게 놓쳤다. `ShotTaken` 뒤에 난다
        PenaltyTaken,  ///< `_value` 는 벌타이다
        HoleCompleted, ///< `_value` 는 이 홀의 타수이다
        HoleAbandoned, ///< 타수 상한에 닿았거나 시간을 넘겼다. `_value` 는 적은 타수이다
        Count,
    };

    /** @brief 판에서 일어난 일 하나입니다. */
    struct GolfEvent
    {
        int32         _side{ SportsSide::kHome };
        int32         _value{ 0 };
        GolfEventType _type{ GolfEventType::ShotTaken };
    };

    /** @brief 샷 하나의 조건입니다. */
    REFLECT()
    struct GolfShot
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _club{ 0 }; ///< 카탈로그의 클럽 줄 번호
        PROPERTY()
        float32 _yaw{ 0.0f }; ///< 라디안
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _power{ 0.0f };
        PROPERTY( Min = -1.0, Max = 1.0 )
        float32 _curve{ 0.0f }; ///< 옆 회전. 양수면 오른쪽으로 휜다
        PROPERTY( Min = -1.0, Max = 1.0 )
        float32 _lift{ 0.0f }; ///< 뒤 회전을 클럽의 값보다 늘리거나 줄이는 비율
    };

    /** @brief 알맞은 샷 찾기의 진행입니다. 후보를 하나씩 끝까지 날려 보고 빗나간 만큼 고칩니다. */
    REFLECT()
    struct GolfPlan
    {
        REFLECT_BODY();

        PROPERTY()
        GolfShot _best{}; ///< 지금까지 구멍에 가장 가까이 선 후보
        PROPERTY()
        GolfShot _candidate{};
        PROPERTY()
        BallState _ball{}; ///< 날리는 중인 후보의 공
        PROPERTY()
        float3 _target{}; ///< 후보가 서야 할 땅 자리. 벌타 자리에 떨어지면 앞으로 당긴다
        PROPERTY()
        float32 _bestGap{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _attempt{ 0 };
        PROPERTY( Min = 0 )
        int32 _ballStepCount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDone{ SW_FALSE };
    };

    /** @brief 선수 한 명입니다. 번호는 쪽(`SportsSide`)이다. */
    REFLECT()
    struct GolfPlayer
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _ball{}; ///< 공이 놓인 자리(공의 가운데)
        PROPERTY( Min = 0 )
        int32 _total{ 0 }; ///< 마친 홀의 타수 합
        PROPERTY( Min = 0 )
        int32 _strokes{ 0 }; ///< 이 홀의 타수(벌타 포함)
        PROPERTY( Min = 0 )
        int32 _lastStrokes{ 0 }; ///< 앞 홀의 타수. 적은 쪽이 다음 홀을 먼저 친다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bDone{ SW_FALSE }; ///< 이 홀을 마쳤다
    };

    /**
     * @class GolfMatch
     * @brief 한 판입니다. 끝은 안의 `MatchState`(팀 둘, 팀마다 참가자 하나)가 가지고 있습니다.
     */
    REFLECT()
    class SW_KIT_API GolfMatch
    {
    public:
        static constexpr const utf8* kPowerStat    = "power";
        static constexpr const utf8* kAccuracyStat = "accuracy";
        static constexpr const utf8* kPutterStat   = "putter";
        /** @brief 선수마다 있어야 하는 능력치입니다(`SportsTeamCatalog::validateTeam`). */
        static constexpr const utf8* kArrStatName[] = { kPowerStat, kAccuracyStat, kPutterStat };

        REFLECT_BODY();

        GolfMatch();

        /**
         * @brief 두 팀의 첫 선수로 판을 준비합니다. 능력치는 `SportsTeamCatalog::validateTeam` 을 지난 팀이어야 합니다.
         * @param catalog 규칙 · 홀 · 수치. 빌려 쓰므로 판보다 오래 살아야 합니다.
         * @param bot 봇 난이도. @p catalog 안의 줄입니다.
         */
        void initialize( const GolfCatalog& catalog, const GolfBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed );
        /** @brief 첫 홀의 티에서 시작합니다. */
        void start();
        /** @brief 프레임 시간을 고정 걸음으로 나눠 진행합니다. */
        void update( GameSeconds frameTime );

        /** @brief 쪽 @p side 를 사람이 치는지 정합니다. 아니면 봇이 친다. */
        void setHuman( int32 side, bool bHuman );
        bool isHuman( int32 side ) const { return _arrHuman[side] == SW_TRUE; }
        /** @brief 참이면 봇이 아무것도 누르지 않습니다. 시간을 넘겨 홀마다 포기한다. */
        void setBotsHeld( bool bHeld ) { _bBotsHeld = bHeld ? SW_TRUE : SW_FALSE; }
        /** @brief 쪽 @p side 의 입력입니다. 눌림은 다음 걸음까지 모읍니다. */
        void setInput( int32 side, const GolfInput& input );

        const vector<GolfPlayer>& getPlayers() const { return _listPlayer; }
        const MatchState&         getMatch() const { return _match; }
        const GolfCourse&         getCourse() const { return _course; }
        /** @brief 움직이는 공입니다. `GolfPhase::BallMoving` 이 아니면 지금 차례의 놓인 공이다. */
        const BallState& getBall() const { return _ball; }
        const GolfShot&  getShot() const { return _shot; }
        const GolfPlan&  getPlan() const { return _plan; }
        bool             isOver() const { return _match.getPhase() == MatchPhase::Ended; }
        GolfPhase        getPhase() const { return _phase; }
        int32            getCurrentSide() const { return _current; }
        /** @brief 지금 홀의 줄 번호(0 부터)입니다. */
        int32 getHole() const { return _hole; }
        /** @brief 쪽 @p side 의 지금까지 타수(이 홀 포함)입니다. */
        int32 computeTotalStrokes( int32 side ) const { return _listPlayer[side]._total + _listPlayer[side]._strokes; }
        /** @brief 겨누는 동안 스윙을 시작해야 하는 남은 초입니다. 다른 단계면 0 입니다. */
        float32 computeShotTimeLeft() const;
        /** @brief 모으고 있거나 이미 정한 세기(0 .. 1)입니다. */
        float32 computePower() const;
        /** @brief 클럽이 공에 닿기까지 남은 초입니다. 지났으면 음수입니다. 내려치는 중일 때만 뜻이 있다. */
        float32 computeImpactTimeLeft() const;
        /** @brief 지금 차례의 공에서 구멍까지의 수평 거리(m)입니다. */
        float32 computePinDistance() const;
        void    pollEvents( vector<GolfEvent>& outListEvent );

        /** @brief 리플렉션 상태 칸을 쓰고, 읽을 때 수와 번호가 이 판과 맞는지 본 뒤 홀의 땅을 다시 짓습니다. 규칙 · 능력치는 저장하지 않으므로 같은 카탈로그와 팀으로 `initialize` 한 판에 읽습니다. */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 경기 전에 읽어 둔 선수의 능력치(0 .. 1)입니다. */
        struct Skill
        {
            float32 _power{ 0.0f };
            float32 _accuracy{ 0.0f };
            float32 _putter{ 0.0f };
        };

        void step();
        void setPhase( GolfPhase phase );
        /** @brief 지금 차례가 이번 걸음에 누른 것입니다. */
        GolfInput makeInput() const;
        // ---- 단계 ----
        void updateAiming( const GolfInput& input );
        void updateCharging( const GolfInput& input );
        void updateImpact( const GolfInput& input );
        void updateBall();
        /** @brief 맞는 때 @p pressTime(내려치기 시작부터의 초)으로 공을 칩니다. */
        void strikeBall( float32 pressTime );
        /** @brief 쪽 @p side 의 놓인 공을 @p shot 으로 친 직후의 공입니다. 라이 손실과 능력치 power 를 넣는다. */
        BallState makeStruckBall( int32 side, const GolfShot& shot ) const;
        // ---- 알맞은 샷 찾기 ----
        /** @brief 클럽 @p club 으로 구멍을 노리는 샷을 처음부터 찾습니다. */
        void startPlan( int32 club );
        void updatePlan();
        /** @brief 날려 본 후보를 재고 다음 후보를 고칩니다. */
        void finishAttempt( GolfBallResult result );
        /** @brief 목표까지 곧장 치는 첫 후보입니다. 비탈 · 바람 · 라이는 날려 본 뒤에 고친다. */
        void aimCandidateAtTarget();
        /** @brief 놓인 자리에 맞는 클럽입니다. 그린이면 퍼터, 아니면 닿는 가장 짧은 클럽이다. */
        int32 findDefaultClub() const;
        // ---- 판의 흐름 ----
        void openHole( int32 hole );
        /** @brief 구멍에서 먼 쪽에 차례를 줍니다. 모두 마쳤으면 다음 홀을 열거나 판을 끝낸다. */
        void startNextTurn();
        void abandonHole();
        /** @brief 남은 홀로 뒤집을 수 없게 앞선 쪽입니다. */
        optional<int32> findDecidedWinner() const;
        void            pushEvent( GolfEventType type, int32 value );
        float32         getPhaseTime() const { return _stepCount.getElapsedSince( _phaseStartStep, _timestep.getStep() ).count(); }
        GolfPlayer&     getCurrentPlayer() { return _listPlayer[_current]; }

    private:
        const GolfCatalog* _pCatalog; ///< 빌린 규칙. `initialize` 뒤에는 늘 있다
        const GolfBotDef*  _pBot;     ///< `_pCatalog` 안의 난이도 줄
        PROPERTY( NoSave )
        GolfCourse _course; ///< 홀 번호와 바람에서 다시 짓는다
        PROPERTY( NoSave )
        array<Skill, SportsSide::kCount> _arrSkill;
        PROPERTY( NoSave )
        NotificationBuffer<GolfEvent> _eventBuffer;
        PROPERTY( NoSave )
        array<uint8, SportsSide::kCount> _arrHuman;
        PROPERTY( NoSave )
        uint8 _bBotsHeld;

        PROPERTY( RuntimeState )
        FixedTimestep _timestep{};
        PROPERTY( RuntimeState )
        GolfStepCount _stepCount{};
        PROPERTY( RuntimeState )
        GolfStepCount _phaseStartStep{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        MatchState _match{};
        PROPERTY( RuntimeState )
        TurnOrder _turnOrder{};
        PROPERTY( RuntimeState )
        BallState _ball{};
        PROPERTY( RuntimeState )
        GolfShot _shot{};
        PROPERTY( RuntimeState )
        GolfPlan _plan{};
        PROPERTY( RuntimeState )
        vector<GolfPlayer> _listPlayer{}; ///< 쪽마다 하나(`SportsSide`)
        PROPERTY( RuntimeState )
        vector<GolfInput> _listInput{}; ///< 쪽마다 하나
        PROPERTY( RuntimeState )
        float3 _wind{};
        PROPERTY( RuntimeState )
        float32 _botHoldTime{ 0.0f }; ///< 봇이 세기를 모으고 있을 시간(초)
        PROPERTY( RuntimeState )
        float32 _botPressTime{ 0.0f }; ///< 봇이 뗀 뒤 다시 누를 때(초)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _hole{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        int32 _current{ SportsSide::kHome };
        PROPERTY( RuntimeState )
        GolfPhase _phase{ GolfPhase::Aiming };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bAimTouched{ SW_FALSE }; ///< 사람이 방향을 돌렸다. 찾은 샷의 방향으로 덮지 않는다
    };
} // namespace sw
