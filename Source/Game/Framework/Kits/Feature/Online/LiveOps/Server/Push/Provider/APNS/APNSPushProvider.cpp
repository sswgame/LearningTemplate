#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/APNS/APNSPushProvider.h"

#include "Core/Base/Constants.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushPayloadUtil.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct APNSPushProviderInternal
        {
            static constexpr size_t      kMaxDeviceTokenSize = 200;
            static constexpr const utf8* kPushTypeAlert      = "alert";
            static constexpr const utf8* kPushTypeBackground = "background";
            static constexpr const utf8* kBackgroundPriority = "5"; ///< 조용한 알림은 우선순위 5 여야 한다(APNs 규칙)
            static constexpr Duration    kServerErrorRetry   = Duration::fromSeconds( 15 * constant::time::kSecondsPerMinute );
            static constexpr Duration    kTokenSignFailed    = Duration::fromMilliseconds( -1 ); ///< `ensureProviderToken` 이 서명하지 못했다(키가 틀림)
        };
    } // namespace
} // namespace sw

namespace sw
{
    APNSPushProvider::APNSPushProvider( APNSPushSettings settings, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient )
        : _settings{ std::move( settings ) }
        , _providerToken{}
        , _deviceURLPrefix{}
        , _resultBuffer{}
        , _mapRequestToDelivery{}
        , _pSecurity{ pSecurity }
        , _pHTTPClient{ pHTTPClient }
        , _tokenIssued{ 0 }
    {
        SW_ASSERT( _settings._tokenRefreshMin > Duration::zero() ); // 제공자 파일의 필수 키다 — 0 이면 403 마다 곧바로 다시 서명한다
        StringBuilder<constant::buffer::kMax256> prefix;
        prefix.appendFormat( "%#/3/device/", _settings._baseURL.str() );
        _deviceURLPrefix = string( prefix.view() );
    }

    APNSPushProvider::~APNSPushProvider() = default; // 키는 _settings 의 SecretText 가 지운다

    bool APNSPushProvider::isValidDeviceToken( string_view token )
    {
        if ( token.empty() || token.size() > APNSPushProviderInternal::kMaxDeviceTokenSize )
            return false;
        for ( const utf8 character : token )
        {
            const bool bHex = ( '0' <= character && character <= '9' ) || ( 'a' <= character && character <= 'f' ) || ( 'A' <= character && character <= 'F' );
            if ( bHex == false )
                return false;
        }
        return true;
    }

    string APNSPushProvider::makePayloadJSON( const PushNotificationMessage& message )
    {
        const int32 argumentCount = message.countArguments();
        string      json;
        JSONWriter  writer{ json };
        writer.beginObject();
        writer.key( "aps" );
        writer.beginObject();
        if ( message.hasAlert() )
        {
            PushPayloadUtil::writeAlert( writer, message, argumentCount );
        }
        else
        {
            writer.key( "content-available" ); // 조용한 알림 — 앱이 깨어나 스스로 갱신한다
            writer.valueInt( 1 );
        }
        writer.endObject();
        PushPayloadUtil::writeAppData( writer, message, argumentCount );
        writer.endObject();
        return json;
    }

    PushDeliveryStatus APNSPushProvider::mapStatus( const HTTPClientResponse& response )
    {
        const HTTPResponseKind kind = response.getKind();
        if ( kind == HTTPResponseKind::Success )
            return PushDeliveryStatus::Delivered;
        if ( kind == HTTPResponseKind::Gone )
            return PushDeliveryStatus::InvalidToken;
        if ( kind == HTTPResponseKind::RateLimited )
            return PushDeliveryStatus::RateLimited;
        return response.isTransientFailure() ? PushDeliveryStatus::Transient : PushDeliveryStatus::Rejected; // 403(제공자 토큰)과 그 밖의 4xx 는 다시 보내지 않는다
    }

    Duration APNSPushProvider::computeRetryAfter( const HTTPClientResponse& response, UnixMilliseconds now )
    {
        const Duration retryAfter = response.getRetryAfter( now );
        if ( retryAfter > Duration::zero() )
            return retryAfter;
        return response.getKind() == HTTPResponseKind::ServerError ? APNSPushProviderInternal::kServerErrorRetry : Duration::zero();
    }

    Duration APNSPushProvider::ensureProviderToken( UnixMilliseconds now )
    {
        using Internal             = APNSPushProviderInternal;
        const Duration sinceIssued = now - _tokenIssued;
        if ( _providerToken.empty() == false && sinceIssued < kTokenRefresh )
            return Duration::zero();
        if ( _tokenIssued != UnixMilliseconds{} && sinceIssued < _settings._tokenRefreshMin ) // 403 으로 버린 직후다 — 잦은 갱신은 429 로 막힌다
            return _settings._tokenRefreshMin - sinceIssued;
        JSONWriter writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( _settings._teamID );
        writer.key( "iat" );
        writer.valueInt( now.toSeconds() );
        writer.endObject();
        const auto payload = writer.finish();
        string     token;
        const bool bSigned = payload.has_value() &&
                             JWTUtil::makeSigned( *_pSecurity, NetSignatureAlgorithm::EcdsaP256Sha256, _settings._keyID, *payload, _settings._privateKeyPem.reveal(), token );
        if ( bSigned == false )
        {
            SW_LOG_ERROR_ID( "ApnsPushProvider.CouldNotSignAPNs", "Could not sign the APNs provider token with the key '%#' - check the authentication key", _settings._keyID.c_str() );
            return Internal::kTokenSignFailed;
        }
        _providerToken = std::move( token );
        _tokenIssued   = now;
        return Duration::zero();
    }

    void APNSPushProvider::send( uint64 deliveryID, const string& deviceToken, const string& locale, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        using Internal = APNSPushProviderInternal;
        (void)locale; // 문구는 현지화 키라 기기가 푼다
        if ( isValidDeviceToken( deviceToken ) == false )
        {
            complete( deliveryID, PushDeliveryStatus::InvalidToken ); // 경로에 넣을 수 없는 토큰이다 — 보내지 않는다
            return;
        }
        const Duration refreshWait = ensureProviderToken( now );
        if ( refreshWait != Duration::zero() )
        {
            if ( refreshWait > Duration::zero() )
                complete( deliveryID, PushDeliveryStatus::RateLimited, refreshWait ); // 다시 서명할 수 있을 때 발송기가 다시 보낸다
            else
                complete( deliveryID, PushDeliveryStatus::Rejected );
            return;
        }
        StringBuilder<constant::buffer::kMax512> url;
        url.appendFormat( "%#%#", _deviceURLPrefix, deviceToken );
        expected<SecureURL> sameOrigin = _settings._baseURL.parseSameOrigin( url.view() );
        if ( sameOrigin.has_value() == false )
        {
            // 토큰 모양은 위에서 걸렀으니 설정의 기반 주소 탓이다. 제공자 토큰을 다른 출처로 보내지 않는다.
            SW_LOG_ERROR_ID( "ApnsPushProvider.RequestLeavesBaseURL", "The APNs request was not sent: %# (%#)", sameOrigin.error().message(), sameOrigin.error().detail() );
            complete( deliveryID, PushDeliveryStatus::Rejected );
            return;
        }
        const bool        bAlert = message.hasAlert();
        HTTPClientRequest request;
        request._method       = HTTPMethod::Post;
        request._url          = std::move( *sameOrigin );
        request._timeout      = _settings._requestTimeout;
        request._protocolMode = HTTPProtocolMode::RequireHTTP2; // APNs 는 HTTP/2 끝점뿐이다. `h2` 가 협상되지 않은 연결로는 제공자 토큰을 보내지 않는다
        request._bodyBytes.append( makePayloadJSON( message ) );
        request._listHeader.push_back( HTTPHeader::makeBearerAuthorization( _providerToken ) ); // 방식 이름은 대소문자를 가리지 않는다(RFC 9110 11.1). HTTP/2 가 머리 이름을 소문자로 쓴다
        request._listHeader.push_back( HTTPHeader{ "apns-topic", _settings._topic } );
        request._listHeader.push_back( HTTPHeader{ "apns-push-type", bAlert ? Internal::kPushTypeAlert : Internal::kPushTypeBackground } );
        if ( bAlert == false )
            request._listHeader.push_back( HTTPHeader{ "apns-priority", Internal::kBackgroundPriority } );
        _mapRequestToDelivery[_pHTTPClient->submitRequest( request )] = deliveryID;
    }

    void APNSPushProvider::finishSend( uint64 deliveryID, const HTTPClientResponse& response, UnixMilliseconds now )
    {
        if ( response.getKind() == HTTPResponseKind::Denied )
        {
            // 제공자 토큰이 거절됐다(만료 · 서명 불일치) — 버려서 다음 배달이 새로 서명하게 한다.
            _providerToken.clear();
            SW_LOG_WARNING_ID( "ApnsPushProvider.APNsRejectedProviderToken", "APNs rejected the provider token (status %#) - it will be signed again after the minimum interval", response.getStatusCode() );
        }
        complete( deliveryID, mapStatus( response ), computeRetryAfter( response, now ) );
    }

    void APNSPushProvider::complete( uint64 deliveryID, PushDeliveryStatus status, Duration retryAfter )
    {
        _resultBuffer.push( PushDeliveryResult{ deliveryID, retryAfter, status } );
    }

    void APNSPushProvider::update( UnixMilliseconds now )
    {
        (void)now;
        _pHTTPClient->update();
        vector<HTTPClientResponse> listResponse;
        (void)_pHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            const auto requestIt = _mapRequestToDelivery.find( response._requestID );
            if ( requestIt == _mapRequestToDelivery.end() )
                continue;
            const uint64 deliveryID = requestIt->second;
            _mapRequestToDelivery.erase( requestIt );
            finishSend( deliveryID, response, now );
        }
    }

    int32 APNSPushProvider::pollResults( vector<PushDeliveryResult>& outListResult )
    {
        const int32 count = static_cast<int32>( _resultBuffer.getCount() );
        _resultBuffer.moveAllTo( outListResult );
        return count;
    }
} // namespace sw
