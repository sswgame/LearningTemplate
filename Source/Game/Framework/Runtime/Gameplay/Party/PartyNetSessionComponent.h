/**
 * @file PartyNetSessionComponent.h
 * @brief 협동 파티의 넷 복제입니다. 서버가 편성 · 육성의 정본이고, 클라이언트는 요청(`PartyCommand` · `RaisingNetRequest`)만 보냅니다. 씬에 `CoopGroupComponent` 와 함께 둡니다.
 * @details 서버는 월드에 들어온 연결을 자리에 앉히고(인증 주체로 앞 자리를 되찾는다) 나간 연결의 자리를 AI 에게 넘긴다. 요청은 보낸 연결의 자리에만 적용한다.
 *          메시지에는 누구의 편성인지 싣지 않는다. 일원 id 는 받은 글을 정의와 견줘 쓰고 `hashed_string` 으로 새로 만들지 않는다.
 *          상태는 자리마다 일원 목록이고, 바뀌면 모두에게, 새로 들어온 연결에는 늘 보냅니다. 육성 상태는 그 자리의 연결에만 보냅니다(남의 것을 보이는 화면이 없다).
 *          게임 플래그(월드 · 파티 · 개인)도 이 표의 줄로 갑니다 — 한 영역은 표 하나이고 빈 영역이 없다. 보내고 받는 것은 판 상태가 듭니다(`GameFlagsReplication`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlagsReplicationClient;
    class INetPeers;
    class PartyReplicationClient;
    class PartyReplicationServer;

    /** @brief 편성 요청 본문입니다. 일원 id 는 아직 글이다. */
    REFLECT()
    struct PartyNetCommand
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxNameLength = 64; ///< 일원 id 글의 바이트

        PROPERTY( MaxCount = PartyNetCommand::kMaxNameLength )
        string _memberName{};
        PROPERTY()
        float3 _point{};
        PROPERTY()
        PartyCommandType _type{ PartyCommandType::Recruit };
        PROPERTY()
        bool _bValue{ false };
    };

    /** @brief 일원 하나(선 위의 꼴)입니다. */
    REFLECT()
    struct PartyNetMember
    {
        REFLECT_BODY();

        PROPERTY( MaxCount = PartyNetCommand::kMaxNameLength )
        string _name{};
        PROPERTY()
        PartyOrder _order{ PartyOrder::Follow };
        PROPERTY()
        bool _bActive{ false };
        PROPERTY()
        bool _bPosted{ false };
        PROPERTY()
        float3 _post{};

        bool operator==( const PartyNetMember& other ) const
        {
            const bool bSameFlags = _order == other._order && _bActive == other._bActive && _bPosted == other._bPosted;
            const bool bSamePost  = _post._x == other._post._x && _post._y == other._post._y && _post._z == other._post._z;
            return bSameFlags && bSamePost && _name == other._name;
        }
    };

    /** @brief 자리 하나의 일원 목록(선 위의 꼴)입니다. */
    REFLECT()
    struct PartyNetSeat
    {
        REFLECT_BODY();

        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<PartyNetMember> _listMember{};

        bool operator==( const PartyNetSeat& other ) const { return _listMember == other._listMember; }
    };

    /** @brief 편성 상태 본문입니다. */
    REFLECT()
    struct PartyStateBody
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _ownSeat{ 0 }; ///< 받는 연결이 앉은 자리. 자리 수를 넘으면 받는 쪽이 거절한다
        PROPERTY( MaxCount = CoopGroupComponent::kMaxSeat )
        vector<PartyNetSeat> _listSeat{};
    };

    /** @brief 선 위의 표식 하나이고 표식 요청 본문입니다. 핸들은 월드마다 달라 대상은 복제 id(번호가 없으면 0 — 자리만 간다)로 싣습니다. */
    REFLECT()
    struct PartyNetMark
    {
        REFLECT_BODY();

        PROPERTY()
        NetObjectID _targetID{ 0 };
        PROPERTY()
        float3 _position{}; ///< 절대 자리
        PROPERTY()
        PingType _type{ PingType::Enemy };
    };

    /** @brief 표식 상태 본문입니다. */
    REFLECT()
    struct PartyMarkStateBody
    {
        REFLECT_BODY();

        /** @brief 협동 자리마다의 표식판과 호스트 표식판 하나가 모두 차도 들어가는 수라, 잘라 보낼 것이 없습니다. */
        static constexpr uint32 kMaxMark = ( CoopGroupComponent::kMaxSeat + 1 ) * static_cast<uint32>( MarkRules::kMaxBoardMark );

        PROPERTY( MaxCount = PartyMarkStateBody::kMaxMark )
        vector<PartyNetMark> _listMark{};
    };

    /** @brief 게임 플래그 하나(선 위의 꼴)입니다. */
    REFLECT()
    struct GameFlagNetEntry
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxNameLength = 64; ///< 플래그 이름의 바이트

        PROPERTY( MaxCount = GameFlagNetEntry::kMaxNameLength )
        string _name{}; ///< 표 철자. 받는 쪽은 선언 표에서 찾고 새로 만들지 않는다
        PROPERTY()
        int32 _value{ 0 }; ///< 0 이면 지운다
    };

    /** @brief 받는 연결의 플레이어가 보는 게임 플래그 가운데 바뀐 것입니다. 어느 범위인지는 싣지 않는다 — 선언(`FlagRegistry`)이 정한다. */
    REFLECT()
    struct GameFlagsStateBody
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxFlag = 256; ///< 본문 하나의 플래그 수. 넘으면 다음 본문으로 잇는다

        PROPERTY( MaxCount = GameFlagsStateBody::kMaxFlag )
        vector<GameFlagNetEntry> _listFlag{};
        PROPERTY()
        bool _bFirst{ false }; ///< 월드에 들어온 뒤 첫 본문 — 앞서 받은 것을 모두 버리고 시작한다
    };

    /** @brief 협동 파티와 게임 플래그 복제의 메시지 표입니다. 처리기가 둘이라 줄마다 받는 처리기를 적는다. */
    struct PartyNetMessage
    {
        static constexpr uint8 kRangeBase = NetMessageRange::kParty;

        using Table = NetWorldMessageTable<kRangeBase,
                                           NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct PartyNetCommandMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, PartyNetCommand>, NetRequestLimit::kCommand>, PartyReplicationServer>,
                                           NetHandledMessageDesc<NetMessageBodyDesc<struct PartyNetStateMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, PartyStateBody>, PartyReplicationClient>,
                                           NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct PartyNetMarkRequestMessage, 2, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, PartyNetMark>, NetRequestLimit::kCommand>, PartyReplicationServer>,
                                           // 자리에 앉은 연결에만 보낸다(팀만 본다)
                                           NetHandledMessageDesc<NetMessageBodyDesc<struct PartyNetMarkStateMessage, 3, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, PartyMarkStateBody>, PartyReplicationClient>,
                                           NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct PartyNetRaisingRequestMessage, 4, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, RaisingNetRequest>, NetRequestLimit::kCommand>, PartyReplicationServer>,
                                           // 그 자리의 연결에만 보낸다
                                           NetHandledMessageDesc<NetMessageBodyDesc<struct PartyNetRaisingStateMessage, 5, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, RaisingNetState>, PartyReplicationClient>,
                                           // 연결마다 그 플레이어가 보는 몫만 보낸다(월드 · 그 파티 · 그 개인)
                                           NetHandledMessageDesc<NetMessageBodyDesc<struct GameFlagsStateMessage, 6, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, GameFlagsStateBody>, GameFlagsReplicationClient>>;
    };

    /** @brief 서버 쪽 — 들어오고 나간 연결과 요청을 쌓고, `update` 가 협동 파티에 적용하고 상태를 보냅니다. */
    class SW_GAME_API PartyReplicationServer : public NetTableHandler<PartyReplicationServer, PartyNetMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        static constexpr uint32 kMaxQueuedCommand = 256;

        PartyReplicationServer();

        void initialize( INetPeers* pPeers );
        /** @brief 쌓인 사건을 @p group 에 적용하고, 바뀌었으면 월드의 모두에게, 새로 들어온 연결에는 늘 상태를 보냅니다(게임 스레드, 틱 밖). */
        void update( CoopGroupComponent& group );

        NetHandleResult receive( NetMessageKey<PartyNetCommandMessage>, const NetMessageContext& context, const PartyNetCommand& body );
        NetHandleResult receive( NetMessageKey<PartyNetMarkRequestMessage>, const NetMessageContext& context, const PartyNetMark& body );
        NetHandleResult receive( NetMessageKey<PartyNetRaisingRequestMessage>, const NetMessageContext& context, const RaisingNetRequest& body );
        void            onPeerEnteredWorld( int32 connectionID ) override;
        void            onPeerLeftWorld( int32 connectionID ) override;

    private:
        ENUM()
        enum class EventType : uint8
        {
            Entered = 0,
            Left,
            Command,
            Mark,
            Raising,
        };

        struct Event
        {
            PartyNetMark      _mark{};
            PartyNetCommand   _command{};
            RaisingNetRequest _raising{};
            int32             _connectionID{ 0 };
            EventType         _type{ EventType::Command };
        };

        /** @brief 연결 하나에 마지막으로 보낸 육성 상태입니다. */
        struct SentRaising
        {
            RaisingNetState _state{};
            int32           _connectionID{ 0 };
        };

        void apply( CoopGroupComponent& group, const Event& event );
        /** @brief 자리에 앉은 연결마다 그 자리의 육성 상태가 바뀌었으면 보냅니다. */
        void sendRaising( const CoopGroupComponent& group );

    private:
        vector<Event>        _listEvent;
        vector<PartyNetSeat> _listSent; ///< 마지막으로 보낸 상태
        vector<int32>        _listJoining;
        vector<CoopPing>     _listSentMark;
        vector<SentRaising>  _listSentRaising;
        NetMessageWriter     _writer;
        INetPeers*           _pPeers;
    };

    /** @brief 클라이언트 쪽 — 받은 상태를 쥐고, 요청을 서버(연결 0)에 보냅니다. */
    class SW_GAME_API PartyReplicationClient : public NetTableHandler<PartyReplicationClient, PartyNetMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        PartyReplicationClient();

        void initialize( INetPeers* pPeers );
        /** @brief 받은 상태를 @p group 의 자리 편성에 입히고, 자리 편성에 쌓인 요청을 보냅니다(게임 스레드, 틱 밖). 자리 0 의 플레이어 오브젝트가 이 기계의 플레이어라, 내 자리의 목록과 바꿔 입힙니다. */
        void update( CoopGroupComponent& group );

        NetHandleResult receive( NetMessageKey<PartyNetStateMessage>, const NetMessageContext& context, const PartyStateBody& body );
        NetHandleResult receive( NetMessageKey<PartyNetMarkStateMessage>, const NetMessageContext& context, const PartyMarkStateBody& body );
        NetHandleResult receive( NetMessageKey<PartyNetRaisingStateMessage>, const NetMessageContext& context, const RaisingNetState& body );
        void            onWorldOpened( uint32 generation ) override;

    private:
        /** @brief 받은 육성 상태를 이 기계의 플레이어(자리 0)에 입히고, 쌓인 요청을 보냅니다. */
        void updateRaising( const CoopGroupComponent& group );

    private:
        vector<PartyNetSeat>      _listSeat;
        vector<PartyCommand>      _listCommand;
        vector<PartyNetMark>      _listMark;
        vector<CoopPing>          _listOutgoingMark;
        vector<RaisingNetRequest> _listOutgoingRaising;
        optional<RaisingNetState> _raising; ///< 서버의 마지막 육성 상태(받기 전에는 없음). 이 월드의 시계가 유대를 식혀도 다음 갱신에 되돌아온다
        NetMessageWriter          _writer;
        INetPeers*                _pPeers;
        uint32                    _ownSeat;
        uint8                     _bFresh;
        uint8                     _bFreshMark;
    };

    /**
     * @class PartyNetSessionComponent
     * @brief 씬 하나의 협동 파티 복제를 게임 네트워크 세션에 잇습니다.
     */
    REFLECT( Category = "Network", DisplayName = "Party Net Session", Tooltip = "Replicates the co-op group's parties over the game's network session" )
    class SW_GAME_API PartyNetSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 편성이 바뀌는 틱(`PostPhysics`) 뒤에 보낸다

        explicit PartyNetSessionComponent( GameObject& owner );
        ~PartyNetSessionComponent() override = default;

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) override;
        void updateNetSession( GameObjectManager& manager ) override;

    private:
        PROPERTY( NoSave )
        PartyReplicationServer _server; ///< 접속을 다시 열면 새로 선다
        PROPERTY( NoSave )
        PartyReplicationClient _client;
    };
} // namespace sw
