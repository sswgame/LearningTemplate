#include "pch.h"

#include "GameFramework/Kits/Feature/Online/LiveOps/Server/Push/Provider/FCM/FCMPushProvider.h"

#include "Core/Foundation/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONWriter.h"

#include "GameFramework/Kits/Feature/Online/LiveOps/Server/Push/PushPayloadUtil.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/URLTextUtil.h"
#include "GameFramework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    namespace
    {
        struct FCMPushProviderInternal
        {
            static constexpr int64 kQuotaMinimumRetryMs = constant::time::kSecondsPerMinute * constant::time::kMillisecondsPerSecond;

            /** @brief FCM v1 오류 몸의 `error.details[].errorCode`(`FcmError`)입니다. 없거나 JSON 이 아니면 빈 글이다 — 몸의 아무 자리의 글자를 찾지 않는다. */
            static string findErrorCode( string_view body )
            {
                if ( body.empty() )
                    return string{};
                JSONDocument document{ NameCase::CaseSensitive };
                if ( document.parse( body, "fcm.error" ) == false )
                    return string{};
                const JSONValue listDetail = document.getRoot().get( "error" ).get( "details" );
                if ( listDetail.isArray() == false )
                    return string{};
                for ( size_t index = 0; index < listDetail.size(); ++index )
                {
                    const JSONValue detail = listDetail.at( index );
                    if ( detail.has( "errorCode" ) )
                        return detail.get( "errorCode" ).asString();
                }
                return string{};
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    FCMPushProvider::FCMPushProvider( FCMPushSettings settings, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient )
        : _tokenSource{ std::move( settings._credentials ), FCMPushSettings::kScope, pSecurity, pHTTPClient, settings._requestTimeoutMs }
        , _sendURL{}
        , _listWaiting{}
        , _resultBuffer{}
        , _mapRequestToDelivery{}
        , _pHTTPClient{ pHTTPClient }
        , _requestTimeoutMs{ settings._requestTimeoutMs }
    {
        expected<SecureURL> sendURL = makeSendURL( settings._sendBaseURL, _tokenSource.getProjectID() ); // 자격은 위에서 토큰 소스로 옮겼다
        if ( sendURL.has_value() )
            _sendURL = std::move( *sendURL );
        else
            SW_LOG_ERROR_ID( "FcmPushProvider.SendURLLeavesBaseURL", "FCM deliveries will be rejected: %# (%#)", sendURL.error().message(), sendURL.error().detail() );
    }

    FCMPushProvider::~FCMPushProvider() = default;

    expected<SecureURL> FCMPushProvider::makeSendURL( const SecureURL& sendBaseURL, string_view projectID )
    {
        StringBuilder<constant::buffer::kMax256> url;
        url.appendFormat( "%#/v1/projects/%#/messages:send", sendBaseURL.str(), projectID );
        return sendBaseURL.parseSameOrigin( url.view() );
    }

    bool FCMPushProvider::isValidTopic( string_view topic )
    {
        return URLTextUtil::isSafeText( topic, "-_.~%" );
    }

    string FCMPushProvider::makeMessageJSON( string_view token, string_view topic, const PushNotificationMessage& message )
    {
        const int32 argumentCount = message.countArguments();
        const bool  bHasAlert     = message.hasAlert();
        const bool  bHasData      = bHasAlert || message._deepLink.empty() == false || argumentCount > 0;
        string      json;
        JSONWriter  writer{ json };
        writer.beginObject();
        writer.key( "message" );
        writer.beginObject();
        PushPayloadUtil::writeOptionalText( writer, "token", token );
        PushPayloadUtil::writeOptionalText( writer, "topic", topic );
        if ( bHasData )
        {
            writer.key( "data" );
            writer.beginObject();
            PushPayloadUtil::writeAppData( writer, message, argumentCount );
            writer.endObject();
        }
        if ( bHasAlert )
        {
            writer.key( "android" );
            writer.beginObject();
            writer.key( "notification" );
            writer.beginObject();
            PushPayloadUtil::writeOptionalText( writer, "title_loc_key", message._titleKey );
            PushPayloadUtil::writeOptionalText( writer, "body_loc_key", message._bodyKey );
            PushPayloadUtil::writeArguments( writer, "body_loc_args", message, argumentCount );
            writer.endObject();
            writer.endObject();

            writer.key( "apns" );
            writer.beginObject();
            writer.key( "payload" );
            writer.beginObject();
            writer.key( "aps" );
            writer.beginObject();
            PushPayloadUtil::writeAlert( writer, message, argumentCount );
            writer.endObject();
            writer.endObject();
            writer.endObject();
        }
        writer.endObject();
        writer.endObject();
        return json;
    }

    PushDeliveryStatus FCMPushProvider::mapStatus( const HTTPClientResponse& response )
    {
        const HTTPResponseKind kind = response.getKind();
        if ( kind == HTTPResponseKind::Success )
            return PushDeliveryStatus::Delivered;
        // 기기를 지우는 것은 FCM 이 토큰이 죽었다고 밝힌 때(`errorCode == "UNREGISTERED"`)뿐이다 — 404 만으로 지우면 끝점 · 프로젝트 설정이 틀린 한 번에 등록이 모두 지워진다(감사 O-15).
        if ( kind != HTTPResponseKind::TransportFailed && FCMPushProviderInternal::findErrorCode( response.getBodyText() ) == "UNREGISTERED" )
            return PushDeliveryStatus::InvalidToken;
        if ( kind == HTTPResponseKind::RateLimited )
            return PushDeliveryStatus::RateLimited;
        return response.isTransientFailure() ? PushDeliveryStatus::Transient : PushDeliveryStatus::Rejected; // 401 · 403 과 그 밖의 4xx 는 다시 보내지 않는다
    }

    int64 FCMPushProvider::computeRetryAfterMs( const HTTPClientResponse& response, UnixMilliseconds nowMs )
    {
        const int64 retryAfterMs = response.getRetryAfterMs( nowMs );
        if ( retryAfterMs > 0 )
            return retryAfterMs;
        return response.getKind() == HTTPResponseKind::RateLimited ? FCMPushProviderInternal::kQuotaMinimumRetryMs : 0;
    }

    void FCMPushProvider::send( uint64 deliveryID, const string& deviceToken, const string& locale, const PushNotificationMessage& message, UnixMilliseconds nowMs )
    {
        (void)locale; // 문구는 현지화 키라 기기가 푼다
        queueSend( deliveryID, makeMessageJSON( deviceToken, {}, message ), nowMs );
    }

    void FCMPushProvider::sendToTopic( uint64 deliveryID, string_view topic, const PushNotificationMessage& message, UnixMilliseconds nowMs )
    {
        if ( isValidTopic( topic ) == false )
        {
            SW_LOG_WARNING_ID( "FcmPushProvider.FCMTopicNotValid", "FCM topic '%#' is not a valid topic name", string( topic ).c_str() );
            complete( deliveryID, PushDeliveryStatus::Rejected );
            return;
        }
        queueSend( deliveryID, makeMessageJSON( {}, topic, message ), nowMs );
    }

    void FCMPushProvider::queueSend( uint64 deliveryID, string&& bodyJSON, UnixMilliseconds nowMs )
    {
        SecretBuffer bodyBytes;
        bodyBytes.append( bodyJSON );
        StringUtil::wipeSecret( bodyJSON );  // 기기 토큰이 든 글 — 지우는 버퍼로 옮긴 뒤 지운다
        const UnixMilliseconds now{ nowMs }; // 서버 루프의 nowMs 는 유닉스 밀리초다 — 서명 토큰의 iat · exp 가 된다
        if ( _tokenSource.hasValidToken( now ) )
        {
            submitSend( deliveryID, bodyBytes, nowMs );
            return;
        }
        Waiting& waiting    = _listWaiting.emplace_back();
        waiting._deliveryID = deliveryID;
        waiting._bodyBytes  = std::move( bodyBytes );
        if ( _tokenSource.request( now ) == false )
            flushWaiting( ServiceAccountTokenSource::ResponseResult::Rejected, nowMs ); // 서명하지 못했다 — 키가 틀렸다
    }

    void FCMPushProvider::submitSend( uint64 deliveryID, const SecretBuffer& bodyBytes, UnixMilliseconds /*nowMs*/ )
    {
        if ( _sendURL.empty() )
        {
            complete( deliveryID, PushDeliveryStatus::Rejected ); // 보낼 주소가 기반 주소를 벗어났다(생성 때 오류 로그). 다른 출처로 토큰을 보내지 않는다
            return;
        }
        HTTPClientRequest request;
        request._method    = HTTPMethod::Post;
        request._url       = _sendURL;
        request._timeoutMs = _requestTimeoutMs;
        request._bodyBytes.assign( bodyBytes.data(), bodyBytes.size() );
        request._listHeader.push_back( HTTPHeader::makeBearerAuthorization( _tokenSource.getToken() ) );
        request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/json" } );
        _mapRequestToDelivery[_pHTTPClient->submitRequest( request )] = deliveryID;
    }

    void FCMPushProvider::flushWaiting( ServiceAccountTokenSource::ResponseResult serviceResult, UnixMilliseconds nowMs )
    {
        vector<Waiting> listWaiting;
        listWaiting.swap( _listWaiting );
        for ( const Waiting& waiting : listWaiting )
        {
            if ( serviceResult == ServiceAccountTokenSource::ResponseResult::Granted )
                submitSend( waiting._deliveryID, waiting._bodyBytes, nowMs );
            else
                complete( waiting._deliveryID, serviceResult == ServiceAccountTokenSource::ResponseResult::Retryable ? PushDeliveryStatus::Transient : PushDeliveryStatus::Rejected );
        }
    }

    void FCMPushProvider::finishSend( uint64 deliveryID, const HTTPClientResponse& response, UnixMilliseconds nowMs )
    {
        if ( response.getKind() == HTTPResponseKind::Denied )
        {
            // 토큰이 거절됐다 — 버려서 다음 배달이 새로 받게 한다.
            _tokenSource.invalidate();
            SW_LOG_WARNING_ID( "FcmPushProvider.FCMRejectedAccessToken", "FCM rejected the access token (status %#) - it will be requested again", response.getStatusCode() );
        }
        complete( deliveryID, mapStatus( response ), computeRetryAfterMs( response, nowMs ) );
    }

    void FCMPushProvider::complete( uint64 deliveryID, PushDeliveryStatus status, int64 retryAfterMs )
    {
        _resultBuffer.push( PushDeliveryResult{ deliveryID, retryAfterMs, status } );
    }

    void FCMPushProvider::update( UnixMilliseconds nowMs )
    {
        _pHTTPClient->update();
        vector<HTTPClientResponse> listResponse;
        (void)_pHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            const ServiceAccountTokenSource::ResponseResult serviceResult = _tokenSource.handleResponse( response, nowMs );
            if ( serviceResult != ServiceAccountTokenSource::ResponseResult::None )
            {
                flushWaiting( serviceResult, nowMs );
                continue;
            }
            const auto requestIt = _mapRequestToDelivery.find( response._requestID );
            if ( requestIt == _mapRequestToDelivery.end() )
                continue;
            const uint64 deliveryID = requestIt->second;
            _mapRequestToDelivery.erase( requestIt );
            finishSend( deliveryID, response, nowMs );
        }
    }

    int32 FCMPushProvider::pollResults( vector<PushDeliveryResult>& outListResult )
    {
        const int32 count = static_cast<int32>( _resultBuffer.getCount() );
        _resultBuffer.moveAllTo( outListResult );
        return count;
    }
} // namespace sw
