#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Fake/FakeReceiptValidator.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct FakeReceiptValidatorInternal
        {
            static constexpr size_t kFieldCount = 4; ///< `fake|상품|거래|상태`

            static ReceiptStatus parseStatus( string_view status, uint8& outbSandbox )
            {
                outbSandbox = SW_FALSE;
                if ( status == "ok" )
                    return ReceiptStatus::Valid;
                if ( status == "sandbox" )
                {
                    outbSandbox = SW_TRUE;
                    return ReceiptStatus::Valid;
                }
                if ( status == "refunded" )
                    return ReceiptStatus::Refunded;
                if ( status == "retry" )
                    return ReceiptStatus::Retry;
                return ReceiptStatus::Invalid;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    FakeReceiptValidator::FakeReceiptValidator()
        : _buyerRule{}
        , _completionBuffer{}
        , _refundBuffer{}
    {
    }

    void FakeReceiptValidator::pollRefunds( vector<ReceiptRefundNotification>& outListNotification )
    {
        _refundBuffer.moveAllTo( outListNotification );
    }

    void FakeReceiptValidator::pushRefund( string_view transactionID, UnixMilliseconds refunded )
    {
        _refundBuffer.push( ReceiptRefundNotification::makeWholeOrder( getStoreName(), transactionID, refunded ) );
    }

    void FakeReceiptValidator::submitValidation( const ReceiptValidationRequest& request, UnixMilliseconds now )
    {
        (void)now; // 결과가 영수증 글로 정해진다 — 시각을 보지 않는다
        _completionBuffer.push( ReceiptValidationResult{} );
        ReceiptValidationResult& result    = _completionBuffer.getLast();
        result._storeName                  = request._storeName;
        result._ticket                     = request._ticket;
        result._accountID                  = request._accountID;
        const vector<string_view> arrField = StringUtil::split( request._payload, "|" );
        const bool                bSplit   = arrField.size() == FakeReceiptValidatorInternal::kFieldCount;
        const bool                bShapeOk = bSplit && arrField[0] == "fake" && arrField[1].empty() == false && arrField[2].empty() == false;
        if ( bShapeOk == false )
        {
            result._status      = ReceiptStatus::Invalid;
            result._failureText = "fake receipt must be fake|product|transaction|status";
            return;
        }
        result._listItem.push_back( ReceiptLineItem{ string( arrField[1] ), 1 } );
        result._transactionID = string( arrField[2] );
        result._status        = FakeReceiptValidatorInternal::parseStatus( arrField[3], result._bSandbox );
    }

    void FakeReceiptValidator::pollCompletions( vector<ReceiptValidationResult>& outListResult )
    {
        _completionBuffer.moveAllTo( outListResult );
    }
} // namespace sw
