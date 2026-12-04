#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Fake/FakeReceiptValidator.h"

namespace sw
{
    namespace
    {
        struct FakeReceiptValidatorInternal
        {
            static constexpr int32 kFieldCount = 4;

            /** @brief `a|b|c|d` 를 네 부분으로 자릅니다. 부분의 수가 다르면 false 를 반환합니다. */
            static bool splitProperties( string_view payload, string_view* pOutProperties )
            {
                int32  fieldIndex = 0;
                size_t start      = 0;
                for ( size_t charIndex = 0; charIndex <= payload.size(); ++charIndex )
                {
                    const bool bEnd = charIndex == payload.size() || payload[charIndex] == '|';
                    if ( bEnd == false )
                        continue;
                    if ( fieldIndex >= kFieldCount )
                        return false;
                    pOutProperties[fieldIndex++] = payload.substr( start, charIndex - start );
                    start                        = charIndex + 1;
                }
                return fieldIndex == kFieldCount;
            }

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
        ReceiptValidationResult& result = _completionBuffer.getLast();
        result._storeName               = request._storeName;
        result._ticket                  = request._ticket;
        result._accountID               = request._accountID;
        string_view arrField[FakeReceiptValidatorInternal::kFieldCount];
        const bool  bSplit   = FakeReceiptValidatorInternal::splitProperties( request._payload, arrField );
        const bool  bShapeOk = bSplit && arrField[0] == "fake" && arrField[1].empty() == false && arrField[2].empty() == false;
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
