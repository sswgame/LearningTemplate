#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/SeatMaskUtil.h"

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
        , _predictedMove{}
        , _predictedFromTick{ 0 }
        , _bInputServed{ SW_FALSE }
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
        _listInputAck.clear();
        _selfPose.reset();
        _sentInputTicks.reset();
        _predictedMove     = float2{};
        _predictedFromTick = 0;
        _bInputServed      = SW_FALSE;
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
        if ( isAwaitingPlayerCommand() == false )
            return false;
        _listPendingCommand.push_back( CommandEntry{ argument, command } );
        return true;
    }

    bool HiddenRoleGameModeComponent::executeCommand( int32 seat, HiddenRoleCommand command, int32 argument )
    {
        if ( isAwaitingPlayerCommand() == false )
            return false;
        const HiddenRolePhase before = _round.getPhase();
        bool                  bDone  = false;
        switch ( command )
        {
            case HiddenRoleCommand::Choose:
            {
                const bool bRole = 0 <= argument && argument < static_cast<int32>( HiddenRoleRole::Count );
                if ( bRole == false || before != HiddenRolePhase::Lobby )
                    return false;
                if ( _round.start( _rules, static_cast<HiddenRoleRole>( argument ), getSeed(), seat ) == false )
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
            case HiddenRoleCommand::Count:
            {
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

    void HiddenRoleGameModeComponent::setRemoteMove( int32 seat, const float2& direction, uint32 sequence )
    {
        if ( seat < 0 || seat >= _rules._playerCount )
            return;
        _listRemoteMove.resize( static_cast<size_t>( _rules._playerCount ) );
        _listInputAck.resize( static_cast<size_t>( _rules._playerCount ) );
        _listRemoteMove[static_cast<size_t>( seat )] = direction;
        NetInputAck& ack                             = _listInputAck[static_cast<size_t>( seat )];
        if ( sequence == 0 )
            ack.reset();
        else if ( sequence != ack.getInputKey() )
            ack.receive( sequence );
    }

    NetInputAck HiddenRoleGameModeComponent::findInputAck( int32 seat ) const
    {
        const bool bKnown = 0 <= seat && seat < static_cast<int32>( _listInputAck.size() );
        return bKnown ? _listInputAck[static_cast<size_t>( seat )] : NetInputAck{};
    }

    void HiddenRoleGameModeComponent::recordSentInput( uint32 sequence )
    {
        if ( sequence != 0 ) // 0 은 자리를 몰라 보내지 않았다
            _sentInputTicks.record( sequence, _predictedFromTick );
    }

    void HiddenRoleGameModeComponent::predictLocalPlayer( GameSeconds frameTime )
    {
        _predictedMove        = _move.clampedToLength( 1.0f ); // 서버가 자르는 값과 같다
        _predictedFromTick    = _selfPose.getTick();
        const int32  seat     = getLocalSeat();
        const bool   bOpen    = _round.getPlayers().empty() == false;
        const bool   bWalking = _bInputServed == SW_TRUE && _round.getPhase() == HiddenRolePhase::Playing;
        const float2 served   = bOpen ? _round.getPlayers()[static_cast<size_t>( seat )]._position : float2{};
        const float2 tracked  = bOpen ? computeTrackedPosition( seat ) : served;
        const auto   walk     = [this, seat]( const float2& position, const float2& move, float32 seconds )
        { return _round.computeMove( _rules, seat, position, move, seconds ); };
        _selfPose.update( frameTime, bOpen && bWalking, tracked, served, _predictedMove, walk );
    }

    void HiddenRoleGameModeComponent::applyReplica( const HiddenRoleRound& round, uint32 serverTick, Duration sendInterval, uint32 inputSequence, uint32 servedTicks )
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
                    _hostTrack.observe( index, float3::fromHorizontal( position ), 0.0f, _rules._moveSpeed );
            }
            const int32            seat     = getLocalSeat();
            const optional<uint32> fromTick = _sentInputTicks.findTick( inputSequence );
            const bool             bWalking = listPlayer.empty() == false && _round.getPhase() == HiddenRolePhase::Playing;
            _bInputServed                   = fromTick.has_value() ? SW_TRUE : SW_FALSE;
            const auto walk                 = [this, seat]( const float2& position, const float2& move, float32 seconds )
            { return _round.computeMove( _rules, seat, position, move, seconds ); };
            if ( bWalking && fromTick.has_value() )
                (void)_selfPose.reconcile( *fromTick + servedTicks, listPlayer[static_cast<size_t>( seat )]._position, walk );
        }
        if ( _round.getPhase() == HiddenRolePhase::Finished )
            _selfPose.clearPrediction(); // 끝난 판은 예측을 더 돌리지 않는다 — 켜 둔 채 굳으면 결과 화면 동안 서버의 자리와 어긋난다
        playChanges( before );
    }

    float2 HiddenRoleGameModeComponent::computeShownPosition( int32 index ) const
    {
        const float2 tracked = computeTrackedPosition( index );
        const bool   bSelf   = index == getLocalSeat() && isReplica();
        return bSelf ? _selfPose.computeShown( tracked ) : tracked;
    }

    float2 HiddenRoleGameModeComponent::computeTrackedPosition( int32 index ) const
    {
        const float2&                           position = _round.getPlayers()[static_cast<size_t>( index )]._position;
        const optional<NetPoseTrack::TrackPose> pose     = _hostTrack.findPose( static_cast<size_t>( index ) );
        const bool                              bTracked = pose.has_value() && position._x < HiddenRoleRound::kUnseenCoordinate;
        return bTracked ? float2{ pose->_position._x, pose->_position._z } : position;
    }

    vector<HiddenRoleGameModeComponent::CommandEntry> HiddenRoleGameModeComponent::takeCommands()
    {
        vector<CommandEntry> listCommand = std::move( _listPendingCommand );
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
        // 현지화 키 · 메시지다(글 위젯이 그릴 때 푼다).
        const int32 subject = _round.getEventSubject();
        switch ( _round.getEvent() )
        {
            case HiddenRoleEvent::None:
            {
                break;
            }
            case HiddenRoleEvent::Downed:
            {
                return SW_LOCALIZED_MESSAGE( "HiddenRole", "EventDowned" ).addInteger( "seat", subject ).str();
            }
            case HiddenRoleEvent::BodyReported:
            {
                return SW_LOCALIZED_MESSAGE( "HiddenRole", "EventBodyReported" ).addInteger( "seat", subject ).str();
            }
            case HiddenRoleEvent::EmergencyCalled:
            {
                return SW_LOCALIZED_MESSAGE( "HiddenRole", "EventEmergencyCalled" ).addInteger( "seat", subject ).str();
            }
            case HiddenRoleEvent::Ejected:
            {
                return SW_LOCALIZED_MESSAGE( "HiddenRole", "EventEjected" ).addInteger( "seat", subject ).str();
            }
            case HiddenRoleEvent::NobodyEjected:
            {
                return SW_LOCKEYREF( "HiddenRole", "EventNobodyEjected" );
            }
            case HiddenRoleEvent::LightsSabotaged:
            {
                return SW_LOCKEYREF( "HiddenRole", "EventLightsSabotaged" );
            }
            case HiddenRoleEvent::LightsFixed:
            {
                return SW_LOCKEYREF( "HiddenRole", "EventLightsFixed" );
            }
            case HiddenRoleEvent::BodyEaten:
            {
                return SW_LOCKEYREF( "HiddenRole", "EventBodyEaten" );
            }
            case HiddenRoleEvent::Spoke:
            {
                // 근접 음성 — 로컬 사람에게 들리는 말만 보인다
                // 클라이언트가 받은 판은 서버가 이미 들리는 말만 남겼다(안 보이는 말한 이는 위치가 지워져 있다)
                const int32 local  = getLocalSeat();
                const bool  bHeard = isReplica() || subject == local || _round.canHear( _rules, local, subject );
                if ( bHeard )
                    return SW_LOCALIZED_MESSAGE( "HiddenRole", "EventSpoke" ).addInteger( "seat", subject ).str();
                break;
            }
        }
        return string{};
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
        {
            predictLocalPlayer( frameTime ); // 판은 서버가 보낸 것(`applyReplica`)만 보이고, 내 자리만 앞서 그린다
            return;
        }
        _hostTrack.clear(); // 판을 이쪽이 돌린다 — 앞서 받은 자리로 그리지 않는다
        for ( NetInputAck& ack : _listInputAck )
        {
            ack.advance( frameTime ); // 대기 · 회의 중에도 센다 — 클라이언트의 예측 틱도 쉬지 않는다
        }
        const HiddenRolePhase before     = _round.getPhase();
        const bool            bAutoLocal = isAutoPlayOn();
        _round.setHumanMask( _remoteMask );
        if ( before == HiddenRolePhase::Lobby )
        {
            if ( bAutoLocal && _round.start( _rules, HiddenRoleRole::Random, getSeed() ) )
                getSoundQueue().queueEvent( _chooseSound );
            return;
        }
        if ( bAutoLocal == false )
            _round.move( _rules, HiddenRoleRound::kLocalPlayer, _move, frameTime );
        for ( int32 seat = 0; seat < static_cast<int32>( _listRemoteMove.size() ); ++seat )
        {
            if ( SeatMaskUtil::has( _remoteMask, seat ) )
                _round.move( _rules, seat, _listRemoteMove[static_cast<size_t>( seat )], frameTime );
        }
        _round.setBotsFrozen( isBotHeld() ); // 개발 명령 `gamemode.holdbots` — 봇을 세워 둔다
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
