#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHiddenRoleField{};
        template <>
        constexpr PrivateField<&HiddenRoleGameModeComponent::_rules> kHiddenRoleField<struct Rules>{};
        template <>
        constexpr PrivateField<&HiddenRoleGameModeComponent::_round> kHiddenRoleField<struct Round>{};
        template <>
        constexpr PrivateField<&HiddenRoleRound::_listPlayer> kHiddenRoleField<struct Players>{};
    } // namespace

    /**
     * @struct HiddenRoleGameModeDevEntries
     * @brief `HiddenRoleGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HiddenRoleGameModeDevEntries final : DevEntryExtension<HiddenRoleGameModeDevEntries, HiddenRoleGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "HiddenRole.Phase", Tooltip = "HiddenRolePhase name of the round" )
        optional<HiddenRolePhase> findPhase() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<HiddenRolePhase>{ getTarget().getRound().getPhase() };
        }
        FUNCTION( Watch = "HiddenRole.Alive", Tooltip = "Players alive" )
        optional<int32> findAliveCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRound().getAliveCount() };
        }
        FUNCTION( Watch = "HiddenRole.Ghost", Tooltip = "1 while the local player is a ghost" )
        optional<int32> findGhost() const
        {
            if ( getTarget().getRound().getPlayers().empty() )
                return nullopt;
            return optional<int32>{ getTarget().getRound().getPlayers()[static_cast<size_t>( getTarget().getLocalSeat() )]._bAlive ? 0 : 1 };
        }
        FUNCTION( Watch = "HiddenRole.TasksDone", Tooltip = "Finished tasks of the crew side" )
        optional<int32> findTaskDoneCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRound().getTaskDoneCount() };
        }
        FUNCTION( Watch = "HiddenRole.Meetings", Tooltip = "Meetings called in this round" )
        optional<int32> findMeetingCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRound().getMeetingCount() };
        }
        FUNCTION( Watch = "HiddenRole.Voting", Tooltip = "1 while votes are accepted" )
        optional<int32> findVoting() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRound().isVotingOpen() ? 1 : 0 };
        }
        FUNCTION( Watch = "HiddenRole.Listeners", Tooltip = "Living players who hear the local player speak" )
        optional<int32> findListenerCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRound().countListeners( getTarget().getRules(), getTarget().getLocalSeat() ) };
        }
        FUNCTION( Watch = "HiddenRole.LightsOut", Tooltip = "1 while the lights are sabotaged" )
        bool isLightsOut() const { return getTarget().getRound().isLightsOut(); }
        FUNCTION( Watch = "HiddenRole.Winner", Tooltip = "HiddenRoleWinner name of the side that won (None until the round ends)" )
        HiddenRoleWinner getWinner() const { return getTarget().getRound().getWinner(); }
        FUNCTION( Watch = "HiddenRole.LastEvent", Tooltip = "HiddenRoleEvent name of the last thing that happened" )
        HiddenRoleEvent getLastEvent() const { return getTarget().getRound().getEvent(); }
        FUNCTION( Watch = "HiddenRole.PlayerX", Tooltip = "X of the local player on the map (m)" )
        optional<float32> findPlayerX() const
        {
            if ( getTarget().getRound().getPlayers().empty() )
                return nullopt;
            return optional<float32>{ getTarget().getRound().getPlayers()[static_cast<size_t>( getTarget().getLocalSeat() )]._position._x };
        }
        /** @brief 이 프로세스가 아는 판에서 시민이 아닌 역할의 수입니다. 가린 판(`HiddenRoleRound::makeSeatView`)을 받은 쪽은 자기 역할과 동료 살인자만 센다. */
        FUNCTION( Watch = "HiddenRole.KnownSpecialRoles", Tooltip = "Players this process knows to hold a role other than Crew (a client sees only its own and its partners)" )
        optional<int32> findKnownSpecialRoleCount() const
        {
            if ( getTarget().getRound().getPlayers().empty() )
                return nullopt;
            int32 count = 0;
            for ( const HiddenRolePlayer& player : getTarget().getRound().getPlayers() )
            {
                count += player._role != HiddenRoleRole::Crew ? 1 : 0;
            }
            return optional<int32>{ count };
        }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.downcrew", Tooltip = "Down the first living crew bot where it stands" )
        bool downCrew()
        {
            const optional<int32> crew = getTarget().getRound().findLivingOther( HiddenRoleRole::Crew );
            return crew.has_value() && downAndSettle( *crew );
        }
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.downself", Tooltip = "Turn the local player into a ghost" )
        bool downSelf() { return downAndSettle( HiddenRoleRound::kLocalPlayer ); }
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.gototask", Tooltip = "Put the local player on the next unfinished task" )
        bool goToTask()
        {
            const optional<int32> task = getTarget().getRound().findNextTask( HiddenRoleRound::kLocalPlayer );
            if ( task.has_value() == false )
                return false;
            kHiddenRoleField<Round>.edit( getTarget() ).placePlayer( HiddenRoleRound::kLocalPlayer, kHiddenRoleField<Rules>.edit( getTarget() )._listTaskPosition[static_cast<size_t>( *task )] );
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.gotobody", Tooltip = "Put the local player on the first body" )
        bool goToBody()
        {
            const optional<int32> body = getTarget().getRound().findBody();
            if ( body.has_value() == false )
                return false;
            kHiddenRoleField<Round>.edit( getTarget() ).placePlayer( HiddenRoleRound::kLocalPlayer, getTarget().getRound().getPlayers()[static_cast<size_t>( *body )]._bodyPosition );
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.gotoplayer", Tooltip = "Put the local player on the first other living player of a role" )
        bool goToPlayer( HiddenRoleRole role )
        {
            const optional<int32> other = getTarget().getRound().findLivingOther( role );
            if ( other.has_value() == false )
                return false;
            kHiddenRoleField<Round>.edit( getTarget() ).placePlayer( HiddenRoleRound::kLocalPlayer, getTarget().getRound().getPlayers()[static_cast<size_t>( *other )]._position );
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.goto", Tooltip = "Put the local player on a map position" )
        bool goToPosition( float32 x, float32 y )
        {
            if ( getTarget().getRound().getPlayers().empty() )
                return false;
            kHiddenRoleField<Round>.edit( getTarget() ).placePlayer( HiddenRoleRound::kLocalPlayer, float2{ x, y } );
            return true;
        }
        /** @brief 플레이어 0 을 뺀 산 사람이 모두 그 역할의 첫 사람을 범인으로 알게 합니다 — 회의의 봇 표가 그 사람에게 간다. */
        [[nodiscard]] FUNCTION( DevCommand = "hiddenrole.suspect", Tooltip = "Make every living bot suspect the first other living player of a role" )
        bool suspectRole( HiddenRoleRole role )
        {
            const optional<int32> suspect = getTarget().getRound().findLivingOther( role );
            if ( suspect.has_value() == false )
                return false;
            vector<HiddenRolePlayer>& listPlayer = kHiddenRoleField<Players>.edit( kHiddenRoleField<Round>.edit( getTarget() ) );
            for ( int32 index = HiddenRoleRound::kLocalPlayer + 1; index < static_cast<int32>( listPlayer.size() ); ++index )
            {
                HiddenRolePlayer& player = listPlayer[static_cast<size_t>( index )];
                if ( player._bAlive && index != *suspect )
                    player._suspect = *suspect;
            }
            return true;
        }
        FUNCTION( DevCommand = "hiddenrole.speak", Tooltip = "Say one thing without a microphone" )
        void feedSpeech() { getTarget().speak(); }

    private:
        [[nodiscard]] bool downAndSettle( int32 playerIndex )
        {
            const int32 aliveBefore = getTarget().getRound().getAliveCount();
            kHiddenRoleField<Round>.edit( getTarget() ).downPlayer( kHiddenRoleField<Rules>.edit( getTarget() ), playerIndex );
            ReflectedMethod<void()>::call( getTarget(), "settle" );
            return getTarget().getRound().getAliveCount() < aliveBefore;
        }
    };
} // namespace sw

#include "HiddenRoleGameModeDevEntries.cpp.gen.inl"
