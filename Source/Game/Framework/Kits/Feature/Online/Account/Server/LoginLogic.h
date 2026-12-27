/**
 * @file LoginLogic.h
 * @brief 로그인 서비스입니다. 가입, 로그인, 게스트 로그인, 외부 로그인, 재접속, 검증, 로그아웃, 중복 로그인, 연동, 탈퇴, 게임 접속 티켓 발급을 처리합니다. 전송은 모르며 스트림 바인딩은 `AccountService` 가 맡습니다.
 * @details - 상태는 모두 저장소(`ServiceStore`)에 있다. 이 객체가 메모리에 가지는 것은 "이 프로세스에 접속해 있는 계정" 과 외부 확인 대기뿐이다.
 *            시도 한도는 휘발 저장소의 서버 전체 창(`SharedWindowCounter`)이 세고, 그 저장소가 세지 못하면 시도를 거절한다.
 *            그래서 서버를 다시 시작해도 세션과 계정은 그대로이고 클라이언트는 토큰으로 돌아온다(`resumeSession`).
 *          - 요청은 저장소에 작업으로 맡기고(해시와 저장은 저장소 워커에서 실행) 결과는 `takeCompletions` 로 요청 태그와 함께 회수한다. 서비스 스레드는 DB 를 기다리지 않는다.
 *            저장소의 `pollCompletions` 는 이 서비스의 스레드에서 부른다. 외부 로그인은 제공자 확인(`IPlatformLoginProvider`)을 거친 뒤 작업을 맡기며, `tick` 이 그 결과를 회수한다.
 *          - 서버 프로세스 여러 개가 한 저장소를 쓸 수 있다. 같은 계정의 동시 로그인은 마지막 로그인이 이기며, 기본 정책에서는 새 로그인이 이전 세션을 밀어낸다.
 *            다른 프로세스가 밀어낸 세션은 `refreshOnlineSessions`(또는 바인딩이 받는 버스 알림)로 알아챈다.
 *          - 로그인, 게스트 로그인, 외부 로그인, 재접속은 클라이언트 빌드 버전을 원격 설정과 비교한다.
 *            원격 설정 키는 `account.minimum_build.<플랫폼>`, `account.recommended_build.<플랫폼>`, `account.store_url.<플랫폼>` 이다.
 *            최소 버전보다 낮으면 작업을 맡기지 않고 `UpdateRequired` 로 끝낸다. 성공 직전에는 제재(`Online/Sanction`)를 확인한다.
 *          - 시각은 호출하는 쪽이 넘기는 벽시계 밀리초이다. 세션 시한이 저장소에 남아 재시작을 넘어 유지되기 때문이다.
 *          - `IAccountDirectory` 를 구현한다. 채팅과 거래가 표시 이름과 접속 여부를 여기서 조회하며, 이 프로세스에 접속해 있는 계정만 볼 수 있다.
 *          - 종료 순서는 저장소 `shutdown`, 저장소 `pollCompletions`(남은 완료가 이 서비스를 호출한다), 서비스 `shutdown` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/PasswordHashQueue.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/IPlatformLoginProvider.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceBackfillJob.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Service/PendingRequestTable.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct LoginCallInput;
    struct LoginStoreContext;
    struct LoginMaintenanceInput;
    struct LoginPasswordCall;
    struct LoginRevocationEntry;
    struct LoginStoreResult;
    template <typename TItem>
    struct ServiceScanPage;

    class CacheStoreRouter;
    class ServiceStore;
    class LoginSecretVault;
    class RemoteConfig;
    class TaskSubsystem;

    /** @brief 로그인 서비스의 작업 종류입니다. */
    enum class LoginOperation : uint8
    {
        Register = 0,
        Login,
        GuestLogin,
        PlatformLogin,
        Resume,
        Validate,
        Logout,
        IssueGameTicket,
        Revoke,
        LinkCredential,
        LinkPlatform,
        UnlinkPlatform,
        ListLinks,
        RequestDeletion,
        CancelDeletion,
        IssueLoginNonce, ///< 저장 일이 아니다 — 휘발 저장소에 nonce 를 쓴다
        SubmitAppeal,
        ReadSanctions,
    };

    /** @brief 끝난 요청 하나입니다. 바인딩이 요청 태그로 응답 대상을 찾습니다. */
    struct LoginCompletion
    {
        LoginGrant                  _grant{};       ///< Login, GuestLogin, PlatformLogin, Resume 의 결과이다. Validate 는 `_revokeReason` 만, RequestDeletion 은 `_deletionDue` 만 쓴다
        NetGameTicket               _ticket{};      ///< IssueGameTicket
        AccountIdentity             _identity{};    ///< Validate, Register(계정 id), Link* 의 결과이다
        AccountLinkSummary          _linkSummary{}; ///< ListLinks
        string                      _loginNonce{};  ///< IssueLoginNonce
        uint64                      _requestTag{ 0 };
        LoginServiceResult          _result{ LoginResult::Ok };
        LoginOperation              _operation{ LoginOperation::Login };
        vector<AccountSanctionView> _listSanction{};          ///< SubmitAppeal, ReadSanctions
        int32                       _maxAppealCount{ 0 };     ///< SubmitAppeal, ReadSanctions
        uint64                      _suspendedAccountID{ 0 }; ///< 정지로 거절한 로그인의 계정이다. 바인딩이 그 연결에 이의 신청만 연다
        UnixMilliseconds            _appealExpiry{};

        /** @brief 세션(토큰 · 신원)을 주는 작업(Login · GuestLogin · PlatformLogin · Resume)이면 true 입니다. */
        bool isGrantOperation() const
        {
            return _operation == LoginOperation::Login || _operation == LoginOperation::GuestLogin || _operation == LoginOperation::PlatformLogin || _operation == LoginOperation::Resume;
        }
        /** @brief 신원(표시 이름 · 게스트 플래그)을 바꾸는 연동 작업(LinkCredential · LinkPlatform)이면 true 입니다. */
        bool isLinkOperation() const { return _operation == LoginOperation::LinkCredential || _operation == LoginOperation::LinkPlatform; }
    };

    /**
     * @class LoginLogic
     * @brief 로그인 서비스입니다. 서버 프로세스마다 하나이며 서비스 스레드 하나에서만 호출합니다.
     */
    REFLECT( DevOnly )
    class SW_KIT_SERVER_API LoginLogic final : public IAccountDirectory
    {
    public:
        REFLECT_BODY( DevOnly );

        LoginLogic();
        ~LoginLogic() override;

        /**
         * @brief @p pStore · @p pCrypto · @p pHasher · @p pTaskManager 는 빌려 씁니다. @p pCrypto 와 @p pHasher 는 스레드 안전해야 합니다(저장소 워커 · 작업 풀 워커에서 부른다).
         *        @p arrTicketMasterKey 는 게임 서버와 나눠 가진 티켓 마스터 키입니다.
         * @details 비밀번호 해시는 저장소 워커가 아니라 @p pTaskManager 위의 상한 있는 줄(`PasswordHashQueue`, `_maxConcurrentPasswordHashes` · `_maxQueuedPasswordHashes`)에서 돈다.
         *          작업 풀이 없거나 상한이 1 미만이면 오류입니다(기동 실패 — 저장소 워커로 대신하지 않는다). 시도 한도(`_attemptBurst` 2 이상 · `_attemptRefill`,
         *          `_sharedAttemptLimit` · `_sharedAttemptSpan`)가 창으로 셀 수 없는 값이어도 오류입니다.
         */
        [[nodiscard]] expected<void> initialize( ServiceStore& store, ILoginCrypto& crypto, IPasswordHasher& hasher, TaskSubsystem& taskManager, const LoginLogicDesc& settings,
                                                 const uint8 ( &arrTicketMasterKey )[LoginTicketAuthority::kMasterKeySize] );
        void                         shutdown();

        /** @brief 외부 로그인 제공자를 등록합니다. 빌려 쓰는 포인터입니다. 같은 이름이 있거나 이름 규칙(`[a-z0-9_]`)을 어기면 false 를 반환합니다. */
        [[nodiscard]] bool registerPlatformProvider( IPlatformLoginProvider* pProvider );
        /**
         * @brief 외부 로그인이 준 연동 비밀(`PlatformLoginVerification::_linkSecret`)을 암호화하는 도구를 지정합니다. 빌려 쓰는 포인터입니다.
         * @details 연동 비밀을 주는 제공자(`supportsRevocation`)를 등록했다면 이것이 있어야 합니다 — 없으면 비밀을 버리고 오류를 남깁니다(평문으로 저장하지 않는다).
         *          철회 대기열(탈퇴한 계정의 비밀)을 읽어 제공자에 철회하는 일도 이 도구로 비밀을 풀어서 한다.
         */
        void setSecretVault( const LoginSecretVault* pVault ) { _pSecretVault = pVault; }
        /** @brief 빌드 버전 확인에 쓸 원격 설정을 지정합니다. 빌려 쓰는 포인터이며, 없으면 확인하지 않습니다. */
        void setRemoteConfig( const RemoteConfig* pRemoteConfig ) { _pRemoteConfig = pRemoteConfig; }
        /**
         * @brief 탈퇴 정리가 계정을 지운 뒤 부를 키트 훅입니다. 키트 조립이 `start` 에서 넘깁니다(모든 키트의 `initialize` 뒤). 훅은 키트가 소유하고 서비스보다 오래 삽니다.
         * @details 판이 오른 훅(2 이상)이 있으면 @p pScheduler 에 다시 돌기 작업(`account.after_delete_replay`, `ServiceBackfillJob`)을 올린다. 회차를 차지한 서버 하나가 돈다.
         *          @p rollout 은 순차 배포 창이다(`OnlineServerConfig::getBackfillRollout`).
         *          판이 1 보다 작거나, 키트 이름이 저장소 키가 될 수 없거나, 다시 돌 훅이 있는데 예약 테이블이 없으면 오류 로그와 false 입니다.
         */
        [[nodiscard]] bool setAccountDeletionHook( vector<AccountDeletionHookEntry> listEntry, ServiceScheduler* pScheduler, Duration rollout );
        /** @brief 외부 확인 결과와 끝난 비밀번호 해시를 회수합니다. 제공자의 `tick` 과 `pollVerifications` 를 부르며, 서비스 스레드의 틱마다 호출합니다. */
        void update( UnixMilliseconds now );
        /**
         * @brief 서버 사이에 나누는 휘발 저장소를 받습니다(빌려 쓴다, 서비스보다 오래 산다). 키트 조립이 `start` 에서 부릅니다.
         * @details 쓰는 곳: 주소 단위 시도 한도(`login/rate/<주소 다이제스트>` 짧은 창 · `login/attempt/<주소 다이제스트>` 긴 창, INCR + TTL — 서버 여럿 · 워커 여럿이 한 셈을 나눈다, 감사 O-14),
         *          비밀번호 로그인의 (이름, 주소) 쌍 시도 창(`login/pair/<다이제스트>`, INCR + TTL `_lockout`, 로그인이 되면 지운다),
         *          비밀번호 로그인의 주소 창(`login/address/<다이제스트>`, TTL `_addressLockout`, 지우지 않는다)과 계정 창(낯선 곳 `login/account/<다이제스트>` · 낯익은 곳
         *          `login/familiar-account/<다이제스트>`, TTL `_accountLockout`, 로그인이 되면 센 쪽을 지운다), 낯익은 곳 표지(`login/familiar/<다이제스트>`, 로그인이 되면 TTL `_familiarLocationLifetime` 으로 쓴다),
         *          외부 로그인 nonce(`login/nonce/<nonce>`, 없을 때만 쓰고 로그인에서 지운다 — 한 번만 쓴다, 감사 O-13).
         *          다이제스트는 비밀 소금(`_limitSalt`)을 쓴 키 해시라 캐시 키에 원격 주소 · 이름이 남지 않는다. 붙이기 전의 시도는 모두 `kUnavailable` 이다(fail-closed).
         */
        void attachCache( CacheStoreRouter* pRouter );
        /** @brief 외부 로그인에 쓸 nonce 를 냅니다. 결과는 `IssueLoginNonce` 완료의 `_loginNonce` 입니다. 주소마다의 짧은 시도 창을 함께 씁니다(nonce 로 캐시를 채우지 못하게). */
        void issueLoginNonce( uint64 clientKey, uint64 requestTag );

        // 요청 함수들이다. 결과는 같은 @p requestTag 로 `takeCompletions` 에서 받는다. 시도 제한이나 빌드 버전에 걸리면 작업을 맡기지 않고 바로 완료를 쌓는다.
        // 비밀번호를 해시하는 요청(가입 · 로그인 · 이름 연동)은 해시 줄에 자리가 없으면 읽기 전에 `kBusy`(다시 시도)로 끝난다 — 계정이 있든 없든 같은 답이다.
        /** @brief 이름 · 비밀번호로 가입합니다. @p clientKey 는 로그인과 같은 시도 제한의 단위입니다. */
        void registerAccount( const LoginCredential& credential, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /** @brief 서버가 스스로 계정을 만듭니다(개발용 시드 계정). 클라이언트 요청이 아니라 시도 제한을 쓰지 않습니다. @p accountID 가 0 이 아니면 그 id 로 만듭니다. */
        void seedAccount( const LoginCredential& credential, UnixMilliseconds now, uint64 requestTag, uint64 accountID = 0 );
        /** @brief 비밀번호로 로그인합니다. @p clientKey 는 시도 제한의 단위이며 원격 주소 해시로, 바인딩이 정합니다. */
        void login( const LoginCredential& credential, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /** @brief 장치 비밀로 들어옵니다. 장치 비밀은 32 B 이며 클라이언트가 로컬에 봉인해 저장합니다. 그 장치의 게스트 계정이 없으면 만듭니다. */
        void guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize], const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now,
                         uint64 requestTag );
        /** @brief 외부 제공자 티켓(ID 토큰, 액세스 토큰)으로 들어옵니다. 없는 제공자는 `ProviderUnavailable` 입니다. */
        void platformLogin( string_view provider, const SecretBytes& ticketBytes, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /** @brief 토큰으로 돌아옵니다. 같은 세션을 쓰고 비밀은 새로 받으며, 이전 토큰은 무효가 됩니다. */
        void resumeSession( const LoginSessionToken& token, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /** @brief 토큰을 확인합니다. 상태는 바꾸지 않습니다. */
        void validateSession( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag );
        void logout( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag );
        /** @brief 게임 서버 @p serverID 로 가는 UDP 접속 티켓을 발급합니다. 세션이 살아 있어야 합니다. */
        void issueGameTicket( const LoginSessionToken& token, const hashed_string& serverID, UnixMilliseconds now, uint64 requestTag );
        /** @brief 계정의 세션을 끊습니다. 운영, 제재, 게임 규칙에서 부릅니다. 이 프로세스에 접속해 있으면 `Revoked` 이벤트가 발생합니다. */
        void revokeAccountSessions( uint64 accountID, LoginRevokeReason reason, UnixMilliseconds now, uint64 requestTag );
        /** @brief 세션 계정에 이름 · 비밀번호를 잇습니다. 해시를 돌리므로 @p clientKey 는 가입 · 로그인과 같은 시도 제한의 단위입니다(로그인한 사용자도 해시 줄을 제한 없이 잡지 못한다). */
        void linkCredential( const LoginSessionToken& token, const LoginCredential& credential, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /**
         * @brief 세션 계정에 외부 계정을 잇습니다. 비밀번호가 있는 계정은 제공자 확인 앞에서 @p password 를 다시 확인한다(탈퇴와 같은 시도 창 · 해시 줄). 틀리면 `WrongCredentials` 이고 제공자에 묻지 않는다.
         * @details 비밀번호가 없는 계정(게스트 · 외부 로그인만)은 @p password 를 보지 않는다. @p clientKey 는 로그인과 같은 시도 제한의 단위다.
         */
        void linkPlatform( const LoginSessionToken& token, string_view provider, const SecretBytes& ticketBytes, const SecretText& password, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        void unlinkPlatform( const LoginSessionToken& token, string_view provider, UnixMilliseconds now, uint64 requestTag );
        void listLinks( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag );
        /** @brief 이의 신청을 냅니다. @p accountID 는 서버가 연결에서 정한 값이며 @p clientKey 는 로그인과 같은 시도 제한의 단위입니다. */
        void submitAppeal( uint64 accountID, ServiceSanctionKind kind, string_view text, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /** @brief 걸린 제재를 조회합니다. 제한은 `submitAppeal` 과 같습니다. */
        void readSanctions( uint64 accountID, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        /**
         * @brief 탈퇴를 예약합니다. 유예 시간이 지나면 계정을 지우고 세션을 끊습니다. 유예 안에 다시 로그인해 `cancelDeletion` 으로 취소할 수 있습니다.
         * @details 비밀번호가 있는 계정은 @p password 를 다시 확인한다(세션 토큰만 훔쳐도 계정을 지우지 못하게). 로그인과 같은 시도 창(`acceptCredentialAttempt`)과 해시 줄을 지나므로
         *          @p clientKey 는 로그인과 같은 단위다. 틀리면 `WrongCredentials` 이다. 비밀번호가 없는 계정(게스트 · 외부 로그인만)은 확인할 비밀이 없어 @p password 를 보지 않는다.
         */
        void requestDeletion( const LoginSessionToken& token, const SecretText& password, uint64 clientKey, UnixMilliseconds now, uint64 requestTag );
        void cancelDeletion( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag );
        /** @brief 예약 시각이 지난 탈퇴 계정을 @p maxCount 개까지 지웁니다. 예약 작업이 분마다 부르며 완료는 없습니다. */
        void deleteDueAccounts( UnixMilliseconds now, int32 maxCount );
        /** @brief 세션의 연결이 끊겼을 때 부릅니다. 재접속 유예를 시작하며 완료는 없고 `Disconnected` 이벤트만 발생합니다. */
        void markDisconnected( uint64 sessionID, UnixMilliseconds now );
        /**
         * @brief 요청 @p requestTag 를 보낸 연결이 닫혔을 때 부릅니다. 저장소 커밋을 아직 맡기지 않았으면(시도 창 · 읽기 · 해시 · 외부 확인 단계) 커밋하지 않고 `kUnavailable` 로 끝낸다.
         * @details 로그인 커밋은 앞 세션 철회와 새 세션을 한 트랜잭션에 쓴다(`LoginStoreLogic::stageSessionOpen`). 커밋을 맡긴 뒤에 닫힌 연결은 그 트랜잭션이 그대로 끝나고,
         *          새 세션은 재접속 유예로 남는다(`AccountService::handleCompletion`).
         */
        void abandonRequest( uint64 requestTag );
        /** @brief 접속해 있는 세션 @p maxCount 개를 돌아가며 다시 읽습니다. 서버가 여러 대일 때 버스 알림을 놓친 변경을 찾아냅니다. */
        void refreshOnlineSessions( UnixMilliseconds now, int32 maxCount );

        void takeCompletions( vector<LoginCompletion>& outListCompletion ) { _completionBuffer.takeAll( outListCompletion ); }
        void pollEvents( vector<LoginEvent>& outListEvent ) { _eventBuffer.takeAll( outListEvent ); }
        /** @brief 이 프로세스에 접속해 있지 않은 세션을 끊은 기록입니다. 밀려남과 운영 조치가 해당하며, 바인딩이 버스로 다른 서버에 알립니다. */
        void pollRemoteRevocations( vector<LoginEvent>& outListEvent ) { _remoteRevokeBuffer.takeAll( outListEvent ); }
        /** @brief 다른 서버가 이 세션을 끊었음을 버스로 받았을 때 부릅니다. 이 프로세스에 접속해 있으면 접속 테이블에서 빼고 `Revoked` 이벤트를 냅니다. */
        void recordRevokedElsewhere( AccountID accountID, uint64 sessionID, LoginRevokeReason reason );

        // IAccountDirectory 구현이다. 이 프로세스에 접속해 있는 계정만 메모리에서 조회하며 저장소는 읽지 않는다
        [[nodiscard]] bool tryGetIdentity( AccountID accountID, AccountIdentity& outIdentity ) const override;
        [[nodiscard]] bool tryGetIdentityByDisplayName( string_view displayName, AccountIdentity& outIdentity ) const override;
        bool               isAccountOnline( AccountID accountID ) const override { return _mapAccountToSession.find( accountID ) != _mapAccountToSession.end(); }

        /** @brief 맡겨 두고 아직 끝나지 않은 요청 수입니다. 외부 확인 대기 · 캐시 요청 · 해시 줄의 자리도 포함합니다. */
        int32 getPendingCount() const;
        /** @brief 이 프로세스에 접속해 있는 계정의 현재 세션 id 입니다. 없으면 0입니다. */
        uint64 findOnlineSessionID( AccountID accountID ) const;

    private:
        /** @brief 외부 제공자의 확인을 기다리는 요청입니다(확인 완료 람다가 값으로 잡는다). */
        struct PendingVerification
        {
            LoginSessionToken _token{}; ///< LinkPlatform
            string            _provider{};
            string            _storeURL{};
            uint64            _requestTag{ 0 };
            UnixMilliseconds  _now{ 0 };
            LoginOperation    _operation{ LoginOperation::PlatformLogin };
            uint8             _bUpdateRecommended{ SW_FALSE };
        };

        /** @brief 제공자 하나에 맡긴 요청(확인 · 철회)의 열쇠입니다. 번호는 제공자마다 따로 센다. */
        struct ProviderRequestKey
        {
            const IPlatformLoginProvider* _pProvider{ nullptr };
            uint64                        _requestID{ 0 };

            bool   operator==( const ProviderRequestKey& other ) const { return _pProvider == other._pProvider && _requestID == other._requestID; }
            uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _pProvider, _requestID ); }
        };

        /**
         * @brief 해시 줄에 들어가도 된다는 증표입니다. 모든 계정이 같이 쓰는 해시 줄(`submitPasswordCall`)은 이것을 받으므로, 시도 제한을 거치지 않은 해시 경로를 만들 수 없다.
         * @details 만드는 곳은 `acceptPasswordAttempt` 의 허용 완료(클라이언트 요청)와 `seedAccount`(서버가 만드는 시드) 둘이다.
         */
        class PasswordHashAdmission
        {
            friend class LoginLogic;
            PasswordHashAdmission() {}
        };

        /**
         * @brief 주소 @p clientKey 의 짧은 시도 창(`login/rate/`, `_attemptBurst` · `_attemptRefill` 를 옮긴 서버 전체 창)을 하나 세고, 허용이면 @p onAllowed 를 부릅니다.
         * @details 넘으면 `kRateLimited` 와 기다릴 시간, 캐시가 없거나 세지 못하면 `kUnavailable` 완료를 쌓는다(fail-closed).
         */
        template <typename TContinue>
        void acceptAttemptRate( uint64 clientKey, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAllowed );
        /** @brief `acceptAttemptRate` 를 지난 뒤 주소의 긴 시도 창(`login/attempt/`, `_sharedAttemptLimit` · `_sharedAttemptSpan`)도 하나 세고, 허용이면 @p onAllowed 를 부릅니다. */
        template <typename TContinue>
        void acceptAttempt( uint64 clientKey, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAllowed );
        /** @brief `acceptAttempt` 를 지나면 해시 줄 증표를 만들어 @p onAccepted( const PasswordHashAdmission&, LoginGrant&& ) 에 넘깁니다. 증표는 허용 완료 안에서만 생긴다. */
        template <typename TContinue>
        void acceptPasswordAttempt( uint64 clientKey, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAccepted );
        /**
         * @brief 비밀번호 로그인의 마지막 시도 창인 계정 창(`_maxAccountFailedCount` · `_accountLockout`)을 세고, 허용이면 해시를 맡깁니다. 규칙 밖 이름(키가 빈)은 세지 않는다.
         * @details 그 (이름, 주소) 의 낯익은 곳 표지가 있으면 `login/familiar-account/`, 없으면 `login/account/` 를 센다(Microsoft Entra 스마트 잠금). 표지를 읽지 못하면 `kUnavailable` 이다.
         */
        void acceptAccountAttempt( const PasswordHashAdmission& admission, LoginGrant&& grant, uint64 requestTag, LoginCallInput&& input );
        /**
         * @brief 이미 있는 비밀번호를 확인하는 요청(로그인 · 탈퇴 재인증)의 시도 창을 차례로 세고, 모두 허용이면 해시를 맡깁니다. @p nameKey 는 정규화한 이름 키이고 규칙 밖 이름이면 비어 있습니다.
         * @details 주소 짧은 창 · 긴 창 → (이름, 주소) 쌍 → 주소 → 계정 창 순서다. 거절은 `input._operation` 의 완료로 쌓는다.
         */
        void acceptCredentialAttempt( uint64 clientKey, const string& nameKey, LoginGrant&& grant, LoginCallInput&& input );
        /** @brief 시도 창을 지난 nonce 발급입니다. nonce 를 만들어 휘발 저장소에 없을 때만 씁니다. */
        void submitLoginNonce( uint64 requestTag );
        /** @brief 가입의 해시 · 커밋을 맡깁니다(`registerAccount` · `seedAccount`). */
        void submitRegistration( const PasswordHashAdmission& admission, const LoginCredential& credential, UnixMilliseconds now, uint64 requestTag, uint64 seedAccountID = 0 );
        /**
         * @brief 서버 전체 창 @p key 를 하나 세고(`SharedWindowCounter`) 허용이면 @p onAllowed 를 부릅니다.
         * @details 넘으면 `kRateLimited` 와 기다릴 시간(창 길이), 저장소가 세지 못하면 `kUnavailable` 이다. 로그인 성공 · 실패 판정은 이 뒤의 단계가 한다.
         */
        template <typename TContinue>
        void recordSharedAttempt( const string& key, const SharedWindowLimit& limit, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAllowed );
        /** @brief `<접두사><(주소, 이름) 키 해시 32 자>` 시도 키를 만듭니다. 소금은 `_limitSalt` 입니다. 암호 연산이 실패하면 false 입니다. */
        [[nodiscard]] bool tryMakeLimitKey( const utf8* pPrefix, uint64 clientKey, string_view nameKey, string& outKey ) const;
        /** @brief 제공자를 찾아 확인을 맡깁니다. 표 검사와 서버 nonce 소비는 앞 단계 `prepareVerification` 이 끝냈습니다. */
        void startVerification( LoginOperation operation, string_view provider, const SecretBytes& ticketBytes, const LoginSessionToken& token, const LoginGrant& buildGrant,
                                UnixMilliseconds now, uint64 requestTag );
        /** @brief 철회할 제공자가 있으면 주기마다 철회 대기열을 읽고, 끝난 철회의 항목을 지웁니다. `update` 가 부릅니다. */
        void updateRevocations( UnixMilliseconds now );
        void pushImmediate( LoginOperation operation, uint64 requestTag, LoginServiceResult result, const LoginGrant& grant );
        /** @brief 연결이 닫혀 커밋하지 않을 요청인지입니다(`abandonRequest`). */
        [[nodiscard]] bool isAbandoned( uint64 requestTag ) const { return _uniqueSetAbandonedTag.count( requestTag ) != 0; }
        /** @brief 빌드 버전을 확인합니다. 최소 버전 미만이면 `UpdateRequired` 이고 @p outGrant 에 상점 주소를 채웁니다. 권장 버전 미만이면 Ok 와 `_bUpdateRecommended` 를 반환합니다. */
        LoginServiceResult evaluateClientBuild( const AccountClientInfo& clientInfo, LoginGrant& outGrant ) const;
        /** @brief 빌드 버전을 확인합니다(`evaluateClientBuild`). 받지 않는 빌드면 그 결과로 즉시 완료를 쌓고 false 입니다. */
        [[nodiscard]] bool tryAcceptBuild( LoginOperation operation, const AccountClientInfo& clientInfo, uint64 requestTag, LoginGrant& outBuildGrant );
        /** @brief 외부 확인의 사전 준비입니다. 제공자와 표 크기를 보고, 서버 nonce 를 쓰는 제공자면 휘발 저장소에서 nonce 를 지운 뒤 `startVerification` 으로 넘깁니다. */
        void prepareVerification( LoginOperation operation, string_view provider, const SecretBytes& ticketBytes, const LoginSessionToken& token,
                                  const LoginGrant& buildGrant, UnixMilliseconds now, uint64 requestTag );
        void finishVerification( const PendingVerification& pending, const PlatformLoginVerification& verification );
        /** @brief @p accountID 에 세션이 없으면 그 신원(신원 표 · 이름 키 표)을 지웁니다. 세션이 빠진 계정만 부른다. */
        void removeIdentityIfOffline( AccountID accountID );
        /** @brief 요청 하나의 저장 일을 맡깁니다. 완료가 `applyCompletion` 으로 간다. */
        void submitCall( LoginCallInput&& input );
        /** @brief 세션 토큰만 싣는 요청을 맡깁니다. */
        void submitTokenCall( LoginOperation operation, const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag );
        /**
         * @brief 비밀번호를 해시하는 요청(가입 · 로그인 · 이름 연동 · 탈퇴 재인증)을 맡깁니다. 해시 줄 자리(티켓)를 먼저 잡고, 없으면 `kBusy` 로 끝내고 false 입니다.
         * @details 가입 · 연동: 형식 확인 → 해시(새 솔트) → 커밋. 로그인: 읽기(`readLoginChallenge`) → 해시 → 커밋(`passwordLogin`). 탈퇴 · 외부 연동 재인증: 읽기(`readSessionChallenge`) → 해시 → 커밋(`requestDeletion` · `confirmPassword`).
         */
        bool submitPasswordCall( const PasswordHashAdmission& admission, LoginCallInput&& input );
        /**
         * @brief 세션의 비밀번호 재인증이 필요한 요청(탈퇴 · 외부 연동)을 시작합니다. 먼저 계정에 비밀번호가 있는지 읽고(`readSessionChallenge`), 있으면 시도 창 · 해시 줄 · 확인으로 보내고(`acceptCredentialAttempt`),
         * 없으면 바로 이어 갑니다(탈퇴는 예약, 외부 연동은 제공자 확인).
         */
        void submitSessionChallengeRead( uint64 clientKey, LoginCallInput&& input );
        /** @brief 비밀번호 확인을 마친(또는 필요 없는) 외부 연동을 제공자 확인으로 잇습니다. */
        void resumeLinkPlatform( const LoginCallInput& input );
        /** @brief 로그인의 읽기 단계를 맡깁니다. */
        void submitLoginRead( uint64 callID );
        /** @brief 비밀번호 요청 @p callID 의 해시를 줄에 맡깁니다(자리는 요청이 든 티켓). */
        void submitPasswordHash( uint64 callID, LoginPasswordCall& call );
        /** @brief 끝난 해시 하나를 다음 단계(커밋)로 잇습니다. */
        void continueAfterHash( const PasswordHashCompletion& completion );
        /** @brief 비밀번호 요청을 끝냅니다 — 비밀번호를 지우고 완료를 적용합니다. */
        void finishPasswordCall( uint64 callID, LoginCompletion&& completion, const LoginStoreResult& serviceResult );
        /** @brief 끊김 · 세션 다시 읽기 · 탈퇴 정리 일을 맡깁니다. 응답이 없다. */
        void                  submitMaintenance( LoginMaintenanceInput&& input );
        static LoginCallInput makeCallInput( LoginOperation operation, uint64 requestTag, UnixMilliseconds now );
        /** @brief 저장 일이 가져갈 도구와 설정의 복사입니다. */
        LoginStoreContext makeStoreContext() const;
        /** @brief 저장 일의 완료입니다. 밀려남, 오프라인, 끊김, 온라인, 이벤트 순서로 적용합니다. */
        void applyCompletion( LoginCompletion&& completion, const LoginStoreResult& serviceResult );
        /** @brief 철회 대기열 읽기의 완료입니다. 읽은 항목의 비밀을 풀어 제공자에 철회를 맡깁니다. */
        void applyRevocationScan( ServiceScanPage<LoginRevocationEntry>&& page, bool bReadOk, UnixMilliseconds now );

    private:
        EventBuffer<LoginEvent>      _eventBuffer;
        EventBuffer<LoginEvent>      _remoteRevokeBuffer;
        EventBuffer<LoginCompletion> _completionBuffer;
        LoginTicketAuthority         _ticketAuthority;
        Secret32                     _limitSalt; ///< 시도 키의 주소 · 이름을 가리는 소금(티켓 주 키에서 뽑는다, `initialize`)
        PROPERTY( Transient )
        LoginLogicDesc                                                     _settings;
        RegistrationList<IPlatformLoginProvider>                           _registeredPlatformProvider; ///< 이름은 제공자 이름이다. 빈 이름 · 겹치는 이름은 이 형식이 거절한다
        PendingRequestTable<ProviderRequestKey, PlatformLoginVerification> _verifications;              ///< 제공자의 확인을 기다리는 요청(완료가 `finishVerification` 으로 잇는다)
        vector<PlatformLoginVerification>                                  _listVerificationScratch;
        vector<PlatformLoginRevocation>                                    _listRevocationScratch;
        PendingRequestTable<ProviderRequestKey, PlatformLoginRevocation>   _revocations; ///< 제공자에 맡긴 연동 철회(완료가 대기열 항목을 지운다)
        PROPERTY( Transient )
        unordered_map<uint64, uint64>                        _mapAccountToSession;  ///< 이 프로세스에 접속해 있는 계정에서 세션으로 가는 맵이다
        unordered_map<uint64, AccountIdentity>               _mapAccountToIdentity; ///< 접속해 있는 계정의 신원이다. 디렉터리가 쓴다
        unordered_map<string, uint64>                        _mapNameKeyToAccount;  ///< 소문자 이름에서 계정으로 가는 맵이다. 접속해 있는 계정만 담는다
        ILoginCrypto*                                        _pCrypto;
        const RemoteConfig*                                  _pRemoteConfig;
        const LoginSecretVault*                              _pSecretVault;
        size_t                                               _refreshCursor;
        ServicePeriodicJob                                   _revocationScanJob;       ///< 철회 대기열 읽기이다(`_revocationScan` 주기)
        string                                               _revocationScanCursor;    ///< 다음 철회 대기열 읽기가 이 키 뒤에서 잇는다. 비면 처음부터 읽는다
        ServiceBackfillJob                                   _deletionReplay;          ///< 판이 오른 탈퇴 훅 다시 돌기(`LoginStoreLogic::replayAccountDeletionHook`)
        Duration                                             _deletionReplayRollout{}; ///< 다시 돌기의 순차 배포 창(`setAccountDeletionHook`)
        ServiceStoreTracker                                  _store;                   ///< 저장소에 맡긴 일의 앞이다
        Subscription                                         _cacheReplyOwner;         ///< 라우터 답의 주인 몫(`attachCache` 가 열고 `shutdown` 이 놓는다)
        CacheStoreRouter*                                    _pRouter{ nullptr };      ///< 서버 사이에 나누는 휘발 저장소이다(빌려 쓴다, `attachCache`)
        SharedWindowCounter                                  _sharedWindow;            ///< 서버 전체 시도 창(주소의 짧은 창 · 긴 창 · (이름, 주소) 쌍 창)을 센다. `attachCache` 가 붙이고 `shutdown` 이 뗀다
        vector<AccountDeletionHookEntry>                     _listAccountDeletionHook; ///< 탈퇴 뒤 키트 정리 훅(`setAccountDeletionHook`)
        PasswordHashQueue                                    _hashQueue;               ///< 비밀번호 해시 줄(작업 풀 위, 상한 있음). 아래 요청 표보다 먼저 선다 — 요청이 든 티켓이 먼저 사라진다
        unordered_map<uint64, unique_ptr<LoginPasswordCall>> _mapPasswordCall;         ///< 진행 중인 비밀번호 요청(단계 사이에 입력 · 티켓 · 문제를 든다)
        unordered_map<uint64, uint64>                        _mapHashJobToCall;        ///< 해시 줄의 일 번호 → 비밀번호 요청 번호
        vector<PasswordHashCompletion>                       _listHashCompletionScratch;
        unordered_set<uint64>                                _uniqueSetAbandonedTag; ///< 연결이 닫혀 커밋하지 않을 요청 태그(완료를 쌓을 때 뺀다)
        IDAllocator<uint64>                                  _passwordCallIDAllocator;
    };
} // namespace sw
