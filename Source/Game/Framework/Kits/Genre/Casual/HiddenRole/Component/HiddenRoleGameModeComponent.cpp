#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleNetSessionComponent.h"

namespace sw
{
    namespace
    {
        struct HiddenRoleGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "HRGM" };
        };
    } // namespace

    HiddenRoleGameModeComponent::HiddenRoleGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _round{}
        , _move{}
        , _listRemoteMove{}
        , _listPendingCommand{}
        , _remoteMask{ 0 }
    {
    }

    HiddenRoleGameModeComponent::~HiddenRoleGameModeComponent() = default;

    bool HiddenRoleGameModeComponent::startGame()
    {
        _round = HiddenRoleRound{};
        _move  = float2{};
        _listPendingCommand.clear();
        _listRemoteMove.clear();
        _hostTrack.clear();
        return true;
    }

    bool HiddenRoleGameModeComponent::choose( HiddenRoleRole preferred )
    {
        return submitCommand( HiddenRoleCommand::Choose, static_cast<int32>( preferred ) );
    }

    bool HiddenRoleGameModeComponent::interact()
    {
        return submitCommand( HiddenRoleCommand::Interact, 0 );
    }

    bool HiddenRoleGameModeComponent::attack()
    {
        return submitCommand( HiddenRoleCommand::Attack, 0 );
    }

    bool HiddenRoleGameModeComponent::sabotage()
    {
        return submitCommand( HiddenRoleCommand::Sabotage, 0 );
    }

    bool HiddenRoleGameModeComponent::vote( int32 target )
    {
        return submitCommand( HiddenRoleCommand::Vote, target );
    }

    bool HiddenRoleGameModeComponent::submitCommand( HiddenRoleCommand command, int32 argument )
    {
        if ( isReplica() == false )
            return executeCommand( HiddenRoleRound::kLocalPlayer, command, argument );
        if ( isAwaitingCommand() == false )
            return false;
        _listPendingCommand.push_back( HiddenRoleCommandEntry{ argument, command } );
        return true;
    }

    bool HiddenRoleGameModeComponent::executeCommand( int32 seat, HiddenRoleCommand command, int32 argument )
    {
        if ( isAwaitingCommand() == false )
            return false;
        const HiddenRolePhase before = _round.getPhase();
        bool                  bDone  = false;
        switch ( command )
        {
            case HiddenRoleCommand::Choose:
            {
                const bool bRole = 0 <= argument && argument <= static_cast<int32>( HiddenRoleRole::Vulture );
                if ( bRole == false || before != HiddenRolePhase::Lobby )
                    return false;
                if ( _round.start( _rules, static_cast<HiddenRoleRole>( argument ), _seed, seat ) == false )
                {
                    SW_LOG_ERROR_ID( "HiddenRole.BadRules", "[HiddenRole] 판을 열 수 없습니다. 임무 자리는 1 인당 임무 수 이상 32 이하이고 특수 역할을 빼고 시민이 남아야 합니다" );
                    return false;
                }
                getSoundQueue().queueEvent( _chooseSound );
                return true;
            }
            case HiddenRoleCommand::Interact:
            {
                bDone = _round.interact( _rules, seat );
                break;
            }
            case HiddenRoleCommand::Attack:
            {
                bDone = _round.attack( _rules, seat );
                break;
            }
            case HiddenRoleCommand::Sabotage:
            {
                bDone = _round.sabotage( _rules, seat );
                break;
            }
            case HiddenRoleCommand::Vote:
            {
                bDone = _round.vote( _rules, seat, argument );
                if ( bDone == false && seat == HiddenRoleRound::kLocalPlayer )
                    getSoundQueue().queueEvent( _refusedSound );
                break;
            }
        }
        if ( bDone == false )
            return false;
        playChanges( before );
        return true;
    }

    void HiddenRoleGameModeComponent::speak()
    {
        if ( isReplica() == false )
            speakAs( HiddenRoleRound::kLocalPlayer );
    }

    void HiddenRoleGameModeComponent::speakAs( int32 seat )
    {
        if ( isStarted() && isMatchEnded() == false )
            _round.speak( _rules, seat );
    }

    void HiddenRoleGameModeComponent::setRemoteMove( int32 seat, const float2& direction )
    {
        if ( seat < 0 || seat >= _rules._playerCount )
            return;
        _listRemoteMove.resize( static_cast<size_t>( _rules._playerCount ) );
        _listRemoteMove[static_cast<size_t>( seat )] = direction;
    }

    void HiddenRoleGameModeComponent::applyReplica( const HiddenRoleRound& round, uint32 serverTick, Duration sendInterval )
    {
        const HiddenRolePhase before = _round.getPhase();
        _round                       = round;
        if ( _hostTrack.beginSample( serverTick, sendInterval ) )
        {
            const vector<HiddenRolePlayer>& listPlayer = _round.getPlayers();
            for ( size_t index = 0; index < listPlayer.size(); ++index )
            {
                // 안 보이는 사람은 넣지 않는다 — 다시 보이면 그 자리에서 새로 시작한다
                const float2& position = listPlayer[index]._position;
                if ( position._x < HiddenRoleRound::kUnseenCoordinate )
                    _hostTrack.observe( index, float3{ position._x, 0.0f, position._y }, 0.0f, _rules._moveSpeed );
            }
        }
        playChanges( before );
    }

    float2 HiddenRoleGameModeComponent::computeShownPosition( int32 index ) const
    {
        const float2&                position = _round.getPlayers()[static_cast<size_t>( index )]._position;
        const optional<NetTrackPose> pose     = _hostTrack.findPose( static_cast<size_t>( index ) );
        const bool                   bTracked = pose.has_value() && position._x < HiddenRoleRound::kUnseenCoordinate;
        return bTracked ? float2{ pose->_position._x, pose->_position._z } : position;
    }

    vector<HiddenRoleCommandEntry> HiddenRoleGameModeComponent::takeCommands()
    {
        vector<HiddenRoleCommandEntry> listCommand = std::move( _listPendingCommand );
        _listPendingCommand.clear();
        return listCommand;
    }

    int32 HiddenRoleGameModeComponent::getLocalSeat() const
    {
        const HiddenRoleNetSessionComponent* pSession = getOwner().getComponent<HiddenRoleNetSessionComponent>();
        if ( pSession == nullptr )
            return HiddenRoleRound::kLocalPlayer;
        // 자리를 아직 모르는 클라이언트는 0 번의 눈으로 본다(명령은 자리가 없으면 나가지 않는다)
        return MathUtil::clamp( pSession->getLocalSeat(), 0, _rules._playerCount - 1 );
    }

    bool HiddenRoleGameModeComponent::isReplica() const
    {
        const HiddenRoleNetSessionComponent* pSession = getOwner().getComponent<HiddenRoleNetSessionComponent>();
        return pSession != nullptr && pSession->isReplica();
    }

    bool HiddenRoleGameModeComponent::freezeBots( float32 on )
    {
        _round.setBotsFrozen( on != 0.0f );
        return true;
    }

    bool HiddenRoleGameModeComponent::downCrew()
    {
        const optional<int32> crew = _round.findLivingOther( HiddenRoleRole::Crew );
        return crew.has_value() && downAndSettle( *crew );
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

    bool HiddenRoleGameModeComponent::goToPlayer( HiddenRoleRole role )
    {
        const optional<int32> other = _round.findLivingOther( role );
        if ( other.has_value() == false )
            return false;
        _round.placePlayer( HiddenRoleRound::kLocalPlayer, _round.getPlayers()[static_cast<size_t>( *other )]._position );
        return true;
    }

    bool HiddenRoleGameModeComponent::goToPosition( float32 x, float32 y )
    {
        if ( _round.getPlayers().empty() )
            return false;
        _round.placePlayer( HiddenRoleRound::kLocalPlayer, float2{ x, y } );
        return true;
    }

    bool HiddenRoleGameModeComponent::suspectRole( HiddenRoleRole role )
    {
        const optional<int32> suspect = _round.findLivingOther( role );
        if ( suspect.has_value() == false )
            return false;
        _round.setSuspect( *suspect );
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
                // 클라이언트가 받은 판은 서버가 이미 들리는 말만 남겼다(안 보이는 말한 이는 위치가 지워져 있다)
                const int32 local  = getLocalSeat();
                const bool  bHeard = isReplica() || subject == local || _round.canHear( _rules, local, subject );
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
        return optional<int32>{ _round.getPlayers()[static_cast<size_t>( getLocalSeat() )]._bAlive ? 0 : 1 };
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
        return optional<int32>{ _round.countListeners( _rules, getLocalSeat() ) };
    }

    optional<float32> HiddenRoleGameModeComponent::findPlayerX() const
    {
        if ( _round.getPlayers().empty() )
            return nullopt;
        return optional<float32>{ _round.getPlayers()[static_cast<size_t>( getLocalSeat() )]._position._x };
    }

    optional<int32> HiddenRoleGameModeComponent::findKnownSpecialRoleCount() const
    {
        if ( _round.getPlayers().empty() )
            return nullopt;
        int32 count = 0;
        for ( const HiddenRolePlayer& player : _round.getPlayers() )
        {
            count += player._role != HiddenRoleRole::Crew ? 1 : 0;
        }
        return optional<int32>{ count };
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
        finishMatch( _round.isWinner( getLocalSeat() ) ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "HiddenRole.Finished", "[HiddenRole] 판이 끝났습니다. 회의 %#회, 생존 %#명", _round.getMeetingCount(), _round.getAliveCount() );
    }

    void HiddenRoleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isReplica() )
            return;         // 서버가 보낸 판(`applyReplica`)만 보인다
        _hostTrack.clear(); // 판을 이쪽이 돌린다 — 앞서 받은 자리로 그리지 않는다
        const HiddenRolePhase before     = _round.getPhase();
        const bool            bAutoLocal = isAutoPlayOn();
        _round.setHumanMask( _remoteMask );
        if ( before == HiddenRolePhase::Lobby )
        {
            if ( bAutoLocal && _round.start( _rules, HiddenRoleRole::Random, _seed ) )
                getSoundQueue().queueEvent( _chooseSound );
            return;
        }
        if ( bAutoLocal == false )
            _round.move( _rules, HiddenRoleRound::kLocalPlayer, _move, frameTime );
        for ( int32 seat = 0; seat < static_cast<int32>( _listRemoteMove.size() ); ++seat )
        {
            if ( ( _remoteMask & ( 1u << seat ) ) != 0 )
                _round.move( _rules, seat, _listRemoteMove[static_cast<size_t>( seat )], frameTime );
        }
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
