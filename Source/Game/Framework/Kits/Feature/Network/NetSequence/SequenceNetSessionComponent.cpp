#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceNetSessionComponent.h"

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
#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    SequenceNetSessionComponent::SequenceNetSessionComponent( GameObject& owner )
        : NetSessionComponent{ owner }
        , _server{}
        , _client{}
    {
    }

    void SequenceNetSessionComponent::onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        startReplicationSession( link, link._pPeers, manager, key, _server, _client, "Sequence" );
    }

    void SequenceNetSessionComponent::updateNetSession( GameObjectManager& /*manager*/ )
    {
        // 보내기는 디렉터(다른 오브젝트)의 재생 상태를 읽고 서버에서는 건너뛰기로 바꾼다 — 틱 뒤 게임 스레드 일이다.
        if ( isServer() )
            _server.update();
        else
            _client.update();
    }

    SequenceNetSessionComponent::ReplicationClient::ReplicationClient()
        : _listPlay{}
        , _writer{}
        , _pHost{ nullptr }
        , _pManager{ nullptr }
    {
    }

    void SequenceNetSessionComponent::ReplicationClient::initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key )
    {
        _pHost    = pHost;
        _pManager = pManager;
        _listPlay.clear();
        if ( pManager != nullptr )
            pManager->getSubsystem<NetObjectTableSubsystem>().captureGameObjects( key );
    }

    void SequenceNetSessionComponent::ReplicationClient::update()
    {
        if ( _pHost == nullptr || _pManager == nullptr )
            return;
        for ( Play& play : _listPlay )
        {
            SequencePlayerComponent* pPlayer = NetSequenceMessage::findDirectorPlayer( *_pManager, play._director );
            if ( pPlayer == nullptr || pPlayer->consumeSkipRequest() == false )
                continue;
            // 전원 재생은 한 사람이 끝내지 않는다(서버도 거절한다). 요청은 꺼내 버린다. 서버가 소유 연결로 검증하고 끝을 보내야 로컬 재생이 끝난다.
            if ( play._audience != SequenceTriggerAudience::Activator || play._bSkipRequested == SW_TRUE )
                continue;
            SequenceNetSkipRequestBody body;
            body._playID     = play._playID;
            const bool bSent = _writer.writeMessage<NetSequenceMessage::Table, NetSequenceSkipRequestMessage>( body ) && _writer.send( *_pHost, NetSendTarget::connection( 0 ) );
            if ( bSent == false )
                continue; // 보내지 못한 요청은 표시하지 않는다 — 다시 누르면 다시 보낸다
            play._bSkipRequested = SW_TRUE;
        }
    }

    void SequenceNetSessionComponent::ReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        _listPlay.clear();
    }

    NetHandleResult SequenceNetSessionComponent::ReplicationClient::receive( NetMessageKey<NetSequenceStartMessage>, const NetMessageContext& /*context*/, const SequenceNetStartBody& body )
    {
        if ( _pManager == nullptr )
            return NetHandleResult::Handled; // 시작하지 않은 클라이언트 — 받을 씬이 없다
        const NetObjectTableSubsystem& table      = _pManager->getSubsystem<NetObjectTableSubsystem>();
        GameObject*                    pDirector  = table.findObject( body._director );
        const GameObject*              pActivator = table.findObject( body._activator );
        SequencePlayerComponent*       pPlayer    = pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
        const SequenceTriggerAudience  audience   = static_cast<SequenceTriggerAudience>( body._audience );
        if ( pPlayer == nullptr )
        {
            SW_LOG_ERROR_ID( "SequenceReplication.StartNoPlayer", "Replicated sequence play %# rejected: net object %# is not an object with a SequencePlayerComponent here", body._playID, body._director );
            return NetHandleResult::Handled;
        }
        if ( audience == SequenceTriggerAudience::Activator )
        {
            // 서버가 그 폰을 가진 연결에만 보낸다 — 이 월드의 로컬 폰이 아니면 서버 · 번호표가 어긋난 것이다(다른 플레이어의 컷씬을 틀지 않는다).
            const PawnComponent* pPawn  = pActivator != nullptr ? pActivator->getComponent<PawnComponent>() : nullptr;
            const bool           bLocal = pPawn != nullptr && ControlSystem::isLocallyControlled( *_pManager, *pPawn );
            if ( bLocal == false )
            {
                SW_LOG_ERROR_ID( "SequenceReplication.StartNotLocalActivator", "Replicated sequence play %# rejected: it plays only for its activator but net object %# is not this client's locally controlled pawn",
                                 body._playID, body._activator );
                return NetHandleResult::Handled;
            }
        }
        // 같은 디렉터의 옛 재생은 서버가 끝을 먼저 보냈다 — 번호가 같으면 늦은 참가의 다시 보냄이라 바꾼다.
        VectorUtil::removeIf( _listPlay, [&body]( const Play& play )
        { return play._playID == body._playID; } );
        // 원격 재생이라 로컬 건너뛰기 · 빨리감기가 서버 재생과 갈리지 않게 요청으로만 받는다
        if ( pPlayer->playRemote( static_cast<int32>( body._frame ) ) == false )
            return NetHandleResult::Handled; // 데이터 결함 — 플레이어가 오류를 남겼다
        _listPlay.push_back( Play{ pDirector->getHandle(), audience, SW_FALSE, body._playID } );
        pPlayer->advance( _pManager->getSubsystem<SceneNetContextSubsystem>().computeSecondsSince( body._serverTick ) ); // 오는 동안 흐른 만큼 따라잡는다
        return NetHandleResult::Handled;
    }

    NetHandleResult SequenceNetSessionComponent::ReplicationClient::receive( NetMessageKey<NetSequenceEndMessage>, const NetMessageContext& /*context*/, const SequenceNetEndBody& body )
    {
        if ( _pManager == nullptr )
            return NetHandleResult::Handled;
        for ( size_t index = 0; index < _listPlay.size(); ++index )
        {
            if ( _listPlay[index]._playID != body._playID )
                continue;
            SequencePlayerComponent* pPlayer = NetSequenceMessage::findDirectorPlayer( *_pManager, _listPlay[index]._director );
            if ( pPlayer != nullptr )
                (void)pPlayer->skipToEnd(); // 서버가 먼저 끝냈다(건너뛰기 · 멈춤). 끝 상태로 점프한다. 원격 표지는 끝내기가 푼다
            VectorUtil::removeAt( _listPlay, index );
            break;
        }
        return NetHandleResult::Handled; // 모르는 번호(이 연결 전의 재생 · 거절한 시작)는 할 일이 없다
    }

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
        _stats = Stats{};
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
