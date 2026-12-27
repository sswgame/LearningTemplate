/**
 * @file TradeTestPolicy.h
 * @brief 거래 키트 테스트가 쓰는 거래 정책입니다(Tests 폴더라 배포 서버 DLL 에 없다). 배포 서버는 설정을 읽는 `ConfigTradePolicy` 를 쓴다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStateMachine.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw::test
{
    /** @brief 화폐 · 아이템 · 인스턴스 아이템을 허용하고(게임 고유 자산은 막는다) 한쪽에 8 항목까지 둡니다. */
    class TradeTestPolicy final : public ITradePolicy
    {
    public:
        bool  isTradable( const LedgerAssetID& assetID ) const override { return assetID.getType() != LedgerAssetType::Custom; }
        int32 getMaxLegsPerSide() const override { return TradeConstant::kMaxLegsPerSide; }
    };
} // namespace sw::test
