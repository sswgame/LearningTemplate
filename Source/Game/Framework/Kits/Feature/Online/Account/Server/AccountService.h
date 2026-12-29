/**
 * @file AccountService.h
 * @brief 계정 서비스의 스트림 바인딩입니다. 프로토콜 표(`OnlineProtocolService`, 영역 `kAccount`)로 요청을 받아 `LoginLogic` 에 맡기고, 완료를 응답으로 돌려줍니다.
 * @details 로그인이나 재접속에 성공하면 호스트에 계정을 연결한다. 세션이 밀려나거나 운영 조치로 끊기면 알림(`AccountRevokedPush`)을 보낸 뒤 연결을 닫고, 연결이 닫히면 재접속 유예를 시작한다.
 *          - 연결의 세션 토큰은 이 객체가 메모리에 보관한다. 로그인 응답으로 클라이언트에 준 토큰이다. 로그아웃, 연동, 티켓 발급은 연결의 주체로 처리하므로 클라이언트가 비밀을 다시 보내지 않는다.
 *          - 이미 로그인했거나 로그인을 맡겨 둔 연결이 로그인, 게스트 로그인, 외부 로그인, 재접속을 요청하면 `kInvalidRequest` 로 거절한다. 한 연결에는 계정 하나만 쓰고, 다른 계정은 새 연결로 접속해야 한다.
 *          - 로그인 응답 몸을 쓰지 못하면 `kInternal` 로 답하고, 저장소 작업이 이미 만든 그 세션은 로그아웃 작업으로 지운다. 응답 몸이 그 세션의 토큰을 실으므로
 *            저장소 작업 전에 쓸 수 없다.
 *          - 저장소 완료는 호스트 `tick` 이 회수한다. 탈퇴 정리와 세션 다시 읽기는 이 객체의 틱이 주기적으로 작업을 맡긴다.
 *          - `IAccountSessionControl` 을 멤버로 든다(`getSessionControl`). GM 과 제재가 계정의 세션을 끊을 수 있고, 사유 코드를 알림에 싣는다.
 *          - 서버가 여러 대일 때(호스트에 캐시와 버스가 있으면) 접속 상태(`CacheAccountPresence`)를 소유한다. 다른 키트는 `getPresence` 로 접근한다.
 *            다른 서버에 접속한 세션을 끊으면 버스 `account.revoke` 로 알리고, 받은 서버가 그 연결을 닫는다. 버스를 놓쳐도 세션 다시 읽기가 찾아낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/CacheAccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountSessionControl.h"
#include "Game/Framework/Runtime/Online/Service/PendingRequestTable.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Foundation/Network/Transport/StreamTransportDesc.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class MetricRegistry;

    /** @brief 계정 바인딩 설정입니다. 키트 설정의 정책 칸 그대로이며, 정책 밖의 칸(다른 바인딩의 스케줄러 등)이 생기면 그때 형식을 가른다. */
    using AccountServiceDesc = AccountServiceSettings;

    /** @brief 계정 키트의 서버 버스 주제입니다. 내보내는 클래스의 정적 멤버로 두지 않습니다(지연 로드 모듈은 데이터를 가져올 수 없습니다). */
    struct AccountBus
    {
        static constexpr ServerBusTopic<AccountRevoked> kRevokeTopic{ "account.revoke" }; ///< 다른 서버에서 끊긴 세션이다
    };

    /**
     * @class AccountService
     * @brief 계정 서비스 바인딩입니다. 호스트 `tick` 스레드에서 씁니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API AccountService final : public OnlineProtocolService<AccountService, AccountProtocol>
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief @p metricRegistry 는 빌려 씁니다(이 객체보다 오래 산다). 지표 기록은 만들 때부터 있어 `initialize` 전 상태를 따로 가리지 않는다. */
        explicit AccountService( MetricRegistry& metricRegistry );

        /** @brief @p pLoginLogic 은 빌려 씁니다. 이 객체보다 오래 살아야 하며 호스트에 등록하기 전에 지정합니다. */
        void initialize( LoginLogic* pLoginLogic, const AccountServiceDesc& settings );
        void shutdown();

        // 프로토콜 표의 메서드 - 결과는 호출 번호로 `takeCompletions` 에서 받는다. 응답은 계정을 연결에 묶은 뒤에 보낸다.
        void handleCall( OnlineServerCall<AccountRegisterMethod> call, const OnlineCallContext& context, const AccountCredentialRequest& request );
        void handleCall( OnlineServerCall<AccountLoginMethod> call, const OnlineCallContext& context, const AccountLoginRequest& request );
        void handleCall( OnlineServerCall<AccountGuestLoginMethod> call, const OnlineCallContext& context, const AccountGuestLoginRequest& request );
        void handleCall( OnlineServerCall<AccountPlatformLoginMethod> call, const OnlineCallContext& context, const AccountPlatformRequest& request );
        void handleCall( OnlineServerCall<AccountResumeMethod> call, const OnlineCallContext& context, const AccountResumeRequest& request );
        void handleCall( OnlineServerCall<AccountLogoutMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<AccountLinkCredentialMethod> call, const OnlineCallContext& context, const AccountCredentialRequest& request );
        void handleCall( OnlineServerCall<AccountLinkPlatformMethod> call, const OnlineCallContext& context, const AccountLinkPlatformRequest& request );
        void handleCall( OnlineServerCall<AccountIssueGameTicketMethod> call, const OnlineCallContext& context, const AccountGameTicketRequest& request );
        void handleCall( OnlineServerCall<AccountUnlinkPlatformMethod> call, const OnlineCallContext& context, const AccountProviderRequest& request );
        void handleCall( OnlineServerCall<AccountListLinksMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<AccountRequestDeletionMethod> call, const OnlineCallContext& context, const AccountDeletionRequest& request );
        void handleCall( OnlineServerCall<AccountCancelDeletionMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<AccountIssueLoginNonceMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<AccountSubmitAppealMethod> call, const OnlineCallContext& context, const AccountAppealRequest& request );
        void handleCall( OnlineServerCall<AccountReadSanctionsMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );

        // IOnlineServerService
        /** @brief 두 리슨 모두에서 받습니다 — GM 도구도 GM 포트에서 로그인합니다. */
        OnlineServiceExposure getExposure() const override { return OnlineServiceExposure::PlayerAndAdmin; }
        void                  onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;
        void                  onHostShutdown( OnlineServiceHost& host ) override;
        void                  onAccountLeft( OnlineServiceHost& host, AccountID accountID ) override;
        /** @brief 로그인을 맡겨 둔 연결이 닫히면 그 로그인을 커밋하지 않게 한다(`LoginLogic::abandonRequest`). */
        void onConnectionClosed( OnlineServiceHost& host, StreamConnectionHandle connection ) override;
        void onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message ) override;

        /** @brief 다른 키트(운영 · 제재)에 거는 세션 끊기 창구입니다. 이 객체와 수명이 같습니다. */
        IAccountSessionControl& getSessionControl() { return _sessionControl; }

        /** @brief 접속 상태 관리자입니다. 거래와 채팅이 빌려 쓰며, 서버 한 대이면 찾기는 "없음" 으로 끝납니다. 이 객체와 수명이 같습니다. */
        AccountPresence* getPresence() { return &_presence; }

    protected:
        uint16 validateRequest( OnlineServiceHost& host, const OnlineCallContext& context ) override;

    private:
        /** @brief 세션 끊기 창구입니다. 바인딩의 `revokeAccountSessions` 로 넘깁니다. 바인딩이 멤버로 들어 수명이 같다. */
        class SessionControl final : public IAccountSessionControl
        {
        public:
            explicit SessionControl( AccountService& server )
                : _server{ server }
            {
            }

            void revokeAccountSessions( AccountID accountID, string_view reasonCode, UnixMilliseconds now ) override { _server.revokeAccountSessions( accountID, reasonCode, now ); }

        private:
            AccountService& _server;
        };

        struct PendingCall
        {
            StreamConnectionHandle _connection{};
            uint8                  _bLogin{ SW_FALSE }; ///< 로그인 메서드이다. 끝나면 겹친 로그인 표에서 뺀다
        };

        struct BoundSession
        {
            LoginSessionToken      _token{};
            StreamConnectionHandle _connection{};
        };

        /** @brief 로그인 메서드 하나를 받아도 되면 호출을 올리고 true 입니다. 이미 로그인했거나 로그인을 맡겨 둔 연결이면 `kInvalidRequest` 로 끝내고 false 입니다. */
        template <typename TKey>
        [[nodiscard]] bool beginLogin( OnlineServerCall<TKey> call, const OnlineCallContext& context );
        /** @brief 세션이 필요한 메서드 하나를 받습니다. 호출을 올리고 세션 토큰을 돌려줍니다. 연결에 세션이 없으면 `kUnauthenticated` 로 끝내고 null 입니다. */
        template <typename TKey>
        [[nodiscard]] const LoginSessionToken* beginSessionCall( OnlineServerCall<TKey> call, const OnlineCallContext& context );

        /** @brief 정지라 로그인을 거절한 연결의 좁은 자격입니다. 이의 신청 · 조회에만 쓴다(그 밖의 요청은 호스트가 연결에 계정이 없어 거절한다). */
        struct AppealGrant
        {
            AccountID        _accountID{ kInvalidAccountID };
            UnixMilliseconds _expiry{};
        };

        /** @brief 이 요청의 이의 신청 대상 계정입니다. 로그인한 계정, 아니면 끝나지 않은 좁은 자격의 계정이며 둘 다 없으면 `kInvalidAccountID` 입니다. */
        AccountID findAppealAccount( const OnlineCallContext& context ) const;

        void trackLogin( uint64 callID, const PendingCall& call );
        void handleCompletion( OnlineServiceHost& host, const PendingCall& call, const LoginCompletion& completion );
        void handleEvent( OnlineServiceHost& host, const LoginEvent& event );
        /** @brief 업무 결과가 공통 오류(시도 제한, 저장소, 빌드 버전)이면 그 오류로 응답하고 true 를 반환합니다. */
        bool respondCommonError( uint64 callID, LoginServiceResult result, const LoginGrant& grant );
        /** @brief 세션의 연결에 알림을 보내고 끊습니다. 세션 테이블에서 먼저 빼서 `onAccountLeft` 가 유예를 걸지 않게 합니다. */
        void revokeBound( OnlineServiceHost& host, AccountID accountID, LoginRevokeReason reason );
        /** @brief 운영 끊기가 남긴 계정의 사유 코드를 꺼내고 지웁니다. 없으면 빈 글입니다. */
        string takeReasonCode( AccountID accountID );
        /** @brief 처음 틱에서 호스트의 캐시와 버스를 연결하고 주제를 구독합니다. */
        void attachHost( OnlineServiceHost& host );
        /** @brief 다른 서버에 접속한 세션을 끊은 기록을 버스로 알립니다. */
        void publishRemoteRevocations( OnlineServiceHost& host );
        /** @brief 계정의 세션을 모두 끊습니다. @p reasonCode 는 끊김 알림에 싣습니다. `getSessionControl` 이 이 함수로 넘깁니다. */
        void revokeAccountSessions( AccountID accountID, string_view reasonCode, UnixMilliseconds now );
        /** @brief 이 연결 계정의 현재 세션 id 입니다. 테스트와 진단에 씁니다. 없으면 0입니다. */
        FUNCTION( TestCallable )
        uint64 findSessionID( AccountID accountID ) const;

    private:
        PendingRequestTable<uint64, LoginCompletion> _logins; ///< 로그인 서비스에 맡기고 완료를 기다리는 호출(호출 번호 → 연결)이다
        unordered_map<AccountID, BoundSession>       _mapAccountToSession;
        unordered_map<AccountID, string>             _mapAccountToReasonCode;
        unordered_map<uint64, uint64>                _mapLoginConnectionToCall; ///< 로그인을 맡겨 두고 완료를 기다리는 연결(packed) → 호출 번호다 — 묶기 전이라 호스트의 연결 주체로는 겹친 로그인을 가리지 못한다
        unordered_map<uint64, AppealGrant>           _mapConnectionToAppeal;    ///< 연결 → 좁은 자격
        vector<LoginCompletion>                      _listCompletionScratch;
        vector<LoginEvent>                           _listEventScratch;
        MetricRegistry&                              _metricRegistry; ///< 호출 표 지표를 올린다(`initialize`)
        OnlinePushRelayLog                           _relayLog;       ///< 다른 서버가 보낸 중계를 바꾸지 못한 일의 지표다. 접속 상태보다 오래 산다
        CacheAccountPresence                         _presence;
        SessionControl                               _sessionControl; ///< 세션 끊기 창구(`getSessionControl`)
        AccountServiceDesc                           _settings;
        LoginLogic*                                  _pLoginLogic;
        UnixMilliseconds                             _now;
        UnixMilliseconds                             _nextDelete;
        UnixMilliseconds                             _nextRefresh;
    };
} // namespace sw
