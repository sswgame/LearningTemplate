/**
 * @file HubSessionKickServer.h
 * @brief 게임 서버 세션에서 내보내기(투표 추방 · 방장 추방) · 세션 재입장 차단 · 사유 알림입니다. 허브 서버와 매치 서버가 같이 씁니다.
 * @details - 신원은 접속 인증기의 주체(계정)만 쓴다. 클라이언트가 보내는 것은 대상 계정과 사유뿐이고, 투표자는 그 연결의 계정이다.
 *          - 서버는 멤버가 바뀔 때마다 각자에게 자기를 뺀 명단(계정 번호)을 보낸다(언리얼 `AGameStateBase::PlayerArray` 의 자리).
 *          - 내보낼 때는 차단에 적고 사유를 신뢰 채널로 보낸 뒤 그 메시지를 비우며 끊는다. 끊김 사유(`NetDisconnectReason`)에는 게임 사유를 싣지 않는다.
 *          - 차단은 방의 것이라 방이 비면 지운다(로비의 차단이 로비와 함께 사라지는 것과 같다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Game/Framework/Runtime/Online/Moderation/VoteKickState.h"
#include "Game/Samples/Hub/Network/HubNetMessageRange.h"

#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;
    class NetMessageRouter;

    /** @brief 내보내 달라는 요청입니다. 방장이 보내면 바로 내보내고, 다른 멤버가 보내면 표 하나입니다. */
    REFLECT()
    struct HubKickRequestBody
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _targetID{ kInvalidAccountID };
        PROPERTY()
        KickReason _reason{ KickReason::None };
    };

    /** @brief 이 연결이 내보내졌다는 알림입니다. 바로 뒤에 끊깁니다. */
    REFLECT()
    struct HubKickedBody
    {
        REFLECT_BODY();
        PROPERTY()
        KickReason _reason{ KickReason::None };
    };

    /** @brief 받는 사람을 뺀 세션 멤버입니다(들어온 차례). */
    REFLECT()
    struct HubSessionRosterBody
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = VoteKickState::kMaxVoteCount )
        vector<AccountID> _listAccountID{};
    };

    /** @brief 세션 내보내기 메시지 표입니다(게임 영역의 셋째 구간 — 둘째는 `HubMatchNetMessage`). */
    struct HubKickMessage
    {
        static constexpr uint32 kMaxRequestPerPoll = 4; ///< 한 연결의 poll 한 번 상한 — 손으로 누르는 속도보다 넉넉하다

        using Table = NetMessageTable<HubNetMessageRange::kSessionKick,
                                      NetLimitedMessageDesc<NetMessageBodyDesc<struct HubKickRequestMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, HubKickRequestBody>, kMaxRequestPerPoll>,
                                      NetMessageBodyDesc<struct HubKickKickedMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, HubKickedBody>,
                                      NetMessageBodyDesc<struct HubKickRosterMessage, 2, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, HubSessionRosterBody>>;
    };

    /**
     * @class HubSessionKickServer
     * @brief 세션 하나의 멤버 · 표 · 차단을 듭니다. 게임 스레드에서 씁니다. 연결을 들이고 내보내는 쪽(서버)이 `accept` · `leave` 를 부릅니다.
     */
    class HubSessionKickServer final : public NetTableHandler<HubSessionKickServer, HubKickMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        HubSessionKickServer();

        // 라우터 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        HubSessionKickServer( const HubSessionKickServer& )            = delete;
        HubSessionKickServer& operator=( const HubSessionKickServer& ) = delete;

        /**
         * @brief @p router 에 답니다. @p minVoteCount 가 0 이면 추방을 쓰지 않는 게임이라 아무것도 하지 않습니다(설정 `GameSettings::_minSessionKickVote`).
         * @return 메시지 영역을 다른 처리기가 쥐었으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool open( INetPeers& peers, NetMessageRouter& router, int32 minVoteCount, int32 maxBanCount );
        void               close();
        bool               isOpen() const { return _pPeers != nullptr; }
        /** @brief 요청자가 대상의 방장인지 묻는 창구입니다. true 면 표를 세지 않고 바로 내보냅니다. 걸지 않으면(허브 월드) 투표뿐입니다. */
        void setOwnerCheck( const Delegate<bool( AccountID, AccountID )>& ownerCheck ) { _ownerCheck = ownerCheck; }

        /**
         * @brief 인증한 연결을 멤버로 들입니다. 차단된 계정이면 사유를 알리고 끊은 뒤 false 입니다. 열지 않았거나 계정이 없으면(0) 세지 않고 true 입니다.
         */
        [[nodiscard]] bool accept( int32 connectionID, AccountID accountID );
        /** @brief 떠난 연결을 뺍니다. 그 사람의 표도 지우고, 방이 비면 차단까지 지웁니다. */
        void leave( int32 connectionID );

        int32 getMemberCount() const { return static_cast<int32>( _listMember.size() ); }
        bool  isBanned( AccountID accountID ) const { return _ballot.isBanned( accountID ); }

        NetHandleResult receive( NetMessageKey<HubKickRequestMessage>, const NetMessageContext& context, const HubKickRequestBody& body );

    private:
        struct Member
        {
            AccountID _accountID{ kInvalidAccountID };
            int32     _connectionID{ constant::invalid_index::kInt32 };
        };

        /** @brief 그 연결의 멤버입니다. 없으면 nullptr 입니다. */
        const Member* findMember( int32 connectionID ) const;
        void          kick( int32 connectionID, AccountID accountID, KickReason reason );
        void          sendKicked( int32 connectionID, KickReason reason );
        void          sendRoster();

    private:
        VoteKickState                          _ballot;
        vector<Member>                         _listMember;        ///< 들어온 차례(명단의 차례)
        unordered_map<AccountID, KickReason>   _mapBannedToReason; ///< 다시 들어온 사람에게 알릴 사유
        NetMessageWriter                       _writer;
        Subscription                           _handlerSubscription;
        Delegate<bool( AccountID, AccountID )> _ownerCheck;
        INetPeers*                             _pPeers;
        int32                                  _minVoteCount;
        int32                                  _maxBanCount;
    };

    /**
     * @class HubSessionKickClient
     * @brief 클라이언트 쪽입니다. 명단과 내보낸 사유를 들고 요청을 보냅니다. 씬을 떠난 뒤에도 사유가 남도록 게임 범위의 온라인 흐름이 듭니다.
     */
    class HubSessionKickClient final : public NetTableHandler<HubSessionKickClient, HubKickMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        HubSessionKickClient();

        HubSessionKickClient( const HubSessionKickClient& )            = delete;
        HubSessionKickClient& operator=( const HubSessionKickClient& ) = delete;

        /** @brief 아직 달지 않았으면 @p router 에 답니다. 프레임마다 불러도 됩니다. */
        void open( NetMessageRouter& router );
        void close() { _handlerSubscription.reset(); }
        /** @brief 연결이 없을 때 부릅니다 — 앞 세션의 명단을 다음 세션의 것으로 읽지 않는다. */
        void clearRoster() { _listMemberID.clear(); }
        /** @brief 명단의 @p memberIndex 번째를 내보내 달라고 청합니다. 그런 멤버가 없으면 false 입니다. */
        [[nodiscard]] bool request( INetPeers& peers, int32 memberIndex, KickReason reason );

        int32      getMemberCount() const { return static_cast<int32>( _listMemberID.size() ); }
        KickReason getRemovedReason() const { return _removedReason; }
        int32      getRemovedCount() const { return _removedCount; }
        /** @brief 아직 처리하지 않은 내보내기가 있으면 한 번 true 입니다. 내보내진 끊김은 다시 붙지 않는다. */
        [[nodiscard]] bool consumeRemoval();

        NetHandleResult receive( NetMessageKey<HubKickKickedMessage>, const NetMessageContext& context, const HubKickedBody& body );
        NetHandleResult receive( NetMessageKey<HubKickRosterMessage>, const NetMessageContext& context, const HubSessionRosterBody& body );

    private:
        vector<AccountID> _listMemberID;
        NetMessageWriter  _writer;
        Subscription      _handlerSubscription;
        int32             _removedCount;
        KickReason        _removedReason;
        uint8             _bRemovalPending;
    };
} // namespace sw
