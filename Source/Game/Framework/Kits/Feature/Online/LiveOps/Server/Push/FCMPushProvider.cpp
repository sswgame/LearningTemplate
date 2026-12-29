#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/FCMPushProvider.h"

#include "Core/Base/Constants.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushPayloadUtil.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/URLTextUtil.h"

namespace sw
{
    namespace
    {
        struct FCMPushProviderInternal
        {
            static constexpr Duration kQuotaMinimumRetry = Duration::fromSeconds( constant::time::kSecondsPerMinute );

            /** @brief FCM v1 오류 몸의 `error.details[].errorCode`(`FcmError`)입니다. 없거나 JSON 이 아니면 빈 글이다 — 몸의 아무 자리의 글자를 찾지 않는다. */
            static string findErrorCode( string_view body )
            {
                if ( body.empty() )
                    return string{};
                JSONDocument document{ TextCase::Exact };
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

            /** @brief 메시지 본문(JSON)입니다. @p token 과 @p topic 중 하나만 채웁니다. 테스트가 봅니다. */
            static string makeMessageJSON( string_view token, string_view topic, const PushNotificationMessage& message )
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
        };
    } // namespace

    FCMPushProvider::FCMPushProvider( FCMPushSettings settings, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient )
        : _tokenSource{ std::move( settings._credentials ), FCMPushSettings::kScope, pSecurity, pHTTPClient, settings._requestTimeout }
        , _sendURL{ std::move( settings._sendURL ) }
        , _listWaiting{}
        , _pHTTPClient{ pHTTPClient }
        , _requestTimeout{ settings._requestTimeout }
    {
        SW_ASSERT( _sendURL.empty() == false ); // 필수 칸이다 — 기동이 `makeSendURL` 로 검사해 채운다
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

    PushDeliveryStatus FCMPushProvider::mapStatus( const HTTPClientResponse& response )
    {
        // 기기를 지우는 것은 FCM 이 토큰이 죽었다고 밝힌 때(`errorCode == "UNREGISTERED"`)뿐이다 — 404 만으로 지우면 끝점 · 프로젝트 설정이 틀린 한 번에 등록이 모두 지워진다(감사 O-15).
        // 401 · 403 과 그 밖의 4xx 는 다시 보내지 않는다.
        const HTTPResponseType type       = response.getType();
        const bool             bAnswered  = type != HTTPResponseType::Success && type != HTTPResponseType::TransportFailed; // 오류 몸이 있을 수 있는 응답만 해석한다
        const bool             bTokenGone = bAnswered && FCMPushProviderInternal::findErrorCode( response.getBodyText() ) == "UNREGISTERED";
        return PushPayloadUtil::mapDeliveryStatus( response, bTokenGone );
    }

    Duration FCMPushProvider::computeRetryAfter( const HTTPClientResponse& response, UnixMilliseconds now )
    {
        return PushPayloadUtil::computeRetryAfter( response, now, HTTPResponseType::RateLimited, FCMPushProviderInternal::kQuotaMinimumRetry );
    }

    void FCMPushProvider::send( uint64 deliveryID, const string& deviceToken, const string& /*locale*/, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        // 문구는 현지화 키라 기기가 푼다
        queueSend( deliveryID, FCMPushProviderInternal::makeMessageJSON( deviceToken, {}, message ), now );
    }

    void FCMPushProvider::sendToTopic( uint64 deliveryID, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        if ( isValidTopic( topic ) == false )
        {
            SW_LOG_WARNING_ID( "FcmPushProvider.FCMTopicNotValid", "FCM topic '%#' is not a valid topic name", string( topic ).c_str() );
            _deliveryQueue.complete( deliveryID, PushDeliveryStatus::Rejected );
            return;
        }
        queueSend( deliveryID, FCMPushProviderInternal::makeMessageJSON( {}, topic, message ), now );
    }

    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): 기기 토큰이 든 글을 받아 그 버퍼를 지운다. 값으로 받으면 왼값을 넘긴 호출자의 사본이 지워지지 않고 남는다
    void FCMPushProvider::queueSend( uint64 deliveryID, string&& bodyJSON, UnixMilliseconds now )
    {
        SecretBuffer bodyBytes;
        bodyBytes.append( bodyJSON );
        StringUtil::wipeSecret( bodyJSON ); // 기기 토큰이 든 글 — 지우는 버퍼로 옮긴 뒤 지운다
        if ( _tokenSource.hasValidToken( now ) )
        {
            submitSend( deliveryID, bodyBytes );
            return;
        }
        Waiting& waiting    = _listWaiting.emplace_back();
        waiting._deliveryID = deliveryID;
        waiting._bodyBytes  = std::move( bodyBytes );
        if ( _tokenSource.request( now ) == false )
            flushWaiting( ServiceAccountTokenSource::ResponseResult::Rejected ); // 서명하지 못했다 — 키가 틀렸다
    }

    void FCMPushProvider::submitSend( uint64 deliveryID, const SecretBuffer& bodyBytes )
    {
        HTTPClientRequest request;
        request._method  = HTTPMethod::Post;
        request._url     = _sendURL;
        request._timeout = _requestTimeout;
        request._bodyBytes.assign( bodyBytes.data(), bodyBytes.size() );
        request._listHeader.push_back( HTTPHeader::makeBearerAuthorization( _tokenSource.getToken() ) );
        request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/json" } );
        _deliveryQueue.trackRequest( _pHTTPClient->submitRequest( request ), deliveryID );
    }

    void FCMPushProvider::flushWaiting( ServiceAccountTokenSource::ResponseResult serviceResult )
    {
        vector<Waiting> listWaiting;
        listWaiting.swap( _listWaiting );
        for ( const Waiting& waiting : listWaiting )
        {
            if ( serviceResult == ServiceAccountTokenSource::ResponseResult::Granted )
                submitSend( waiting._deliveryID, waiting._bodyBytes );
            else
                _deliveryQueue.complete( waiting._deliveryID, serviceResult == ServiceAccountTokenSource::ResponseResult::Retryable ? PushDeliveryStatus::Transient : PushDeliveryStatus::Rejected );
        }
    }

    void FCMPushProvider::finishSend( uint64 deliveryID, const HTTPClientResponse& response, UnixMilliseconds now )
    {
        if ( response.getType() == HTTPResponseType::Denied )
        {
            // 토큰이 거절됐다 — 버려서 다음 배달이 새로 받게 한다.
            _tokenSource.invalidate();
            SW_LOG_WARNING_ID( "FcmPushProvider.FCMRejectedAccessToken", "FCM rejected the access token (status %#) - it will be requested again", response.getStatusCode() );
        }
        _deliveryQueue.complete( deliveryID, mapStatus( response ), computeRetryAfter( response, now ) );
    }

    void FCMPushProvider::update( UnixMilliseconds now )
    {
        _pHTTPClient->update();
        vector<HTTPClientResponse> listResponse;
        (void)_pHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            const ServiceAccountTokenSource::ResponseResult serviceResult = _tokenSource.handleResponse( response, now );
            if ( serviceResult != ServiceAccountTokenSource::ResponseResult::None )
            {
                flushWaiting( serviceResult );
                continue;
            }
            const optional<uint64> deliveryID = _deliveryQueue.takeDelivery( response._requestID );
            if ( deliveryID.has_value() )
                finishSend( *deliveryID, response, now );
        }
    }
} // namespace sw
