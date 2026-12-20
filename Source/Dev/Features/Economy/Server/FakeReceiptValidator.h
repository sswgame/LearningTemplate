/**
 * @file FakeReceiptValidator.h
 * @brief 가짜 스토어 "fake" 입니다. 영수증 `fake|<상품 id>|<거래 id>|<ok|invalid|refunded|retry|sandbox>` 를 그대로 믿고 다음 `pollCompletions` 에서 결과를 냅니다. 결과는 결정적입니다.
 * @details 개발 서버와 테스트 전용이다(`isDevelopmentOnly`). 개발 기능 DLL(`DevFeature_Server_Economy`)에만 있고 배포는 이 코드를 짓지 않는다. 서명이 없으므로 확장점이 비어 있는 서버의 경제 서비스는 이것을 가진 레지스트리를 거절한다(2선 방어).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"

namespace sw
{
    /** @class FakeReceiptValidator @brief 가짜 영수증 검증 제공자입니다. */
    class FakeReceiptValidator final : public IReceiptValidator
    {
    public:
        static constexpr const utf8* kStoreName = "fake"; ///< 스토어 이름이자 제공자 파일의 `kind`(`EconomyDevExtension::_pKind`)

        FakeReceiptValidator();

        const utf8* getStoreName() const override { return kStoreName; }
        bool        isDevelopmentOnly() const override { return true; }
        /** @brief 가짜 스토어의 영수증에는 구매자가 없다 — 먼저 낸 계정이 받는다(`ReceiptBuyerBinding::None`). */
        const ReceiptBuyerRule& getBuyerRule() const override { return _buyerRule; }
        void                    submitValidation( const ReceiptValidationRequest& request, UnixMilliseconds now ) override;
        /** @brief 스토어 통신이 없어 할 일이 없습니다. 결과는 맡길 때 이미 정해진다. */
        void update( UnixMilliseconds now ) override { (void)now; }
        void pollCompletions( vector<ReceiptValidationResult>& outListResult ) override;
        void pollRefunds( vector<ReceiptRefundNotification>& outListNotification ) override;
        /** @brief 다음 `pollRefunds` 에 환불 알림 하나를 냅니다(테스트와 개발 서버). */
        void  pushRefund( string_view transactionID, UnixMilliseconds refunded );
        int32 getPendingCount() const { return static_cast<int32>( _completionBuffer.getCount() ); }

    private:
        ReceiptBuyerRule                       _buyerRule;
        EventBuffer<ReceiptValidationResult>   _completionBuffer; ///< 맡길 때 정해진 결과 — `pollCompletions` 가 가져간다
        EventBuffer<ReceiptRefundNotification> _refundBuffer;     ///< `pushRefund` 가 쌓은 환불 알림 — `pollRefunds`
    };
} // namespace sw
