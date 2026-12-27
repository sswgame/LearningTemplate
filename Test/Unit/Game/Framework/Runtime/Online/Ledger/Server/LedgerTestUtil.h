/**
 * @file LedgerTestUtil.h
 * @brief 온라인 서버 테스트가 원장 잔액을 읽는 도우미입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct LedgerTestUtil
    {
        /** @brief 계정 @p accountID 의 자산 @p assetID 잔액입니다. 읽기가 지면 단언 실패로 적고 0 입니다(행이 없으면 0 이 맞는 잔액이다). */
        static int64 readAccountBalance( IServiceStoreConnection& connection, AccountID accountID, string_view assetID )
        {
            LedgerBalance balance;
            SW_EXPECT_TRUE( LedgerStore::readBalance( connection, LedgerHolder::makeAccount( accountID ), *LedgerAssetID::tryParse( assetID ), balance ) == ServiceStoreResult::Ok );
            return balance._amount;
        }

        /** @brief 계정 @p accountID 가 가진 장비 개체의 수입니다. 읽기가 지면 단언 실패로 적는다. */
        static int32 countAccountItems( IServiceStoreConnection& connection, AccountID accountID )
        {
            vector<LedgerBalance> listBalance;
            SW_EXPECT_TRUE( LedgerStore::listBalances( connection, LedgerHolder::makeAccount( accountID ), listBalance ) == ServiceStoreResult::Ok );
            int32 count = 0;
            for ( const LedgerBalance& balance : listBalance )
            {
                count += balance._assetID.getType() == LedgerAssetType::ItemInstance && balance._amount == 1 ? 1 : 0;
            }
            return count;
        }

        /** @brief 상태 @p state 의 장비 개체 @p assetID 하나를 계정 @p accountID 에 발행합니다. */
        static void mintItem( IServiceStoreConnection& connection, AccountID accountID, string_view assetID, const LedgerItemState& state, string_view journalKey )
        {
            LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
            const LedgerAssetID   asset   = LedgerAssetID::parseOrEmpty( assetID );
            request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( accountID ), asset, 1 );
            request._listMintItem.push_back( LedgerItem{ asset, state } );
            execute( connection, request, journalKey, "test.mint" );
        }

        /** @brief 발행처 → 계정 @p accountID 로 @p amount 를 옮깁니다. 같은 @p journalKey 로 다시 부르면 원장이 재생으로 막는다. @p now 는 내역 · 분개 만료에 적히는 시각입니다. */
        static void grant( IServiceStoreConnection& connection, const ILedgerPolicy& policy, AccountID accountID, string_view assetID, int64 amount, string_view journalKey, UnixMilliseconds now = UnixMilliseconds{} )
        {
            LedgerTransferRequest request{ policy };
            request._time = now;
            request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( accountID ), LedgerAssetID::parseOrEmpty( assetID ), amount );
            execute( connection, request, journalKey, "test.grant" );
        }

        /** @brief 계정 @p accountID → 소멸처로 정책 없이 @p amount 를 옮깁니다. */
        static void spend( IServiceStoreConnection& connection, AccountID accountID, string_view assetID, int64 amount, string_view journalKey )
        {
            LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
            request.addPosting( LedgerHolder::makeAccount( accountID ), LedgerHolder::makeSink(), LedgerAssetID::parseOrEmpty( assetID ), amount );
            execute( connection, request, journalKey, "test.spend" );
        }

    private:
        static void execute( IServiceStoreConnection& connection, LedgerTransferRequest& request, string_view journalKey, const utf8* pReason )
        {
            request._journalKey = string( journalKey );
            request._reason     = pReason;
            LedgerTransferResult result;
            SW_EXPECT_TRUE( LedgerStore::executeTransfer( connection, request, result ) == LedgerResult::Ok );
        }
    };
} // namespace sw::test
