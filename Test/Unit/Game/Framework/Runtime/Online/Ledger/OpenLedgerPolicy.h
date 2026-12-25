/**
 * @file OpenLedgerPolicy.h
 * @brief 계정으로 들어오는 원장 이동에 테스트가 붙이는 정책입니다(Tests 폴더라 배포에 없다). 상한이 없고 모든 자산을 옮길 수 있다.
 * @details 원장 요청은 생성자에서 정책을 받는다(`LedgerTransferRequest{ policy }`). 상한이나 이전 불가를 보는 테스트는 자기 정책을 쓴다.
 */
#pragma once
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw::test
{
    class OpenLedgerPolicy final : public ILedgerPolicy
    {
    public:
        static constexpr const utf8* kInstanceOnlyAsset = "item.instance_only"; ///< 개체로만 발행하는 자산(장비)

        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view /*assetID*/ ) const override { return true; }
        bool  needsInstance( string_view assetID ) const override { return assetID == kInstanceOnlyAsset; }
        /** @brief 기본 상태의 개체 `item.instance_only-<seed 16 진>` 입니다. */
        [[nodiscard]] optional<LedgerItem> issueItem( string_view assetID, uint64 seed ) const override
        {
            const optional<LedgerAssetID> instanceID = LedgerAssetID::makeItemInstance( "instance_only", seed );
            if ( needsInstance( assetID ) == false || instanceID.has_value() == false )
                return nullopt;
            return LedgerItem{ *instanceID, {} };
        }

        /** @brief 테스트가 함께 쓰는 하나입니다. 상태가 없어 저장소 스레드와 나눠도 된다. */
        static const ILedgerPolicy& get()
        {
            static const OpenLedgerPolicy s_policy;
            return s_policy;
        }
    };
} // namespace sw::test
