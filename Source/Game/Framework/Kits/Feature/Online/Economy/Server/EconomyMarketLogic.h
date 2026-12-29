/**
 * @file EconomyMarketLogic.h
 * @brief 거래소(위탁 판매)의 저장 함수입니다. 올린 자산은 원장의 맡김에 두고, 팔리면 값(수수료 제외)은 판 사람에게, 자산은 산 사람에게 한 트랜잭션으로 옮깁니다.
 * @details 목록은 서버의 것이고 클라이언트는 등록 id 만 보냅니다(언리얼 · PlayFab 의 마켓플레이스와 같다). 판매처 범위(채널 · 서버 · 통합)는 저장 키의 앞부분이라
 *          다른 범위의 등록은 읽히지도 사지지도 않습니다. 저장소 스레드에서 부릅니다.
 *          등록마다 만료 색인 줄이 함께 서고 함께 지워집니다. 기간이 끝난 등록은 `sweepExpired` 가 그 색인을 시각 순으로 읽어 판 사람 지갑으로 돌려줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

namespace sw
{
    class CurrencyCatalog;
    template <typename TRecord>
    class ServiceRecordTable;
    struct EconomyListingRecord;
    struct EconomySellerRecord;

    /** @brief 등록 · 구매 · 거두기 입력입니다. 쓰는 칸만 채웁니다. */
    struct EconomyMarketInput
    {
        LedgerAssetID    _assetID{};    ///< 등록
        string           _listingID{};  ///< 구매 · 거두기. 등록은 새 id(판 사람 id + 멱등 키의 16 진)
        string           _journalKey{}; ///< `LedgerJournalKey::makeFromIdempotency( makeAccountScope( 계정 ), 멱등 키 )`
        int64            _amount{ 0 };  ///< 등록
        int64            _price{ 0 };   ///< 등록. 묶음 전체의 값
        uint64           _accountID{ 0 };
        UnixMilliseconds _now{};
    };

    /** @brief 만료 등록 정리 한 번의 결과입니다. */
    struct EconomyMarketSweepStats
    {
        vector<LedgerBalanceChange> _listChange{};       ///< 돌려받아 잔액이 바뀐 계정이다. 서비스가 그 계정에 알린다
        int32                       _returnedCount{ 0 }; ///< 이번에 판 사람에게 돌려준 등록 수. 다른 서버가 먼저 돌려준 등록 · 소각한 등록은 세지 않는다
        ServiceTTLDuePass           _pass{};             ///< 다음 묶음에 넘길 바퀴다. 남긴 줄은 다음 바퀴가 다시 한다
    };

    /** @brief 거래소 저장 함수 모음입니다. */
    struct SW_KIT_SERVER_API EconomyMarketLogic
    {
        static const ServiceRecordTable<EconomyListingRecord>& getListingTable(); ///< "econ_listing"
        static const ServiceRecordTable<EconomySellerRecord>&  getSellerTable();  ///< "econ_seller"
        static const ServiceIndexTable&                        getExpiryTable();  ///< "econ_listing_expiry"(키는 `<만료 16 진>/<등록 키>`)
        static LedgerHolder                                    makeEscrowHolder( string_view listingID );

        static EconomyServiceResult sell( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketSettings& policy, const EconomyMarketInput& input,
                                          EconomyPurchaseReply& outReply );
        /** @brief 삽니다. 판 사람이 있으면 @p outSellerID 와 바뀐 잔액 @p outListSellerChange 를 돌려줘 서비스가 알림을 보냅니다. */
        static EconomyServiceResult buy( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketSettings& policy, const EconomyMarketInput& input,
                                         EconomyPurchaseReply& outReply, uint64& outSellerID, vector<LedgerBalance>& outListSellerChange );
        static EconomyServiceResult cancel( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketSettings& policy, const EconomyMarketInput& input,
                                            EconomyPurchaseReply& outReply );
        /** @brief 판매처 안의 목록을 읽습니다. 기간이 끝난 남의 등록은 빠지고, `_bMineOnly` 면 내 등록 전부입니다. */
        static EconomyServiceResult browse( IServiceStoreConnection& connection, const EconomyMarketSettings& policy, uint64 accountID, const EconomyMarketRequest& request,
                                            UnixMilliseconds now, EconomyMarketReply& outReply );
        /**
         * @brief 바퀴 @p pass 의 다음 묶음입니다. 기간이 끝난 등록을 @p maxCount 개까지 지우고 맡긴 자산을 판 사람 지갑으로 돌려줍니다. 판매처 범위를 가리지 않습니다.
         * @details 등록마다 한 트랜잭션이라 사기 · 거두기 · 다른 서버의 정리와 겹쳐도 자산은 한 번만 움직입니다.
         *          판 사람이 탈퇴로 지워졌으면 소각합니다.
         *          우편이 아니라 지갑인 까닭: 거두기(`cancel`)와 같은 자리로 돌아가고, 우편은 받지 않으면 보관 기한 뒤에 맡긴 첨부가 소각된다.
         */
        static void sweepExpired( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, UnixMilliseconds now, int32 maxCount, const ServiceTTLDuePass& pass,
                                  EconomyMarketSweepStats& outStats );
        /** @brief 탈퇴한 계정의 등록을 지우고 맡긴 자산을 소각합니다. */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now );
    };
} // namespace sw
