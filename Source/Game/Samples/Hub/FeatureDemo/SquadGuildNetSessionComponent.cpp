#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/SquadGuildNetSessionComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/ILeaderboardScoreSink.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/FeatureDemo/SquadBattleDemoComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    namespace
    {
        /** @brief 점수를 내는 순위표 키트는 그 키트가 선 전용 서버에만 있다. */
        using SquadGuildServerKits = ServerKitDependencies<ServerKitRequired<>, ServerKitOptional<ILeaderboardScoreSink>>;
    } // namespace

    SquadGuildNetSessionComponent::SquadGuildNetSessionComponent( GameObject& owner )
        : SeatNetSessionComponent{ owner }
    {
    }

    SquadGuildNetSessionComponent::~SquadGuildNetSessionComponent() = default;

    void SquadGuildNetSessionComponent::onEndPlay()
    {
        _judge.reset();
        _listSeatKey.clear();
        _recorder.clear();
        _state           = SquadGuildNetState{};
        _bHasState       = SW_FALSE;
        _bStartQueued    = SW_FALSE;
        _bStartRequested = SW_FALSE;
        SeatNetSessionComponent::onEndPlay();
    }

    void SquadGuildNetSessionComponent::submitStart()
    {
        if ( _bHasState == SW_FALSE )
            return; // 앞 판의 번호를 모르면 받은 번호가 새 입장인지 가릴 수 없다
        _bStartQueued    = SW_TRUE;
        _bStartRequested = SW_TRUE;
    }

    void SquadGuildNetSessionComponent::recordStep( uint32 buttonMask )
    {
        if ( isReplica() )
            _recorder.push( buttonMask );
    }

    void SquadGuildNetSessionComponent::finishRound( int32 damage )
    {
        if ( isReplica() )
            _recorder.flush();
        else
            _judge.recordDamage( SquadContenderKey{}, damage );
    }

    int32 SquadGuildNetSessionComponent::getBestDamage() const
    {
        return isReplica() ? _state._bestDamage : _judge.getBestDamage( SquadContenderKey{} );
    }

    int32 SquadGuildNetSessionComponent::getRank() const
    {
        return isReplica() ? _state._rank : _judge.getRank( SquadContenderKey{} );
    }

    void SquadGuildNetSessionComponent::updateServerGame( GameObjectManager& /*manager*/, SeatSessionServer& server )
    {
        const vector<SeatAction>              listAction = server.takeActions();
        const SquadBattleDemoComponent* const pDemo      = getOwner().getComponent<SquadBattleDemoComponent>();
        const optional<SquadGuildRules>       rules      = pDemo != nullptr ? pDemo->findGuildRules() : nullopt;
        const SceneNetContext* const          pLink      = SceneNetContextSubsystem::findBoundFor( *this );
        if ( rules.has_value() == false || pLink == nullptr )
            return;
        _listSeatKey.assign( static_cast<size_t>( getSeatCount() ), nullopt );
        for ( int32 seat = kHostSeat + 1; seat < getSeatCount(); ++seat )
        {
            const optional<int32> connection = server.findConnection( seat );
            if ( connection.has_value() )
                _listSeatKey[static_cast<size_t>( seat )] = SquadContenderKey::make( pLink->_pPeers->getConnectionPrincipal( *connection ), *connection );
        }
        const MonotonicNanoseconds now = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        for ( const SeatAction& action : listAction )
        {
            const optional<SquadContenderKey>& key = _listSeatKey[static_cast<size_t>( action._seat )];
            if ( key.has_value() == false )
                continue; // 보내고 나갔다
            if ( action._action == static_cast<uint32>( SquadGuildCommand::Start ) )
            {
                (void)_judge.start( *rules, *key, pDemo->computeGuildDay(), now + rules->_timeLimit + _inputGrace ); // 거절은 늘지 않은 판 번호와 남은 횟수로 안다
                continue;
            }
            const optional<SquadInputRun> run = SquadInputRun::unpack( action._argument );
            if ( action._action == static_cast<uint32>( SquadGuildCommand::Input ) && run.has_value() )
                _judge.applyInput( *rules, *key, *run );
        }
        _judge.closeExpired( now );
        _judge.removeDeparted( _listSeatKey );
        reportScores();
    }

    void SquadGuildNetSessionComponent::reportScores()
    {
        for ( const SquadGuildScore& score : _judge.takeScores() )
        {
            const bool bRanked = score._accountID != 0 && score._damage > 0;
            if ( bRanked == false || _boardID.empty() )
                continue;
            const optional<SquadGuildServerKits> kits  = SquadGuildServerKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
            ILeaderboardScoreSink* const         pSink = kits.has_value() ? kits->find<ILeaderboardScoreSink>() : nullptr;
            if ( pSink == nullptr )
            {
                SW_LOG_ERROR_ID( "SquadGuild.NoLeaderboard", "[SquadGuild] 길드 보스 피해 %# 를 보드 '%#' 에 내지 못했다 - 서버 설정에 순위표 키트가 없다", score._damage, _boardID.c_str() );
                continue;
            }
            const LeaderboardResult result =
                pSink->submitScore( _boardID, static_cast<AccountID>( score._accountID ), score._damage, NetIdempotencyKey::create(), DeterministicRunUtil::nowUnixMilliseconds() );
            if ( result != LeaderboardResult::Ok )
                SW_LOG_ERROR_ID( "SquadGuild.ScoreRefused", "[SquadGuild] 보드 '%#' 가 길드 보스 피해 %# 를 받지 않았다(결과 %#)", _boardID.c_str(), score._damage, static_cast<int32>( result ) );
        }
    }

    void SquadGuildNetSessionComponent::writeSeatState( GameObjectManager& /*manager*/, int32 seat, vector<uint8>& outBytes )
    {
        const SquadBattleDemoComponent* const pDemo  = getOwner().getComponent<SquadBattleDemoComponent>();
        const optional<SquadGuildRules>       rules  = pDemo != nullptr ? pDemo->findGuildRules() : nullopt;
        const bool                            bKnown = static_cast<size_t>( seat ) < _listSeatKey.size() && _listSeatKey[static_cast<size_t>( seat )].has_value();
        if ( rules.has_value() == false || bKnown == false )
            return;
        const SquadGuildNetState state = _judge.makeState( *rules, *_listSeatKey[static_cast<size_t>( seat )], pDemo->computeGuildDay() );
        if ( StateIO::writeBytes( state, outBytes ) == false )
            SW_LOG_ERROR_ID( "SquadGuild.StateNotWritten", "[SquadGuild] 자리 %# 의 상태를 쓰지 못했다", seat );
    }

    void SquadGuildNetSessionComponent::updateClientGame( GameObjectManager& /*manager*/, SeatSessionClient& client )
    {
        vector<uint8> bytes;
        if ( client.takeState( bytes ) && bytes.empty() == false )
        {
            SquadGuildNetState state;
            if ( StateIO::readBytes( bytes.data(), bytes.size(), state ) )
                applyState( state );
            else
                SW_LOG_WARNING_ID( "SquadGuild.StateNotRead", "[SquadGuild] 서버 상태 %# 바이트를 읽지 못했다", bytes.size() );
        }
        if ( _bStartQueued == SW_TRUE )
        {
            _bStartQueued = SW_FALSE;
            client.sendAction( static_cast<uint32>( SquadGuildCommand::Start ), 0 );
        }
        for ( const SquadInputRun& run : _recorder.takeRuns() )
        {
            client.sendAction( static_cast<uint32>( SquadGuildCommand::Input ), run.pack() );
        }
    }

    void SquadGuildNetSessionComponent::applyState( const SquadGuildNetState& state )
    {
        const bool bNewRun   = _bHasState == SW_TRUE && state._runNumber != _state._runNumber;
        const bool bAccepted = bNewRun && _bStartRequested == SW_TRUE;
        _state               = state;
        _bHasState           = SW_TRUE;
        if ( bAccepted == false )
            return;
        _bStartRequested = SW_FALSE;
        _recorder.clear();
        SquadBattleDemoComponent* const pDemo = getOwner().getComponent<SquadBattleDemoComponent>();
        if ( pDemo != nullptr )
            pDemo->startAcceptedGuildRound();
    }
} // namespace sw
