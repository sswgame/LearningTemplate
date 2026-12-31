/**
 * @file GameFlagsReplication.h
 * @brief 게임 플래그의 넷 복제입니다. 서버의 값을 연결마다 그 플레이어가 보는 몫만 보냅니다 — 월드는 모두에게, 파티는 그 파티원에게, 개인은 그 플레이어에게.
 * @details 어느 표를 보내고 어느 표에 쓰는지는 선언의 범위(`FlagScope`)와 표를 고르는 창구 하나(`GameStateComponent::findOpenFlags`)가 정합니다. 플래그를 더할 때 여기는 고치지 않는다.
 *          클라이언트의 표는 서버의 사본입니다. 조건식 · 화면은 혼자 하는 판과 같은 표를 읽고, 클라이언트가 그 표에 쓴 값은 다음 갱신에 서버의 값으로 돌아옵니다.
 *          판 상태가 듭니다(씬마다 하나). 씬 데이터에 놓는 컴포넌트가 아니라 복제를 빠뜨린 씬이 생기지 않습니다. 언리얼은 `AGameState` · `APlayerState` 의 복제 속성(`COND_OwnerOnly`)이 같은 일을 한다(기억에 의존).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyNetSessionComponent.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"

namespace sw
{
    class GameFlags;
    class GameObject;
    class GameObjectManager;
    class GameStateComponent;
    class INetPeers;

    /** @brief 플레이어 한 명이 보는 플래그 표들의 판입니다. 같으면 그 사이 값이 바뀌지 않았습니다. */
    struct GameFlagsRevision
    {
        struct Table
        {
            const GameFlags* _pFlags{ nullptr }; ///< 표의 주소(견주기만 한다)
            uint32           _revision{ 0 };

            bool operator==( const Table& other ) const { return _pFlags == other._pFlags && _revision == other._revision; }
        };

        EnumArray<FlagScope, Table> _arrTable{};
        uint64                      _playerID{ 0 }; ///< 플레이어 오브젝트의 id. 지워진 표의 자리에 새 표가 서도 갈린다

        /** @brief @p pPlayer 가 지금 보는 표들의 판입니다. 플레이어가 없으면 월드의 표만 듭니다. */
        [[nodiscard]] static GameFlagsRevision make( GameStateComponent& state, const GameObject* pPlayer );

        bool operator==( const GameFlagsRevision& other ) const { return _playerID == other._playerID && _arrTable == other._arrTable; }
    };

    /** @brief 서버 쪽 — 월드에 든 연결마다 그 플레이어가 보는 플래그를, 바뀐 것만 보냅니다. */
    class SW_GAME_API GameFlagsReplicationServer : public NetTableHandler<GameFlagsReplicationServer, PartyNetMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        GameFlagsReplicationServer();

        void initialize( INetPeers* pPeers );
        /** @brief 연결마다 마지막으로 보낸 뒤 바뀐 플래그를 보냅니다(게임 스레드, 틱 밖). 처음에는 빈 목록이라도 보내 받는 쪽이 서버의 값으로 시작하게 합니다. */
        void update( GameStateComponent& state, const GameObjectManager& manager );

        void onPeerEnteredWorld( int32 connectionID ) override;
        void onPeerLeftWorld( int32 connectionID ) override;

    private:
        /** @brief 월드에 든 연결 하나에 마지막으로 보낸 것입니다. */
        struct Peer
        {
            unordered_map<FlagName, int32> _mapSent{};
            GameFlagsRevision              _revision{};
            int32                          _connectionID{ 0 };
            bool                           _bJustEntered{ true };
            bool                           _bStarted{ false }; ///< 첫 본문을 보냈다
        };

        /** @brief 플레이어 @p pPlayer(아직 조종자가 없는 연결이면 nullptr — 월드 플래그만)가 보는 값을 @p peer 에 보냅니다. */
        void send( Peer& peer, GameStateComponent& state, const GameObject* pPlayer );

    private:
        vector<Peer>     _listPeer;
        NetMessageWriter _writer;
        INetPeers*       _pPeers;
    };

    /** @brief 클라이언트 쪽 — 받은 플래그를 쥐고, 이 기계의 플레이어가 보는 표들을 그 값으로 맞춥니다. */
    class SW_GAME_API GameFlagsReplicationClient : public NetTableHandler<GameFlagsReplicationClient, PartyNetMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        GameFlagsReplicationClient();

        void initialize();
        /** @brief 새로 받았거나 표가 바뀌었으면 표들을 받은 값과 같게 합니다(게임 스레드, 틱 밖). 서버의 첫 본문을 받기 전에는 건드리지 않습니다. */
        void update( GameStateComponent& state, const GameObjectManager& manager );

        NetHandleResult receive( NetMessageKey<GameFlagsStateMessage>, const NetMessageContext& context, const GameFlagsStateBody& body );
        void            onWorldOpened( uint32 generation ) override;

    private:
        unordered_map<FlagName, int32> _mapReceived;  ///< 서버의 값(0 인 것은 없다)
        GameFlagsRevision              _applied;      ///< 마지막으로 맞춘 뒤의 표들
        uint8                          _bStarted : 1; ///< 이 월드의 첫 본문을 받았다
        uint8                          _bFresh   : 1; ///< 받고 아직 맞추지 않았다
        [[maybe_unused]] uint8         _reserved : 6;
    };

    /**
     * @class GameFlagsReplication
     * @brief 월드의 역할에 맞는 쪽을 라우터에 달고 돌립니다. 사라질 때 등록을 풉니다.
     */
    class SW_GAME_API GameFlagsReplication
    {
    public:
        GameFlagsReplication();

        GameFlagsReplication( const GameFlagsReplication& )            = delete;
        GameFlagsReplication& operator=( const GameFlagsReplication& ) = delete;

        /** @brief 처리기를 달고(세션이 새로 섰으면 다시), @p state 가 열렸으면 한 번 돌립니다. 넷 링크가 없는 월드에서는 하는 일이 없습니다. */
        void update( GameStateComponent& state, const GameObjectManager& manager );

    private:
        GameFlagsReplicationServer _server;
        GameFlagsReplicationClient _client;
        Subscription               _handler; ///< 라우터에 단 처리기의 등록(처리기보다 뒤에 선언 — 먼저 풀린다)
    };
} // namespace sw
