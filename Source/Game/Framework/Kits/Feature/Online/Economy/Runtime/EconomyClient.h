/**
 * @file EconomyClient.h
 * @brief 경제 키트의 클라이언트입니다. 잔액 캐시를 보관합니다.
 * @details - 성공 응답의 잔액을 캐시에 넣는다. 지갑 전체 응답은 스냅샷이고 구매와 지급 응답은 바뀐 것만 담는다. 다른 키트(거래, 우편, GM)가 옮긴 잔액은 서버가 알림으로 보낸다 — 게임이 옮기지 않는다.
 *          - 로컬 지갑은 원장의 읽기 사본이다. 온라인 게임은 `Wallet::add`, `trySpend`, `charge` 를 부르지 않고 `applyLedgerBalances( wallet )` 로만 맞춘다. 서버가 원본이기 때문이다.
 *          - 다른 키트 · 운영이 바꾼 잔액(우편 수령 · 만료 반환, 거래 정산, GM 지급 · 회수, 환불 회수)은 서버가 알림(`EconomyBalanceChangedPush`)으로 보내며, 받으면 캐시를 그 값으로 덮는다.
 *          - 구매와 지급을 재시도할 때는 같은 멱등 키를 쓴다. 응답의 `_idempotencyKey` 를 다시 넘기며, 새 키는 새 구매로 취급한다.
 *          - 장비의 마모는 게임이 닳는 대로 `reportWear` 로 쌓고 간격마다 `flushWear` 로 보낸다. 보낸 것이 원장에 적힐 때까지 `applyLedgerEquipment` 가 그만큼 뺀 내구도를 비춘다.
 *          - 요청은 `call<EconomyPurchaseMethod>( request, onReply, key )` 이고 규칙은 `OnlineProtocolClient` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Equipment;
    class Inventory;
    class Wallet;

    /** @brief 받은 잔액 목록이 캐시의 무엇을 바꾸는지입니다. */
    ENUM()
    enum class EconomyBalanceUpdate : uint8
    {
        Changed = 0, ///< 바뀐 통화만 담았다(구매 · 지급 응답, 잔액 변경 알림). 담긴 통화만 덮는다
        Snapshot,    ///< 지갑 전체다(지갑 응답). 캐시를 통째로 바꾼다
    };

    /**
     * @class EconomyClient
     * @brief 경제 클라이언트입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API EconomyClient final : public OnlineProtocolClient<EconomyClient, EconomyProtocol>
    {
    public:
        REFLECT_BODY( DevReflect );
        EconomyClient();

        /** @brief 캐시(원장 사본)로 @p inoutWallet 을 덮어씁니다. 캐시에 없는 통화는 0이 되고 빚은 음수 그대로 둡니다. 화면 이벤트는 차이만큼 발생합니다. */
        void applyLedgerBalances( Wallet& inoutWallet ) const;
        /**
         * @brief 캐시(원장 사본)의 장비 개체를 가방 @p inoutBag 과 장비 @p pEquipment(장비 칸이 없는 게임은 nullptr)에 비춥니다. 원장에 없는 개체는 빼고 수량 아이템은 건드리지 않습니다.
         * @return 가방에 자리가 없거나, 가방의 카탈로그가 모르는 정의이거나, 상태를 아직 못 받아 넣지 못한 수입니다.
         */
        int32 applyLedgerEquipment( Inventory& inoutBag, Equipment* pEquipment ) const;
        /** @brief 개체 @p instanceID 가 @p wear 만큼 닳았음을 쌓습니다(`Inventory::takeServerWear`). 지갑에 없는 개체이거나 서버가 마모를 받지 않으면 버립니다. */
        void reportWear( uint64 instanceID, float32 wear );
        /**
         * @brief 쌓인 마모를 서버에 보냅니다. 한 번에 하나씩, 서버가 받는 상한까지 나눠 보내며 남은 것은 응답을 받는 대로 이어 보냅니다. 쌓인 것이 없거나 보내는 중이면 false 입니다.
         * @details 일시 오류로 끝난 보고는 다음 부름이 같은 멱등 키로 다시 보내 두 번 닳지 않는다. 서버가 거절한 보고(부서져 없어진 개체)는 버린다.
         */
        bool flushWear();

        int64  getBalance( string_view assetID ) const;
        uint32 getRevision() const { return _revision; }
        int64  getStashAmount( string_view assetID ) const;
        int32  getStashSlotCount() const { return _stashSlotCount; }
        /** @brief 이번 달(UTC) 결제 금액입니다. 지갑을 아직 받지 못했으면 비어 있습니다(월 한도는 모르면 막는다). */
        optional<int64> getMonthPaid() const { return _monthPaid; }
        /** @brief 마지막 지갑 응답의, 한도 있는 상품마다 이번 주기에 산 수입니다. 목록에 없는 상품은 0 입니다. */
        const vector<EconomyPurchaseUse>& getPurchaseUses() const { return _listPurchaseUse; }
        /** @brief 마지막 거래소 목록 응답입니다(`call<EconomyBrowseMarketMethod>` 뒤). */
        const vector<EconomyListingView>& getListings() const { return _listListing; }
        /** @brief 캐시의 잔액 전체(원장 사본)입니다. 판매 화면이 가진 아이템(`item.`)을 고른다. */
        const vector<LedgerBalance>& getBalances() const { return _listBalance; }
        /** @brief 마지막 지갑 · 작업장 응답의 장비 개체 상태입니다. 지금 가졌는지는 잔액이 정본이다(알림은 상태를 싣지 않는다). */
        const vector<LedgerItem>& getItems() const { return _listItem; }
        /** @brief 마지막 구매 내역 첫 쪽입니다(`call<EconomyGetHistoryMethod>` 뒤). */
        const vector<EconomyHistoryEntry>& getHistory() const { return _listHistory; }

        // OnlineProtocolClient 의 훅 - 잔액을 싣는 메서드만 캐시를 고친다
        using OnlineProtocolClient::onCallSucceeded;
        /** @brief 지갑 응답을 끝 쪽까지 모아 한 번에 캐시를 바꿉니다. 다음 쪽은 스스로 청합니다 — 모으는 동안 온 변경은 마지막에 다시 얹습니다. */
        void onCallSucceeded( NetMessageKey<EconomyGetWalletMethod>, const EconomyWalletRequest& request, const EconomyWalletReply& reply );
        void onCallSucceeded( NetMessageKey<EconomyPurchaseMethod>, const EconomyPurchaseRequest& request, const EconomyPurchaseReply& reply );
        void onCallSucceeded( NetMessageKey<EconomyRedeemReceiptMethod>, const EconomyRedeemRequest& request, const EconomyRedeemReply& reply );
        void onCallSucceeded( NetMessageKey<EconomyWithdrawPurchaseMethod>, const EconomyWithdrawRequest& request, const EconomyWithdrawReply& reply );
        void onCallSucceeded( NetMessageKey<EconomyGetStashMethod>, const OnlineNoBody&, const EconomyStashReply& reply ) { applyStash( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyStashDepositMethod>, const EconomyStashMoveRequest&, const EconomyStashReply& reply ) { applyStash( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyStashWithdrawMethod>, const EconomyStashMoveRequest&, const EconomyStashReply& reply ) { applyStash( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyStashExpandMethod>, const OnlineNoBody&, const EconomyStashReply& reply ) { applyStash( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyRefundPurchaseMethod>, const EconomyRefundRequest&, const EconomyPurchaseReply& reply ) { applyTradeReply( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyGiftPurchaseMethod>, const EconomyGiftRequest&, const EconomyPurchaseReply& reply ) { applyTradeReply( reply ); }
        void onCallSucceeded( NetMessageKey<EconomySellOnMarketMethod>, const EconomySellRequest&, const EconomyPurchaseReply& reply ) { applyTradeReply( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyBuyFromMarketMethod>, const EconomyListingRequest&, const EconomyPurchaseReply& reply ) { applyTradeReply( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyCancelListingMethod>, const EconomyListingRequest&, const EconomyPurchaseReply& reply ) { applyTradeReply( reply ); }
        void onCallSucceeded( NetMessageKey<EconomyGetHistoryMethod>, const EconomyHistoryRequest& request, const EconomyHistoryReply& reply );
        void onCallSucceeded( NetMessageKey<EconomyBrowseMarketMethod>, const EconomyMarketRequest& request, const EconomyMarketReply& reply );
        /** @brief 작업장 응답의 개체 상태를 캐시에 넣고 바뀐 잔액을 맞춥니다. */
        void onCallSucceeded( NetMessageKey<EconomyUseWorkshopMethod>, const EconomyWorkshopRequest& request, const EconomyWorkshopReply& reply );
        /** @brief 잔액 변경 알림을 받으면 바뀐 잔액을 캐시에 넣습니다. */
        void onPush( NetMessageKey<EconomyBalanceChangedPush>, const EconomyBalanceChanged& body );
        // OnlineClientService
        void onClientAccountChanged( OnlineServiceClient& client ) override;

    private:
        /** @brief 아직 보내지 않은 마모입니다. */
        struct PendingWear
        {
            LedgerAssetID _assetID{};
            float32       _wear{ 0.0f };
        };

        void onWearReplied( const OnlineResult<EconomyWorkshopReply>& result );
        /** @brief 지갑의 둘째 쪽부터 실패하면 모으던 지갑을 버립니다. 성공한 쪽은 `onCallSucceeded` 가 이미 모았습니다. */
        void onWalletPageReplied( const OnlineResult<EconomyWalletReply>& result );
        /** @brief 원장에 아직 적히지 않은 개체 @p assetID 의 마모(쌓인 것 + 보낸 것)입니다. */
        float32 computePendingWear( const LedgerAssetID& assetID ) const;
        /** @brief 응답 · 알림이 바뀐 잔액을 실었으면 캐시에 넣습니다. 상태를 모르는 장비 개체가 들어왔으면 지갑을 다시 받습니다. */
        void applyChangedBalances( const vector<LedgerBalance>& listBalance );
        /** @brief 구매류 응답이 바꾼 잔액을 캐시에 넣습니다. */
        void applyTradeReply( const EconomyPurchaseReply& reply );
        /** @brief 창고 응답의 창고와 바뀐 잔액을 캐시에 넣습니다. */
        void applyStash( const EconomyStashReply& reply );
        /** @brief @p balances 에서 자산 id 글이 @p assetID 인 줄의 수량입니다. 없으면 0 입니다. */
        static int64 getAmount( const vector<LedgerBalance>& listBalance, string_view assetID );
        /** @brief 잔액을 캐시에 넣습니다. 다른 키트 응답의 잔액도 게임이 이 함수로 넘깁니다. */
        FUNCTION( TestCallable )
        void applyBalances( const vector<LedgerBalance>& listBalance, EconomyBalanceUpdate update );
        /** @brief @p listChange 에 담긴 자산의 잔액만 @p inoutListBalance 에 덮거나 더합니다. */
        static void mergeBalances( const vector<LedgerBalance>& listChange, vector<LedgerBalance>& inoutListBalance );
        /** @brief 개체 @p item 의 상태를 @p inoutListItem 에 덮거나 더합니다. */
        static void mergeItem( const LedgerItem& item, vector<LedgerItem>& inoutListItem );
        /** @brief 지갑의 다음 쪽을 기다리는 중이면 true 입니다. */
        bool isCollectingWallet() const { return _walletPages._nextAssetID.isEmpty() == false; }

    private:
        vector<LedgerBalance>       _listBalance;
        vector<LedgerBalance>       _listStash;
        vector<EconomyListingView>  _listListing;
        optional<int64>             _monthPaid;
        vector<EconomyHistoryEntry> _listHistory;
        vector<EconomyPurchaseUse>  _listPurchaseUse;
        vector<LedgerItem>          _listItem;
        EconomyWalletReply          _walletPages;              ///< 모으는 중인 지갑. `_nextAssetID` 가 비면 모으는 중이 아니다
        vector<LedgerBalance>       _listWalletChangedBalance; ///< 모으는 동안 바뀐 잔액. 먼저 읽은 쪽보다 새것이다
        vector<LedgerItem>          _listWalletChangedItem;    ///< 모으는 동안 바뀐 개체 상태
        vector<PendingWear>         _listPendingWear;
        EconomyWorkshopRequest      _wearRequest; ///< 결과를 모르는 마모 보고. 다시 보낼 때 본문이 같아야 하므로 그 뒤에 닳은 것은 `_listPendingWear` 에 쌓는다
        NetIdempotencyKey           _wearKey;     ///< `_wearRequest` 의 키. 무효면 결과를 기다리는 보고가 없다
        float32                     _maxWearPerReport;
        int32                       _stashSlotCount;
        uint32                      _revision;
        uint8                       _bWearSending; ///< `_wearRequest` 의 응답을 기다린다
    };
} // namespace sw
