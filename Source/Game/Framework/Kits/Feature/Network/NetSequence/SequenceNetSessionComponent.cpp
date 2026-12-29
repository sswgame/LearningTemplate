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
        _listPlay.push_back( Play{ body._playID, pDirector->getHandle(), audience, SW_FALSE } );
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
} // namespace sw
