/**
 * @file OwnedHTTPClient.h
 * @brief 외부 서비스 제공자 하나가 쓰는 HTTP 클라이언트 묶음입니다. 플랫폼 전송을 띄운 클라이언트(HTTP/1.1 `HTTPClient` · HTTP/2 `HTTP2Client`)와, 그 클라이언트가 빌려 쓰는 호스트별 클라이언트 TLS 컨텍스트를 함께 소유합니다.
 * @details 제공자(외부 로그인, 푸시, 영수증)는 응답을 자기만 회수하므로 제공자마다 하나를 둡니다. TLS 컨텍스트는 클라이언트보다 오래 살아야 해서 한 객체에 담고 선언 순서로 소멸을 맞춥니다.
 *          두 프로토콜의 소유 · TLS 등록 규칙은 이 템플릿 하나이고, 다른 것은 클라이언트 형식의 `kALPNProtocol` 뿐이다. ALPN 을 협상하는 프로토콜(h2)은 평문 주소를 거절하고,
 *          ALPN 이 없는 HTTP/1.1 만 개발 빌드의 평문 루프백(`SecureURL::parseDevelopmentLoopback`)을 TLS 없이 받는다.
 *          신뢰 파일이 없으면 오류입니다. 개발용 인증서로 조용히 바꾸면 실제 제공자에 닿지 못한 채 기동이 끝나기 때문입니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    class ITLSContext;

    /**
     * @class HTTPClientTLSSet
     * @brief 클라이언트 하나가 빌려 쓰는 호스트별 클라이언트 TLS 컨텍스트의 소유자입니다. `OwnedClient` 가 씁니다.
     */
    class SW_GAME_API HTTPClientTLSSet
    {
    public:
        HTTPClientTLSSet();
        ~HTTPClientTLSSet(); // `ITLSContext` 는 앞 선언이라 지우기는 .cpp 에서 한다

        HTTPClientTLSSet( const HTTPClientTLSSet& )            = delete;
        HTTPClientTLSSet& operator=( const HTTPClientTLSSet& ) = delete;

        /**
         * @brief @p url 호스트의 클라이언트 TLS 컨텍스트를 @p trustFile(CA 번들 PEM)로 만들어 소유하고 돌려줍니다. 클라이언트에 등록할 것이 없으면 nullptr 입니다.
         * @details nullptr 인 때: 빈 주소(그 제공자가 쓰지 않는 칸), 이미 등록한 호스트, @p alpnProtocol 이 빈 프로토콜의 평문 주소.
         *          오류인 때: @p alpnProtocol 이 있는데 평문 주소, 신뢰 파일이 빔(@p trustOption 은 그 파일을 정하는 설정 이름으로, 오류 대상에 적는다), 컨텍스트를 만들지 못함.
         */
        [[nodiscard]] expected<ITLSContext*> add( const SecureURL& url, string_view trustFile, string_view trustOption, string_view alpnProtocol );
        void                                 clear();

    private:
        vector<unique_ptr<ITLSContext>> _listTLSContext;
        vector<string>                  _listHost; ///< TLS 컨텍스트를 등록한 호스트
    };

    /**
     * @class OwnedClient
     * @brief 클라이언트 @p TClient 와 그 TLS 컨텍스트의 소유자입니다. 서비스 스레드 하나에서 씁니다.
     * @tparam TClient `HTTPClient` 또는 `HTTP2Client`. `kALPNProtocol` · `initialize` · `shutdown` · `registerTLSContext` 가 있어야 한다.
     */
    template <typename TClient>
    class OwnedClient
    {
    public:
        /** @param clock 요청 시한을 재는 단조 시계입니다. 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        explicit OwnedClient( const IClock& clock )
            : _tlsSet{}
            , _client{ clock }
        {
        }
        ~OwnedClient() { shutdown(); }

        OwnedClient( const OwnedClient& )            = delete;
        OwnedClient& operator=( const OwnedClient& ) = delete;

        /**
         * @brief 플랫폼 전송으로 클라이언트를 띄웁니다. 실패하면 false 입니다.
         * @param settings 시한 · 응답 본문 상한 · 동시 요청 수
         * @param protocolSettings 프로토콜만의 설정(HTTP/2 는 `HTTP2ConnectionDesc`)
         */
        template <typename... TProtocolSettings>
        [[nodiscard]] bool initialize( const HTTPClientDesc& settings, const TProtocolSettings&... protocolSettings )
        {
            return _client.initialize( StreamTransportFactory::createPlatformTransport(), StreamTransportDesc{}, settings, protocolSettings... );
        }

        /** @brief 날아가던 요청을 끝내고 TLS 컨텍스트를 놓습니다. 두 번 불러도 됩니다. */
        void shutdown()
        {
            _client.shutdown(); // 클라이언트가 컨텍스트 빌림을 먼저 놓아야 지울 수 있다
            _tlsSet.clear();
        }

        /**
         * @brief @p url 호스트의 클라이언트 TLS 컨텍스트를 만들어 등록합니다(`HTTPClientTLSSet::add`). 이미 등록한 호스트는 건너뜁니다.
         * @details 주소는 담긴 `SecureURL` 로만 받는다. 설정 글은 읽는 쪽이 기동 때 한 번 담는다(글로 받으면 여기서 다시 해석해 규칙이 두 곳에 생긴다).
         */
        [[nodiscard]] expected<void> registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption )
        {
            expected<ITLSContext*> context = _tlsSet.add( url, trustFile, trustOption, TClient::kALPNProtocol );
            if ( context.has_value() == false )
                return unexpected( context.error() );
            if ( *context != nullptr )
                _client.registerTLSContext( url.getAddress()._host, *context );
            return {};
        }

        TClient& get() { return _client; }

    private:
        HTTPClientTLSSet _tlsSet; ///< `_client` 보다 오래 산다(먼저 선언)
        TClient          _client;
    };

    using OwnedHTTPClient = OwnedClient<HTTPClient>;
} // namespace sw
