/**
 * @file NetStrangerRoadSessionComponent.h
 * @brief "낯선 플레이어 동행" 의 온라인 짝입니다. 서버가 접속자의 몸 자리로 짝을 맺고, 각 접속에는 그 사람이 보는 동행만 보냅니다.
 * @details 사람은 기존 매치메이킹(`stranger_duo`)이 서버 한 대에 모은다. 클라이언트는 실을 값이 없는 신호(ping)만 보내고, 누가 보냈는지는 연결 번호로 정한다.
 *          계정 · 이름은 보내지 않는다(익명).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"
#include "Game/Samples/Hub/Network/HubNetMessageRange.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;
    class NetClock;

    /** @brief 짝에게 내는 신호입니다. 누가 냈는지는 연결이 정하므로 실을 값이 없습니다. */
    REFLECT()
    struct StrangerPingBody
    {
        REFLECT_BODY();
    };

    /** @brief 동행의 메시지 표입니다. 게임 영역의 넷째 칸을 씁니다. */
    struct NetStrangerRoadMessage
    {
        static constexpr uint8 kRangeBase = HubNetMessageRange::kStrangerRoad;

        using Table = NetWorldMessageTable<kRangeBase,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct NetStrangerRoadPingMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, StrangerPingBody>, NetRequestLimit::kCommand>,
                                           NetMessageBodyDesc<struct NetStrangerRoadStateMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, StrangerPartnerView>>;
    };

    /**
     * @class NetStrangerRoadSessionComponent
     * @brief 씬의 넷 링크가 있으면 동행 복제를 엽니다. 링크가 없는 월드에서는 아무것도 하지 않습니다.
     */
    REFLECT( Category = "Network", DisplayName = "Stranger Road Net Session", Tooltip = "Server pairs connected players by body position and replicates each one's companion state" )
    class NetStrangerRoadSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 몸이 움직인 뒤의 자리로 잰다

        explicit NetStrangerRoadSessionComponent( GameObject& owner );
        ~NetStrangerRoadSessionComponent() override = default;

        /** @brief 짝에게 신호를 냅니다(클라이언트). 플레이 입력은 `Client/StrangerRoadViewComponent` 가 부르고, 개발 명령은 테스트용이다. */
        FUNCTION( DevCommand = "stranger.ping", Tooltip = "Sends a ping to the paired stranger (client)" )
        bool ping();

        FUNCTION( Watch = "StrangerRoad.Paired", Tooltip = "1 while the server pairs this client with a stranger" )
        int32 getPaired() const { return _client.getView()._bPaired ? 1 : 0; }
        FUNCTION( Watch = "StrangerRoad.MyEnergy", Tooltip = "Own companion energy received from the server" )
        int32 getMyEnergy() const { return _client.getView()._myEnergy; }
        FUNCTION( Watch = "StrangerRoad.PartnerEnergy", Tooltip = "Stranger's companion energy received from the server" )
        int32 getPartnerEnergy() const { return _client.getView()._partnerEnergy; }
        FUNCTION( Watch = "StrangerRoad.PingCount", Tooltip = "Pings the pair has exchanged" )
        int32 getPingCount() const { return _client.getView()._pingCount; }

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) override;
        void updateNetSession( GameObjectManager& manager ) override;

    private:
        /** @brief 서버 쪽 — 받은 신호를 쌓고, `update` 가 짝에 적용한 뒤 바뀐 동행만 그 연결에 보냅니다. */
        class Server : public NetTableHandler<Server, NetStrangerRoadMessage::Table, NetMessageDirection::ToServer>
        {
        public:
            Server();

            void initialize( INetPeers* pPeers );
            void update( const StrangerBondRules& rules, const vector<StrangerCandidate>& listCandidate, GameSeconds frameTime );

            NetHandleResult receive( NetMessageKey<NetStrangerRoadPingMessage>, const NetMessageContext& context, const StrangerPingBody& body );
            void            onPeerEnteredWorld( int32 connectionID ) override;
            void            onPeerLeftWorld( int32 connectionID ) override;

        private:
            struct Sent
            {
                StrangerPartnerView _view{};
                int32               _connectionID{ 0 };
            };

            void removePeer( int32 connectionID );

        private:
            StrangerPairSet  _pairSet;
            vector<Sent>     _listSent; ///< 연결마다 마지막으로 보낸 동행
            vector<int32>    _listPing;
            NetMessageWriter _writer;
            INetPeers*       _pPeers;
        };

        /** @brief 클라이언트 쪽 — 받은 동행을 쥐고, 신호를 서버(연결 0)에 보냅니다. */
        class Client : public NetTableHandler<Client, NetStrangerRoadMessage::Table, NetMessageDirection::ToClient>
        {
        public:
            Client();

            void initialize( INetPeers* pPeers );
            /** @brief 신호를 보냅니다. 서버에 닿을 연결이 없으면 false 입니다. */
            [[nodiscard]] bool         sendPing();
            const StrangerPartnerView& getView() const { return _view; }

            NetHandleResult receive( NetMessageKey<NetStrangerRoadStateMessage>, const NetMessageContext& context, const StrangerPartnerView& body );
            void            onWorldOpened( uint32 generation ) override;

        private:
            StrangerPartnerView _view;
            NetMessageWriter    _writer;
            INetPeers*          _pPeers;
        };

        PROPERTY( Category = "Companion", DisplayName = "Rules" )
        StrangerBondRules _rules{};
        PROPERTY( NoSave )
        Server _server;
        PROPERTY( NoSave )
        Client _client;
        PROPERTY( NoSave )
        const NetClock* _pClock; ///< 이 월드의 서버 시계(링크의 라우터가 쥔다)
        PROPERTY( NoSave )
        float64 _lastServerTick; ///< 서버 — 앞 갱신의 서버 틱(흐른 시간을 잰다)
    };
} // namespace sw
