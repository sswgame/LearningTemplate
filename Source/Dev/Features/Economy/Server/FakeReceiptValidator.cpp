#include "pch.h"

#include "Dev/Features/Economy/Server/FakeReceiptValidator.h"

#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDevExtension.h"

#include "Foundation/Network/DevOnlineExtension.h"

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

            static unique_ptr<IReceiptValidator> createFakeReceiptValidator()
            {
                return make_unique<FakeReceiptValidator>();
            }

            static constexpr EconomyDevExtension kDevExtension{
                { FakeReceiptValidator::kStoreName, &createFakeReceiptValidator }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    // 개발 기능 DLL 이 올라올 때 키트의 확장점에 가짜 종류 이름과 검증기 공장을 건다. DLL 이 내려가면 등록자 소멸이 칸을 비운다. 배포는 이 DLL 이 없어 칸이 비고, 제공자 파일의 그 종류는 키트가 "모르는 종류" 로 거절한다.
    // shortcut: 키트가 쥔 가짜 검증기의 가상 표가 이 DLL 에 있어 이 DLL 만 따로 내리면 안 된다, 서버 키트 리로드 순서(키트가 먼저 내려가는지)를 통합에서 확인하고 어긋나면 올린다.
    SW_REGISTER_DEV_ONLINE_EXTENSION( EconomyDevExtension, FakeReceiptValidatorInternal::kDevExtension );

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
