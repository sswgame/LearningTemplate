#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Apple/AppleReceiptValidator.h"

#include "Core/Base/Constants.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/ReflectionMacros.h"

// 애플 서명 본문(JWSTransactionDecodedPayload · ResponseBodyV2DecodedPayload)은 서명을 확인한 뒤 `JSONFields::readExternal` 로 읽는다. 쓰지 않는 클레임은 넘긴다.
// 번들 · 환경은 빈 글이면 대조에서 걸러진다. 칸 꼴이 틀린 본문은 애플이 서명했어도 읽지 않는다.
namespace sw
{
    /** @brief 서명한 거래(JWSTransactionDecodedPayload)에서 쓰는 클레임입니다. 시각은 유닉스 밀리초다. */
    REFLECT()
    struct AppleSignedTransaction
    {
        REFLECT_BODY();
        PROPERTY( Name = "transactionId" )
        string _transactionID{}; ///< 없으면 틀이 거절한다
        PROPERTY( Name = "appAccountToken" )
        string _buyerToken{}; ///< 클라이언트가 구매 때 찍은 값(`ReceiptBuyerToken`)
        PROPERTY( Name = "productId" )
        string _productID{}; ///< 거래 하나에 상품 하나다. 없으면 틀이 거절한다(환불이면 상관없다)
        PROPERTY( Name = "quantity" )
        int64 _quantity{ 0 }; ///< 애플 문서: 산 상품의 수
        PROPERTY( Name = "purchaseDate" )
        optional<int64> _purchaseTime{};
        PROPERTY( Name = "bundleId" )
        string _bundleID{};
        PROPERTY( Name = "environment" )
        string _environment{};
        PROPERTY( Name = "revocationDate" )
        optional<int64> _revocationTime{}; ///< 있으면 애플이 거둔 거래다
    };

    /** @brief 서버 알림(ResponseBodyV2DecodedPayload)의 `data` 입니다. */
    REFLECT()
    struct AppleNotificationData
    {
        REFLECT_BODY();
        PROPERTY( Name = "bundleId" )
        string _bundleID{};
        PROPERTY( Name = "environment" )
        string _environment{};
        PROPERTY( Name = "signedTransactionInfo" )
        string _signedTransaction{}; ///< 다시 서명을 확인한 뒤에야 읽는다
    };

    /** @brief 서버 알림의 클레임입니다. 요약 알림처럼 `data` 가 없는 것은 빈 칸으로 남아 대조에서 걸러진다. */
    REFLECT()
    struct AppleNotification
    {
        REFLECT_BODY();
        PROPERTY( Name = "notificationType" )
        string _notificationType{};
        PROPERTY( Name = "data" )
        AppleNotificationData _data{};
    };

    /** @brief 알림 기록 답(`notificationHistory` 는 줄마다 서명을 확인해 따로 읽는다)의 쪽 정보입니다. */
    REFLECT()
    struct AppleHistoryPage
    {
        REFLECT_BODY();
        PROPERTY( Name = "hasMore" )
        bool _bHasMore{ false };
        PROPERTY( Name = "paginationToken" )
        string _paginationToken{};
    };
} // namespace sw

namespace sw
{
    namespace
    {
        struct AppleReceiptValidatorInternal
        {
            static constexpr size_t      kMaxTransactionIDSize  = 20;
            static constexpr Duration    kAuthLifetime          = Duration::fromSeconds( 20 * constant::time::kSecondsPerMinute );
            static constexpr Duration    kAuthRefreshMargin     = Duration::fromSeconds( 5 * constant::time::kSecondsPerMinute );
            static constexpr const utf8* kEnvironmentProduction = "Production";
            static constexpr const utf8* kEnvironmentSandbox    = "Sandbox";
        };
    } // namespace
} // namespace sw

namespace sw
{
    AppleReceiptValidator::AppleReceiptValidator( AppleReceiptSettings settings, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient )
        : StoreReceiptValidator{
              settings._buyerRule, ReceiptPollWindow{ settings._historyPollInterval, settings._historyLookback, settings.getHistoryMaxAge() },
              pHTTPClient
    },
        _settings{ std::move( settings ) },
        _authorization{},
        _pSecurity{ pSecurity },
        _authExpires{}
    {
    }

    bool AppleReceiptValidator::isTransactionID( string_view text )
    {
        if ( text.empty() || text.size() > AppleReceiptValidatorInternal::kMaxTransactionIDSize )
            return false;
        for ( const utf8 character : text )
        {
            if ( character < '0' || character > '9' )
                return false;
        }
        return true;
    }

    string AppleReceiptValidator::makeTransactionURL( string_view transactionID ) const
    {
        StringBuilder<constant::buffer::kMax256> url;
        url.appendFormat( "%#/inApps/v1/transactions/%#", _settings._baseURL.str(), transactionID );
        return string( url.view() );
    }

    string AppleReceiptValidator::makeHistoryURL( string_view paginationToken ) const
    {
        StringBuilder<constant::buffer::kMax1024> url;
        url.appendFormat( "%#/inApps/v1/notifications/history", _settings._baseURL.str() );
        if ( paginationToken.empty() == false )
            url.appendFormat( "?paginationToken=%#", PercentUtil::encode( paginationToken ) );
        return string( url.view() );
    }

    optional<JWTVerified> AppleReceiptValidator::verifyJws( string_view compact, int64 unixSeconds ) const
    {
        JWTUnverified token;
        if ( token.parse( compact ) == false || token.getAlgorithm() != NetSignatureAlgorithm::EcdsaP256Sha256 )
            return nullopt;
        const bool   bMarkers = _settings._bRequireAppleMarkers == SW_TRUE;
        NetPublicKey leafKey;
        const bool   bChainOk = _pSecurity->verifyCertificateChain( token.getCertificateChain(), _settings._trustedRootsPem, unixSeconds,
                                                                  bMarkers ? string_view( AppleReceiptSettings::kLeafOid ) : string_view{},
                                                                  bMarkers ? string_view( AppleReceiptSettings::kIntermediateOid ) : string_view{}, leafKey );
        if ( bChainOk == false )
            return nullopt;
        // 애플 서명 거래에는 iss · aud · exp 가 없다 — 신뢰는 위에서 확인한 애플 루트 사슬의 리프 키에서 온다.
        return std::move( token ).verify( *_pSecurity, leafKey, JWTClaimRule::makeSignatureOnly() );
    }

    const HTTPHeader* AppleReceiptValidator::makeAuthorization( UnixMilliseconds now )
    {
        using Internal = AppleReceiptValidatorInternal;
        if ( _authorization._value.empty() == false && now + Internal::kAuthRefreshMargin < _authExpires )
            return &_authorization;
        const int64            issuedAtSec = now.toSeconds();
        const UnixMilliseconds expires     = now + Internal::kAuthLifetime;
        JSONWriter             writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( _settings._issuerID );
        writer.key( "iat" );
        writer.valueInt( issuedAtSec );
        writer.key( "exp" );
        writer.valueInt( expires.toSeconds() );
        writer.key( "aud" );
        writer.valueString( AppleReceiptSettings::kAudience );
        writer.key( "bid" );
        writer.valueString( _settings._bundleID );
        writer.endObject();
        const auto payload = writer.finish();
        string     token;
        const bool bSigned =
            payload.has_value() && JWTUtil::makeSigned( *_pSecurity, NetSignatureAlgorithm::EcdsaP256Sha256, _settings._keyID, *payload, _settings._privateKeyPem.reveal(), token );
        if ( bSigned == false )
        {
            SW_LOG_ERROR_ID( "AppleReceiptValidator.CouldNotSignApp", "Could not sign the App Store Server API token with the key '%#'", _settings._keyID.c_str() );
            _authorization = HTTPHeader{ "Authorization", "" }; // 빈 값이면 다음 요청이 다시 서명한다
            return nullptr;
        }
        _authorization = HTTPHeader::makeBearerAuthorization( token );
        StringUtil::wipeSecret( token );
        _authExpires = expires;
        return &_authorization;
    }

    expected<void> AppleReceiptValidator::readPayload( string_view payload, ReceiptQuery& outQuery ) const
    {
        if ( isTransactionID( payload ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "apple receipt must be the numeric transaction id" } );
        outQuery._transactionID = string( payload );
        return {};
    }

    expected<HTTPClientRequest> AppleReceiptValidator::makeHTTPRequest( const ReceiptCall& call, UnixMilliseconds now )
    {
        const bool          bRefundPage = call._kind == ReceiptCall::Kind::RefundPage;
        expected<SecureURL> url         = _settings._baseURL.parseSameOrigin( bRefundPage ? makeHistoryURL( call._pageToken ) : makeTransactionURL( call._query._transactionID ) );
        if ( url.has_value() == false )
            return unexpected( url.error() );
        const HTTPHeader* pAuthorization = makeAuthorization( now );
        if ( pAuthorization == nullptr )
            return unexpected( Error{ ErrorKind::ExternalFailure, "the App Store Server API token could not be signed" } ); // 틀이 보내지 않고 다시 시도로 끝낸다
        HTTPClientRequest request;
        request._url     = std::move( *url );
        request._timeout = _settings._requestTimeout;
        request._listHeader.push_back( *pAuthorization );
        request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
        if ( bRefundPage == false )
            return request;
        string     body;
        JSONWriter writer{ body };
        writer.beginObject();
        writer.key( "startDate" );
        writer.valueInt( getRefundWindow().getFrom().count() );
        writer.key( "endDate" );
        writer.valueInt( getRefundWindow().getTo().count() );
        writer.key( "notificationType" );
        writer.valueString( "REFUND" );
        writer.endObject();
        request._method = HTTPMethod::Post;
        request._bodyBytes.append( body );
        request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/json" } );
        return request;
    }

    void AppleReceiptValidator::parseOrder( const JSONValue& root, const ReceiptCall& call, UnixMilliseconds now, ReceiptOrderInfo& outInfo )
    {
        using Internal                         = AppleReceiptValidatorInternal;
        const JSONValue             signedInfo = root.get( "signedTransactionInfo" );
        const optional<JWTVerified> verified   = signedInfo.isString() ? verifyJws( signedInfo.asString(), now.toSeconds() ) : nullopt;
        if ( verified.has_value() == false )
        {
            // 영수증은 거래 id 뿐이고 이 글은 TLS 너머 애플이 준다 — 확인이 안 되면 루트 파일이나 중간 장비 탓이지 "그런 거래가 없다" 가 아니다. Invalid 면 결제한 사람의 영수증을 버린다.
            outInfo._status      = ReceiptStatus::Retry;
            outInfo._failureText = "the signed transaction does not verify against the Apple root";
            SW_LOG_ERROR_ID( "AppleReceiptValidator.SignedTransactionAppleDoes", "The signed transaction %# from Apple does not verify - check rootCertificateFile", call._query._transactionID.c_str() );
            return;
        }
        vector<string>                                   listIgnoredKey;
        const PropertyReadResult<AppleSignedTransaction> read = JSONFields::readExternal<AppleSignedTransaction>( verified->getClaims(), "apple signed transaction", listIgnoredKey );
        if ( read._bValid == false )
        {
            outInfo._status      = ReceiptStatus::Invalid; // 애플이 이런 꼴을 서명하지 않는다(오류는 JSONFields 가 키 이름과 함께 남겼다)
            outInfo._failureText = "the signed transaction has malformed fields";
            return;
        }
        const AppleSignedTransaction& transaction = read._value;
        outInfo._transactionID                    = transaction._transactionID;
        outInfo._storeBuyerID                     = transaction._buyerToken;
        outInfo._listItem.push_back( ReceiptLineItem{ transaction._productID, transaction._quantity } );
        if ( transaction._purchaseTime.has_value() )
            outInfo._purchaseTime = UnixMilliseconds{ *transaction._purchaseTime };
        if ( transaction._bundleID != _settings._bundleID )
        {
            outInfo._status      = ReceiptStatus::Invalid;
            outInfo._failureText = "the signed transaction belongs to another bundle";
            return;
        }
        if ( transaction._environment.empty() )
        {
            outInfo._status      = ReceiptStatus::Invalid; // 서명한 답이 환경을 말하지 않으면 운영 결제로 치지 않는다
            outInfo._failureText = "the signed transaction has no environment";
            return;
        }
        // 운영이라고 정확히 말한 것만 운영 결제다 — Sandbox 말고도 Xcode · LocalTesting 같은 테스트 환경이 있다(기억에 의존). 샌드박스 서버의 답은 모두 샌드박스다.
        outInfo._bSandbox = transaction._environment != Internal::kEnvironmentProduction || _settings._bSandboxServer == SW_TRUE ? SW_TRUE : SW_FALSE;
        if ( transaction._revocationTime.has_value() )
        {
            outInfo._status      = ReceiptStatus::Refunded;
            outInfo._failureText = "apple revoked this transaction";
            return;
        }
        outInfo._status = ReceiptStatus::Valid;
    }

    void AppleReceiptValidator::parseRefundPage( const JSONValue& root, UnixMilliseconds now, ReceiptRefundPage& outPage )
    {
        using Internal                  = AppleReceiptValidatorInternal;
        const utf8*     pOurEnvironment = _settings._bSandboxServer == SW_TRUE ? Internal::kEnvironmentSandbox : Internal::kEnvironmentProduction;
        const JSONValue history         = root.get( "notificationHistory" );
        for ( size_t index = 0; history.isArray() && index < history.size(); ++index )
        {
            const JSONValue             signedPayload = history.at( index ).get( "signedPayload" );
            const optional<JWTVerified> notification  = signedPayload.isString() ? verifyJws( signedPayload.asString(), now.toSeconds() ) : nullopt;
            if ( notification.has_value() == false )
            {
                outPage._bIncomplete = SW_TRUE; // 읽지 못한 알림이 환불일 수 있다 — 구간을 옮기지 않는다
                SW_LOG_ERROR_ID( "AppleReceiptValidator.AppleNotificationDoesNot", "An Apple notification does not verify against the Apple root - the next poll reads it again" );
                continue;
            }
            vector<string>                              listIgnoredKey;
            const PropertyReadResult<AppleNotification> notificationRead = JSONFields::readExternal<AppleNotification>( notification->getClaims(), "apple notification", listIgnoredKey );
            const AppleNotification&                    claims           = notificationRead._value;
            const bool                                  bOurRefund       = notificationRead._bValid && claims._notificationType == "REFUND" && claims._data._bundleID == _settings._bundleID && claims._data._environment == pOurEnvironment &&
                                    claims._data._signedTransaction.empty() == false;
            if ( bOurRefund == false )
                continue;
            const optional<JWTVerified> transaction = verifyJws( claims._data._signedTransaction, now.toSeconds() );
            if ( transaction.has_value() == false )
            {
                outPage._bIncomplete = SW_TRUE;
                SW_LOG_ERROR_ID( "AppleReceiptValidator.AppleRefundTransactionDoesNot", "The transaction of an Apple refund notification does not verify - the next poll reads it again" );
                continue;
            }
            const PropertyReadResult<AppleSignedTransaction> transactionRead     = JSONFields::readExternal<AppleSignedTransaction>( transaction->getClaims(), "apple refunded transaction", listIgnoredKey );
            const AppleSignedTransaction&                    refundedTransaction = transactionRead._value;
            const bool                                       bOurTransaction     = transactionRead._bValid && isTransactionID( refundedTransaction._transactionID ) && refundedTransaction._bundleID == _settings._bundleID;
            if ( bOurTransaction == false ) // 지급 때의 거래 id 는 늘 숫자 글이다 — 다른 모양 · 다른 앱은 깨진 줄이다
                continue;
            const UnixMilliseconds refunded = refundedTransaction._revocationTime.has_value() ? UnixMilliseconds{ *refundedTransaction._revocationTime } : now;
            addRefund( ReceiptRefundNotification::makeWholeOrder( getStoreName(), refundedTransaction._transactionID, refunded ) ); // 애플 환불은 거래 전체다
        }
        vector<string>                             listIgnoredKey;
        const PropertyReadResult<AppleHistoryPage> page            = JSONFields::readExternal<AppleHistoryPage>( root, "apple notification history", listIgnoredKey, { "notificationHistory" } );
        const bool                                 bCannotContinue = page._value._bHasMore && page._value._paginationToken.empty();
        if ( page._bValid == false || bCannotContinue )
        {
            outPage._bIncomplete = SW_TRUE; // 쪽이 더 있다는데 이을 수 없다
            return;
        }
        if ( page._value._bHasMore )
            outPage._nextPageToken = page._value._paginationToken;
    }

    void AppleReceiptValidator::onCredentialRejected( const HTTPClientResponse& response )
    {
        _authorization = HTTPHeader{}; // 우리 토큰이 거절됐다 — 다음 요청이 새로 만든다(옮겨 넣기가 앞 값을 지운다)
        SW_LOG_ERROR_ID( "AppleReceiptValidator.AppleRejectedAppStore", "Apple rejected the App Store Server API token (status %#, issuer '%#', key '%#') - check issuerId, keyId and the signing key", response.getStatusCode(), _settings._issuerID.c_str(),
                         _settings._keyID.c_str() );
    }
} // namespace sw

#include "AppleReceiptValidator.cpp.gen.inl"
