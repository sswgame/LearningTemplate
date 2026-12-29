/**
 * @file OnlineProviderGroup.h
 * @brief 온라인 서버 키트의 외부 제공자 그룹(외부 로그인 · 영수증 · 푸시)입니다. 제공자 파일을 읽어 제공자를 만들고, 제공자마다 쓸 HTTP 클라이언트와 TLS 컨텍스트를 소유합니다.
 * @details 그룹의 틀(파일 읽기, 항목마다 클라이언트와 제공자 만들기, 하나라도 틀리면 모두 버리기, 클라이언트를 제공자보다 먼저 종료)은 이 템플릿 하나다.
 *          키트마다 다른 계약(제공자 인터페이스, 항목 읽기, 비밀 읽기와 TLS 등록)은 설정 형식 `TConfig` 의 정적 멤버가 준다.
 *          언리얼 Online Subsystem 이 인터페이스(Identity · Purchase 등)마다 설정으로 제공자를 고르는 자리이고, 모듈 등록 대신 설정 파일의 `type` 가 구현을 고른다.
 *          `TConfig` 가 줄 것:
 *          - `using Provider` — 제공자 인터페이스
 *          - `kProvidersOption` · `kTrustOption` — 키트 설정의 옵션 이름(오류 글과 TLS 등록 이름에 쓴다)
 *          - `static expected<void> readEntry( const OnlineProviderEntry&, TConfig& )` — 모르는 키와 빠진 필수 키는 오류다
 *          - `static expected<unique_ptr<Provider>> createProvider( const TConfig&, string_view trustFile, OnlineProviderClients& )` — 비밀 읽기, 클라이언트 시작과 TLS 등록, 제공자 생성
 *          - `string_view getProviderName() const` — 기동 오류에 붙일 제공자 이름
 *          비밀이 없거나 TLS 를 등록하지 못하면 가짜로 대신 뜨지 않고 그룹 전체가 실패한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTP/HTTP2Connection.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"

namespace sw
{
    class OwnedHTTPClient;
    class SecureURL;

    struct ServiceAccountCredentials;

    /**
     * @class OnlineProviderClients
     * @brief 제공자 하나가 쓰는 HTTP 클라이언트 묶음입니다. 제공자는 응답을 자기만 회수하므로 쓰는 쪽마다 클라이언트를 하나씩 받습니다.
     */
    class SW_ONLINE_CORE_SERVER_API OnlineProviderClients
    {
    public:
        /** @brief 서비스 계정으로 서는 제공자(구글 영수증 · FCM) 하나의 설정 값입니다(`OnlineProviderClients::startServiceAccountClient`). */
        struct ServiceAccountDesc
        {
            string_view _environment{}; ///< 서비스 계정 JSON 을 담은 환경 변수 이름(필수)
            string_view _tokenURL{};    ///< 비우면 서비스 계정의 `token_uri`
            string_view _baseURL{};     ///< 비우면 제공자의 공식 주소
            string_view _trustFile{};   ///< 신뢰 PEM 경로(`OnlineProviderFile::getTrustText`)
            const utf8* _pTrustOption{ nullptr };
        };

        /** @param http2Settings 서버가 `h2` 를 고른 연결마다 쓸 상한입니다(온라인 서버 설정의 `_maxHTTP2ControlRepliesPerSecond`). */
        OnlineProviderClients( const IClock& clock, const HTTP2ConnectionDesc& http2Settings );
        ~OnlineProviderClients();

        /** @brief 그룹의 목록이 자랄 때 옮깁니다. 클라이언트는 힙에 있어 제공자가 빌린 주소는 그대로다. */
        OnlineProviderClients( OnlineProviderClients&& other ) noexcept;
        OnlineProviderClients& operator=( OnlineProviderClients&& )      = delete;
        OnlineProviderClients( const OnlineProviderClients& )            = delete;
        OnlineProviderClients& operator=( const OnlineProviderClients& ) = delete;

        /**
         * @brief HTTP 클라이언트를 새로 시작합니다. 시작하지 못하면 오류입니다(제어 프레임 상한이 빠진 설정 포함).
         * @param protocolMode 제공자가 받는 프로토콜입니다. `RequireHTTP2`(APNs)는 요청이 모두 한 연결에 겹치므로 동시 요청 상한을 넓힌다(`HTTPConstant::kHTTP2MaxConcurrentRequests`).
         */
        [[nodiscard]] expected<OwnedHTTPClient*> startHTTPClient( HTTPProtocolMode protocolMode );
        /**
         * @brief 환경 변수의 서비스 계정 JSON 을 @p outCredentials 로 읽고, 토큰 주소와 @p inoutBaseURL 에 설정 값을 얹은 뒤 프로토콜을 협상하는 클라이언트를 시작해 두 주소의 TLS 를 등록합니다.
         * @details 변수 이름이 비었거나 변수가 없거나 JSON 이 틀리면 폴백 없이 오류다. @p inoutBaseURL 은 제공자의 공식 주소를 담아 넘긴다.
         */
        [[nodiscard]] expected<OwnedHTTPClient*> startServiceAccountClient( const ServiceAccountDesc& desc, ServiceAccountCredentials& outCredentials, SecureURL& inoutBaseURL );
        /** @brief 날아가던 요청을 끝내고 TLS 컨텍스트를 놓습니다. 제공자를 버리기 전에 부릅니다. */
        void shutdown();

    private:
        const IClock*                       _pClock;
        HTTP2ConnectionDesc                 _http2Settings;
        vector<unique_ptr<OwnedHTTPClient>> _listHTTPClient;
    };

    /**
     * @class OnlineProviderGroup
     * @brief 서버 하나의 외부 제공자 그룹입니다. 서비스 스레드에서만 씁니다. 제공자를 빌려 쓰는 쪽(로그인 서비스 · 레지스트리 · 발송기)을 내린 뒤에 `shutdown` 해야 합니다.
     */
    template <typename TConfig>
    class OnlineProviderGroup
    {
    public:
        using Provider = typename TConfig::Provider;

        OnlineProviderGroup() = default;
        ~OnlineProviderGroup() { shutdown(); }

        OnlineProviderGroup( const OnlineProviderGroup& )            = delete;
        OnlineProviderGroup& operator=( const OnlineProviderGroup& ) = delete;

        /** @brief 키트 설정의 두 경로 @p providersFile · @p trustFile 을 풀고(`OnlineServerKitEntry::resolveFile`, 옵션 이름은 `TConfig` 의 것) 서버 설정의 HTTP/2 상한으로 위 `initialize` 를 부릅니다. 키트 조립이 쓰는 길입니다. */
        [[nodiscard]] expected<void> initialize( const OnlineServerKitEntry& entry, const OnlineServerKitContext& context, const string& providersFile, const string& trustFile )
        {
            const expected<optional<AbsolutePath>> providers = entry.resolveFile( providersFile, TConfig::kProvidersOption );
            if ( providers.has_value() == false )
                return unexpected( providers.error() );
            const expected<optional<AbsolutePath>> trust = entry.resolveFile( trustFile, TConfig::kTrustOption );
            if ( trust.has_value() == false )
                return unexpected( trust.error() );
            HTTP2ConnectionDesc http2Settings;
            http2Settings._maxControlRepliesPerSecond = context._pConfig->_maxHTTP2ControlRepliesPerSecond;
            return initialize( *providers, *trust, context._clock, http2Settings );
        }

        /** @brief HTTP 클라이언트를 먼저 종료하고 제공자와 컨텍스트를 버립니다. */
        void shutdown()
        {
            for ( Entry& entry : _listEntry )
            {
                entry._clients.shutdown();
            }
            _listEntry.clear();
        }

        int32     getProviderCount() const { return static_cast<int32>( _listEntry.size() ); }
        Provider* getProvider( int32 index ) const { return _listEntry[static_cast<size_t>( index )]._provider.get(); }

    private:
        friend struct OnlineProviderGroupTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 제공자 파일 @p providersFile 을 읽어(`OnlineProviderFile::read`) 항목마다 클라이언트와 제공자를 만듭니다.
         * @param http2Settings 제공자의 클라이언트가 `h2` 연결에 쓰는 상한입니다(`OnlineProviderClients`).
         * @return 파일을 정하지 않았으면 제공자 없이 성공이다. 하나라도 실패하면 만든 것을 모두 버리고, 제공자 이름을 붙인 오류입니다.
         */
        [[nodiscard]] expected<void> initialize( const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile, const IClock& clock, const HTTP2ConnectionDesc& http2Settings )
        {
            shutdown();
            vector<TConfig> listConfig;
            expected<void>  read = OnlineProviderFile::read<TConfig>( providersFile, trustFile, TConfig::kProvidersOption, TConfig::kTrustOption, &TConfig::readEntry, listConfig );
            if ( read.has_value() == false )
                return read;
            const string_view trustText = OnlineProviderFile::getTrustText( trustFile );
            for ( const TConfig& config : listConfig )
            {
                Entry&                         entry    = _listEntry.emplace_back( clock, http2Settings );
                expected<unique_ptr<Provider>> provider = TConfig::createProvider( config, trustText, entry._clients );
                if ( provider.has_value() && *provider == nullptr )
                    provider = unexpected( Error{ Error::Type::InvalidArgument, "the online provider has invalid settings" } );
                if ( provider.has_value() == false )
                {
                    Error error = provider.error();
                    error.prependDetail( ": " ).prependDetail( config.getProviderName() ); // 여러 제공자 가운데 어느 것이 틀렸는지 기동 오류가 말한다
                    shutdown();
                    return unexpected( error );
                }
                entry._provider = std::move( *provider );
            }
            return {};
        }

    private:
        struct Entry
        {
            OnlineProviderClients _clients;  ///< TLS 컨텍스트와 함께 소유한다
            unique_ptr<Provider>  _provider; ///< 클라이언트를 빌려 쓰므로 먼저 소멸한다(나중 선언)

            Entry( const IClock& clock, const HTTP2ConnectionDesc& http2Settings )
                : _clients{ clock, http2Settings }
                , _provider{}
            {
            }
        };

        vector<Entry> _listEntry{};
    };
} // namespace sw
