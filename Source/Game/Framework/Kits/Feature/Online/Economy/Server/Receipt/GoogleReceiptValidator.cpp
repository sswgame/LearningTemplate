#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/GoogleReceiptValidator.h"

#include "Core/Base/Constants.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/URLTextUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 구글 답(purchases.products · voidedpurchases)은 바깥 문서라 `JSONFields::readExternal` 로 읽는다. 쓰지 않는 키(`type` · `regionCode` · `consumptionState`)는 넘긴다.
// 구글은 int64 를 글("1700000000000")로 보낸다. 그 칸(시각)만 `LooseNumber` 로 글을 받고, 나머지는 JSON 형식이 맞아야 읽힌다.
namespace sw
{
    /** @brief `purchases.products.get` 의 답입니다. 구글 문서가 없을 수 있다고 한 칸은 필수가 아니고, 기본값이 그 뜻이다. */
    REFLECT()
    struct GoogleProductPurchase
    {
        REFLECT_BODY();
        PROPERTY( Name = "orderId" )
        string _orderID{}; ///< 보류 중인 구매에는 없다
        PROPERTY( Name = "purchaseToken" )
        string _purchaseToken{};
        PROPERTY( Name = "obfuscatedExternalAccountId" )
        string _buyerToken{}; ///< 클라이언트가 구매 때 찍은 값(`ReceiptBuyerToken`)
        PROPERTY( Name = "productId" )
        string _productID{}; ///< 없으면 주소에 넣은 상품이다
        PROPERTY( LooseNumber, Name = "purchaseTimeMillis" )
        int64 _purchaseTime{ 0 };
        PROPERTY( Required, Name = "purchaseState" )
        int32 _purchaseState{ constant::invalid_index::kInt32 };
        PROPERTY( Name = "purchaseType" )
        int32 _purchaseType{ constant::invalid_index::kInt32 }; ///< 테스트 구매에만 있다
        PROPERTY( Name = "acknowledgementState" )
        int32 _acknowledgementState{ 0 }; ///< 말하지 않으면 확인 전으로 본다 — 확인된 구매를 다시 알리면 스토어가 거절할 뿐이지만, 알리지 않은 구매는 사흘 뒤 환불되고 지급한 재화를 거둔다
        PROPERTY( Name = "quantity" )
        int32 _quantity{ 1 }; ///< 구글 문서: 없으면 1 이다
    };

    /** @brief `voidedpurchases.list` 의 줄 하나입니다. 주문 번호가 없는 줄은 알릴 곳이 없어 버린다(`addRefund`). */
    REFLECT()
    struct GoogleVoidedPurchase
    {
        REFLECT_BODY();
        PROPERTY( Name = "orderId" )
        string _orderID{};
        PROPERTY( LooseNumber, Name = "voidedTimeMillis" )
        optional<int64> _voidedTime{}; ///< 없으면 지금이다
        PROPERTY( Name = "voidedQuantity" )
        int64 _voidedQuantity{ 0 }; ///< 수량 부분 환불에만 있다
    };

    /** @brief `voidedpurchases.list` 의 `tokenPagination` 입니다. */
    REFLECT()
    struct GoogleTokenPagination
    {
        REFLECT_BODY();
        PROPERTY( Name = "nextPageToken" )
        string _nextPageToken{};
    };

    /** @brief `voidedpurchases.list` 의 쪽입니다. 줄(`voidedPurchases`)은 하나씩 읽는다 — 깨진 줄 하나로 쪽의 다른 환불을 미루지 않는다. 구글은 빈 배열을 적지 않는다. */
    REFLECT()
    struct GoogleVoidedPage
    {
        REFLECT_BODY();
        PROPERTY( Name = "tokenPagination" )
        GoogleTokenPagination _pagination{};
    };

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
                request._method  = method;
                request._url     = url;
                request._timeout = timeout;
                request._listHeader.push_back( HTTPHeader::makeBearerAuthorization( token ) );
                request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
                if ( method == HTTPMethod::Post )
                {
                    request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/json" } );
                    request._bodyBytes.append( "{}" );
                }
                return request;
            }

            /** @brief 영수증 `<상품 id>|<구매 토큰>` 을 나눕니다. 두 부분이 `[A-Za-z0-9._-]`(토큰은 `_` · `-` 포함, 1~512 자)가 아니면 false 입니다. */
            static bool splitPayload( string_view payload, string& outProductID, string& outPurchaseToken )
            {
                string_view product;
                string_view token;
                if ( StringUtil::trySplitOnce( payload, '|', product, token ) == false )
                    return false;
                if ( GoogleReceiptValidatorInternal::isFieldText( product ) == false || GoogleReceiptValidatorInternal::isFieldText( token ) == false )
                    return false;
                outProductID     = string( product );
                outPurchaseToken = string( token );
                return true;
            }

            /** @brief `purchaseState` 를 영수증 상태로 바꿉니다. */
            static ReceiptStatus mapPurchaseState( int32 purchaseState )
            {
                if ( purchaseState == 0 )
                    return ReceiptStatus::Valid;
                if ( purchaseState == 1 )
                    return ReceiptStatus::Refunded;
                if ( purchaseState == 2 )
                    return ReceiptStatus::Retry;
                return ReceiptStatus::Invalid;
            }
        };
    } // namespace

    GoogleReceiptValidator::GoogleReceiptValidator( GoogleReceiptSettings settings, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient )
        : StoreReceiptValidator{
              settings._buyerRule, ReceiptPollSpan{ settings._voidedPollInterval, settings._voidedLookback, settings._voidedMaxAge },
              pHTTPClient
    },
        _settings{ std::move( settings ) },
        _tokenSource{ std::move( _settings._credentials ), GoogleReceiptSettings::kScope, pSecurity, pHTTPClient, _settings._requestTimeout }
    {
    }

    GoogleReceiptValidator::~GoogleReceiptValidator() = default;

    string GoogleReceiptValidator::makeProductURL( string_view productID, string_view purchaseToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#/androidpublisher/v3/applications/%#/purchases/products/%#/tokens/%#", _settings._baseURL.str(), PercentUtil::encode( _settings._packageName ),
                          PercentUtil::encode( productID ), PercentUtil::encode( purchaseToken ) );
        return url.toString();
    }

    string GoogleReceiptValidator::makeAcknowledgeURL( string_view productID, string_view purchaseToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#:acknowledge", makeProductURL( productID, purchaseToken ) );
        return url.toString();
    }

    string GoogleReceiptValidator::makeVoidedURL( UnixMilliseconds since, string_view pageToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#/androidpublisher/v3/applications/%#/purchases/voidedpurchases?startTime=%#&maxResults=%#&type=0&includeQuantityBasedPartialRefund=true", _settings._baseURL.str(),
                          PercentUtil::encode( _settings._packageName ), since.count(), kVoidedMaxResults ); // startTime 은 유닉스 밀리초 정수다
        if ( pageToken.empty() == false )
            url.appendFormat( "&token=%#", PercentUtil::encode( pageToken ) );
        return url.toString();
    }

    expected<void> GoogleReceiptValidator::readPayload( string_view payload, ReceiptQuery& outQuery ) const
    {
        if ( GoogleReceiptValidatorInternal::splitPayload( payload, outQuery._productID, outQuery._queryKey ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "google receipt must be <product id>|<purchase token>" } );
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
        switch ( call._type )
        {
            case ReceiptCall::Type::Validate:
            {
                url = makeProductURL( call._query._productID, call._query._queryKey );
                break;
            }
            case ReceiptCall::Type::ConfirmDelivery:
            {
                url    = makeAcknowledgeURL( call._query._productID, call._query._queryKey );
                method = HTTPMethod::Post;
                break;
            }
            case ReceiptCall::Type::RefundPage:
            {
                url = makeVoidedURL( getRefundPollSpan().getQueryStartTime(), call._pageToken );
                break;
            }
            case ReceiptCall::Type::Count:
            {
                break; // 요청 종류가 아니다 — 빈 URL 이라 아래 검사가 거절한다
            }
        }
        const expected<SecureURL> sameOrigin = _settings._baseURL.parseSameOrigin( url );
        if ( sameOrigin.has_value() == false )
            return unexpected( sameOrigin.error() );
        return Internal::makeRequest( *sameOrigin, _settings._requestTimeout, _tokenSource.getToken(), method );
    }

    void GoogleReceiptValidator::parseOrder( const JSONValue& root, const ReceiptCall& /*call*/, UnixMilliseconds now, ReceiptOrderInfo& outInfo )
    {
        vector<string>                                  listIgnoredKey;
        const PropertyReadResult<GoogleProductPurchase> read = JSONFields::readExternal<GoogleProductPurchase>( root, "google purchase", listIgnoredKey );
        if ( read._bValid == false )
        {
            outInfo._status      = ReceiptStatus::Invalid; // 구글이 이런 답을 주지 않는다 — 읽을 수 없는 응답이다(오류는 JSONFields 가 키 이름과 함께 남겼다)
            outInfo._failureText = "google purchase has missing or malformed fields";
            return;
        }
        const GoogleProductPurchase& purchase = read._value;
        outInfo._transactionID                = purchase._orderID;
        outInfo._answeredKey                  = purchase._purchaseToken;
        outInfo._storeBuyerID                 = purchase._buyerToken;
        if ( purchase._purchaseTime > 0 )
            outInfo._purchaseTime = UnixMilliseconds{ purchase._purchaseTime };
        outInfo._listItem.push_back( ReceiptLineItem{ purchase._productID, purchase._quantity } );
        outInfo._status   = GoogleReceiptValidatorInternal::mapPurchaseState( purchase._purchaseState );
        outInfo._bSandbox = purchase._purchaseType == 0 ? SW_TRUE : SW_FALSE; // 라이선스 테스트 구매
        if ( outInfo._status != ReceiptStatus::Valid )
        {
            StringBuilder<constant::buffer::kMax256> failureTextBuilder;
            failureTextBuilder.appendFormat( "google purchase state %#", purchase._purchaseState );
            outInfo._failureText = failureTextBuilder.toString();
        }
        outInfo._bNeedsDeliveryConfirm = purchase._acknowledgementState == 0 ? SW_TRUE : SW_FALSE;
        outInfo._deliveryDeadline      = ( outInfo._purchaseTime.count() > 0 ? outInfo._purchaseTime : now ) + GoogleReceiptSettings::kAcknowledgeSpan;
    }

    void GoogleReceiptValidator::parseRefundPage( const JSONValue& root, UnixMilliseconds now, ReceiptRefundPage& outPage )
    {
        vector<string>                             listIgnoredKey;
        const PropertyReadResult<GoogleVoidedPage> page             = JSONFields::readExternal<GoogleVoidedPage>( root, "google voided page", listIgnoredKey, { "voidedPurchases" } );
        const JSONValue                            voided           = root.get( "voidedPurchases" );
        const bool                                 bVoidedMalformed = voided.isValid() && voided.isArray() == false;
        if ( page._bValid == false || bVoidedMalformed )
        {
            outPage._bIncomplete = SW_TRUE; // 읽지 못한 쪽을 성공으로 치면 그 쪽의 환불을 영영 놓친다
            return;
        }
        for ( size_t index = 0; voided.isArray() && index < voided.size(); ++index )
        {
            StringBuilder<constant::buffer::kMax64> rowName;
            rowName.appendFormat( "google voided purchase[%#]", index );
            const PropertyReadResult<GoogleVoidedPurchase> row = JSONFields::readExternal<GoogleVoidedPurchase>( voided.at( index ), rowName.view(), listIgnoredKey );
            if ( row._bValid == false )
            {
                outPage._bIncomplete = SW_TRUE; // 읽지 못한 줄을 지나치면 그 환불을 영영 놓친다
                continue;
            }
            const GoogleVoidedPurchase& entry      = row._value;
            const UnixMilliseconds      voidedTime = entry._voidedTime.has_value() ? UnixMilliseconds{ *entry._voidedTime } : now;
            if ( entry._voidedQuantity <= 0 )
            {
                addRefund( ReceiptRefundNotification::makeWholeOrder( getStoreName(), entry._orderID, voidedTime ) );
                continue;
            }
            // 같은 주문의 부분 환불은 따로 한 줄씩 온다. 취소 시각과 수로 서로 가른다.
            StringBuilder<constant::buffer::kMax64> refundID;
            refundID.appendFormat( "%#.%#", voidedTime.count(), entry._voidedQuantity );
            addRefund( ReceiptRefundNotification::makeUnits( getStoreName(), entry._orderID, refundID.view(), {}, entry._voidedQuantity, voidedTime ) );
        }
        outPage._nextPageToken = page._value._pagination._nextPageToken;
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

#include "GoogleReceiptValidator.cpp.gen.inl"
