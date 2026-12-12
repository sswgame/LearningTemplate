/**
 * @file MatchState.h
 * @brief 한 판의 규칙입니다. 팀과 참가자(역할), 점수와 시간 제한, 부활 대기와 부활 비용(팀 전력 게이지), 도움 판정, 탈락과 순위, 끝내기를 다룹니다.
 * @details 장르 공통이다. 팀 데스매치(점수), 기체 대전(코스트 게이지), 배틀로얄(부활 없음, 순위), 비대칭 대전(역할이 다른 두 팀)이 설정만 바꿔서 쓴다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchPhase.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MatchStepTag;
    /** @brief 점수판이 진행 중에 돈 고정 걸음 수입니다. 한 걸음 길이는 주인 시뮬레이션이 `MatchState::initialize` 에 준다. */
    using MatchStep = StepCount<MatchStepTag>;

    class Archive;
    class ValidationContext;

    /** @brief 판 설정입니다. 0 은 "없음" 입니다. */
    struct MatchRules
    {
        Duration _warmupSeconds{};
        Duration _timeLimitSeconds{};
        Duration _respawnDelaySeconds{ Duration::fromSeconds( 5 ) };
        Duration _assistWindowSeconds{ Duration::fromSeconds( 10 ) }; ///< 죽기 전 이 시간 안에 피해를 준 다른 사람이 도움을 준 것으로 본다
        int32    _scoreLimit{ 0 };
        int32    _scorePerKill{ 1 };
        uint8    _bRespawn{ SW_TRUE };
        uint8    _bLastTeamStandingWins{ SW_FALSE }; ///< 살아 있는(부활할 수 있는) 팀이 하나 남으면 끝난다. 배틀로얄과 섬멸전에서 쓴다
    };
} // namespace sw

namespace sw
{
    /** @brief 팀 하나입니다. 리플렉션 구조체 — 점수판의 상태 칸(`vector`)이 원소로 싣는다. */
    REFLECT()
    struct MatchTeam
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        int32 _score{ 0 };
        PROPERTY()
        int32 _costPool{ 0 }; ///< 부활 비용을 내는 전력 게이지. 0 으로 시작하면 무제한이다
        PROPERTY()
        int32 _placement{ 0 }; ///< 탈락이나 종료 때 정한 순위(1 이면 우승, 0 이면 아직 없음)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bIgnoreCost{ SW_TRUE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bEliminated{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 참가자가 받은 피해 하나(도움 판정용)입니다. 리플렉션 구조체 — `MatchParticipant::_listDamage` 의 원소입니다. */
    REFLECT()
    struct MatchDamageRecord
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _attacker{ constant::invalid_index::kInt32 };
        PROPERTY()
        float32 _time{ 0.0f };
    };

    /** @brief 참가자 하나입니다. 리플렉션 구조체 — 점수판의 상태 칸(`vector`)이 원소로 싣는다. */
    REFLECT()
    struct MatchParticipant
    {
        REFLECT_BODY();

        using DamageRecord = MatchDamageRecord;

        PROPERTY()
        hashed_string _role{}; ///< "Killer", "Survivor", "Striker" 등. 게임이 정한다
        PROPERTY()
        vector<DamageRecord> _listDamage{};
        PROPERTY()
        Countdown _respawnTimer{};
        PROPERTY()
        float32 _damageDealt{ 0.0f };
        PROPERTY()
        int32 _team{ constant::invalid_index::kInt32 };
        PROPERTY()
        int32 _kills{ 0 };
        PROPERTY()
        int32 _deaths{ 0 };
        PROPERTY()
        int32 _assists{ 0 };
        PROPERTY()
        int32 _respawnCost{ 0 }; ///< 죽으면 팀 게이지에서 빠지는 값(기체 코스트)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAlive{ SW_TRUE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bEliminated{ SW_FALSE }; ///< 더 이상 부활하지 않는다
    };
} // namespace sw

namespace sw
{
    /** @brief 판에서 일어난 일입니다. */
    struct MatchEvent
    {
        enum class Kind : uint8
        {
            PhaseChanged = 0, ///< _value = MatchPhase
            Killed,           ///< _participant 는 죽은 쪽이고, _other 는 죽인 쪽이다(없으면 환경)
            Assisted,         ///< _participant 는 도운 쪽이고, _other 는 죽은 쪽이다
            Respawned,
            ParticipantEliminated,
            TeamEliminated, ///< _team 은 팀이고, _value 는 순위이다
            ScoreChanged,   ///< _team 은 팀이고, _value 는 새 점수이다
            MatchEnded      ///< _team 은 이긴 팀이다(없으면 무승부)
        };
        optional<int32> _participant{};
        optional<int32> _other{};
        optional<int32> _team{};
        int32           _value{ 0 };
        Kind            _kind{ Kind::PhaseChanged };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MatchState
     * @brief 판의 점수판입니다. 누가 누구를 죽였는지는 게임이 `reportKill` 로 알립니다. 이 클래스는 몸과 체력을 알지 못합니다.
     * @details 부활 비용은 죽은 참가자의 팀 게이지에서 빠지고, 게이지가 0 이하가 되면 그 팀은 진 것으로 본다(SD 건담 캡슐파이터의 전력 게이지,
     *          G 제네레이션의 코스트제). 배틀로얄은 `_bRespawn = false` 와 `_bLastTeamStandingWins` 로 설정하고, 팀이 탈락할 때마다 남은 팀 수 + 1 을 순위로 받는다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API MatchState
    {
    public:
        REFLECT_BODY();

        MatchState();

        /** @brief 규칙과 한 걸음 길이 @p step(주인 시뮬레이션의 고정 걸음)으로 비웁니다. 경과 · 단계 시간은 걸음 수로 세고 초는 이 길이로 낸다. */
        void initialize( const MatchRules& settings, StepSeconds step );
        /** @brief 팀을 추가합니다. @p costPool 이 0 이면 부활 비용이 없습니다. */
        int32 addTeam( const hashed_string& name, int32 costPool = 0 );
        /** @brief 참가자를 추가하고 번호를 돌려줍니다. 없는 팀이면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addParticipant( int32 team, const hashed_string& role, int32 respawnCost = 0 );
        void                          start();
        /** @brief 한 걸음(`initialize` 의 길이) 진행합니다. 주인의 고정 걸음마다 한 번 부른다. */
        void update();

        /** @brief 피해를 기록합니다. 도움 판정과 통계에 씁니다. @p attacker 가 없으면(환경) 기록하지 않습니다. */
        void reportDamage( optional<int32> attacker, int32 victim, float32 amount );
        /** @brief 죽음을 알립니다. @p killer 가 없으면 환경이 죽인 것입니다(낙사, 자기장). */
        void reportKill( int32 victim, optional<int32> killer );
        /** @brief 부활 없이 탈락시킵니다. 배틀로얄의 기절 후 확인 사살과 비대칭 대전의 희생에 씁니다. */
        void eliminate( int32 participant );
        /** @brief 팀 점수를 더합니다. 거점, 목표, 탈출에 씁니다. */
        void addScore( int32 team, int32 amount );
        /** @brief 판을 바로 끝냅니다. 탈출구나 화물 운반 같은 목표를 달성했을 때 씁니다. @p winningTeam 이 없거나 없는 팀이면 무승부입니다. */
        void finishMatch( optional<int32> winningTeam );

        MatchPhase getPhase() const { return _phase; }
        float32    getElapsed() const { return _elapsedStep.getElapsed( _step ).count(); }
        float32    getRemaining() const;
        /** @brief 이긴 팀입니다. 무승부이거나 아직 끝나지 않았으면 없습니다. */
        optional<int32>         getWinningTeam() const;
        const MatchTeam*        findTeam( int32 team ) const;
        const MatchParticipant* findParticipant( int32 participant ) const;
        int32                   getTeamCount() const { return static_cast<int32>( _listTeam.size() ); }
        int32                   getParticipantCount() const { return static_cast<int32>( _listParticipant.size() ); }
        /** @brief 살아 있거나 부활할 수 있는 팀원 수입니다. */
        int32 countStanding( int32 team ) const;
        void  pollEvents( vector<MatchEvent>& outListEvent );
        /** @brief 쌓인 알림을 꺼내 돌려줍니다. 다음 `takeEvents` 까지 유효합니다(`EventBuffer::takeAll`). */
        [[nodiscard]] const vector<MatchEvent>& takeEvents() { return _eventBuffer.takeAll(); }
        /** @brief 쌓인 알림을 꺼내지 않고 버립니다. 상태를 읽은 뒤 처리기도 부른다. */
        void discardEvents() { _eventBuffer.clear(); }

        /**
         * @brief 팀, 참가자(부활 타이머 포함), 경과 시간, 단계 시간, 승리 팀, 단계(리플렉션 상태 칸)를 씁니다. 설정은 `initialize` 가 받은 것이므로 저장하지 않고, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 데이터가 깨졌거나 번호가 목록 밖이면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(단계 시작 걸음, 팀 · 공격자 · 승리 팀 번호). 점수판을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        bool isValidParticipant( int32 participant ) const { return 0 <= participant && participant < static_cast<int32>( _listParticipant.size() ); }
        bool isValidTeam( int32 team ) const { return 0 <= team && team < static_cast<int32>( _listTeam.size() ); }
        void setPhase( MatchPhase phase );
        void eliminateTeam( int32 team );
        void resolveEndConditions();
        void finishByScore();
        void pushEvent( MatchEvent::Kind kind, optional<int32> participant, optional<int32> other, optional<int32> team, int32 value );
        /** @brief 지금 단계에 들어온 뒤 지난 초입니다. */
        float32 computePhaseSeconds() const { return _elapsedStep.getElapsedSince( _phaseStartStep, _step ).count(); }

    private:
        PROPERTY( RuntimeState )
        vector<MatchTeam> _listTeam{};
        PROPERTY( RuntimeState )
        vector<MatchParticipant> _listParticipant{};
        PROPERTY( Transient )
        NotificationBuffer<MatchEvent> _eventBuffer;
        PROPERTY( Transient )
        MatchRules _settings;
        PROPERTY( Transient )
        StepSeconds _step{}; ///< 한 걸음 길이. 설정처럼 `initialize` 가 받으므로 싣지 않는다
        PROPERTY( RuntimeState )
        MatchStep _elapsedStep{}; ///< 시작(대기 뒤)부터 돈 걸음 수
        PROPERTY( RuntimeState )
        MatchStep _phaseStartStep{};       ///< 지금 단계에 들어온 걸음. 읽기가 `_elapsedStep` 이하인지 본다
        PROPERTY( RuntimeState, Min = -1 ) // 승리 팀 없음은 팀 정본의 `kNoTeam`(-1, `TeamAttitude.h`)이다. 밖으로는 `getWinningTeam` 이 optional 로 낸다
        int32 _winningTeam;
        PROPERTY( RuntimeState )
        MatchPhase _phase{ MatchPhase::Waiting };
    };
} // namespace sw
