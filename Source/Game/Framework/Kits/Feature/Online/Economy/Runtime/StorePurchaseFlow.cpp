#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StorePurchaseFlow.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/ReceiptBuyerToken.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"

namespace sw
{
    StorePurchaseFlow::StorePurchaseFlow( IStoreBillingBridge& bridge, EconomyClient& client, const ReportDelegate& onReport )
        : _onReport{ onReport }
        , _bridge{ bridge }
        , _client{ client }
    {
    }

    bool StorePurchaseFlow::begin( uint64 accountID, string_view productID )
    {
        if ( accountID == 0 || productID.empty() )
        {
            SW_LOG_WARNING_ID( "StorePurchaseFlow.CannotBegin", "A store purchase needs a signed-in account and a product - without the account token the store takes the money and the server refuses the grant" );
            return false;
        }
        // 유료 결제는 나이를 확인한 기기만(14 세 이상). 클라이언트 쪽 막기다 — 서버 강제는 본인 인증을 붙일 때 계정에 둔다
        static const hashed_string s_purchaseRule( "commerce.purchase" );
        if ( ContentRatingSubsystem::isAllowed( s_purchaseRule ) == false )
        {
            SW_LOG_WARNING_ID( "StorePurchaseFlow.AgeRestricted", "연령 규칙이 유료 결제를 막았다" );
            return false;
        }
        StoreBillingRequest request;
        request._productID  = string( productID );
        request._buyerToken = ReceiptBuyerToken::make( accountID );
        return _bridge.beginPurchase( request );
    }

    void StorePurchaseFlow::update()
    {
        vector<StoreBillingResult> listResult;
        _bridge.pollResults( listResult );
        for ( const StoreBillingResult& result : listResult )
        {
            if ( result._status == StoreBillingStatus::Purchased )
            {
                EconomyRedeemRequest request;
                request._storeName = _bridge.getStoreName();
                request._payload   = result._receiptPayload;
                redeem( request, NetIdempotencyKey::create() );
                continue;
            }
            StorePurchaseReport finished;
            finished._billing     = result._status;
            finished._failureText = result._failureText;
            notifyReport( finished );
        }
    }

    void StorePurchaseFlow::retryRedeem( const StorePurchaseReport& finished )
    {
        if ( finished._bRetryable == SW_TRUE )
            redeem( finished._redeem, finished._key );
    }

    void StorePurchaseFlow::redeem( const EconomyRedeemRequest& request, const NetIdempotencyKey& key )
    {
        // 콜백은 정확히 한 번(보내지 못하면 이 안에서 바로) 온다.
        // 요청(영수증 글을 든다)을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다.
        (void)_client.call<EconomyMethod::RedeemReceipt>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<EconomyMethod::RedeemReceipt>, [this, pRequest = make_shared<const EconomyRedeemRequest>( request )]( const OnlineResult<EconomyRedeemReply>& reply )
        { onRedeemReply( *pRequest, reply ); } ),
                                                          key );
    }

    void StorePurchaseFlow::onRedeemReply( const EconomyRedeemRequest& request, const OnlineResult<EconomyRedeemReply>& reply )
    {
        StorePurchaseReport finished;
        finished._redeem  = request;
        finished._key     = reply._idempotencyKey;
        finished._billing = StoreBillingStatus::Purchased;
        finished._result  = reply._errorCode != OnlineError::kOk ? EconomyServiceResult::fail( reply._errorCode ) : EconomyServiceResult{ reply._reply._result };

        const EconomyServiceResult result = finished._result;
        // 공통 범주의 재시도(장애 · 충돌 · 도배 제한)와 업무 결과의 재시도(스토어 대기)를 `OnlineResult::isRetryable` 이 함께 본다
        finished._bRetryable = reply.isRetryable() ? SW_TRUE : SW_FALSE;
        if ( result == EconomyResult::BuyerTokenMissing )
            SW_LOG_WARNING_ID( "StorePurchaseFlow.BuyerTokenMissing", "The store answer has no account token - the '%#' billing bridge must pass StoreBillingRequest::_buyerToken to the purchase (obfuscatedAccountId / appAccountToken)", _bridge.getStoreName() );
        // 지급됐거나, 돌려줄 것이 없거나, 이 거래가 이미 지급됐다(AlreadyRedeemed — 어느 계정이 다시 내도 더 받지 못한다). 그 밖의 거절은 마치지 않아 맞는 계정이 다시 낼 수 있다.
        // AlreadyRedeemed 를 열어 두면 스토어가 기동마다 같은 영수증을 다시 내고, 구글 소비형은 소비되지 않아 같은 상품을 다시 살 수 없다.
        const bool bSpent = result == EconomyResult::Ok || result == EconomyResult::ReceiptRefunded || result == EconomyResult::AlreadyRedeemed;
        if ( bSpent )
            _bridge.finishPurchase( finished._redeem._payload );
        notifyReport( finished );
    }

    void StorePurchaseFlow::notifyReport( const StorePurchaseReport& finished )
    {
        if ( _onReport.isBound() )
            _onReport( finished );
    }
} // namespace sw
