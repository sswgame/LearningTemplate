/**
 * @file HiddenRoleGameModeComponent.h
 * @brief 숨은 역할 키트(`Game_HiddenRole`)의 디렉터 — 한 판(`HiddenRoleRound`)을 진행합니다.
 * @details 대기 화면에서 희망 역할을 골라 시작하고, 결과가 나면 미니게임을 끝낸다. 플레이어 0 만 사람이고 나머지는 봇이다.
 *          시나리오: `dev/automation/hidden_role/hidden_role.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/HiddenRoleRound.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HiddenRoleGameModeComponent
     * @brief 임무와 처치, 신고 · 회의 · 투표, 유령을 진행합니다.
     */
    REFLECT( Category = "HiddenRole", DisplayName = "Hidden Role Game Mode", Tooltip = "Runs a social deduction round: tasks, kills, body reports, meetings, votes, ghosts and proximity voice" )
    class SW_KIT_API HiddenRoleGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit HiddenRoleGameModeComponent( GameObject& owner );
        ~HiddenRoleGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 대기 화면에서 @p preferred 역할로 판을 엽니다. */
        [[nodiscard]] bool choose( HiddenRoleRole preferred );
        /** @brief 걸음 방향입니다(길이 1 이하). 다음 갱신까지 유지합니다. */
        void               setMoveInput( const float2& direction ) { _move = direction; }
        [[nodiscard]] bool interact();
        [[nodiscard]] bool attack();
        [[nodiscard]] bool sabotage();
        /** @brief 회의에서 @p target(-1 은 건너뛰기)에게 투표합니다. */
        [[nodiscard]] bool vote( int32 target );
        /** @brief 로컬 사람이 마이크에 말했습니다. */
        void speak();

        // ---- 읽기 ----
        bool                   isAwaitingCommand() const { return isStarted() && isMatchEnded() == false && isAutoPlayOn() == false; }
        bool                   isAcceptingInput() const override { return isAwaitingCommand(); }
        const HiddenRoleRound& getRound() const { return _round; }
        const HiddenRoleRules& getRules() const { return _rules; }
        /** @brief 마지막 사건을 화면 문장으로 만듭니다. 없으면 빈 글입니다. */
        string describeEvent() const;

        FUNCTION( Watch = "HiddenRole.Phase", Tooltip = "HiddenRolePhase name of the round" )
        optional<HiddenRolePhase> findPhase() const;
        FUNCTION( Watch = "HiddenRole.Alive", Tooltip = "Players alive" )
        optional<int32> findAliveCount() const;
        FUNCTION( Watch = "HiddenRole.Ghost", Tooltip = "1 while the local player is a ghost" )
        optional<int32> findGhost() const;
        FUNCTION( Watch = "HiddenRole.TasksDone", Tooltip = "Finished tasks of the crew side" )
        optional<int32> findTaskDoneCount() const;
        FUNCTION( Watch = "HiddenRole.Meetings", Tooltip = "Meetings called in this round" )
        optional<int32> findMeetingCount() const;
        FUNCTION( Watch = "HiddenRole.Voting", Tooltip = "1 while votes are accepted" )
        optional<int32> findVoting() const;
        FUNCTION( Watch = "HiddenRole.Listeners", Tooltip = "Living players who hear the local player speak" )
        optional<int32> findListenerCount() const;

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.freeze", Tooltip = "Stop (1) or run (0) the bots" ) bool freezeBots( float32 on );
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.downcrew", Tooltip = "Down the first living crew bot where it stands" ) bool downCrew();
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.downself", Tooltip = "Turn the local player into a ghost" ) bool downSelf();
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.gototask", Tooltip = "Put the local player on the next unfinished task" ) bool goToTask();
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.gotobody", Tooltip = "Put the local player on the first body" ) bool goToBody();
        FUNCTION( DevCommand = "hiddenrole.speak", Tooltip = "Say one thing without a microphone" )
        void feedSpeech() { speak(); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        [[nodiscard]] bool downAndSettle( int32 playerIndex );
        /** @brief 판이 끝났으면 결과를 보이기 시작합니다. */
        void settle();
        void playChanges( HiddenRolePhase before );

    private:
        PROPERTY( Required, Category = "Round", DisplayName = "Rules" )
        HiddenRoleRules _rules{};
        PROPERTY( Category = "Round", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Meeting Sound" )
        hashed_string _meetingSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        PROPERTY( CustomState )
        HiddenRoleRound _round;
        PROPERTY( Transient )
        float2 _move;
    };
} // namespace sw
