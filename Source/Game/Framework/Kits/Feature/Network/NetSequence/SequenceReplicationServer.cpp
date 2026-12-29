#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceReplicationServer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    static_assert( NetSequenceMessage::Table::kWorldScoped, "late join rides world enter/leave and the router drops old-world messages by the world generation byte - the table must be world scoped" );

    SequencePlayerComponent* NetSequenceMessage::findDirectorPlayer( GameObjectManager& manager, const GameObjectHandle& director )
    {
        GameObject* pDirector = manager.resolveGameObject( director );
        return pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
    }

    SequenceReplicationServer::SequenceReplicationServer()
        : _livePlay{}
        , _listSeenTrigger{}
        , _stats{}
        , _writer{}
        , _pHost{ nullptr }
        , _pManager{ nullptr }
        , _playIDAllocator{}
    {
    }

    void SequenceReplicationServer::initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key )
    {
        _pHost    = pHost;
        _pManager = pManager;
        _livePlay.reset();
        _listSeenTrigger.clear();
        _stats = SequenceReplicationStats{};
        _playIDAllocator.restore( 1 );
        if ( pManager == nullptr )
            return;
        pManager->getSubsystem<NetObjectTableSubsystem>().captureGameObjects( key );
        // 시작 전에 튼 재생은 보내지 않는다 — 지금 발동 수가 기준이다.
        for ( SequenceTriggerComponent* pTrigger : pManager->getComponentRegistry().getAll<SequenceTriggerComponent>() )
        {
            _listSeenTrigger.push_back( SeenTrigger{ TComponentHandle<SequenceTriggerComponent>( pTrigger ), pTrigger->getActivationCount() } );
        }
    }

    void SequenceReplicationServer::update()
    {
        if ( _pHost == nullptr || _pManager == nullptr )
            return;
        const NetLateJoinSendCount joined = _livePlay.update(
            _writer, *_pHost,
            [this]( const Play& play )
        {
            const SequencePlayerComponent* pPlayer = NetSequenceMessage::findDirectorPlayer( *_pManager, play._director );
            return pPlayer != nullptr && pPlayer->isPlaying();
        },
            [this]( const Play& play )
        { sendEnd( play ); },
            // 그 플레이어만의 재생은 그 폰을 가진 연결 하나의 것이다. 새 연결은 그 폰을 갖지 않는다.
            [this]( const Play& play )
        { return play._audience == SequenceTriggerAudience::Everyone && writeStart( play ); },
            [this]
        { sendNewPlays(); } );
        _stats._startSentCount += joined._sentCount;
        _stats._sendRejectedCount += joined._rejectedCount;
    }

    NetHandleResult SequenceReplicationServer::receive( NetMessageKey<NetSequenceSkipRequestMessage>, const NetMessageContext& context, const SequenceNetSkipRequestBody& body )
    {
        // 클라이언트가 보낸 값은 믿지 않는다: 살아 있는 재생 · 그 플레이어만의 재생 · 요청한 연결이 그 폰을 가진 연결일 때만 서버 재생을 끝낸다.
        // 위조 · 늦은 요청(이미 끝난 재생)은 셈만 한다 — 연결마다 로그를 남기면 요청으로 로그를 채울 수 있다.
        const Play*              pPlay   = findPlay( body._playID );
        const bool               bOwner  = pPlay != nullptr && pPlay->_audience == SequenceTriggerAudience::Activator && pPlay->_targetConnection == context._connectionID;
        SequencePlayerComponent* pPlayer = bOwner && _pManager != nullptr ? NetSequenceMessage::findDirectorPlayer( *_pManager, pPlay->_director ) : nullptr;
        if ( pPlayer == nullptr || pPlayer->skipToEnd() == false )
        {
            ++_stats._skipRejectedCount;
            return NetHandleResult::Handled;
        }
        ++_stats._skipAcceptedCount; // 끝 메시지는 다음 `update` 가 디렉터가 멈춘 것을 보고 보낸다
        return NetHandleResult::Handled;
    }

    void SequenceReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        _livePlay.onPeerEnteredWorld( connectionID );
    }

    void SequenceReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        _livePlay.onPeerLeftWorld( connectionID );
    }

    const SequenceReplicationServer::Play* SequenceReplicationServer::findPlay( uint32 playID ) const
    {
        return VectorUtil::findBy<&Play::_playID>( _livePlay.getItems(), playID );
    }

    bool SequenceReplicationServer::tryMakePlay( const SequenceTriggerComponent& trigger, const SequenceTriggerPlay& triggerPlay, Play& outPlay )
    {
        const NetObjectTableSubsystem& table      = _pManager->getSubsystem<NetObjectTableSubsystem>();
        const GameObject*              pDirector  = _pManager->resolveGameObject( trigger.getSequence() );
        const GameObject*              pActivator = _pManager->resolveGameObject( triggerPlay._activator );
        const NetObjectID              director   = pDirector != nullptr ? table.findID( *pDirector ) : NetObjectID{ 0 };
        const NetObjectID              activator  = pActivator != nullptr ? table.findID( *pActivator ) : NetObjectID{ 0 };
        if ( director == 0 || activator == 0 )
        {
            SW_LOG_ERROR_ID( "SequenceReplication.PlayNotReplicated", "Sequence trigger '%#' played on the server but is not replicated: its %# has no net id (not a captured scene object and not a registered spawned object)",
                             trigger.getOwnerName().c_str(), director == 0 ? "sequence object" : "activator" );
            return false;
        }
        outPlay                 = Play{};
        outPlay._director       = triggerPlay._director;
        outPlay._activator      = triggerPlay._activator;
        outPlay._directorNetID  = director;
        outPlay._activatorNetID = activator;
        outPlay._audience       = trigger.getAudience();
        if ( outPlay._audience == SequenceTriggerAudience::Activator )
        {
            const PawnComponent*  pPawn      = pActivator->getComponent<PawnComponent>();
            const optional<int32> connection = pPawn != nullptr ? pPawn->findInputConnection() : optional<int32>{};
            if ( connection.has_value() )
                outPlay._targetConnection = *connection;
            // 가진 연결이 없는 폰(리슨 서버 호스트 · 혼자 조종)은 서버 월드에서만 돈다 — 원격에 보낼 곳이 없다.
        }
        return true;
    }

    bool SequenceReplicationServer::writeStart( const Play& play )
    {
        const SequencePlayerComponent* pPlayer = NetSequenceMessage::findDirectorPlayer( *_pManager, play._director );
        if ( pPlayer == nullptr || pPlayer->isPlaying() == false )
            return false;
        SequenceNetStartBody body;
        body._playID     = play._playID;
        body._director   = play._directorNetID;
        body._activator  = play._activatorNetID;
        body._frame      = static_cast<uint32>( pPlayer->getCurrentFrame() > 0 ? pPlayer->getCurrentFrame() : 0 );
        body._audience   = static_cast<uint8>( play._audience );
        body._serverTick = _pManager->getSubsystem<SceneNetContextSubsystem>().getServerTick();
        return _writer.writeMessage<NetSequenceMessage::Table, NetSequenceStartMessage>( body );
    }

    uint32 SequenceReplicationServer::sendToAudience( const Play& play )
    {
        if ( play._audience == SequenceTriggerAudience::Everyone )
            return static_cast<uint32>( _writer.send( *_pHost, NetSendTarget::all() ) );
        if ( play._targetConnection < 0 )
            return 0;
        if ( _writer.send( *_pHost, NetSendTarget::connection( play._targetConnection ) ) )
            return 1;
        ++_stats._sendRejectedCount; // 대상이 떠났다
        return 0;
    }

    void SequenceReplicationServer::sendEnd( const Play& play )
    {
        SequenceNetEndBody body;
        body._playID = play._playID;
        if ( _writer.writeMessage<NetSequenceMessage::Table, NetSequenceEndMessage>( body ) )
            _stats._endSentCount += sendToAudience( play );
    }

    void SequenceReplicationServer::startPlay( const SequenceTriggerComponent& trigger, const SequenceTriggerPlay& triggerPlay )
    {
        Play play{};
        if ( tryMakePlay( trigger, triggerPlay, play ) == false )
        {
            ++_stats._unreplicableCount;
            return;
        }
        play._playID = _playIDAllocator.allocate();
        if ( writeStart( play ) == false )
            return; // 같은 프레임에 끝났다(건너뛰기) — 보낼 재생이 없다
        _stats._startSentCount += sendToAudience( play );
        _livePlay.add( play );
    }

    void SequenceReplicationServer::sendNewPlays()
    {
        size_t seenCursor = 0; // 트리거는 레지스트리 순서로 쌓이므로 앞 항목의 다음 칸부터 본다 — 갱신마다 트리거 수의 제곱을 훑지 않는다
        for ( SequenceTriggerComponent* pTrigger : _pManager->getComponentRegistry().getAll<SequenceTriggerComponent>() )
        {
            const TComponentHandle<SequenceTriggerComponent> handle( pTrigger );
            SeenTrigger*                                     pSeen = seenCursor < _listSeenTrigger.size() && _listSeenTrigger[seenCursor]._trigger == handle
                                                                       ? &_listSeenTrigger[seenCursor]
                                                                       : VectorUtil::findBy<&SeenTrigger::_trigger>( _listSeenTrigger, handle );
            if ( pSeen == nullptr )
            {
                _listSeenTrigger.push_back( SeenTrigger{ handle, 0 } ); // 시작 뒤에 생긴 트리거(스트리밍 셀) — 0 부터 센다
                pSeen = &_listSeenTrigger.back();
            }
            seenCursor = static_cast<size_t>( pSeen - _listSeenTrigger.data() ) + 1;
            if ( pTrigger->getActivationCount() == pSeen->_activationCount )
                continue;
            // 한 갱신 사이에 여러 플레이어가 들어올 수 있다 — 본 번호 뒤의 재생을 모두 보낸다(이미 거둔 재생은 끝난 것이라 보낼 것이 없다).
            const uint32 seenCount  = pSeen->_activationCount;
            pSeen->_activationCount = pTrigger->getActivationCount();
            for ( const SequenceTriggerPlay& triggerPlay : pTrigger->getPlays() )
            {
                if ( triggerPlay._serial > seenCount )
                    startPlay( *pTrigger, triggerPlay );
            }
        }
        // 사라진 트리거(셀이 내려감 · 파괴)의 기록은 지운다 — 다시 올라오면 0 부터 센다(트리거의 발동 수도 다시 0 이다).
        VectorUtil::removeIf( _listSeenTrigger, [this]( const SeenTrigger& seen )
        { return _pManager->resolveComponent( seen._trigger ) == nullptr; } );
    }
} // namespace sw
