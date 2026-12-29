/**
 * @file AccountClient.h
 * @brief 계정 키트의 클라이언트입니다. 프로토콜 표(`OnlineProtocolClient`)로 서며, 가입, 로그인, 게스트 로그인, 외부 로그인, 재접속, 로그아웃, 연동, 연동 해제,
 *        탈퇴, 게임 접속 티켓 요청을 보내고 응답과 알림(밀려남)을 꺼냅니다.
 * @details - 로그인이나 재접속에 성공하면 세션 토큰을 메모리에 보관한다. 다시 연결되면(Hello 뒤 `onClientReady`) 그 토큰으로 재접속을 먼저 보낸다.
 *            재접속을 보내기 전에 서비스 클라이언트의 세션 요청 보류(`OnlineServiceClient::holdSessionRequests`)를 걸어, 그동안 모든 키트(이 키트 포함)의 세션 요청을
 *            재접속 응답까지 모은다. 서버가 아직 주체를 모르는 순간에 요청이 닿지 않게 하려는 것이다. 재접속이 실패하면 모은 요청은 그 이유로 끝난다
 *            (공통 범주면 그 범주, 죽은 토큰이면 `kUnauthenticated`).
 *          - 밀려남 알림(`AccountRevokedPush`)을 받으면 토큰을 버리고 이벤트를 낸다. 서버가 곧 연결을 닫는다. 토큰을 디스크에 저장할지는 게임이 정한다(`getToken`, `setToken`).
 *          - 게스트 장치 비밀은 부르는 쪽(게임)이 만들어 넘긴다(`guestLogin`). 보관은 게임의 로컬 저장소 슬롯이다(`LocalStoreSubsystem`, 장치 키로 봉인).
 *          - 모든 호출과 꺼내기는 `OnlineServiceClient::update` 을 부르는 스레드에서 한다. 응답은 `pollReplies` 큐로 간다(로그인 흐름이 틱마다 꺼낸다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    struct NetConnectCredentials;
    class OnlineServiceClient;
    class OnlineSessionSubsystem;

    /** @brief 끝난 요청 하나입니다. 전송 오류나 공통 범주이면 `_errorCode`(`OnlineError`)가 0이 아니며 `_result` 도 그 범주입니다(`LoginServiceResult`). */
    struct AccountClientReply
    {
        LoginGrant                  _grant{}; ///< 공통 범주면 그 자세한 몸만 담긴다(`kRateLimited` 의 `_retryAfter`, `kUpdateRequired` 의 `_storeURL`)
        NetGameTicket               _ticket{};
        AccountLinkSummary          _linkSummary{};
        string                      _loginNonce{}; ///< IssueLoginNonce — 제공자에 넘겨 ID 토큰에 싣고, 티켓 `토큰|nonce` 로 한 번 쓴다
        uint64                      _requestID{ 0 };
        uint16                      _errorCode{ 0 };
        LoginServiceResult          _result{ LoginResult::Ok };
        vector<AccountSanctionView> _listSanction{}; ///< SubmitAppeal, ReadSanctions
        int32                       _maxAppealCount{ 0 };
        uint16                      _operation{ AccountProtocol::Table::getIDOf<AccountLoginMethod>() }; ///< 메서드 번호이다. 이름표로는 `isReplyOf` 로 견준다
        uint8                       _bAutomatic{ SW_FALSE };                                             ///< 다시 연결된 뒤 이 객체가 스스로 보낸 재접속이다

        bool isOk() const { return _errorCode == OnlineError::kOk && _result == LoginResult::Ok; }
        /** @brief 이름표 @p TKey 메서드의 응답이면 true 입니다. */
        template <typename TKey>
        bool isReplyOf() const
        {
            return _operation == AccountProtocol::Table::getIDOf<TKey>();
        }
        /** @brief 실패의 짧은 글("error 7, result 3")입니다. 로그 · 오류 상세에 쓴다(비밀 값은 싣지 않는다). */
        SW_KIT_API string describeFailure() const;
    };

    /**
     * @class AccountClient
     * @brief 계정 클라이언트입니다.
     */
    class SW_KIT_API AccountClient final : public OnlineProtocolClient<AccountClient, AccountProtocol>
    {
    public:
        AccountClient();

        /** @brief @p pClient 는 빌려 씁니다. `registerClientService( this )` 는 호출하는 쪽이 서비스 클라이언트를 초기화하기 전에 부릅니다. */
        void initialize( OnlineServiceClient* pClient, const AccountClientInfo& clientInfo );

        uint64 registerAccount( string_view loginName, const SecretText& password );
        uint64 login( string_view loginName, const SecretText& password );
        uint64 guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize] );
        /** @brief @p ticket 은 외부 로그인 결과(`PlatformLoginClientResult::_ticket`)다. 요청은 지우는 비밀 형식(`SecretBytes`)으로 싣는다. */
        uint64 platformLogin( string_view provider, const SecretBuffer& ticket );
        /** @brief 보관 중인 토큰으로 재접속합니다. 토큰이 없으면 바로 InvalidToken 으로 응답합니다. */
        uint64 resume();
        uint64 logout();
        uint64 linkCredential( string_view loginName, const SecretText& password );
        /** @brief 외부 계정을 잇습니다. 비밀번호가 있는 계정은 현재 비밀번호 @p password 를 서버가 다시 확인하고(틀리면 `WrongCredentials`), 없는 계정은 빈 값을 줍니다. */
        uint64 linkPlatform( string_view provider, const SecretBuffer& ticket, const SecretText& password );
        uint64 issueGameTicket( string_view serverID );
        uint64 unlinkPlatform( string_view provider );
        uint64 listLinks();
        /** @brief 탈퇴를 예약합니다. 비밀번호가 있는 계정은 현재 비밀번호 @p password 를 서버가 다시 확인하고(틀리면 `WrongCredentials`), 게스트 · 외부 로그인만 있는 계정은 빈 값을 줍니다. */
        uint64 requestDeletion( const SecretText& password );
        uint64 cancelDeletion();
        /** @brief 외부 로그인(OIDC)에 쓸 서버 발급 nonce 를 받습니다. 답의 `_loginNonce` 를 제공자 인증 요청에 싣고, 받은 ID 토큰과 함께 `토큰|nonce` 티켓으로 `platformLogin` 합니다. */
        uint64 issueLoginNonce();
        /** @brief 걸린 제재에 이의를 냅니다. 정지로 로그인을 거절당한 연결에서도 보낼 수 있습니다. */
        uint64 submitAppeal( ServiceSanctionType type, string_view text );
        /** @brief 걸린 제재를 조회합니다. */
        uint64 readSanctions();

        int32 pollReplies( vector<AccountClientReply>& outListReply );
        int32 pollEvents( vector<AccountRevokedPush>& outListEvent );

        bool isLoggedIn() const { return _bLoggedIn == SW_TRUE; }
        /** @brief 게임 범위의 온라인 세션이 로그인했으면 그 세션, 아니면 nullptr 입니다(클라이언트 창구가 요청을 낼 수 있는지). */
        [[nodiscard]] static OnlineSessionSubsystem* findSignedSession();
        const LoginSessionToken&                     getToken() const { return _token; }
        void                                         setToken( const LoginSessionToken& token ) { _token = token; }
        const AccountIdentity&                       getIdentity() const { return _identity; }

        /** @brief 접속 티켓으로 UDP 자격(티켓 64 B, 티켓 비밀)을 채웁니다. */
        static void makeConnectCredentials( const NetGameTicket& ticket, NetConnectCredentials& outCredentials );

        // OnlineProtocolClient 의 훅
        void onPush( NetMessageKey<AccountRevokedPush>, const AccountRevokedPush& body );
        // OnlineClientService
        void onClientReady( OnlineServiceClient& client ) override;
        void onClientDisconnected( OnlineServiceClient& client ) override;
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {} // 바뀜을 알리는 쪽이다 — 앞 계정의 값은 새 승인이 덮는다

    private:
        /** @brief 재접속을 보냅니다. 세션 요청 보류를 먼저 건다 — 응답(`finishResume`)이 푼다. */
        uint64 sendResume( bool bAutomatic );
        void   onGrantReply( const OnlineResult<AccountGrantReply>& result );
        void   onTicketReply( const OnlineResult<AccountTicketReply>& result );
        void   onLinkReply( const OnlineResult<AccountLinkReply>& result );
        void   onNonceReply( const OnlineResult<AccountNonceReply>& result );
        void   onSanctionReply( const OnlineResult<AccountSanctionReply>& result );
        /** @brief 응답의 공통 부분(번호, 종류, 결과, 공통 오류의 자세한 몸)을 채웁니다. */
        template <typename TReply>
        static AccountClientReply makeReply( const OnlineResult<TReply>& result );
        /** @brief 성공이면 응답 칸 @p ReplyMember 를 답 칸 @p ClientMember 에 옮겨 쌓습니다(티켓 · nonce · 연동 요약 응답). */
        template <auto ReplyMember, auto ClientMember, typename TReply>
        void pushFieldReply( const OnlineResult<TReply>& result );
        /** @brief 재접속 응답 뒤입니다. 죽은 토큰을 버리고 세션 요청 보류를 풉니다(실패면 모은 요청을 그 이유로 끝낸다). */
        void finishResume( const AccountClientReply& reply );

    private:
        NotificationBuffer<AccountClientReply> _replyBuffer; ///< 응답이 세션 토큰을 들므로 꺼내지 않는 게임에서 끝없이 쌓여 머물지 않게 상한을 둔다
        NotificationBuffer<AccountRevokedPush> _eventBuffer;
        AccountClientInfo                      _clientInfo;
        AccountIdentity                        _identity;
        LoginSessionToken                      _token;
        uint8                                  _bLoggedIn;
        uint8                                  _bResuming;
        uint8                                  _bAutomaticResume; ///< 날아가는 재접속이 다시 연결된 뒤 이 객체가 스스로 보낸 것이다
    };
} // namespace sw
