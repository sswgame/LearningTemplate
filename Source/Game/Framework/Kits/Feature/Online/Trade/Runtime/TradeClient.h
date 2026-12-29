/**
 * @file TradeClient.h
 * @brief 거래 키트의 클라이언트입니다. `OnlineServiceClient` 에 등록하는 `OnlineClientService` 이며, 신청, 수락, 제시, 잠금, 확정, 취소를 보내고(`OnlineProtocolClient`) 응답과 알림(스냅샷)을 꺼냅니다.
 * @details - 모든 요청에 멱등 키를 싣는다. 같은 버튼을 두 번 누르거나 다시 연결한 뒤 재시도해도 두 번 적용되지 않는다. 정산은 분개 키로도 막힌다. 재시도할 때는 응답에 실린 키를 다시 넘긴다.
 *          - 화면이 비추는 스냅샷 하나(`getSnapshot`)를 보관한다. 확정은 그 스냅샷의 두 버전을 싣는다. 내가 본 것만 확정한다는 뜻이다.
 *          - 정산 잔액(`LedgerBalance`)은 서버가 경제 키트의 잔액 변경 알림으로도 보내 지갑이 스스로 맞는다. 인벤토리 미러는 게임이 넣는다. 원장이 소유의 원본이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

#include "Foundation/Network/Request/NetRequestClient.h"

namespace sw
{
    class Inventory;

    /** @brief 아이템 id 를 원장 자산 id 로 바꿉니다. 거래할 수 없는 아이템이면 false 를 반환합니다. 게임이 경제 키트의 카탈로그로 연결합니다(키트끼리는 서로 모른다). */
    using ItemAssetIDResolver = bool ( * )( const hashed_string& itemID, string& outAssetID );
    /** @brief 거래 클라이언트 응답 하나입니다. */
    struct TradeClientReply
    {
        TradeSnapshot         _snapshot{};
        vector<LedgerBalance> _listBalance{};
        NetIdempotencyKey     _idempotencyKey{}; ///< 재시도할 때 그대로 다시 넘기는 키이다
        uint64                _requestID{ 0 };
        uint16                _method{ 0 };
        uint16                _errorCode{ 0 }; ///< 전송 오류나 공통 범주(`OnlineError`)이다. 0이 아니면 `_result` 는 뜻이 없다
        TradeResult           _result{ TradeResult::Ok };
    };

    /** @brief 거래 알림 하나입니다. */
    struct TradeClientUpdate
    {
        TradeSnapshot         _snapshot{};
        vector<LedgerBalance> _listBalance{};
        uint16                _type{ 0 }; ///< `TradeInvitedPush` · `TradeUpdatePush` · `TradeClosedPush` 의 번호(`TradeProtocol::Table::getPushTypeOf`) 중 하나이다
    };

    /**
     * @class TradeClient
     * @brief 거래 클라이언트입니다.
     */
    class SW_KIT_API TradeClient final : public OnlineProtocolClient<TradeClient, TradeProtocol>
    {
    public:
        /**
         * @brief 거래 화면이 인벤토리 슬롯 @p listSlot 에서 거래 항목을 만듭니다. 슬롯을 (원장 자산 id, 수량)으로 바꾸며 같은 아이템의 슬롯은 한 항목으로 합칩니다.
         * @details 빈 슬롯 · 범위 밖 · 같은 슬롯 두 번은 공통 범주 `kInvalidRequest` 이고, 귀속(`ItemDef::_bBound`) · 바꿀 수 없는 아이템은 NotTradable 입니다.
         *          서버 개체 슬롯(`InventorySlot::_instanceID`)은 `item.<정의>-<개체 id>` 양 1 이 됩니다. 서버 id 없이 인스턴스 상태(꾸미기, 떨어진 부품, 외형 피해, 내구도, 강화, 끼운 것)만 있는 슬롯은
         *          원장이 상태를 모르므로 NotTradable 입니다.
         */
        static TradeServiceResult makeLegs( const Inventory& inventory, const vector<int32>& listSlot, ItemAssetIDResolver pAssetIDFromItem, vector<LedgerAssetAmount>& outListLeg );

        TradeClient();

        uint64 invite( string_view peerDisplayName, const NetIdempotencyKey& key = NetIdempotencyKey{} );
        uint64 respond( uint64 tradeID, bool bAccept, const NetIdempotencyKey& key = NetIdempotencyKey{} );
        uint64 setOffer( uint64 tradeID, const vector<LedgerAssetAmount>& listLeg, const NetIdempotencyKey& key = NetIdempotencyKey{} );
        uint64 lock( uint64 tradeID, const NetIdempotencyKey& key = NetIdempotencyKey{} );
        /** @brief 지금 비추는 스냅샷의 (내 버전, 상대 버전)으로 확정합니다. */
        uint64 confirm( uint64 tradeID, const NetIdempotencyKey& key = NetIdempotencyKey{} );
        uint64 cancel( uint64 tradeID, const NetIdempotencyKey& key = NetIdempotencyKey{} );

        int32 pollReplies( vector<TradeClientReply>& outListReply );
        int32 pollUpdates( vector<TradeClientUpdate>& outListUpdate );

        /** @brief 내 계정 id 입니다. 스냅샷에서 내 쪽을 찾는 데 쓰며 로그인한 뒤 게임이 넣습니다. */
        void                 setAccountID( AccountID accountID ) { _accountID = accountID; }
        const TradeSnapshot& getSnapshot() const { return _snapshot; }

        // OnlineProtocolClient 의 훅
        void onPush( NetMessageKey<TradeInvitedPush>, const TradeNotification& body );
        void onPush( NetMessageKey<TradeUpdatePush>, const TradeNotification& body );
        void onPush( NetMessageKey<TradeClosedPush>, const TradeNotification& body );
        // OnlineClientService
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override
        {
            _replyBuffer.clear();
            _updateBuffer.clear();
            _snapshot  = TradeSnapshot{};
            _accountID = kInvalidAccountID;
        }

    private:
        /** @brief 메서드 @p TKey 를 보냅니다. 응답은 `pollReplies` 로 꺼냅니다. 이 클래스의 `.cpp` 안에서만 부릅니다. */
        template <typename TKey>
        uint64 send( const typename MethodOf<TKey>::Request& request, const NetIdempotencyKey& key );
        /** @brief 기기의 연령 규칙(`social.trade`)이 거래를 허용하는지입니다. */
        static bool isTradeAllowed();
        /** @brief 보내지 않고 `kForbidden` 응답을 남깁니다(요청 id 0). */
        uint64 refuse( uint16 method );
        void   onReply( const OnlineResult<TradeReply>& result );
        void   recordUpdate( uint16 type, const TradeNotification& body );
        void   observe( const TradeSnapshot& snapshot );
        /** @brief 버전을 직접 지정해 확정합니다. 재시도할 때 처음 본 버전 그대로 씁니다. */
        uint64 confirmSeen( uint64 tradeID, uint32 seenOwnRevision, uint32 seenPeerRevision, const NetIdempotencyKey& key );

    private:
        EventBuffer<TradeClientReply>         _replyBuffer;  ///< 보낸 요청의 응답이라 버리지 않는다
        NotificationBuffer<TradeClientUpdate> _updateBuffer; ///< 서버 푸시라 게임이 꺼내지 않으면 최근 것만 남긴다(화면은 `_snapshot` 을 본다)
        TradeSnapshot                         _snapshot;
        AccountID                             _accountID;
    };
} // namespace sw
