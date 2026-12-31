#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameFlagsReplication.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    namespace
    {
        struct GameFlagsReplicationInternal
        {
            /** @brief 서버에서 연결 @p connectionID 가 조종하는 플레이어 오브젝트입니다. 아직 조종자를 세우지 않은 연결이면 nullptr 입니다. */
            static const GameObject* findPlayerOf( const GameObjectManager& manager, int32 connectionID )
            {
                for ( const ControllerComponent* pController : manager.getComponentRegistry().getAll<ControllerComponent>() )
                {
                    if ( pController->findInputConnection() == connectionID )
                        return &pController->getOwner();
                }
                return nullptr;
            }

            /** @brief 클라이언트에서 이 기계의 플레이어(첫 로컬 플레이어) 오브젝트입니다. 연결 하나에 플레이어가 하나다. */
            static const GameObject* findLocalPlayer( const GameObjectManager& manager )
            {
                for ( const PlayerControllerComponent* pController : manager.getComponentRegistry().getAll<PlayerControllerComponent>() )
                {
                    if ( pController->getPlayerIndex() == 0 )
                        return &pController->getOwner();
                }
                return nullptr;
            }
        };
    } // namespace

    GameFlagsRevision GameFlagsRevision::make( GameStateComponent& state, const GameObject* pPlayer )
    {
        GameFlagsRevision revision;
        revision._playerID = pPlayer != nullptr ? pPlayer->getObjectID() : 0;
        for ( const FlagScope scope : EnumRange<FlagScope>{} )
        {
            const GameFlags* const pFlags = state.findOpenFlags( scope, pPlayer );
            if ( pFlags != nullptr )
                revision._arrTable[scope] = Table{ pFlags, pFlags->getRevision() };
        }
        return revision;
    }

    GameFlagsReplicationServer::GameFlagsReplicationServer()
        : _listPeer{}
        , _writer{}
        , _pPeers{ nullptr }
    {
    }

    void GameFlagsReplicationServer::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _listPeer.clear();
    }

    void GameFlagsReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        onPeerLeftWorld( connectionID ); // 다시 들어온 연결은 처음부터 받는다
        Peer peer;
        peer._connectionID = connectionID;
        _listPeer.push_back( std::move( peer ) );
    }

    void GameFlagsReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        (void)VectorUtil::removeSingleBy<&Peer::_connectionID>( _listPeer, connectionID );
    }

    void GameFlagsReplicationServer::update( GameStateComponent& state, const GameObjectManager& manager )
    {
        if ( _pPeers == nullptr )
            return;
        for ( Peer& peer : _listPeer )
        {
            // 연결 번호는 다시 쓰인다. 떠난 사람의 조종자가 그 번호를 놓고 새 사람이 자리에 앉는 것은 이 프레임의 뒤(자리 · 폰을 복제하는 세션 컴포넌트)라, 지금 찾으면 앞사람의 플레이어다.
            if ( peer._bJustEntered )
            {
                peer._bJustEntered = false;
                continue;
            }
            send( peer, state, GameFlagsReplicationInternal::findPlayerOf( manager, peer._connectionID ) );
        }
    }

    void GameFlagsReplicationServer::send( Peer& peer, GameStateComponent& state, const GameObject* pPlayer )
    {
        const GameFlagsRevision revision = GameFlagsRevision::make( state, pPlayer );
        if ( peer._bStarted && peer._revision == revision )
            return;
        peer._revision = revision;

        unordered_map<FlagName, int32> mapFlag;
        vector<GameFlagNetEntry>       listChange;
        vector<GameFlagEntry>          listEntry;
        for ( const FlagScope scope : EnumRange<FlagScope>{} )
        {
            const GameFlags* const pFlags = state.findOpenFlags( scope, pPlayer );
            if ( pFlags == nullptr )
                continue;
            pFlags->fillEntries( listEntry );
            for ( const GameFlagEntry& entry : listEntry )
            {
                if ( FlagRegistry::findScope( entry._name ) != scope )
                    continue; // 개인 표에 남은 파티 플래그는 파티에 앉은 동안 그 플레이어가 보는 값이 아니다
                const string_view name( entry._name.c_str() );
                if ( name.size() > GameFlagNetEntry::kMaxNameLength )
                {
                    SW_LOG_ERROR_ONCE_FOR_ID( "GameFlags.ReplicatedNameTooLong", name, "플래그 '%#' 의 이름이 %# 바이트를 넘어 클라이언트에 보내지 못합니다 - 이름을 줄이세요", entry._name.c_str(), GameFlagNetEntry::kMaxNameLength );
                    continue;
                }
                const auto sentIter = peer._mapSent.find( entry._name );
                const bool bChanged = sentIter == peer._mapSent.end() || sentIter->second != entry._value;
                if ( bChanged )
                    listChange.push_back( GameFlagNetEntry{ string( name ), entry._value } );
                mapFlag[entry._name] = entry._value;
            }
        }
        for ( const auto& [flag, value] : peer._mapSent )
        {
            if ( ContainerUtil::contains( mapFlag, flag ) == false )
                listChange.push_back( GameFlagNetEntry{ string( flag.c_str() ), 0 } );
        }
        peer._mapSent = std::move( mapFlag );

        size_t index = 0;
        while ( peer._bStarted == false || index < listChange.size() )
        {
            GameFlagsStateBody body;
            body._bFirst = peer._bStarted == false;
            while ( index < listChange.size() && body._listFlag.size() < GameFlagsStateBody::kMaxFlag )
            {
                body._listFlag.push_back( std::move( listChange[index] ) );
                ++index;
            }
            if ( _writer.writeMessage<PartyNetMessage::Table, GameFlagsStateMessage>( body ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( peer._connectionID ) ); // 끊겼으면 보낼 곳이 없다
            peer._bStarted = true;
        }
    }

    GameFlagsReplicationClient::GameFlagsReplicationClient()
        : _mapReceived{}
        , _applied{}
        , _bStarted{ SW_FALSE }
        , _bFresh{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void GameFlagsReplicationClient::initialize()
    {
        _mapReceived.clear();
        _bStarted = SW_FALSE;
        _bFresh   = SW_FALSE;
    }

    void GameFlagsReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        initialize();
    }

    NetHandleResult GameFlagsReplicationClient::receive( NetMessageKey<GameFlagsStateMessage>, const NetMessageContext& /*context*/, const GameFlagsStateBody& body )
    {
        if ( body._bFirst )
        {
            _mapReceived.clear();
            _bStarted = SW_TRUE;
        }
        for ( const GameFlagNetEntry& entry : body._listFlag )
        {
            const optional<FlagName> flag = FlagRegistry::find( entry._name );
            if ( flag.has_value() == false )
            {
                SW_LOG_WARNING_ID( "GameFlags.ReplicatedFlagUndeclared", "서버가 보낸 플래그 '%#' 는 이 게임의 플래그 표에 없어 버립니다(서버와 모드 · 콘텐츠가 다르다)", entry._name.c_str() );
                continue;
            }
            if ( entry._value != 0 )
                _mapReceived[*flag] = entry._value;
            else
                _mapReceived.erase( *flag );
        }
        _bFresh = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void GameFlagsReplicationClient::update( GameStateComponent& state, const GameObjectManager& manager )
    {
        if ( _bStarted == SW_FALSE )
            return;
        const GameObject* const pPlayer = GameFlagsReplicationInternal::findLocalPlayer( manager );
        if ( _bFresh == SW_FALSE && _applied == GameFlagsRevision::make( state, pPlayer ) )
            return;
        vector<GameFlagEntry> listEntry;
        for ( const FlagScope scope : EnumRange<FlagScope>{} )
        {
            GameFlags* const pFlags = state.findOpenFlags( scope, pPlayer );
            if ( pFlags == nullptr )
                continue;
            pFlags->fillEntries( listEntry );
            for ( const GameFlagEntry& entry : listEntry )
            {
                const bool bInScope = FlagRegistry::findScope( entry._name ) == scope;
                if ( bInScope && ContainerUtil::contains( _mapReceived, entry._name ) == false )
                    pFlags->setFlag( entry._name, 0 );
            }
            for ( const auto& [flag, value] : _mapReceived )
            {
                if ( FlagRegistry::findScope( flag ) == scope )
                    pFlags->setFlag( flag, value );
            }
        }
        _bFresh  = SW_FALSE;
        _applied = GameFlagsRevision::make( state, pPlayer );
    }

    GameFlagsReplication::GameFlagsReplication()
        : _server{}
        , _client{}
        , _handler{}
    {
    }

    void GameFlagsReplication::update( GameStateComponent& state, const GameObjectManager& manager )
    {
        const SceneNetContext* const pLink = SceneNetContextSubsystem::findBoundFor( state );
        if ( pLink == nullptr )
            return; // 넷 없이 도는 월드이거나, 틱과 틱 뒤 사이에 세션이 닫혔다
        const bool bServer = pLink->_role == NetPeerRole::Server;
        if ( _handler.isActive() == false )
        {
            if ( bServer )
            {
                _server.initialize( pLink->_pPeers );
                _handler = pLink->_pRouter->registerHandler( &_server );
            }
            else
            {
                _client.initialize();
                _handler = pLink->_pRouter->registerHandler( &_client );
            }
        }
        if ( _handler.isActive() == false || state.isInitialized() == false )
            return; // 달지 못한 까닭은 라우터가 남겼다. 열리지 않은 판도 처리기는 단다 — 먼저 온 본문을 잃지 않는다
        if ( bServer )
            _server.update( state, manager );
        else
            _client.update( state, manager );
    }
} // namespace sw
