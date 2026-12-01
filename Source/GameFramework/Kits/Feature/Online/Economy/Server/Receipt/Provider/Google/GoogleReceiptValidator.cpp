#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Google/GoogleReceiptValidator.h"

#include "Core/Encoding/PercentUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/JSON/JSONDocument.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/URLTextUtil.h"
#include "GameFramework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    namespace
    {
        struct GoogleReceiptValidatorInternal
        {
            static constexpr size_t kMaxFieldSize = 512;

            static bool isFieldText( string_view text )
            {
                return text.size() <= kMaxFieldSize && URLTextUtil::isSafeText( text, "-_." );
            }

            static HTTPClientRequest makeRequest( const SecureURL& url, Duration timeout, string_view token, HTTPMethod method )
            {
                HTTPClientRequest request;
                request._method    = method;
                request._url       = url;
                request._timeoutMs = timeout.toMilliseconds(); // HTTP 요청 칸은 정수 밀리초다
                request._listHeader.push_back( HTTPHeader::makeBearerAuthorization( token ) );
                request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
                if ( method == HTTPMethod::Post )
                {
                    request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/json" } );
                    request._bodyBytes.append( "{}" );
                }
                return request;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    GoogleReceiptValidator::GoogleReceiptValidator( GoogleReceiptSettings settings, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient )
        : StoreReceiptValidator{
              settings._buyerRule, ReceiptPollWindow{ settings._voidedPollInterval, settings._voidedLookback, settings._voidedMaxAge },
              pHTTPClient
    },
        _settings{ std::move( settings ) },
        _tokenSource{ std::move( _settings._credentials ), GoogleReceiptSettings::kScope, pSecurity, pHTTPClient, _settings._requestTimeout.toMilliseconds() }
    {
    }

    GoogleReceiptValidator::~GoogleReceiptValidator() = default;

    bool GoogleReceiptValidator::splitPayload( string_view payload, string& outProductID, string& outPurchaseToken )
    {
        const size_t bar = payload.find( '|' );
        if ( bar == string_view::npos )
            return false;
        const string_view product = payload.substr( 0, bar );
        const string_view token   = payload.substr( bar + 1 );
        if ( GoogleReceiptValidatorInternal::isFieldText( product ) == false || GoogleReceiptValidatorInternal::isFieldText( token ) == false )
            return false;
        outProductID     = string( product );
        outPurchaseToken = string( token );
        return true;
    }

    ReceiptStatus GoogleReceiptValidator::mapPurchaseState( int32 purchaseState )
    {
        if ( purchaseState == 0 )
            return ReceiptStatus::Valid;
        if ( purchaseState == 1 )
            return ReceiptStatus::Refunded;
        if ( purchaseState == 2 )
            return ReceiptStatus::Retry;
        return ReceiptStatus::Invalid;
    }

    string GoogleReceiptValidator::makeProductURL( string_view productID, string_view purchaseToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#/androidpublisher/v3/applications/%#/purchases/products/%#/tokens/%#", _settings._baseURL.str(), PercentUtil::encode( _settings._packageName ),
                          PercentUtil::encode( productID ), PercentUtil::encode( purchaseToken ) );
        return string( url.view() );
    }

    string GoogleReceiptValidator::makeAcknowledgeURL( string_view productID, string_view purchaseToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#:acknowledge", makeProductURL( productID, purchaseToken ) );
        return string( url.view() );
    }

    string GoogleReceiptValidator::makeVoidedURL( int64 sinceUnixMs, string_view pageToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#/androidpublisher/v3/applications/%#/purchases/voidedpurchases?startTime=%#&maxResults=%#&type=0&includeQuantityBasedPartialRefund=true", _settings._baseURL.str(),
                          PercentUtil::encode( _settings._packageName ), sinceUnixMs, kVoidedMaxResults );
        if ( pageToken.empty() == false )
            url.appendFormat( "&token=%#", PercentUtil::encode( pageToken ) );
        return string( url.view() );
    }

    expected<void> GoogleReceiptValidator::readPayload( string_view payload, ReceiptQuery& outQuery ) const
    {
        if ( splitPayload( payload, outQuery._productID, outQuery._queryKey ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "google receipt must be <product id>|<purchase token>" } );
        return {};
    }

    StoreReceiptValidator::AuthState GoogleReceiptValidator::prepareAuth( UnixMilliseconds now )
    {
        if ( _tokenSource.hasValidToken( now ) )
            return AuthState::Ready;
        return _tokenSource.request( now ) ? AuthState::Waiting : AuthState::Failed;
    }

    bool GoogleReceiptValidator::consumeAuthResponse( const HTTPClientResponse& response, UnixMilliseconds now )
    {
        const ServiceAccountTokenSource::ResponseResult result = _tokenSource.handleResponse( response, now );
        if ( result == ServiceAccountTokenSource::ResponseResult::None )
            return false;
        flushWaiting( result == ServiceAccountTokenSource::ResponseResult::Granted, now );
        return true;
    }

    expected<HTTPClientRequest> GoogleReceiptValidator::makeHTTPRequest( const ReceiptCall& call, UnixMilliseconds /*now*/ )
    {
        using Internal = GoogleReceiptValidatorInternal;
        string     url;
        HTTPMethod method = HTTPMethod::Get;
        switch ( call._kind )
        {
            case ReceiptCall::Kind::Validate:
            {
                url = makeProductURL( call._query._productID, call._query._queryKey );
                break;
            }
            case ReceiptCall::Kind::ConfirmDelivery:
            {
                url    = makeAcknowledgeURL( call._query._productID, call._query._queryKey );
                method = HTTPMethod::Post;
                break;
            }
            case ReceiptCall::Kind::RefundPage:
            {
                url = makeVoidedURL( getRefundWindow().getFromMs(), call._pageToken );
                break;
            }
        }
        const expected<SecureURL> sameOrigin = _settings._baseURL.parseSameOrigin( url );
        if ( sameOrigin.has_value() == false )
            return unexpected( sameOrigin.error() );
        return Internal::makeRequest( *sameOrigin, _settings._requestTimeout, _tokenSource.getToken(), method );
    }

    void GoogleReceiptValidator::parseOrder( const JSONValue& root, const ReceiptCall& /*call*/, UnixMilliseconds now, ReceiptOrderInfo& outInfo )
    {
        outInfo._transactionID = readText( root, "orderId" );
        outInfo._answeredKey   = readText( root, "purchaseToken" );               // 구글 문서: 없을 수 있다
        outInfo._storeBuyerID  = readText( root, "obfuscatedExternalAccountId" ); // 클라이언트가 구매 때 찍은 값(`ReceiptBuyerToken`)
        int64 purchaseMs       = 0;
        if ( StringUtil::parseInt64( readText( root, "purchaseTimeMillis" ), purchaseMs ) )
            outInfo._purchaseTime = UnixMilliseconds{ purchaseMs };
        int32      purchaseState        = constant::invalid_index::kInt32;
        int32      purchaseType         = constant::invalid_index::kInt32;
        int32      quantity             = 1; // 구글 문서: 없으면 1 이다
        int32      acknowledgementState = 0; // 말하지 않으면 확인 전으로 본다 — 확인된 구매를 다시 알리면 스토어가 거절할 뿐이지만, 알리지 않은 구매는 사흘 뒤 환불되고 지급한 재화를 거둔다
        const bool bPurchaseStateOk     = root.readMember( "purchaseState", Requirement::Optional, purchaseState );
        const bool bPurchaseTypeOk      = root.readMember( "purchaseType", Requirement::Optional, purchaseType );
        const bool bAcknowledgementOk   = root.readMember( "acknowledgementState", Requirement::Optional, acknowledgementState );
        const bool bQuantityOk          = root.readMember( "quantity", Requirement::Optional, quantity );
        const bool bPropertiesOk        = bPurchaseStateOk && bPurchaseTypeOk && bAcknowledgementOk && bQuantityOk;
        if ( bPropertiesOk == false )
        {
            outInfo._status      = ReceiptStatus::Invalid; // 구글이 이런 칸을 이렇게 주지 않는다 — 읽을 수 없는 응답이다(오류는 JSON 읽기가 남겼다)
            outInfo._failureText = "google purchase has fields of the wrong type";
            return;
        }
        outInfo._listItem.push_back( ReceiptLineItem{ readText( root, "productId" ), quantity } ); // 구글 문서: 상품은 없을 수 있다. 없으면 주소에 넣은 상품이다
        outInfo._status   = mapPurchaseState( purchaseState );
        outInfo._bSandbox = purchaseType == 0 ? SW_TRUE : SW_FALSE; // 라이선스 테스트 구매
        if ( outInfo._status != ReceiptStatus::Valid )
        {
            StringBuilder<constant::buffer::kMax256> failureTextBuilder;
            failureTextBuilder.appendFormat( "google purchase state %#", purchaseState );
            outInfo._failureText = string( failureTextBuilder.view() );
        }
        outInfo._bNeedsDeliveryConfirm = acknowledgementState == 0 ? SW_TRUE : SW_FALSE;
        outInfo._deliveryDeadline      = ( outInfo._purchaseTime.count() > 0 ? outInfo._purchaseTime : now ) + GoogleReceiptSettings::kAcknowledgeWindow;
    }

    void GoogleReceiptValidator::parseRefundPage( const JSONValue& root, UnixMilliseconds now, ReceiptRefundPage& outPage )
    {
        const JSONValue voided = root.get( "voidedPurchases" );
        for ( size_t index = 0; voided.isArray() && index < voided.size(); ++index )
        {
            const JSONValue entry        = voided.at( index );
            int64           voidedMs     = now.count();
            int64           parsedVoided = 0;
            if ( StringUtil::parseInt64( readText( entry, "voidedTimeMillis" ), parsedVoided ) )
                voidedMs = parsedVoided;
            const string orderID        = readText( entry, "orderId" );
            int64        voidedQuantity = 0; // 구글 문서: 수량 부분 환불에만 있다
            if ( entry.readMember( "voidedQuantity", Requirement::Optional, voidedQuantity ) == false )
            {
                outPage._bIncomplete = SW_TRUE; // 읽지 못한 줄을 지나치면 그 환불을 영영 놓친다
                continue;
            }
            if ( voidedQuantity <= 0 )
            {
                addRefund( ReceiptRefundNotification::makeWholeOrder( getStoreName(), orderID, UnixMilliseconds{ voidedMs } ) );
                continue;
            }
            // 같은 주문의 부분 환불은 따로 한 줄씩 온다. 취소 시각과 수로 서로 가른다.
            StringBuilder<constant::buffer::kMax64> refundID;
            refundID.appendFormat( "%#.%#", voidedMs, voidedQuantity );
            addRefund( ReceiptRefundNotification::makeUnits( getStoreName(), orderID, refundID.view(), {}, voidedQuantity, UnixMilliseconds{ voidedMs } ) );
        }
        outPage._nextPageToken = readText( root, "tokenPagination.nextPageToken" );
        // 다음 쪽 토큰 없이 상한까지 찼으면 뒤쪽을 이을 길이 없다 — 틀이 구간을 옮기지 않는다.
        const bool bFull    = voided.isArray() && voided.size() >= static_cast<size_t>( kVoidedMaxResults );
        outPage._bTruncated = bFull && outPage._nextPageToken.empty() ? SW_TRUE : SW_FALSE;
    }

    void GoogleReceiptValidator::onCredentialRejected( const HTTPClientResponse& response )
    {
        _tokenSource.invalidate(); // 토큰이 거절됐다 — 다음 요청이 새로 받는다
        SW_LOG_ERROR_ID( "GoogleReceiptValidator.GoogleRejectedAccessToken", "Google rejected the access token or the service account has no access to '%#' (status %#)", _settings._packageName.c_str(), response.getStatusCode() );
    }
} // namespace sw
