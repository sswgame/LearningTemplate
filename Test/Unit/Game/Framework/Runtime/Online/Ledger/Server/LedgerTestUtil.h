/**
 * @file LedgerTestUtil.h
 * @brief 온라인 서버 테스트가 원장 잔액을 읽는 도우미입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct LedgerTestUtil
    {
        /** @brief 계정 @p accountID 의 자산 @p assetID 잔액입니다. 읽기가 지면 단언 실패로 적고 0 입니다(행이 없으면 0 이 맞는 잔액이다). */
        static int64 readAccountBalance( IServiceStoreConnection& connection, AccountID accountID, string_view assetID )
        {
            LedgerBalance balance;
            SW_EXPECT_TRUE( Ledger::readBalance( connection, LedgerHolder::makeAccount( accountID ), *LedgerAssetID::tryParse( assetID ), balance ) == ServiceStoreResult::Ok );
            return balance._amount;
        }
    };
} // namespace sw::test
