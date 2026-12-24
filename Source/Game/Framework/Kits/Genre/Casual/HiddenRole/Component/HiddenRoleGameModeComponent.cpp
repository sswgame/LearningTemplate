#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct HiddenRoleGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "HRGM" };
        };
    } // namespace

    HiddenRoleGameModeComponent::HiddenRoleGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _round{}
        , _move{}
    {
    }

    HiddenRoleGameModeComponent::~HiddenRoleGameModeComponent() = default;

    bool HiddenRoleGameModeComponent::startGame()
    {
        _round = HiddenRoleRound{};
        _move  = float2{};
        return true;
    }

    bool HiddenRoleGameModeComponent::choose( HiddenRoleRole preferred )
    {
        const bool bLobby = isAwaitingCommand() && _round.getPhase() == HiddenRolePhase::Lobby;
        if ( bLobby == false )
            return false;
        if ( _round.start( _rules, preferred, _seed ) == false )
        {
            SW_LOG_ERROR_ID( "HiddenRole.BadRules", "[HiddenRole] 판을 열 수 없습니다. 임무 자리는 1 인당 임무 수 이상 32 이하이고 특수 역할을 빼고 시민이 남아야 합니다" );
            return false;
        }
        getSoundQueue().queueEvent( _chooseSound );
        return true;
    }

    bool HiddenRoleGameModeComponent::interact()
    {
        const HiddenRolePhase before = _round.getPhase();
        if ( isAwaitingCommand() == false || _round.interact( _rules, HiddenRoleRound::kLocalPlayer ) == false )
            return false;
        playChanges( before );
        return true;
    }

    bool HiddenRoleGameModeComponent::attack()
    {
        const HiddenRolePhase before = _round.getPhase();
        if ( isAwaitingCommand() == false || _round.attack( _rules, HiddenRoleRound::kLocalPlayer ) == false )
            return false;
        playChanges( before );
        return true;
    }

    bool HiddenRoleGameModeComponent::sabotage()
    {
        return isAwaitingCommand() && _round.sabotage( _rules, HiddenRoleRound::kLocalPlayer );
    }

    bool HiddenRoleGameModeComponent::vote( int32 target )
    {
        const HiddenRolePhase before = _round.getPhase();
        if ( isAwaitingCommand() == false )
            return false;
        if ( _round.vote( _rules, HiddenRoleRound::kLocalPlayer, target ) == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        playChanges( before );
        return true;
    }

    void HiddenRoleGameModeComponent::speak()
    {
        if ( isStarted() && isMatchEnded() == false )
            _round.speak( _rules, HiddenRoleRound::kLocalPlayer );
    }

    bool HiddenRoleGameModeComponent::freezeBots( float32 on )
    {
        _round.setBotsFrozen( on != 0.0f );
        return true;
    }

    bool HiddenRoleGameModeComponent::downCrew()
    {
        const vector<HiddenRolePlayer>& listPlayer = _round.getPlayers();
        for ( int32 index = HiddenRoleRound::kLocalPlayer + 1; index < static_cast<int32>( listPlayer.size() ); ++index )
        {
            const HiddenRolePlayer& player = listPlayer[static_cast<size_t>( index )];
            if ( player._bAlive && player._role == HiddenRoleRole::Crew )
                return downAndSettle( index );
        }
        return false;
    }

    bool HiddenRoleGameModeComponent::downSelf()
    {
        return downAndSettle( HiddenRoleRound::kLocalPlayer );
    }

    bool HiddenRoleGameModeComponent::downAndSettle( int32 playerIndex )
    {
        const int32 aliveBefore = _round.getAliveCount();
        _round.downPlayer( _rules, playerIndex );
        settle();
        return _round.getAliveCount() < aliveBefore;
    }

    bool HiddenRoleGameModeComponent::goToTask()
    {
        const optional<int32> task = _round.findNextTask( HiddenRoleRound::kLocalPlayer );
        if ( task.has_value() == false )
            return false;
        _round.placePlayer( HiddenRoleRound::kLocalPlayer, _rules._listTaskPosition[static_cast<size_t>( *task )] );
        return true;
    }

    bool HiddenRoleGameModeComponent::goToBody()
    {
        const optional<int32> body = _round.findBody();
        if ( body.has_value() == false )
            return false;
        _round.placePlayer( HiddenRoleRound::kLocalPlayer, _round.getPlayers()[static_cast<size_t>( *body )]._bodyPosition );
        return true;
    }

    string HiddenRoleGameModeComponent::describeEvent() const
    {
        StringBuilder line;
        const int32   subject = _round.getEventSubject();
        switch ( _round.getEvent() )
        {
            case HiddenRoleEvent::None:
            {
                break;
            }
            case HiddenRoleEvent::Downed:
            {
                line.append( "P" ).append( subject ).append( " went down" );
                break;
            }
            case HiddenRoleEvent::BodyReported:
            {
                line.append( "P" ).append( subject ).append( " reported a body" );
                break;
            }
            case HiddenRoleEvent::EmergencyCalled:
            {
                line.append( "P" ).append( subject ).append( " called a meeting" );
                break;
            }
            case HiddenRoleEvent::Ejected:
            {
                line.append( "P" ).append( subject ).append( " was voted out" );
                break;
            }
            case HiddenRoleEvent::NobodyEjected:
            {
                line.append( "Nobody was voted out" );
                break;
            }
            case HiddenRoleEvent::LightsSabotaged:
            {
                line.append( "The lights are out" );
                break;
            }
            case HiddenRoleEvent::LightsFixed:
            {
                line.append( "The lights are back" );
                break;
            }
            case HiddenRoleEvent::BodyEaten:
            {
                line.append( "A body disappeared" );
                break;
            }
            case HiddenRoleEvent::Spoke:
            {
                // 근접 음성 — 로컬 사람에게 들리는 말만 보인다
                const bool bHeard = subject == HiddenRoleRound::kLocalPlayer || _round.canHear( _rules, HiddenRoleRound::kLocalPlayer, subject );
                if ( bHeard )
                    line.append( "P" ).append( subject ).append( " speaks" );
                break;
            }
        }
        return line.toString();
    }

    optional<HiddenRolePhase> HiddenRoleGameModeComponent::findPhase() const
    {
        if ( isStarted() == false )
            return nullopt;
        return optional<HiddenRolePhase>{ _round.getPhase() };
    }

    optional<int32> HiddenRoleGameModeComponent::findAliveCount() const
    {
        if ( isStarted() == false )
            return nullopt;
        return optional<int32>{ _round.getAliveCount() };
    }

    optional<int32> HiddenRoleGameModeComponent::findGhost() const
    {
        if ( _round.getPlayers().empty() )
            return nullopt;
        return optional<int32>{ _round.getPlayers()[HiddenRoleRound::kLocalPlayer]._bAlive ? 0 : 1 };
    }

    optional<int32> HiddenRoleGameModeComponent::findTaskDoneCount() const
    {
        if ( isStarted() == false )
            return nullopt;
        return optional<int32>{ _round.getTaskDoneCount() };
    }

    optional<int32> HiddenRoleGameModeComponent::findMeetingCount() const
    {
        if ( isStarted() == false )
            return nullopt;
        return optional<int32>{ _round.getMeetingCount() };
    }

    optional<int32> HiddenRoleGameModeComponent::findVoting() const
    {
        if ( isStarted() == false )
            return nullopt;
        return optional<int32>{ _round.isVotingOpen() ? 1 : 0 };
    }

    optional<int32> HiddenRoleGameModeComponent::findListenerCount() const
    {
        if ( isStarted() == false )
            return nullopt;
        return optional<int32>{ _round.countListeners( _rules, HiddenRoleRound::kLocalPlayer ) };
    }

    void HiddenRoleGameModeComponent::playChanges( HiddenRolePhase before )
    {
        if ( before != HiddenRolePhase::Meeting && _round.getPhase() == HiddenRolePhase::Meeting )
            getSoundQueue().queueEvent( _meetingSound );
        settle();
    }

    void HiddenRoleGameModeComponent::settle()
    {
        if ( _round.getPhase() != HiddenRolePhase::Finished || isMatchEnded() )
            return;
        finishMatch( _round.isLocalWinner() ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "HiddenRole.Finished", "[HiddenRole] 판이 끝났습니다. 회의 %#회, 생존 %#명", _round.getMeetingCount(), _round.getAliveCount() );
    }

    void HiddenRoleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const HiddenRolePhase before     = _round.getPhase();
        const bool            bAutoLocal = isAutoPlayOn();
        if ( before == HiddenRolePhase::Lobby )
        {
            if ( bAutoLocal && _round.start( _rules, HiddenRoleRole::Random, _seed ) )
                getSoundQueue().queueEvent( _chooseSound );
            return;
        }
        if ( bAutoLocal == false )
            _round.move( _rules, HiddenRoleRound::kLocalPlayer, _move, frameTime );
        _round.update( _rules, frameTime, bAutoLocal );
        // 자동 진행 중인 사람은 투표를 건너뛴다
        if ( bAutoLocal && _round.isVotingOpen() )
            (void)_round.vote( _rules, HiddenRoleRound::kLocalPlayer, HiddenRolePlayer::kSkip );
        playChanges( before );
    }

    void HiddenRoleGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( HiddenRoleGameModeComponentInternal::kStateFormat );
        io.value( _round );
        io.end();
    }
} // namespace sw
