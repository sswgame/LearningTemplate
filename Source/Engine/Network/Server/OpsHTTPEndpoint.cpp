#include "pch.h"

#include "Engine/Network/Server/OpsHTTPEndpoint.h"

#include "Core/Hash/SecureUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Network/HTTP/HTTP1MessageHead.h"
#include "Engine/Network/HTTP/SecureURL.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    namespace
    {
        struct OpsHTTPEndpointInternal
        {
            static constexpr string_view kMetricContentType = "text/plain; version=0.0.4; charset=utf-8";
            static constexpr string_view kTextContentType   = "text/plain; charset=utf-8";

            static void writeText( int32 status, string_view contentType, string_view body, HTTPServerResponse& outResponse )
            {
                outResponse._statusCode = status;
                outResponse._listHeader.resize( 2 );
                outResponse._listHeader[0]._name  = "Content-Type";
                outResponse._listHeader[0]._value = string( contentType );
                outResponse._listHeader[1]._name  = "Cache-Control";
                outResponse._listHeader[1]._value = "no-store";
                outResponse._bodyBytes.assign( reinterpret_cast<const uint8*>( body.data() ), reinterpret_cast<const uint8*>( body.data() ) + body.size() );
            }

            /** @brief 요청의 `Authorization: Bearer <토큰>` 이 @p bearerToken 과 같으면 true 입니다(값 비교는 길이에만 시간이 든다). */
            static bool hasBearerToken( const HTTPServerRequest& request, string_view bearerToken )
            {
                constexpr string_view   kScheme = "Bearer ";
                const HTTPHeader* const pHeader = request.findHeader( "Authorization" );
                if ( pHeader == nullptr )
                    return false;
                const string_view value = pHeader->_value;
                return value.size() > kScheme.size() && StringUtil::startsWith( value, kScheme, TextCase::IgnoreCase ) && SecureUtil::equalsConstantTime( value.substr( kScheme.size() ), bearerToken );
            }

            /**
             * @brief 루프백 바인드가 이 기계 이름이 아닌 `Host` 를 받았으면 true 입니다. 브라우저는 늘 Host 를 싣고, DNS 리바인딩은 공격자의 이름을 싣는다.
             * @details Host 가 없는 요청은 HTTP/1.0 뿐이다(HTTP/1.1 은 파서가 400 으로 거른다). 값의 문법도 파서가 이미 봤다.
             */
            static bool isMisdirected( const HTTPServerRequest& request, const NetAddress& bindAddress )
            {
                const HTTPHeader* const pHost = request.findHeader( "Host" );
                if ( bindAddress.isLoopback() == false || pHost == nullptr )
                    return false;
                HTTPAddress authority;
                return HTTPAddress::parseAuthority( pHost->_value, authority ) == false || TransportSecurity::isLocalHost( authority._host ) == false;
            }

            /** @brief 서버 설정입니다. 몸은 받지 않는다(GET 만 답한다 — 몸이 있으면 413). */
            static HTTPServerDesc makeServerConfig( const OpsHTTPEndpointDesc& settings )
            {
                HTTPServerDesc serverSettings;
                serverSettings._listenAddress       = settings._bindAddress;
                serverSettings._maxRequestHeadBytes = settings._maxRequestBytes;
                serverSettings._maxRequestBodyBytes = 0;
                serverSettings._requestTimeout      = settings._requestTimeout;
                serverSettings._dispatch            = HTTPServerDispatch::OnReceive;
                return serverSettings;
            }
        };
    } // namespace

    OpsHTTPEndpoint::OpsHTTPEndpoint( ClockReference clock )
        : _server{ clock }
        , _settings{}
        , _pMetricRegistry{}
        , _pHealthRegistry{}
    {
    }

    OpsHTTPEndpoint::~OpsHTTPEndpoint()
    {
        shutdown();
    }

    bool OpsHTTPEndpoint::initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const OpsHTTPEndpointDesc& settings,
                                      const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry )
    {
        if ( transport == nullptr )
            return false;
        if ( settings._bearerToken.empty() && isBindAllowedWithoutToken( settings._bindAddress ) == false )
        {
            SW_LOG_ERROR_ID( "OpsHTTPEndpoint.PublicBindNeedsToken", "Ops HTTP endpoint refuses to listen on %# without a bearer token - bind to loopback or a private address, or set the token", settings._bindAddress.toString().c_str() );
            return false;
        }
        _settings.set( settings );
        _pMetricRegistry.set( &metricRegistry );
        _pHealthRegistry.set( pHealthRegistry );
        if ( _server.initialize( std::move( transport ), transportSettings, OpsHTTPEndpointInternal::makeServerConfig( settings ),
                                 SW_DELEGATE_METHOD( HTTPRequestFunction, &OpsHTTPEndpoint::onRequest, this ) ) == false )
        {
            SW_LOG_ERROR_ID( "OpsHTTPEndpoint.OpsHTTPEndpointCould2", "Ops HTTP endpoint could not listen on %#", settings._bindAddress.toString().c_str() );
            shutdown();
            return false;
        }
        NetAddress listenAddress = settings._bindAddress;
        listenAddress._port      = _server.getListenPort(); // 포트 0(아무 포트)이면 실제로 받은 포트
        SW_LOG_INFO_ID( "OpsHTTPEndpoint.OpsHTTPEndpointListening", "Ops HTTP endpoint listening on %# (/metrics /healthz /readyz)", listenAddress.toString().c_str() );
        return true;
    }

    void OpsHTTPEndpoint::shutdown()
    {
        _server.shutdown();
        // 설정 · 레지스트리는 initialize 가 한 번 정한다 — 다시 시작할 수 있게 서버를 멈춘 뒤 비운다.
        _settings.reset();
        _pMetricRegistry.reset();
        _pHealthRegistry.reset();
    }

    uint16 OpsHTTPEndpoint::getListenPort() const
    {
        return _server.getListenPort();
    }

    void OpsHTTPEndpoint::respond( const HTTPServerRequest& request, const NetAddress& bindAddress, const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry,
                                   MonotonicNanoseconds now, const SecretText& bearerToken, HTTPServerResponse& outResponse )
    {
        using Internal = OpsHTTPEndpointInternal;
        if ( Internal::isMisdirected( request, bindAddress ) )
        {
            Internal::writeText( HTTPConstant::kStatusMisdirectedRequest, Internal::kTextContentType, "misdirected request\n", outResponse );
            return;
        }
        // 탐침(쿠버네티스 kubelet 은 비밀 머리를 실을 수 없다)은 상태 코드만 받는다. 지표와 준비 보고 본문은 토큰이 있어야 한다.
        const bool        bAuthorized = bearerToken.empty() || Internal::hasBearerToken( request, bearerToken.reveal() );
        const string_view target      = request._path;
        if ( request._method != HTTPMethod::Get )
        {
            Internal::writeText( HTTPConstant::kStatusMethodNotAllowed, Internal::kTextContentType, "only GET\n", outResponse );
            return;
        }

        const bool bHealthProbe = target == "/healthz" || target == "/readyz";
        if ( bAuthorized == false && bHealthProbe == false )
        {
            Internal::writeText( HTTPConstant::kStatusUnauthorized, Internal::kTextContentType, "unauthorized\n", outResponse );
            return;
        }
        if ( target == "/metrics" )
        {
            string body;
            metricRegistry.writePrometheusText( body );
            Internal::writeText( HTTPConstant::kStatusOk, Internal::kMetricContentType, body, outResponse );
            return;
        }
        if ( target == "/healthz" && pHealthRegistry != nullptr )
        {
            const bool bLive = pHealthRegistry->isLive( now );
            Internal::writeText( bLive ? HTTPConstant::kStatusOk : HTTPConstant::kStatusServiceUnavailable, Internal::kTextContentType, bLive ? "ok\n" : "stalled\n", outResponse );
            return;
        }
        if ( target == "/readyz" && pHealthRegistry != nullptr )
        {
            const bool bReady = pHealthRegistry->isReady( now );
            string     body   = bReady ? "ready\n" : "not ready\n";
            if ( bAuthorized )
            {
                body.clear();
                pHealthRegistry->writeReport( body, now ); // 서비스별 상태는 토큰이 있을 때만 보인다
            }
            Internal::writeText( bReady ? HTTPConstant::kStatusOk : HTTPConstant::kStatusServiceUnavailable, Internal::kTextContentType, body, outResponse );
            return;
        }
        Internal::writeText( HTTPConstant::kStatusNotFound, Internal::kTextContentType, "not found\n", outResponse );
    }

    int32 OpsHTTPEndpoint::makeResponse( string_view requestHead, const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry, MonotonicNanoseconds now,
                                         const SecretText& bearerToken, string& outResponse )
    {
        const OpsHTTPEndpointDesc settings{};
        const HTTPServerDesc      serverSettings = OpsHTTPEndpointInternal::makeServerConfig( settings );
        HTTPMessageParser         parser;
        parser.reset( HTTPMessageType::Request, serverSettings._maxRequestBodyBytes, serverSettings._maxRequestHeadBytes );
        (void)parser.append( reinterpret_cast<const uint8*>( requestHead.data() ), requestHead.size() );
        const StreamParseResult state = parser.append( reinterpret_cast<const uint8*>( HTTP1MessageHead::kHeadEnd.data() ), HTTP1MessageHead::kHeadEnd.size() );
        HTTPServerResponse      response;
        HTTPServerRequest       request;
        if ( state == StreamParseResult::Failed )
            response._statusCode = parser.getFailureStatus();
        else if ( state != StreamParseResult::Complete || parser.takeRequest( request ) == false )
            response._statusCode = HTTPConstant::kStatusBadRequest;
        else
            respond( request, settings._bindAddress, metricRegistry, pHealthRegistry, now, bearerToken, response );
        vector<uint8> bytes;
        if ( HTTPServerResponse::write( response, bytes ) == false )
        {
            response             = HTTPServerResponse{};
            response._statusCode = HTTPConstant::kStatusServerError;
            (void)HTTPServerResponse::write( response, bytes ); // 사용자 머리가 없어 늘 쓴다
        }
        outResponse.assign( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
        return response._statusCode;
    }

    void OpsHTTPEndpoint::onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
    {
        // 처리기는 `initialize` 가 레지스트리를 받은 뒤에만 불린다.
        respond( request, _settings->_bindAddress, *_pMetricRegistry.get(), _pHealthRegistry.get(), MonotonicClock::now(), _settings->_bearerToken, outResponse );
    }
} // namespace sw
