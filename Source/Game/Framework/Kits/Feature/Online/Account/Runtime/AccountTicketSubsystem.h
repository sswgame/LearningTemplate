/**
 * @file AccountTicketSubsystem.h
 * @brief 로그인 서버에 계정으로 로그인해 게임 접속 티켓을 받아 오는 막는 도우미입니다(OnlineKits F5 의 클라이언트 쪽 구동기).
 * @details 로그인 서비스 포트에 연결해 Hello → 로그인 → 티켓 요청까지 시한 안에 진행하고 `NetConnectCredentials` 를 돌려준다. 그 뒤 부르는 쪽이
 *          `NetSessionSubsystem::tryMakeTicketClientParams( 게임 주소, 자격 )` 로 세션 인자를 만들어 `initialize` 한다(`net.ticketconnect` 개발 명령이 그 조립이다).
 *          티켓은 계정 세션에 묶여 있어 로그인 연결을 열어 둔 채 쓴다 — 도우미 객체가 살아 있는 동안 연결이 유지되고 `shutdown` 이 닫는다.
 *          막는 호출이라 게임 루프가 아닌 자리(개발 명령 · 도구 · 시나리오 구동기)에서 쓴다. 비밀번호는 요청 구조체에만 있고 로그인을 보낸 뒤 지운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IStreamTransport;
    struct NetConnectCredentials;

    /** @brief 티켓 받기 요청입니다. 모든 칸이 필수입니다(빈 값으로 조용히 시도하지 않는다). */
    struct AccountTicketParams
    {
        string     _loginAddress{}; ///< 로그인 서비스 포트 `host:port`(서버 설정 `_servicePort`)
        string     _loginName{};
        SecretText _password{};
        string     _serverID{};                             ///< 티켓을 받을 게임 서버 이름(서버 조립 `gameConnect` 의 `serverName` 과 같아야 한다)
        string     _gameBuild{};                            ///< Hello 와 로그인에 싣는 게임 빌드 글
        string     _platform{};                             ///< 로그인에 싣는 플랫폼 글(`[a-z0-9_]`)
        string     _tlsTrustFile{};                         ///< 로그인 서버의 TLS 인증서를 믿을 CA 번들 PEM(프로젝트 루트 기준). 비면 Dev 만 `build/Cache/Certificates/` 의 개발용 인증서를 못 박아 믿는다(서버 서비스 스트림은 늘 TLS 이다)
        Duration   _timeout{ Duration::fromSeconds( 10 ) }; ///< 연결부터 티켓까지 통틀어 기다리는 시한
    };

    /** @brief 막지 않는 티켓 받기(`AccountTicketSubsystem::poll`)의 한 걸음 결과입니다. 실패는 `expected` 의 오류입니다. */
    ENUM()
    enum class AccountTicketStep : uint8
    {
        Pending,  ///< 아직 연결 · 로그인 · 티켓을 기다린다 — 다음 틱에 다시 부른다
        Received, ///< 티켓을 받았다(연결은 열린 채로 남는다)
    };

    /**
     * @class AccountTicketSubsystem
     * @brief 로그인 연결 하나를 들고 티켓을 받아 줍니다.
     * @details 계정 키트의 모듈 서브시스템이다(`SW_MODULE_SUBSYSTEM( Engine, … )`) — 엔진 범위 아래 키트의 자식 범위에 서서 `GameInstanceSubsystem::getSubsystem<AccountTicketSubsystem>()` 로 찾힌다.
     *          티켓이 계정 세션에 묶여 로그인 연결을 쥐어야 하므로 연결의 수명은 엔진 기동 단계와 같고, 키트가 내려가면 자식 범위째 닫힌다(함수 정적 객체가 DLL 소멸까지 쥐지 않는다).
     *          언리얼 `UGameInstanceSubsystem` 의 온라인 세션 도우미와 같은 자리지만 게임을 다시 세워도 로그인이 남게 엔진 범위다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API AccountTicketSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "AccountTicketSubsystem", MemoryTag::Game );

        AccountTicketSubsystem();
        ~AccountTicketSubsystem() override;

        AccountTicketSubsystem( const AccountTicketSubsystem& )            = delete;
        AccountTicketSubsystem& operator=( const AccountTicketSubsystem& ) = delete;

        // Subsystem — 세울 것이 없다(연결은 `requestTicket` 가 연다). 종료가 연결을 닫는다.
        void shutdownSubsystem() override { shutdown(); }

        /**
         * @brief 로그인해 티켓을 받습니다. 시한 안에 끝나지 않거나 서버가 거절하면 그 이유입니다(자격 없이 붙는 길로 대신하지 않는다).
         * @details 이미 연결이 있으면 먼저 닫는다. 성공하면 연결은 열린 채로 남는다(`shutdown` 으로 닫는다).
         */
        [[nodiscard]] expected<void> requestTicket( AccountTicketParams request, NetConnectCredentials& outCredentials );
        /**
         * @brief 막지 않는 길의 시작 — @p transport(빌린다, 객체보다 오래 산다)와 @p security 로 로그인 서버에 붙기 시작합니다. 시한은 @p now 부터 셉니다.
         * @details `requestTicket` 가 플랫폼 전송 · TLS 로 이 길을 막고 돌린다. 테스트는 루프백 전송 · 평문과 수동 시각으로 돌린다(시한 · 재접속을 실제 시간 없이 잰다).
         *          요청 검사는 `requestTicket` 와 같다. 이미 연결이 있으면 먼저 닫는다.
         */
        [[nodiscard]] expected<void> begin( AccountTicketParams request, IStreamTransport& transport, OnlineClientSecurity security, MonotonicMilliseconds now );
        /** @brief 로그인 연결을 닫습니다. 두 번 불러도 됩니다. */
        void shutdown();

    private:
        /** @brief 요청의 필수 칸 · 로그인 주소를 봅니다. 연결을 열기 전에 거절한다. */
        static expected<NetAddress> validateRequest( const AccountTicketParams& request );
        /** @brief 연결을 닫고 @p error 를 돌려줍니다(실패 길 한 곳). */
        unexpected<Error> fail( Error error );
        /**
         * @brief 연결을 한 번 돌리고 진행을 봅니다. 받았으면 @p outCredentials 를 채우고 `Received` 입니다.
         * @details 시한이 지났거나 서버가 거절했거나 시작하지 않았으면 오류이고, 실패하면 연결을 닫는다(같은 요청을 다시 하려면 `begin` 부터).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        expected<AccountTicketStep> poll( MonotonicMilliseconds now, NetConnectCredentials& outCredentials );

    private:
        unique_ptr<ITLSContext>      _tlsContext; ///< 로그인 연결의 TLS(클라이언트 `_client` 가 빌린다 — 먼저 선언해 나중에 지운다)
        unique_ptr<IStreamTransport> _pTransport;
        OnlineServiceClient          _client;
        AccountClient                _account;
        string                       _loginName; ///< 진행 중인 요청(`begin` 이 채운다)
        SecretText                   _password;  ///< 로그인을 보낸 뒤 지운다
        string                       _serverID;
        MonotonicMilliseconds        _deadline;
        uint8                        _bServiceRegistered : 1;
        uint8                        _bPending           : 1; ///< `begin` 뒤 끝나지 않았다
        uint8                        _bLoginSent         : 1;
        uint8                        _bTicketSent        : 1;
    };
} // namespace sw
