#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginStoreLogic.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct LoginLogicInternal
        {
            static constexpr utf8   kMinimumBuildKey[]          = "account.minimum_build.";
            static constexpr utf8   kRecommendedBuildKey[]      = "account.recommended_build.";
            static constexpr utf8   kStoreURLKey[]              = "account.store_url.";
            static constexpr utf8   kRateKeyPrefix[]            = "login/rate/"; // `_attemptBurst` 를 옮긴 짧은 창. 긴 창(`login/attempt/`)과 셈이 섞이지 않게 접두를 가른다
            static constexpr utf8   kAttemptKeyPrefix[]         = "login/attempt/";
            static constexpr utf8   kPairKeyPrefix[]            = "login/pair/";
            static constexpr utf8   kAddressKeyPrefix[]         = "login/address/";          // 비밀번호 로그인만 세는 주소 창. 가입 · 연동까지 세는 `login/attempt/` 와 셈을 가른다
            static constexpr utf8   kAccountKeyPrefix[]         = "login/account/";          // 낯선 곳(그 이름으로 들어온 적 없는 주소)의 계정 창
            static constexpr utf8   kFamiliarAccountKeyPrefix[] = "login/familiar-account/"; // 낯익은 곳의 계정 창. 낯선 곳의 실패가 채우지 못한다(Microsoft Entra 스마트 잠금)
            static constexpr utf8   kFamiliarKeyPrefix[]        = "login/familiar/";         // 그 (이름, 주소) 로 로그인에 성공했다는 표지. `_familiarLocationLifetime` 동안 산다
            static constexpr uint64 kAccountKeyAddress          = 0;                         ///< 계정 창 키는 주소를 섞지 않는다(이름 하나에 창 하나)
            static constexpr utf8   kNonceKeyPrefix[]           = "login/nonce/";
            static constexpr utf8   kLimitSaltLabel[]           = "sw-login-limit-salt-v1";

            static constexpr const utf8* kDeletionReplayJobID          = "account.after_delete_replay";
            static constexpr int32       kDeletionReplayAccountsPerRun = 32;                                                              ///< 저장소 일 하나가 다시 부르는 계정 상한. 훅마다 계정의 표를 지우므로 작게 잡고, 남으면 다음 틱에 다시 맡겨 로그인 일이 사이에 낀다
            static constexpr Duration    kDeletionReplayInterval       = Duration::fromSeconds( 10 * constant::time::kSecondsPerMinute ); ///< 저장소 문제로 멈추면 다음 회차가 잇는다

            /** @brief 돌아가며 다시 읽는 차례가 해시 맵의 순서에 기대지 않게(결정적이게) 계정 id 로 정렬합니다. */
            struct SessionRefLess
            {
                bool operator()( const LoginSessionRef& left, const LoginSessionRef& right ) const { return left._accountID < right._accountID; }
            };

            static string makeNameKey( string_view displayName ) { return StringUtil::toLower( displayName ); }

            /** @brief 이미 있는 비밀번호를 확인하는 요청(로그인 · 탈퇴 · 외부 연동의 재인증)이면 true 입니다. 읽기(문제) → 해시 → 커밋 세 단계이고, 가입 · 이름 연동은 새 솔트로 해시 → 커밋 두 단계다. */
            static bool isVerifyOperation( LoginOperation operation )
            {
                return operation == LoginOperation::Login || operation == LoginOperation::RequestDeletion || operation == LoginOperation::LinkPlatform;
            }

            static string makeConfigKey( const utf8* pPrefix, string_view platform )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%#%#", pPrefix, platform );
                return key.toString();
            }
        };
    } // namespace

    /** @brief 로그인 요청 하나의 입력입니다. 저장소 스레드가 읽는 값 복사이고, 돈 뒤 비밀(비밀번호 · 장치 비밀 · 외부 주체)을 지운다. */
    struct LoginCallInput
    {
        LoginCredential     _credential{};
        LoginSessionToken   _token{};
        hashed_string       _serverID{};
        string              _provider{};
        string              _subject{};
        string              _displayNameHint{};
        string              _storeURL{};
        vector<uint8>       _listSealedLinkSecret{}; ///< 외부 로그인이 준 연동 비밀(이미 암호화됨). 없으면 비어 있다
        SecretBytes         _ticketBytes{};          ///< 외부 연동(LinkPlatform)의 제공자 티켓. 비밀번호 확인을 마친 뒤 제공자 확인으로 넘기려고 든다
        uint64              _accountID{ 0 };
        uint64              _requestTag{ 0 };
        UnixMilliseconds    _now{ 0 };
        LoginOperation      _operation{ LoginOperation::Login };
        LoginRevokeReason   _revokeReason{ LoginRevokeReason::Administrative };
        string              _appealText{};
        ServiceSanctionKind _sanctionKind{ ServiceSanctionKind::Suspend };
        Secret32            _deviceSecret{};
        string              _attemptPairKey{};     ///< 비밀번호 로그인의 (이름, 주소) 시도 키. 서비스 스레드만 쓰고, 로그인이 되면 지운다
        string              _attemptAccountKey{};  ///< 비밀번호 로그인의 계정(이름) 시도 키. 규칙 밖 이름이면 비어 있다. 낯익은 곳이면 낯익은 곳의 창 키로 바뀐다. 로그인이 되면 지운다
        string              _familiarAccountKey{}; ///< 낯익은 곳의 계정 창 키. 규칙 밖 이름이면 비어 있다
        string              _familiarKey{};        ///< 이 (이름, 주소) 의 낯익은 곳 표지 키. 규칙 밖 이름이면 비어 있다. 로그인이 되면 쓴다
        uint8               _bUpdateRecommended{ SW_FALSE };

        /** @brief 빌드 확인 결과 @p buildGrant 의 권장 표시와 상점 주소를 싣습니다. */
        void setBuildGrant( const LoginGrant& buildGrant )
        {
            _bUpdateRecommended = buildGrant._bUpdateRecommended;
            _storeURL           = buildGrant._storeURL;
        }
        /** @brief 성공한 완료 @p inoutCompletion 에 권장 표시와 상점 주소를 옮깁니다. */
        void applyBuildGrant( LoginCompletion& inoutCompletion ) const
        {
            if ( inoutCompletion._result != LoginResult::Ok || _bUpdateRecommended == SW_FALSE )
                return;
            inoutCompletion._grant._bUpdateRecommended = SW_TRUE;
            inoutCompletion._grant._storeURL           = _storeURL;
        }
    };

    /** @brief 저장 일이 저장소 스레드로 가져가는 도구와 설정입니다(`LoginLogic::makeStoreContext`). 설정은 값 복사이고 도구 둘은 저장소 스레드가 읽기만 한다. */
    struct LoginStoreContext
    {
        ILoginCrypto*               _pCrypto{ nullptr };
        const LoginTicketAuthority* _pAuthority{ nullptr };
        LoginLogicDesc              _settings{};
    };

    /** @brief 끊김, 세션 다시 읽기, 탈퇴 정리의 입력입니다. 완료가 없고 부작용만 있습니다. */
    struct LoginMaintenanceInput
    {
        vector<LoginSessionRef>          _listOnline{};
        uint64                           _disconnectedSessionID{ 0 };
        UnixMilliseconds                 _now{ 0 };
        int32                            _deleteCount{ 0 };
        vector<AccountDeletionHookEntry> _listAccountDeletionHook{}; ///< 탈퇴 정리가 부를 키트 훅(정리 일에만 싣는다)
    };

    /**
     * @brief 진행 중인 비밀번호 요청 하나입니다(가입 · 로그인 · 이름 연동 · 탈퇴 재인증). 서비스 스레드만 만지고, 단계 사이에 입력 · 해시 줄 자리 · 로그인 문제를 듭니다.
     * @details 비밀번호는 로그인 · 탈퇴 재인증이 끝날 때까지 든다(커밋이 "그사이 바뀌었다" 고 하면 다시 해시한다). 가입 · 연동은 해시를 맡기며 지운다. 저장소 일로는 가지 않는다.
     */
    struct LoginPasswordCall
    {
        LoginCallInput                    _input{};
        optional<PasswordHashReservation> _ticket{};    ///< 해시 줄 자리 — 해시를 맡기면 줄이 가져간다
        PasswordHashChallenge             _challenge{}; ///< 로그인의 읽기 단계가 낸 문제
        PasswordHashRecord                _prepared{};  ///< 가입 · 연동의 새 비밀번호, 로그인의 다시 해시(새 솔트 · 설정 매개변수)
        int32                             _restartCount{ 0 };
    };

    namespace
    {
        /** @brief 로그인 요청 · 정리 일이 완료로 넘기는 값입니다. */

        struct LoginCallResult
        {
            LoginCompletion  _completion{};
            LoginStoreResult _serviceResult{};
        };

        /** @brief 비밀번호 로그인의 읽기 단계가 넘기는 값입니다. */
        struct LoginChallengeReadResult
        {
            PasswordHashChallenge _challenge{};
            LoginServiceResult    _result{ LoginResult::Ok };
        };

        /** @brief 비밀번호 로그인의 커밋 단계가 넘기는 값입니다. `_bHashStale` 이면 그사이 솔트 · 매개변수가 바뀌어 읽기부터 다시 한다. */
        struct PasswordLoginResult
        {
            LoginCallResult _done{};
            uint8           _bHashStale : 1;

            PasswordLoginResult()
                : _bHashStale{ SW_FALSE }
            {
            }
        };

        /** @brief 저장소 스레드에서 도는 로그인 일입니다. 서비스 멤버를 만지지 않고 인자로 받은 값만 씁니다. */
        struct LoginStoreJobs
        {
            static LoginCallResult runCall( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                            LoginCallInput& inoutInput )
            {
                LoginCallInput& input = inoutInput;
                LoginCallResult done;
                done._completion._operation  = input._operation;
                done._completion._requestTag = input._requestTag;
                runOperation( connection, context, input, done );
                // 워커를 떠나면 비밀번호, 장치 비밀, 외부 주체를 보관하지 않는다. 별도로 지우기(secureZero)는 하지 않으며 서버의 관례를 따른다.
                input._credential._password.secureZero();
                input._subject.clear();
                input._deviceSecret.secureZero();
                return done;
            }

            static void runOperation( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                      LoginCallInput& input, LoginCallResult& done )
            {
                LoginCompletion&       completion = done._completion;
                LoginStoreLogic        logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, done._serviceResult };
                const UnixMilliseconds now = input._now;
                switch ( input._operation )
                {
                    case LoginOperation::Register:
                    case LoginOperation::Login:
                    case LoginOperation::LinkCredential:
                    {
                        // 비밀번호 요청은 해시 줄을 지나는 길(`submitPasswordCall`)로만 온다 — 저장소 일에서 해시하지 않는다.
                        SW_ASSERT( false && "password requests go through LoginLogic::submitPasswordCall" );
                        completion._result = LoginServiceResult::fail( OnlineError::kUnavailable );
                        break;
                    }
                    case LoginOperation::GuestLogin:
                    {
                        completion._result = logic.guestLogin( input._deviceSecret.reveal(), now, completion._grant );
                        break;
                    }
                    case LoginOperation::PlatformLogin:
                    {
                        completion._result = logic.platformLogin( input._provider, input._subject, input._displayNameHint, &input._listSealedLinkSecret, now, completion._grant );
                        break;
                    }
                    case LoginOperation::Resume:
                    {
                        completion._result = logic.resumeSession( input._token, now, completion._grant );
                        break;
                    }
                    case LoginOperation::Validate:
                    {
                        completion._result = logic.validateSession( input._token, now, completion._identity, &completion._grant._revokeReason );
                        break;
                    }
                    case LoginOperation::Logout:
                    {
                        completion._result = logic.logout( input._token, now );
                        break;
                    }
                    case LoginOperation::IssueGameTicket:
                    {
                        completion._result = logic.issueGameTicket( input._token, input._serverID, now, completion._ticket );
                        break;
                    }
                    case LoginOperation::Revoke:
                    {
                        completion._result = logic.revokeAccountSessions( input._accountID, input._revokeReason, now );
                        break;
                    }
                    case LoginOperation::LinkPlatform:
                    {
                        completion._result = logic.linkPlatform( input._token, input._provider, input._subject, &input._listSealedLinkSecret, now, completion._identity );
                        break;
                    }
                    case LoginOperation::UnlinkPlatform:
                    {
                        completion._result = logic.unlinkPlatform( input._token, input._provider, now );
                        break;
                    }
                    case LoginOperation::ListLinks:
                    {
                        completion._result = logic.listLinks( input._token, now, completion._linkSummary );
                        break;
                    }
                    case LoginOperation::RequestDeletion:
                    {
                        // 비밀번호가 없는 계정만 여기서 끝난다(`LoginLogic::requestDeletion` 이 갈랐다). 있는 계정은 증명이 없어 저장 규칙이 거절한다.
                        bool bHashStale    = false;
                        completion._result = logic.requestDeletion( input._token, PasswordProof{}, now, completion._grant._deletionDue, bHashStale );
                        break;
                    }
                    case LoginOperation::CancelDeletion:
                    {
                        completion._result = logic.cancelDeletion( input._token, now );
                        break;
                    }
                    case LoginOperation::IssueLoginNonce:
                    {
                        completion._result = LoginServiceResult::fail( OnlineError::kInternal ); // 저장 일로 맡기지 않는다(`issueLoginNonce`)
                        break;
                    }
                    case LoginOperation::SubmitAppeal:
                    {
                        completion._result = logic.submitAppeal( input._accountID, input._sanctionKind, input._appealText, now );
                        if ( completion._result == LoginResult::Ok )
                            completion._result = logic.readSanctions( input._accountID, now, completion._listSanction );
                        completion._maxAppealCount = context._settings._maxAppealCount;
                        break;
                    }
                    case LoginOperation::ReadSanctions:
                    {
                        completion._result         = logic.readSanctions( input._accountID, now, completion._listSanction );
                        completion._maxAppealCount = context._settings._maxAppealCount;
                        break;
                    }
                }
                input.applyBuildGrant( completion );
            }

            static LoginStoreResult runMaintenance( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                                    const LoginMaintenanceInput& input )
            {
                LoginStoreResult serviceResult;
                LoginStoreLogic  logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, serviceResult };
                if ( input._disconnectedSessionID != 0 )
                    logic.markDisconnected( input._disconnectedSessionID, input._now );
                if ( input._listOnline.empty() == false )
                    logic.refreshSessions( input._listOnline, input._now );
                if ( input._deleteCount > 0 )
                    (void)logic.deleteDueAccounts( input._now, input._deleteCount, input._listAccountDeletionHook );
                return serviceResult;
            }

            /** @brief 비밀번호 요청의 완료 틀입니다(작업 종류 · 요청 태그). */
            static LoginCompletion makePasswordCompletion( const LoginPasswordCall& call )
            {
                LoginCompletion completion;
                completion._operation  = call._input._operation;
                completion._requestTag = call._input._requestTag;
                return completion;
            }

            /** @brief 비밀번호를 확인하는 요청의 읽기 단계입니다(저장소 스레드). 로그인은 @p loginName, 재인증(탈퇴 · 외부 연동)은 @p token 의 세션으로 계정을 찾는다. 비밀번호는 오지 않는다. */
            static LoginChallengeReadResult runReadChallenge( IServiceStoreConnection& connection, const LoginStoreContext& context, LoginOperation operation, const string& loginName, const LoginSessionToken& token,
                                                              UnixMilliseconds now )
            {
                LoginStoreResult         unused;
                LoginStoreLogic          logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, unused };
                LoginChallengeReadResult read;
                read._result = operation == LoginOperation::Login ? logic.readLoginChallenge( loginName, read._challenge ) : logic.readSessionChallenge( token, now, read._challenge );
                return read;
            }

            /** @brief 가입 · 이름 연동의 커밋 단계입니다(저장소 스레드). @p input 의 비밀번호는 이미 지웠다 — 해시를 마친 @p prepared 만 쓴다. */
            static LoginCallResult runPasswordRegisterOrLink( IServiceStoreConnection& connection, const LoginStoreContext& context, const LoginCallInput& input, const PasswordHashRecord& prepared )
            {
                LoginCallResult done;
                done._completion._operation  = input._operation;
                done._completion._requestTag = input._requestTag;
                LoginStoreLogic logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, done._serviceResult };
                if ( input._operation == LoginOperation::Register )
                {
                    uint64 accountID                        = 0;
                    done._completion._result                = logic.registerAccount( input._credential, prepared, &accountID, input._accountID );
                    done._completion._identity._accountID   = accountID;
                    done._completion._identity._displayName = input._credential._loginName;
                    return done;
                }
                done._completion._result = logic.linkCredential( input._token, input._credential, prepared, input._now, done._completion._identity );
                return done;
            }

            /** @brief 비밀번호 로그인의 커밋 단계입니다(저장소 스레드). */
            static PasswordLoginResult runPasswordLogin( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                                         const LoginCallInput& input, const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult )
            {
                PasswordLoginResult commit;
                commit._done._completion._operation  = input._operation;
                commit._done._completion._requestTag = input._requestTag;
                LoginStoreLogic logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, commit._done._serviceResult };
                bool            bHashStale       = false;
                commit._done._completion._result = logic.passwordLogin( challenge, hashResult, input._now, commit._done._completion._grant, bHashStale );
                commit._bHashStale               = bHashStale ? SW_TRUE : SW_FALSE;
                return commit;
            }

            /** @brief 탈퇴 재인증의 커밋 단계입니다(저장소 스레드). 해시를 마친 @p hashResult 가 맞으면 탈퇴를 예약한다. */
            static PasswordLoginResult runPasswordDeletion( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                                            const LoginCallInput& input, const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult )
            {
                PasswordLoginResult commit;
                commit._done._completion._operation  = input._operation;
                commit._done._completion._requestTag = input._requestTag;
                LoginStoreLogic logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, commit._done._serviceResult };
                bool            bHashStale       = false;
                commit._done._completion._result = logic.requestDeletion( input._token, PasswordProof{ &challenge, &hashResult }, input._now, commit._done._completion._grant._deletionDue, bHashStale );
                commit._bHashStale               = bHashStale ? SW_TRUE : SW_FALSE;
                return commit;
            }

            /** @brief 외부 연동 앞의 비밀번호 확인의 커밋 단계입니다(저장소 스레드). 상태를 바꾸지 않고 맞는지만 본다 — 맞으면 서비스가 제공자 확인으로 잇는다. */
            static PasswordLoginResult runPasswordConfirm( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                                           const LoginCallInput& input, const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult )
            {
                PasswordLoginResult commit;
                commit._done._completion._operation  = input._operation;
                commit._done._completion._requestTag = input._requestTag;
                LoginStoreLogic logic{ connection, *context._pCrypto, context._settings, *context._pAuthority, commit._done._serviceResult };
                bool            bHashStale       = false;
                commit._done._completion._result = logic.confirmPassword( input._token, PasswordProof{ &challenge, &hashResult }, input._now, bHashStale );
                commit._bHashStale               = bHashStale ? SW_TRUE : SW_FALSE;
                return commit;
            }

            /** @brief 이미 있는 비밀번호를 확인하는 요청(`isVerifyOperation`)의 커밋 단계를 작업 종류대로 고릅니다. */
            static PasswordLoginResult runPasswordCommit( IServiceStoreConnection& connection, const LoginStoreContext& context,
                                                          const LoginCallInput& input, const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult )
            {
                if ( input._operation == LoginOperation::RequestDeletion )
                    return runPasswordDeletion( connection, context, input, challenge, hashResult );
                if ( input._operation == LoginOperation::LinkPlatform )
                    return runPasswordConfirm( connection, context, input, challenge, hashResult );
                return runPasswordLogin( connection, context, input, challenge, hashResult );
            }
        };
    } // namespace

    LoginLogic::LoginLogic()
        : _eventBuffer{}
        , _remoteRevokeBuffer{}
        , _completionBuffer{}
        , _ticketAuthority{}
        , _limitSalt{}
        , _settings{}
        , _registeredPlatformProvider{ "LoginLogicPlatformProvider", RegistrationOrder::Insertion }
        , _verifications{}
        , _listVerificationScratch{}
        , _listRevocationScratch{}
        , _revocations{}
        , _mapAccountToSession{}
        , _mapAccountToIdentity{}
        , _mapNameKeyToAccount{}
        , _pCrypto{ nullptr }
        , _pRemoteConfig{ nullptr }
        , _pSecretVault{ nullptr }
        , _refreshCursor{ 0 }
        , _revocationScanJob{}
        , _revocationScanCursor{}
        , _deletionReplay{}
        , _store{}
        , _sharedWindow{}
        , _listAccountDeletionHook{}
        , _hashQueue{}
        , _mapPasswordCall{}
        , _mapHashJobToCall{}
        , _listHashCompletionScratch{}
        , _uniqueSetAbandonedTag{}
        , _passwordCallIDAllocator{}
    {
    }

    LoginLogic::~LoginLogic() = default; // 비밀번호 요청(`LoginPasswordCall`)이 이 파일에서 완전한 형식이다

    expected<void> LoginLogic::initialize( ServiceStore& store, ILoginCrypto& crypto, IPasswordHasher& hasher, TaskSubsystem& taskManager, const LoginLogicDesc& settings,
                                           const uint8 ( &arrTicketMasterKey )[LoginTicketAuthority::kMasterKeySize] )
    {
        const string rangeError = ConfigRangeUtil::describeRangeErrors( static_cast<const LoginSettings&>( settings ) );
        if ( rangeError.empty() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the login service refused its operating values (account kit _login)", rangeError } );
        const bool bAttemptLimitsOk = SharedWindowLimit::fromBucket( settings._attemptBurst, settings._attemptRefill ).isValid() &&
                                      SharedWindowLimit::fromWindow( settings._sharedAttemptLimit, settings._sharedAttemptSpan ).isValid();
        if ( bAttemptLimitsOk == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the login service needs _attemptBurst of at least 2 with a positive _attemptRefill, and a positive _sharedAttemptLimit and _sharedAttemptSpan (account kit)" } );
        PasswordHashQueueDesc hashSettings;
        hashSettings._maxConcurrentPasswordHashes = settings._maxConcurrentPasswordHashes;
        hashSettings._maxQueuedPasswordHashes     = settings._maxQueuedPasswordHashes;
        expected<void> queued                     = _hashQueue.initialize( taskManager, hasher, hashSettings );
        if ( queued.has_value() == false )
            return queued;
        _store.linkStore( &store );
        _pCrypto  = &crypto;
        _settings = settings;
        _revocationScanJob.setPeriod( settings._revocationScan );
        _ticketAuthority.initialize( &crypto, arrTicketMasterKey );
        // 시도 키의 주소 소금은 티켓 주 키에서 뽑는다. 서버 모두 같은 주 키를 가지므로 같은 주소가 같은 캐시 키로 모인다.
        if ( crypto.tryComputeKeyedHash( arrTicketMasterKey, LoginTicketAuthority::kMasterKeySize, reinterpret_cast<const uint8*>( LoginLogicInternal::kLimitSaltLabel ),
                                         static_cast<int32>( sizeof( LoginLogicInternal::kLimitSaltLabel ) - 1 ), _limitSalt.reveal(), Secret32::kSize ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "the login service could not derive the login attempt key salt" } );
        return {};
    }

    void LoginLogic::shutdown()
    {
        // 도는 해시는 끝까지 기다리고(워커가 쓰는 칸을 먼저 놓지 않는다) 답은 버린다 — 연결이 닫히며 호스트가 답 없는 요청을 끝낸다.
        _listHashCompletionScratch.clear();
        _hashQueue.shutdown( _listHashCompletionScratch );
        _listHashCompletionScratch.clear();
        for ( auto& entry : _mapPasswordCall )
        {
            entry.second->_input._credential._password.secureZero();
        }
        _mapPasswordCall.clear();
        _mapHashJobToCall.clear();
        _uniqueSetAbandonedTag.clear();
        _ticketAuthority.shutdown();
        _limitSalt.secureZero();
        _mapAccountToSession.clear();
        _mapAccountToIdentity.clear();
        _mapNameKeyToAccount.clear();
        _verifications.cancelAll(); // 답을 기다리던 요청은 버린다 — 연결이 닫히며 호스트가 답 없는 요청을 끝낸다
        _cacheReplyOwner.reset();   // 기다리던 캐시 답이 이 객체를 부르지 않게 한다
        _sharedWindow.shutdown();   // 시도 창의 답도 같다
        _pRouter = nullptr;
        _revocations.cancelAll(); // 철회 대기열 항목은 저장소에 남아 다음 기동이 다시 한다
        _registeredPlatformProvider.clear();
        _eventBuffer.clear();
        _remoteRevokeBuffer.clear();
        _store.linkStore( nullptr );
        _pCrypto       = nullptr;
        _pRemoteConfig = nullptr;
        _pSecretVault  = nullptr;
        _revocationScanJob.finish();
        _deletionReplay.shutdown();
    }

    bool LoginLogic::registerPlatformProvider( IPlatformLoginProvider* pProvider )
    {
        if ( pProvider == nullptr || StringUtil::isTokenText( pProvider->getName(), LoginConstant::kMaxProviderNameSize, "_" ) == false )
        {
            SW_LOG_ERROR_ID( "LoginLogic.PlatformLoginProviderNo", "platform login provider has no valid name" );
            return false;
        }
        return _registeredPlatformProvider.addOrLogError( pProvider, "Platform login provider", pProvider->getName() ) == RegistrationResult::Added;
    }

    void LoginLogic::update( UnixMilliseconds now )
    {
        for ( IPlatformLoginProvider* pProvider : _registeredPlatformProvider.getItems() )
        {
            pProvider->update( now );
            _listVerificationScratch.clear();
            (void)pProvider->pollVerifications( _listVerificationScratch );
            for ( const PlatformLoginVerification& verification : _listVerificationScratch )
            {
                (void)_verifications.answer( ProviderRequestKey{ pProvider, verification._verificationID }, verification ); // 모르는 번호(내린 뒤의 답)는 버린다
            }
        }
        _listHashCompletionScratch.clear();
        (void)_hashQueue.pollCompletions( _listHashCompletionScratch );
        for ( const PasswordHashCompletion& completion : _listHashCompletionScratch )
        {
            continueAfterHash( completion );
        }
        updateRevocations( now );
        if ( _deletionReplay.tryStart( _store, now ) )
        {
            _deletionReplay.start( _store, [listEntry = _listAccountDeletionHook, rollout = _deletionReplayRollout, now]( IServiceStoreConnection& connection, ServiceBackfillReport& outReport )
            { return LoginStoreLogic::replayAccountDeletionHook( connection, listEntry, LoginLogicInternal::kDeletionReplayAccountsPerRun, rollout, now, outReport ); } );
        }
    }

    bool LoginLogic::setAccountDeletionHook( vector<AccountDeletionHookEntry> listEntry, ServiceScheduler* pScheduler, Duration rollout )
    {
        bool bReplay = false;
        for ( const AccountDeletionHookEntry& entry : listEntry )
        {
            // 진행 레코드 키가 키트 이름이다. 받지 못할 이름은 판을 올린 뒤에야 다시 돌기가 멈춰 드러나므로 기동에서 막는다
            const uint32 version = entry._pHook->getVersion();
            if ( version < IAccountDeletionHook::kFirstVersion || ServiceTransaction::isValidKey( entry._kitName ) == false )
            {
                SW_LOG_ERROR_ID( "LoginLogic.AccountDeletionHookInvalid", "LoginLogic: the after-delete hook of kit '%#' needs a version of 1 or more and a kit name usable as a store key",
                                 entry._kitName.c_str() );
                return false;
            }
            bReplay = bReplay || version > IAccountDeletionHook::kFirstVersion;
        }
        _listAccountDeletionHook = std::move( listEntry );
        _deletionReplayRollout   = rollout;
        if ( bReplay == false )
            return true;
        if ( pScheduler == nullptr )
        {
            SW_LOG_ERROR_ID( "LoginLogic.DeletionReplayNeedsScheduler", "LoginLogic: an after-delete hook raised its version but there is no scheduler to run it again" );
            return false;
        }
        return _deletionReplay.initialize( *pScheduler, LoginLogicInternal::kDeletionReplayJobID, LoginLogicInternal::kDeletionReplayInterval );
    }

    void LoginLogic::updateRevocations( UnixMilliseconds now )
    {
        bool bAnyRevoker = false;
        for ( IPlatformLoginProvider* pProvider : _registeredPlatformProvider.getItems() )
        {
            if ( pProvider->supportsRevocation() == false )
                continue;
            bAnyRevoker = true;
            _listRevocationScratch.clear();
            (void)pProvider->pollRevocations( _listRevocationScratch );
            for ( const PlatformLoginRevocation& revocation : _listRevocationScratch )
            {
                (void)_revocations.answer( ProviderRequestKey{ pProvider, revocation._revocationID }, revocation );
            }
        }
        const bool bSecretsReadable = _pSecretVault != nullptr && _pSecretVault->isReady();
        const bool bMayScan         = bAnyRevoker && bSecretsReadable && _revocations.isIdle() && _store.hasStore();
        if ( bMayScan == false || _revocationScanJob.tryStart( now ) == false )
            return;
        const int32 maxCount = _settings._revocationBatchSize;
        _store.submit( [maxCount, afterKey = _revocationScanCursor]( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<ServiceScanPage<LoginRevocationEntry>> read;
            read._result = LoginStoreLogic::listRevocations( connection, afterKey, maxCount, read._value );
            return read;
        }, [this, now]( ServiceStoreRead<ServiceScanPage<LoginRevocationEntry>>& read )
        { applyRevocationScan( std::move( read._value ), read.isOk(), now ); } );
    }

    void LoginLogic::applyRevocationScan( ServiceScanPage<LoginRevocationEntry> page, bool bReadOk, UnixMilliseconds now )
    {
        _revocationScanJob.finish();
        if ( bReadOk == false || _pSecretVault == nullptr )
            return;                               // 저장소에 문제가 있으므로 다음 주기에 같은 자리부터 다시 읽는다
        _revocationScanCursor = page._nextCursor; // 비면 다음 읽기는 처음부터다
        for ( LoginRevocationEntry& entry : page._listItem )
        {
            IPlatformLoginProvider* pProvider = _registeredPlatformProvider.findByName( entry._provider );
            if ( pProvider == nullptr || pProvider->supportsRevocation() == false )
            {
                SW_LOG_WARNING_ID( "LoginLogic.LoginRevokeQueueHolds", "login revoke queue holds a secret of provider '%#' that is not configured here - it stays in the queue", entry._provider.c_str() );
                continue;
            }
            SecretText secret; // 풀어 낸 비밀 — 사라질 때 지운다
            if ( _pSecretVault->open( entry._sealedSecret, entry._provider, secret ) == false )
            {
                SW_LOG_ERROR_ID( "LoginLogic.LoginRevokeQueueEntry", "login revoke queue entry '%#' cannot be opened (wrong secret key?) - it stays in the queue", entry._key.c_str() );
                continue;
            }
            const uint64 revocationID = pProvider->submitRevocation( secret.reveal(), now );
            (void)_revocations.track( ProviderRequestKey{ pProvider, revocationID }, 0, [this, key = std::move( entry._key )]( const PlatformLoginRevocation& revocation )
            {
                // 제공자에 닿지 못했으면 대기열에 남아 다음 읽기가 다시 한다. 지우지 못하면 다음 읽기가 같은 철회를 다시 한다(제공자는 이미 무효인 토큰을 받아들인다).
                if ( revocation._bUnavailable == SW_FALSE && _store.hasStore() )
                {
                    _store.submit( [key]( IServiceStoreConnection& connection )
                    { (void)LoginStoreLogic::removeRevocation( connection, key ); },
                                   [] {} );
                }
            } );
        }
    }

    int32 LoginLogic::getPendingCount() const
    {
        const int32 cacheCount = _pRouter != nullptr ? _pRouter->getPendingCount( _cacheReplyOwner ) : 0;
        return _store.getOpenCount() + _verifications.getOpenCount() + cacheCount + _sharedWindow.getPendingCount() + _hashQueue.getOpenCount();
    }

    void LoginLogic::attachCache( CacheStoreRouter* pRouter )
    {
        SW_ASSERT( pRouter != nullptr );
        _pRouter         = pRouter;
        _cacheReplyOwner = pRouter->createReplySubscription();
        _sharedWindow.initialize( *pRouter );
    }

    bool LoginLogic::tryMakeLimitKey( const utf8* pPrefix, uint64 clientKey, string_view nameKey, string& outKey ) const
    {
        // 원격 주소는 비밀 소금과 함께 해시해 키에 남기지 않는다(IPv4 는 `NetAddress::makeLimitKey` 가 주소를 그대로 담는다). 이름도 같이 넣어 키에서 보이지 않는다.
        if ( _pCrypto == nullptr || nameKey.size() > static_cast<size_t>( LoginConstant::kMaxLoginNameSize ) )
            return false;
        uint8 arrInfo[sizeof( uint64 ) + LoginConstant::kMaxLoginNameSize];
        ByteOrderCodec::writeUint64( arrInfo, clientKey );
        if ( nameKey.empty() == false )
            Memory::copy( arrInfo + sizeof( uint64 ), nameKey.data(), nameKey.size() );
        uint8 arrDigest[2 * sizeof( uint64 )];
        if ( _pCrypto->tryComputeKeyedHash( _limitSalt.reveal(), Secret32::kSize, arrInfo, static_cast<int32>( sizeof( uint64 ) + nameKey.size() ), arrDigest, sizeof( arrDigest ) ) == false )
            return false;
        ByteReader                              digest( arrDigest, sizeof( arrDigest ) );
        const uint64                            digestHigh = digest.readUint64();
        const uint64                            digestLow  = digest.readUint64();
        StringBuilder<constant::buffer::kMax64> key;
        key.appendFormat( "%#%#%#", pPrefix, ServiceKeyUtil::makeHex64( digestHigh ), ServiceKeyUtil::makeHex64( digestLow ) );
        outKey = key.toString();
        return true;
    }

    template <typename TContinue>
    void LoginLogic::recordSharedAttempt( const string& key, const SharedWindowLimit& limit, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAllowed )
    {
        // 거절 답에 실을 빌드 결과는 단계마다 사본을 만들지 않고 한 객체를 다음 단계로 옮긴다(허용이면 onAllowed 가 받아 가고, 거절이면 여기서 쓴다)
        _sharedWindow.record( key, limit, [this, operation, requestTag, grant = std::move( grant ), onAllowed = std::forward<TContinue>( onAllowed )]( const SharedWindowDecision& windowReply ) mutable
        {
            if ( windowReply.isAllowed() )
            {
                onAllowed( std::move( grant ) );
                return;
            }
            grant._retryAfter = windowReply._retryAfter; // 넘었으면 창이 끝날 때까지(위 끝), 세지 못했으면 0
            pushImmediate( operation, requestTag, LoginServiceResult::fail( windowReply.getError() ), grant );
        } );
    }

    template <typename TContinue>
    void LoginLogic::acceptAttemptRate( uint64 clientKey, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAllowed )
    {
        string key;
        if ( tryMakeLimitKey( LoginLogicInternal::kRateKeyPrefix, clientKey, string_view{}, key ) == false )
        {
            pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), grant );
            return;
        }
        recordSharedAttempt( key, SharedWindowLimit::fromBucket( _settings._attemptBurst, _settings._attemptRefill ), operation, requestTag, std::move( grant ), std::forward<TContinue>( onAllowed ) );
    }

    template <typename TContinue>
    void LoginLogic::acceptAttempt( uint64 clientKey, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAllowed )
    {
        acceptAttemptRate( clientKey, operation, requestTag, std::move( grant ), [this, clientKey, operation, requestTag, onAllowed = std::forward<TContinue>( onAllowed )]( LoginGrant&& rateGrant ) mutable
        {
            string key;
            if ( tryMakeLimitKey( LoginLogicInternal::kAttemptKeyPrefix, clientKey, string_view{}, key ) == false )
            {
                pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), rateGrant );
                return;
            }
            recordSharedAttempt( key, SharedWindowLimit::fromWindow( _settings._sharedAttemptLimit, _settings._sharedAttemptSpan ), operation, requestTag, std::move( rateGrant ),
                                 std::move( onAllowed ) );
        } );
    }

    template <typename TContinue>
    void LoginLogic::acceptPasswordAttempt( uint64 clientKey, LoginOperation operation, uint64 requestTag, LoginGrant&& grant, TContinue&& onAccepted )
    {
        acceptAttempt( clientKey, operation, requestTag, std::move( grant ), [onAccepted = std::forward<TContinue>( onAccepted )]( LoginGrant&& attemptGrant ) mutable
        { onAccepted( PasswordHashAdmission{}, std::move( attemptGrant ) ); } );
    }

    void LoginLogic::issueLoginNonce( uint64 clientKey, uint64 requestTag )
    {
        acceptAttemptRate( clientKey, LoginOperation::IssueLoginNonce, requestTag, LoginGrant{}, [this, requestTag]( LoginGrant&& )
        { submitLoginNonce( requestTag ); } );
    }

    void LoginLogic::submitLoginNonce( uint64 requestTag )
    {
        uint8      arrNonce[LoginConstant::kLoginNonceSize]{};
        const bool bReady = _pRouter != nullptr && _settings._loginNonceLifetime > Duration::zero() && _pCrypto != nullptr &&
                            _pCrypto->fillRandom( arrNonce, LoginConstant::kLoginNonceSize );
        if ( bReady == false )
        {
            pushImmediate( LoginOperation::IssueLoginNonce, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), LoginGrant{} );
            return;
        }
        string nonce;
        for ( int32 offset = 0; offset < LoginConstant::kLoginNonceSize; offset += static_cast<int32>( sizeof( uint64 ) ) )
        {
            uint64 word = 0;
            Memory::copy( &word, arrNonce + offset, sizeof( uint64 ) );
            nonce += ServiceKeyUtil::makeHex64( word );
        }
        Memory::secureZero( arrNonce, sizeof( arrNonce ) );
        StringBuilder<constant::buffer::kMax128> nonceKey;
        nonceKey.appendFormat( "%#%#", LoginLogicInternal::kNonceKeyPrefix, nonce );
        _pRouter->submit( CacheRequest::makeSet( nonceKey.view(), CacheValue::makeMarker(), _settings._loginNonceLifetime, CacheCondition::IfAbsent ), _cacheReplyOwner, [this, requestTag, nonce = std::move( nonce )]( const CacheReply& reply )
        {
            LoginCompletion completion;
            completion._operation  = LoginOperation::IssueLoginNonce;
            completion._requestTag = requestTag;
            completion._result     = reply._result == ServiceStoreResult::Ok ? LoginServiceResult{ LoginResult::Ok } : LoginServiceResult::fail( OnlineError::kUnavailable );
            if ( reply._result == ServiceStoreResult::Ok )
                completion._loginNonce = nonce;
            if ( requestTag != 0 )
                _completionBuffer.push( std::move( completion ) );
        } );
    }

    void LoginLogic::registerAccount( const LoginCredential& credential, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        // 가입도 비싼 비밀번호 해시를 돌린다 - 로그인과 같은 한도로 막지 않으면 해시로 서버를 묶을 수 있다
        acceptPasswordAttempt( clientKey, LoginOperation::Register, requestTag, LoginGrant{}, [this, credential, now, requestTag]( const PasswordHashAdmission& admission, LoginGrant&& )
        { submitRegistration( admission, credential, now, requestTag ); } );
    }

    void LoginLogic::seedAccount( const LoginCredential& credential, UnixMilliseconds now, uint64 requestTag, uint64 accountID )
    {
        submitRegistration( PasswordHashAdmission{}, credential, now, requestTag, accountID ); // 서버가 만드는 시드 — 클라이언트 요청이 아니라 시도 제한을 쓰지 않는다
    }

    void LoginLogic::submitRegistration( const PasswordHashAdmission& admission, const LoginCredential& credential, UnixMilliseconds now, uint64 requestTag, uint64 seedAccountID )
    {
        LoginCallInput input = makeCallInput( LoginOperation::Register, requestTag, now );
        input._credential    = credential;
        input._accountID     = seedAccountID;
        if ( submitPasswordCall( admission, std::move( input ) ) == false && requestTag == 0 )
            SW_LOG_WARNING_ID( "LoginLogic.SeedAccountBusy", "seed account '%#' was not registered - the password hash queue is full (raise _maxQueuedPasswordHashes)", credential._loginName.c_str() );
    }

    void LoginLogic::login( const LoginCredential& credential, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginGrant buildGrant;
        if ( tryAcceptBuild( LoginOperation::Login, clientInfo, requestTag, buildGrant ) == false )
            return;
        LoginCallInput input = makeCallInput( LoginOperation::Login, requestTag, now );
        input._credential    = credential;
        input.setBuildGrant( buildGrant );
        string nameKey;
        if ( LoginStoreLogic::normalizeLoginName( credential._loginName, nameKey ) == false )
            nameKey.clear(); // 규칙 밖 이름은 저장소가 없는 이름으로 답한다. 주소마다 한 셈으로 모으고 계정 창은 없다(그 이름의 계정이 없다)
        acceptCredentialAttempt( clientKey, nameKey, std::move( buildGrant ), std::move( input ) );
    }

    void LoginLogic::acceptCredentialAttempt( uint64 clientKey, const string& nameKey, LoginGrant&& grant, LoginCallInput&& input )
    {
        // 비밀번호 시도 창은 좁은 것부터 센다(OWASP 인증 치트시트: 계정 단위와 주소 단위를 따로 제한한다).
        // (이름, 주소) 쌍 `_maxFailedCount` → 주소 `_maxAddressAttemptCount`(이름을 바꿔 가며 훑기) → 계정 `_maxAccountFailedCount`(여러 주소로 나눈 추측).
        // 계정 창을 마지막에 둬 앞 창이 끊은 시도는 피해자의 계정 창에 세지 않는다. 없는 이름도 같은 셈 · 같은 답(kRateLimited)이라 계정 열거가 안 된다.
        // 계정 창은 낯선 곳 · 낯익은 곳으로 둘이다(`acceptAccountAttempt`). 탈퇴 재인증도 같은 창을 세므로 로그인과 합쳐 추측 횟수가 늘지 않는다.
        const uint64         requestTag = input._requestTag;
        const LoginOperation operation  = input._operation;
        string               addressKey;
        const bool           bAccountKeysMade = nameKey.empty() ||
                                                ( tryMakeLimitKey( LoginLogicInternal::kAccountKeyPrefix, LoginLogicInternal::kAccountKeyAddress, nameKey, input._attemptAccountKey ) &&
                                                  tryMakeLimitKey( LoginLogicInternal::kFamiliarAccountKeyPrefix, LoginLogicInternal::kAccountKeyAddress, nameKey, input._familiarAccountKey ) &&
                                                  tryMakeLimitKey( LoginLogicInternal::kFamiliarKeyPrefix, clientKey, nameKey, input._familiarKey ) );
        const bool           bKeysMade        = tryMakeLimitKey( LoginLogicInternal::kPairKeyPrefix, clientKey, nameKey, input._attemptPairKey ) &&
                                                tryMakeLimitKey( LoginLogicInternal::kAddressKeyPrefix, clientKey, string_view{}, addressKey ) && bAccountKeysMade;
        if ( bKeysMade == false )
        {
            input._credential._password.secureZero();
            pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), grant );
            return;
        }
        acceptPasswordAttempt( clientKey, operation, requestTag, std::move( grant ),
                               [this, operation, requestTag, addressKey = std::move( addressKey ), input = std::move( input )]( const PasswordHashAdmission& admission, LoginGrant&& attemptGrant ) mutable
        {
            const string pairKey = input._attemptPairKey;
            recordSharedAttempt( pairKey, SharedWindowLimit::fromWindow( _settings._maxFailedCount, _settings._lockout ), operation, requestTag, std::move( attemptGrant ),
                                 [this, admission, operation, requestTag, addressKey = std::move( addressKey ), input = std::move( input )]( LoginGrant&& pairGrant ) mutable
            {
                recordSharedAttempt( addressKey, SharedWindowLimit::fromWindow( _settings._maxAddressAttemptCount, _settings._addressLockout ), operation, requestTag,
                                     std::move( pairGrant ), [this, admission, requestTag, input = std::move( input )]( LoginGrant&& addressGrant ) mutable
                { acceptAccountAttempt( admission, std::move( addressGrant ), requestTag, std::move( input ) ); } );
            } );
        } );
    }

    void LoginLogic::acceptAccountAttempt( const PasswordHashAdmission& admission, LoginGrant&& grant, uint64 requestTag, LoginCallInput&& input )
    {
        if ( input._attemptAccountKey.empty() )
        {
            (void)submitPasswordCall( admission, std::move( input ) ); // 해시 자리가 없으면 kBusy 완료를 이미 쌓았다
            return;
        }
        const LoginOperation operation = input._operation;
        if ( _pRouter == nullptr )
        {
            input._credential._password.secureZero();
            pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), grant );
            return;
        }
        // 스마트 잠금(Microsoft Entra): 이 (이름, 주소) 로 로그인한 적이 있으면 낯익은 곳의 창을 센다. 낯선 곳에서 남이 틀린 비밀번호로 계정 창을 채워도 본인은 잠기지 않는다.
        // 없는 이름은 성공한 적이 없어 늘 낯선 곳이다. 있는 이름의 낯선 곳과 같은 읽기 · 같은 셈 · 같은 답이라 계정 열거가 안 된다.
        const string familiarKey = input._familiarKey;
        _pRouter->submit( CacheRequest::makeGet( familiarKey ), _cacheReplyOwner, [this, admission, grant = std::move( grant ), operation, requestTag, input = std::move( input )]( const CacheReply& reply ) mutable
        {
            const bool bFamiliar = reply._result == ServiceStoreResult::Ok;
            if ( bFamiliar == false && reply._result != ServiceStoreResult::NotFound )
            {
                input._credential._password.secureZero(); // 낯익은 곳인지 모르면 거절한다(fail-closed, 다른 시도 창과 같다)
                pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), grant );
                return;
            }
            if ( bFamiliar )
                input._attemptAccountKey = input._familiarAccountKey; // 로그인이 되면 센 창을 지운다(`finishPasswordCall`)
            const string accountKey = input._attemptAccountKey;
            recordSharedAttempt( accountKey, SharedWindowLimit::fromWindow( _settings._maxAccountFailedCount, _settings._accountLockout ), operation, requestTag, std::move( grant ),
                                 [this, admission, input = std::move( input )]( LoginGrant&& ) mutable
            { (void)submitPasswordCall( admission, std::move( input ) ); } );
        } );
    }

    void LoginLogic::guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize], const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now,
                                 uint64 requestTag )
    {
        LoginGrant buildGrant;
        if ( tryAcceptBuild( LoginOperation::GuestLogin, clientInfo, requestTag, buildGrant ) == false )
            return;
        LoginCallInput input = makeCallInput( LoginOperation::GuestLogin, requestTag, now );
        Memory::copy( input._deviceSecret.reveal(), arrDeviceSecret, LoginConstant::kDeviceSecretSize );
        input.setBuildGrant( buildGrant );
        acceptAttempt( clientKey, LoginOperation::GuestLogin, requestTag, std::move( buildGrant ), [this, input = std::move( input )]( LoginGrant&& ) mutable
        { submitCall( std::move( input ) ); } );
    }

    void LoginLogic::platformLogin( string_view provider, const SecretBytes& ticketBytes, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now,
                                    uint64 requestTag )
    {
        LoginGrant buildGrant;
        if ( tryAcceptBuild( LoginOperation::PlatformLogin, clientInfo, requestTag, buildGrant ) == false )
            return;
        acceptAttempt( clientKey, LoginOperation::PlatformLogin, requestTag, std::move( buildGrant ), [this, provider = string( provider ), ticketBytes, now, requestTag]( const LoginGrant& attemptGrant )
        { prepareVerification( LoginOperation::PlatformLogin, provider, ticketBytes, LoginSessionToken{}, attemptGrant, now, requestTag ); } );
    }

    void LoginLogic::resumeSession( const LoginSessionToken& token, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginGrant buildGrant;
        if ( tryAcceptBuild( LoginOperation::Resume, clientInfo, requestTag, buildGrant ) == false )
            return;
        LoginCallInput input = makeCallInput( LoginOperation::Resume, requestTag, now );
        input._token         = token;
        input.setBuildGrant( buildGrant );
        acceptAttempt( clientKey, LoginOperation::Resume, requestTag, std::move( buildGrant ), [this, input = std::move( input )]( LoginGrant&& ) mutable
        { submitCall( std::move( input ) ); } );
    }

    void LoginLogic::submitAppeal( uint64 accountID, ServiceSanctionKind kind, string_view text, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::SubmitAppeal, requestTag, now );
        input._accountID     = accountID;
        input._sanctionKind  = kind;
        input._appealText    = string( text );
        acceptAttempt( clientKey, LoginOperation::SubmitAppeal, requestTag, LoginGrant{}, [this, input = std::move( input )]( LoginGrant&& ) mutable
        { submitCall( std::move( input ) ); } );
    }

    void LoginLogic::readSanctions( uint64 accountID, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::ReadSanctions, requestTag, now );
        input._accountID     = accountID;
        acceptAttempt( clientKey, LoginOperation::ReadSanctions, requestTag, LoginGrant{}, [this, input = std::move( input )]( LoginGrant&& ) mutable
        { submitCall( std::move( input ) ); } );
    }

    void LoginLogic::validateSession( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        submitTokenCall( LoginOperation::Validate, token, now, requestTag );
    }

    void LoginLogic::logout( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        submitTokenCall( LoginOperation::Logout, token, now, requestTag );
    }

    void LoginLogic::issueGameTicket( const LoginSessionToken& token, const hashed_string& serverID, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::IssueGameTicket, requestTag, now );
        input._token         = token;
        input._serverID      = serverID;
        submitCall( std::move( input ) );
    }

    void LoginLogic::revokeAccountSessions( uint64 accountID, LoginRevokeReason reason, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::Revoke, requestTag, now );
        input._accountID     = accountID;
        input._revokeReason  = reason;
        submitCall( std::move( input ) );
    }

    void LoginLogic::linkCredential( const LoginSessionToken& token, const LoginCredential& credential, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        // 해시 줄은 모든 계정이 같이 쓴다. 게스트(장치 비밀만으로 생긴다) 여럿이 연동을 쏟아 남의 로그인을 kBusy 로 막지 못하게 가입과 같은 제한을 건다.
        LoginCallInput input = makeCallInput( LoginOperation::LinkCredential, requestTag, now );
        input._token         = token;
        input._credential    = credential;
        acceptPasswordAttempt( clientKey, LoginOperation::LinkCredential, requestTag, LoginGrant{}, [this, input = std::move( input )]( const PasswordHashAdmission& admission, LoginGrant&& ) mutable
        { (void)submitPasswordCall( admission, std::move( input ) ); } ); // 자리가 없으면 kBusy 완료를 이미 쌓았다
    }

    void LoginLogic::linkPlatform( const LoginSessionToken& token, string_view provider, const SecretBytes& ticketBytes, const SecretText& password, uint64 clientKey, UnixMilliseconds now,
                                   uint64 requestTag )
    {
        // 세션 토큰만으로 제 외부 계정을 붙이면 훔친 세션이 로그아웃 · 비밀번호 변경 뒤에도 계정에 들어온다. 비밀번호가 있는 계정은 제공자 확인 앞에서 비밀번호를 다시 확인한다.
        LoginCallInput input        = makeCallInput( LoginOperation::LinkPlatform, requestTag, now );
        input._token                = token;
        input._credential._password = password;
        input._provider             = string( provider );
        input._ticketBytes          = ticketBytes;
        submitSessionChallengeRead( clientKey, std::move( input ) );
    }

    void LoginLogic::resumeLinkPlatform( const LoginCallInput& input )
    {
        prepareVerification( LoginOperation::LinkPlatform, input._provider, input._ticketBytes, input._token, LoginGrant{}, input._now, input._requestTag );
    }

    void LoginLogic::unlinkPlatform( const LoginSessionToken& token, string_view provider, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::UnlinkPlatform, requestTag, now );
        input._token         = token;
        input._provider      = string( provider );
        submitCall( std::move( input ) );
    }

    void LoginLogic::listLinks( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        submitTokenCall( LoginOperation::ListLinks, token, now, requestTag );
    }

    void LoginLogic::requestDeletion( const LoginSessionToken& token, const SecretText& password, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input        = makeCallInput( LoginOperation::RequestDeletion, requestTag, now );
        input._token                = token;
        input._credential._password = password;
        submitSessionChallengeRead( clientKey, std::move( input ) );
    }

    void LoginLogic::submitSessionChallengeRead( uint64 clientKey, LoginCallInput&& input )
    {
        // 비밀번호가 있는 계정인지는 저장소가 안다. 해시 · 시도 창 앞의 값싼 읽기로 먼저 갈래를 정한다(세션 토큰이 맞아야 읽힌다).
        // 비밀번호가 있으면 로그인과 같은 시도 창 · 해시 줄 · 해시 확인을 지나고, 없으면(게스트 · 외부 로그인만) 세션이 곧 증거라 바로 잇는다.
        const LoginOperation    operation = input._operation;
        const LoginSessionToken token     = input._token;
        const UnixMilliseconds  now       = input._now;
        _store.submit( [context = makeStoreContext(), operation, token, now]( IServiceStoreConnection& connection )
        { return LoginStoreJobs::runReadChallenge( connection, context, operation, string{}, token, now ); },
                       [this, clientKey, input = std::move( input )]( LoginChallengeReadResult& read ) mutable
        {
            if ( read._result != LoginResult::Ok )
            {
                input._credential._password.secureZero();
                pushImmediate( input._operation, input._requestTag, read._result, LoginGrant{} );
                return;
            }
            if ( read._challenge._bKnownAccount == SW_FALSE )
            {
                input._credential._password.secureZero(); // 확인할 비밀번호가 없다
                if ( input._operation == LoginOperation::LinkPlatform )
                {
                    // 제공자 확인은 바깥 HTTP 호출이라 외부 로그인(`platformLogin`)과 같은 주소 단위 제한을 지난다. 세션 하나로 제공자 호출을 쏟지 못하게 한다.
                    const uint64 requestTag = input._requestTag;
                    acceptAttempt( clientKey, LoginOperation::LinkPlatform, requestTag, LoginGrant{}, [this, input = std::move( input )]( LoginGrant&& )
                    { resumeLinkPlatform( input ); } );
                }
                else
                {
                    submitCall( std::move( input ) );
                }
                return;
            }
            acceptCredentialAttempt( clientKey, read._challenge._nameKey, LoginGrant{}, std::move( input ) );
        } );
    }

    void LoginLogic::cancelDeletion( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        submitTokenCall( LoginOperation::CancelDeletion, token, now, requestTag );
    }

    void LoginLogic::deleteDueAccounts( UnixMilliseconds now, int32 maxCount )
    {
        if ( maxCount <= 0 )
            return;
        LoginMaintenanceInput input;
        input._now                     = now;
        input._deleteCount             = maxCount;
        input._listAccountDeletionHook = _listAccountDeletionHook;
        submitMaintenance( std::move( input ) );
    }

    void LoginLogic::markDisconnected( uint64 sessionID, UnixMilliseconds now )
    {
        LoginMaintenanceInput input;
        input._now                   = now;
        input._disconnectedSessionID = sessionID;
        submitMaintenance( std::move( input ) );
    }

    void LoginLogic::refreshOnlineSessions( UnixMilliseconds now, int32 maxCount )
    {
        if ( _mapAccountToSession.empty() || maxCount <= 0 )
            return;
        vector<LoginSessionRef> listOnline;
        listOnline.reserve( _mapAccountToSession.size() );
        for ( const auto& [accountID, sessionID] : _mapAccountToSession )
        {
            listOnline.push_back( LoginSessionRef{ accountID, sessionID, LoginRevokeReason::None } );
        }
        VectorUtil::sort( listOnline, LoginLogicInternal::SessionRefLess{} );
        LoginMaintenanceInput input;
        input._now             = now;
        const int32 checkCount = MathUtil::min( maxCount, static_cast<int32>( listOnline.size() ) );
        for ( int32 validateIndex = 0; validateIndex < checkCount; ++validateIndex )
        {
            input._listOnline.push_back( listOnline[( _refreshCursor + static_cast<size_t>( validateIndex ) ) % listOnline.size()] );
        }
        _refreshCursor = ( _refreshCursor + static_cast<size_t>( checkCount ) ) % listOnline.size();
        submitMaintenance( std::move( input ) );
    }

    void LoginLogic::recordRevokedElsewhere( AccountID accountID, uint64 sessionID, LoginRevokeReason reason )
    {
        const auto onlineIt = _mapAccountToSession.find( accountID );
        if ( onlineIt == _mapAccountToSession.end() || onlineIt->second != sessionID )
            return; // 이 프로세스의 세션이 아니다. 이미 새 세션으로 바뀌었다
        _mapAccountToSession.erase( onlineIt );
        _eventBuffer.push( LoginEvent{ accountID, sessionID, reason, LoginEvent::Kind::Revoked } );
        removeIdentityIfOffline( accountID );
    }

    bool LoginLogic::tryGetIdentity( AccountID accountID, AccountIdentity& outIdentity ) const
    {
        const auto identityIt = _mapAccountToIdentity.find( accountID );
        if ( identityIt == _mapAccountToIdentity.end() )
            return false;
        outIdentity = identityIt->second;
        return true;
    }

    bool LoginLogic::tryGetIdentityByDisplayName( string_view displayName, AccountIdentity& outIdentity ) const
    {
        const auto nameIt = _mapNameKeyToAccount.find( LoginLogicInternal::makeNameKey( displayName ) );
        return nameIt != _mapNameKeyToAccount.end() && tryGetIdentity( nameIt->second, outIdentity );
    }

    uint64 LoginLogic::findOnlineSessionID( AccountID accountID ) const
    {
        const auto onlineIt = _mapAccountToSession.find( accountID );
        return onlineIt == _mapAccountToSession.end() ? 0 : onlineIt->second;
    }

    void LoginLogic::abandonRequest( uint64 requestTag )
    {
        if ( requestTag != 0 )
            _uniqueSetAbandonedTag.insert( requestTag ); // 완료를 쌓을 때 뺀다(`pushImmediate` · `applyCompletion`)
    }

    void LoginLogic::submitCall( LoginCallInput&& input )
    {
        if ( isAbandoned( input._requestTag ) )
        {
            pushImmediate( input._operation, input._requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), LoginGrant{} );
            return;
        }
        _store.submit( [context = makeStoreContext(), input = std::move( input )]( IServiceStoreConnection& connection ) mutable
        { return LoginStoreJobs::runCall( connection, context, input ); },
                       [this]( LoginCallResult& done )
        { applyCompletion( std::move( done._completion ), done._serviceResult ); } );
    }

    bool LoginLogic::submitPasswordCall( const PasswordHashAdmission& /*admission*/, LoginCallInput&& input )
    {
        // 형식으로만 쓴다 — 시도 제한을 지난 경로만 부를 수 있다
        if ( isAbandoned( input._requestTag ) )
        {
            input._credential._password.secureZero();
            pushImmediate( input._operation, input._requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), LoginGrant{} );
            return true; // 해시 자리 부족이 아니다 — 연결이 닫혀 해시 · 커밋을 하지 않는다
        }
        // 자리부터 잡는다 — 없으면 읽기 전에 kBusy(다시 시도, 멱등 응답으로 기억하지 않는다). 계정이 있든 없든 같은 답이다.
        optional<PasswordHashReservation> ticket = _hashQueue.tryReserve();
        if ( ticket.has_value() == false )
        {
            input._credential._password.secureZero();
            pushImmediate( input._operation, input._requestTag, LoginServiceResult::fail( OnlineError::kBusy ), LoginGrant{} );
            return false;
        }
        if ( LoginLogicInternal::isVerifyOperation( input._operation ) == false )
        {
            // 가입 · 연동은 형식 밖 입력에 해시를 치르지 않는다(자리는 티켓 소멸이 돌려준다).
            const LoginServiceResult valid = LoginStoreLogic::validateNewCredential( input._credential );
            if ( valid != LoginResult::Ok )
            {
                input._credential._password.secureZero();
                pushImmediate( input._operation, input._requestTag, valid, LoginGrant{} );
                return true;
            }
        }
        const uint64                  callID = _passwordCallIDAllocator.allocate();
        unique_ptr<LoginPasswordCall> pCall  = make_unique<LoginPasswordCall>();
        pCall->_input                        = std::move( input );
        pCall->_ticket                       = std::move( ticket );
        LoginPasswordCall& call              = *pCall;
        _mapPasswordCall.emplace( callID, std::move( pCall ) );
        if ( LoginLogicInternal::isVerifyOperation( call._input._operation ) )
            submitLoginRead( callID );
        else
            submitPasswordHash( callID, call );
        return true;
    }

    void LoginLogic::submitLoginRead( uint64 callID )
    {
        const auto callIt = _mapPasswordCall.find( callID );
        if ( callIt == _mapPasswordCall.end() )
            return;
        // 비밀번호는 저장소 일로 가지 않는다 — 이름 · 토큰만 사본으로 싣는다
        const LoginCallInput& readInput = callIt->second->_input;
        _store.submit( [context = makeStoreContext(), operation = readInput._operation, loginName = readInput._credential._loginName, token = readInput._token, now = readInput._now]( IServiceStoreConnection& connection )
        { return LoginStoreJobs::runReadChallenge( connection, context, operation, loginName, token, now ); },
                       [this, callID]( LoginChallengeReadResult& read )
        {
            const auto readIt = _mapPasswordCall.find( callID );
            if ( readIt == _mapPasswordCall.end() )
                return; // 서비스를 내렸다
            LoginPasswordCall& call = *readIt->second;
            if ( read._result != LoginResult::Ok || isAbandoned( call._input._requestTag ) )
            {
                LoginCompletion completion = LoginStoreJobs::makePasswordCompletion( call );
                completion._result         = read._result != LoginResult::Ok ? read._result : LoginServiceResult::fail( OnlineError::kUnavailable );
                finishPasswordCall( callID, std::move( completion ), LoginStoreResult{} );
                return;
            }
            call._challenge = read._challenge;
            submitPasswordHash( callID, call );
        } );
    }

    void LoginLogic::submitPasswordHash( uint64 callID, LoginPasswordCall& call )
    {
        SW_ASSERT( call._ticket.has_value() && "a password call holds its hash queue seat until it hashes" );
        PasswordHashRequest request;
        request._password = call._input._credential._password;
        bool bSaltFilled  = true;
        if ( LoginLogicInternal::isVerifyOperation( call._input._operation ) )
        {
            request._arrHashParams[0] = call._challenge._hashParams;
            request._hashCount        = 1;
            if ( call._challenge._bRehash == SW_TRUE )
            {
                // 매개변수가 바뀐 계정 — 비밀번호를 아는 지금 새 솔트 · 설정 매개변수로도 계산해 둔다(커밋이 바꾼다).
                PasswordHashParams& prepared = call._prepared._hashParams;
                prepared._params             = _settings._passwordHashParams;
                bSaltFilled                  = _pCrypto->fillRandom( prepared._arrSalt, LoginConstant::kSaltSize );
                request._arrHashParams[1]    = prepared;
                request._hashCount           = 2;
            }
        }
        else
        {
            PasswordHashParams& prepared = call._prepared._hashParams;
            prepared._params             = _settings._passwordHashParams;
            bSaltFilled                  = _pCrypto->fillRandom( prepared._arrSalt, LoginConstant::kSaltSize );
            request._arrHashParams[0]    = prepared;
            request._hashCount           = 1;
            call._input._credential._password.secureZero(); // 가입 · 연동은 다시 해시할 일이 없다 — 줄에 넘긴 사본만 남는다
        }
        if ( bSaltFilled == false )
        {
            request._password.secureZero();
            LoginCompletion completion = LoginStoreJobs::makePasswordCompletion( call );
            completion._result         = LoginServiceResult::fail( OnlineError::kUnavailable );
            finishPasswordCall( callID, std::move( completion ), LoginStoreResult{} );
            return;
        }
        const uint64 jobID = _hashQueue.submit( std::move( *call._ticket ), std::move( request ) );
        call._ticket.reset();
        _mapHashJobToCall[jobID] = callID;
    }

    void LoginLogic::continueAfterHash( const PasswordHashCompletion& completion )
    {
        const auto jobIt = _mapHashJobToCall.find( completion._jobID );
        if ( jobIt == _mapHashJobToCall.end() )
            return;
        const uint64 callID = jobIt->second;
        _mapHashJobToCall.erase( jobIt );
        const auto callIt = _mapPasswordCall.find( callID );
        if ( callIt == _mapPasswordCall.end() )
            return;
        LoginPasswordCall& call = *callIt->second;
        // 연결이 닫힌 요청은 커밋하지 않는다 — 커밋은 앞 세션 철회와 새 세션을 한 트랜잭션에 쓰므로, 받을 사람이 없는 로그인이 멀쩡한 세션을 밀어낸다.
        if ( completion._bComputed == SW_FALSE || isAbandoned( call._input._requestTag ) )
        {
            LoginCompletion failed = LoginStoreJobs::makePasswordCompletion( call );
            failed._result         = LoginServiceResult::fail( OnlineError::kUnavailable );
            finishPasswordCall( callID, std::move( failed ), LoginStoreResult{} );
            return;
        }
        LoginCallInput input = call._input;
        input._credential._password.secureZero(); // 커밋은 해시만 쓴다 — 비밀번호는 저장소 일로 가지 않는다
        input._ticketBytes.secureZero();          // 외부 연동의 제공자 티켓도 가지 않는다(커밋은 토큰 · 시각만 본다). 티켓은 서비스가 든 사본(`call`)으로 제공자 확인에 넘긴다
        if ( LoginLogicInternal::isVerifyOperation( call._input._operation ) == false )
        {
            Memory::copy( call._prepared._arrHash, completion._arrHash[0], LoginConstant::kPasswordHashSize );
            _store.submit( [context = makeStoreContext(), input = std::move( input ), prepared = call._prepared]( IServiceStoreConnection& connection )
            { return LoginStoreJobs::runPasswordRegisterOrLink( connection, context, input, prepared ); },
                           [this, callID]( LoginCallResult& done )
            { finishPasswordCall( callID, std::move( done._completion ), done._serviceResult ); } );
            return;
        }
        PasswordHashResult hashResult;
        Memory::copy( hashResult._arrHash, completion._arrHash[0], LoginConstant::kPasswordHashSize );
        if ( call._challenge._bRehash == SW_TRUE )
        {
            hashResult._rehash = call._prepared;
            Memory::copy( hashResult._rehash._arrHash, completion._arrHash[1], LoginConstant::kPasswordHashSize );
            hashResult._bHasRehash = SW_TRUE;
        }
        _store.submit( [context = makeStoreContext(), input = std::move( input ), challenge = call._challenge, hashResult]( IServiceStoreConnection& connection )
        { return LoginStoreJobs::runPasswordCommit( connection, context, input, challenge, hashResult ); }, [this, callID]( PasswordLoginResult& commit )
        {
            const auto commitIt = _mapPasswordCall.find( callID );
            if ( commitIt == _mapPasswordCall.end() )
                return; // 서비스를 내렸다
            LoginPasswordCall& pending = *commitIt->second;
            if ( commit._bHashStale == SW_TRUE && pending._restartCount < LoginStoreLogic::kMaxHashRestartCount )
            {
                // 해시하는 사이 비밀번호 · 매개변수가 바뀌었다 — 읽기부터 다시 한다. 자리를 다시 잡는다(없으면 kBusy).
                ++pending._restartCount;
                pending._ticket = _hashQueue.tryReserve();
                if ( pending._ticket.has_value() )
                {
                    submitLoginRead( callID );
                    return;
                }
                LoginCompletion busy = LoginStoreJobs::makePasswordCompletion( pending );
                busy._result         = LoginServiceResult::fail( OnlineError::kBusy );
                finishPasswordCall( callID, std::move( busy ), LoginStoreResult{} );
                return;
            }
            finishPasswordCall( callID, std::move( commit._done._completion ), commit._done._serviceResult );
        } );
    }

    void LoginLogic::finishPasswordCall( uint64 callID, LoginCompletion&& completion, const LoginStoreResult& serviceResult )
    {
        const auto callIt = _mapPasswordCall.find( callID );
        if ( callIt == _mapPasswordCall.end() )
            return;
        LoginPasswordCall& call = *callIt->second;
        call._input.applyBuildGrant( completion );
        call._input._credential._password.secureZero();
        // 맞는 비밀번호로 들어왔으면 그 쌍과 이번에 센 계정 창(낯선 곳 · 낯익은 곳 중 하나)의 셈을 지운다. 같은 주소(NAT)의 본인이 앞선 오타 때문에 창 끝까지 막히지 않게 한다.
        // 주소 창은 지우지 않는다. 지우면 공격자가 제 계정 로그인을 섞어 주소의 셈을 비운다.
        const bool bLoggedIn = completion._result == LoginResult::Ok && _pRouter != nullptr;
        for ( const string* pKey : { &call._input._attemptPairKey, &call._input._attemptAccountKey } )
        {
            if ( bLoggedIn && pKey->empty() == false )
                _pRouter->submit( CacheRequest::makeErase( *pKey ), _cacheReplyOwner, []( const CacheReply& ) {} );
        }
        // 이 (이름, 주소) 를 낯익은 곳으로 적는다(들어올 때마다 수명을 새로 건다). 쓰지 못하면 다음 로그인이 낯선 곳의 창을 셀 뿐이라 답을 기다리지 않는다.
        if ( bLoggedIn && call._input._familiarKey.empty() == false )
            _pRouter->submit( CacheRequest::makeSet( call._input._familiarKey, CacheValue::makeMarker(), _settings._familiarLocationLifetime, CacheCondition::Always ), _cacheReplyOwner, []( const CacheReply& ) {} );
        // 외부 연동은 비밀번호를 확인한 것만으로 끝나지 않는다 — 맞으면 제공자 확인으로 잇고(완료는 그 뒤 연동 커밋이 낸다), 틀리면 이 완료가 답이다.
        const bool bLinkConfirmed = call._input._operation == LoginOperation::LinkPlatform && completion._result == LoginResult::Ok;
        if ( bLinkConfirmed )
            resumeLinkPlatform( call._input );
        _mapPasswordCall.erase( callIt );
        if ( bLinkConfirmed == false )
            applyCompletion( std::move( completion ), serviceResult );
    }

    void LoginLogic::submitMaintenance( LoginMaintenanceInput&& input )
    {
        _store.submit( [context = makeStoreContext(), input = std::move( input )]( IServiceStoreConnection& connection )
        { return LoginStoreJobs::runMaintenance( connection, context, input ); },
                       [this]( const LoginStoreResult& serviceResult )
        {
            LoginCompletion none;
            none._requestTag = 0; // 요청 태그 0은 완료 목록에 쌓지 않는다(applyCompletion)
            applyCompletion( std::move( none ), serviceResult );
        } );
    }

    LoginCallInput LoginLogic::makeCallInput( LoginOperation operation, uint64 requestTag, UnixMilliseconds now )
    {
        LoginCallInput input;
        input._operation  = operation;
        input._requestTag = requestTag;
        input._now        = now;
        return input;
    }

    LoginStoreContext LoginLogic::makeStoreContext() const
    {
        return LoginStoreContext{ _pCrypto, &_ticketAuthority, _settings };
    }

    void LoginLogic::submitTokenCall( LoginOperation operation, const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( operation, requestTag, now );
        input._token         = token;
        submitCall( std::move( input ) );
    }

    bool LoginLogic::tryAcceptBuild( LoginOperation operation, const AccountClientInfo& clientInfo, uint64 requestTag, LoginGrant& outBuildGrant )
    {
        const LoginServiceResult build = evaluateClientBuild( clientInfo, outBuildGrant );
        if ( build == LoginResult::Ok )
            return true;
        pushImmediate( operation, requestTag, build, outBuildGrant );
        return false;
    }

    void LoginLogic::applyCompletion( LoginCompletion&& completion, const LoginStoreResult& serviceResult )
    {
        if ( completion._result == LoginResult::AccountSuspended )
        {
            completion._suspendedAccountID = serviceResult._suspendedAccountID;
            completion._appealExpiry       = serviceResult._appealExpiry;
        }
        for ( const LoginSessionRef& revoked : serviceResult._listRevoked )
        {
            const auto onlineIt = _mapAccountToSession.find( revoked._accountID );
            if ( onlineIt == _mapAccountToSession.end() || onlineIt->second != revoked._sessionID )
            {
                // 다른 서버(또는 재접속 유예 중)의 세션이므로 바인딩이 버스로 알린다.
                _remoteRevokeBuffer.push( LoginEvent{ revoked._accountID, revoked._sessionID, revoked._reason, LoginEvent::Kind::Revoked } );
                continue;
            }
            _mapAccountToSession.erase( onlineIt );
            _eventBuffer.push( LoginEvent{ revoked._accountID, revoked._sessionID, revoked._reason, LoginEvent::Kind::Revoked } );
        }
        for ( const LoginSessionRef& offline : serviceResult._listOffline )
        {
            const auto onlineIt = _mapAccountToSession.find( offline._accountID );
            if ( onlineIt != _mapAccountToSession.end() && onlineIt->second == offline._sessionID )
                _mapAccountToSession.erase( onlineIt );
        }
        for ( const LoginSessionRef& disconnected : serviceResult._listDisconnected )
        {
            const auto onlineIt = _mapAccountToSession.find( disconnected._accountID );
            if ( onlineIt == _mapAccountToSession.end() || onlineIt->second != disconnected._sessionID )
                continue;
            _mapAccountToSession.erase( onlineIt );
            _eventBuffer.push( LoginEvent{ disconnected._accountID, disconnected._sessionID, LoginRevokeReason::None, LoginEvent::Kind::Disconnected } );
        }
        for ( const LoginSessionRef& online : serviceResult._listOnline )
        {
            const auto onlineIt = _mapAccountToSession.find( online._accountID );
            if ( onlineIt != _mapAccountToSession.end() && onlineIt->second != online._sessionID )
                _eventBuffer.push( LoginEvent{ online._accountID, onlineIt->second, LoginRevokeReason::DuplicateLogin, LoginEvent::Kind::Revoked } );
            _mapAccountToSession[online._accountID] = online._sessionID;
        }
        for ( const LoginEvent& event : serviceResult._listEvent )
        {
            _eventBuffer.push( event );
        }
        // 신원 캐시는 접속해 있는 계정만 가진다.
        const bool bRegisterGrant = completion._result == LoginResult::Ok && completion.isGrantOperation() && completion._grant._identity._accountID != kInvalidAccountID;
        if ( bRegisterGrant )
        {
            const AccountIdentity& identity                                                = completion._grant._identity;
            _mapAccountToIdentity[identity._accountID]                                     = identity;
            _mapNameKeyToAccount[LoginLogicInternal::makeNameKey( identity._displayName )] = identity._accountID;
        }
        const bool bUpdateLinkedIdentity = completion._result == LoginResult::Ok && completion.isLinkOperation() && isAccountOnline( completion._identity._accountID );
        if ( bUpdateLinkedIdentity )
        {
            // 연동이 표시 이름과 게스트 플래그를 바꿨으므로 이전 이름 인덱스를 지우고 새 것으로 바꾼다.
            const AccountIdentity& identity = completion._identity;
            const auto             oldIt    = _mapAccountToIdentity.find( identity._accountID );
            if ( oldIt != _mapAccountToIdentity.end() )
                _mapNameKeyToAccount.erase( LoginLogicInternal::makeNameKey( oldIt->second._displayName ) );
            _mapAccountToIdentity[identity._accountID]                                     = identity;
            _mapNameKeyToAccount[LoginLogicInternal::makeNameKey( identity._displayName )] = identity._accountID;
        }
        // 세션이 빠졌거나 방금 신원을 올린 계정만 본다 — 모든 완료마다 접속 계정 전체를 훑지 않는다(신원 표의 키는 늘 세션 표의 부분집합이다).
        for ( const LoginSessionRef& revoked : serviceResult._listRevoked )
        {
            removeIdentityIfOffline( revoked._accountID );
        }
        for ( const LoginSessionRef& offline : serviceResult._listOffline )
        {
            removeIdentityIfOffline( offline._accountID );
        }
        for ( const LoginSessionRef& disconnected : serviceResult._listDisconnected )
        {
            removeIdentityIfOffline( disconnected._accountID );
        }
        if ( bRegisterGrant )
            removeIdentityIfOffline( completion._grant._identity._accountID );
        if ( completion._requestTag != 0 )
        {
            _uniqueSetAbandonedTag.erase( completion._requestTag );
            _completionBuffer.push( std::move( completion ) );
        }
    }

    void LoginLogic::pushImmediate( LoginOperation operation, uint64 requestTag, LoginServiceResult result, const LoginGrant& grant )
    {
        LoginCompletion completion;
        completion._operation  = operation;
        completion._requestTag = requestTag;
        completion._result     = result;
        completion._grant      = grant;
        _uniqueSetAbandonedTag.erase( requestTag );
        _completionBuffer.push( std::move( completion ) );
    }

    LoginServiceResult LoginLogic::evaluateClientBuild( const AccountClientInfo& clientInfo, LoginGrant& outGrant ) const
    {
        if ( _pRemoteConfig == nullptr )
            return LoginResult::Ok;
        if ( StringUtil::isTokenText( clientInfo._platform, LoginConstant::kMaxPlatformTextSize, "_" ) == false )
            return LoginResult::Ok; // 플랫폼을 모르면 빌드 버전을 확인할 수 없다. 온라인 스키마 해시(Hello)가 따로 막는다
        string minimumBuild;
        string recommendedBuild;
        (void)_pRemoteConfig->tryGetText( LoginLogicInternal::makeConfigKey( LoginLogicInternal::kStoreURLKey, clientInfo._platform ), outGrant._storeURL ); // 선택 값이다 — 없으면 비워 둔다
        const bool bMinimum     = _pRemoteConfig->tryGetText( LoginLogicInternal::makeConfigKey( LoginLogicInternal::kMinimumBuildKey, clientInfo._platform ), minimumBuild );
        const bool bRecommended = _pRemoteConfig->tryGetText( LoginLogicInternal::makeConfigKey( LoginLogicInternal::kRecommendedBuildKey, clientInfo._platform ),
                                                              recommendedBuild );
        if ( bMinimum && clientInfo.compareBuildTo( minimumBuild ) < 0 )
            return LoginServiceResult::fail( OnlineError::kUpdateRequired );
        if ( bRecommended && clientInfo.compareBuildTo( recommendedBuild ) < 0 )
            outGrant._bUpdateRecommended = SW_TRUE;
        else
            outGrant._storeURL.clear();
        return LoginResult::Ok;
    }

    void LoginLogic::prepareVerification( LoginOperation operation, string_view provider, const SecretBytes& ticketBytes, const LoginSessionToken& token,
                                          const LoginGrant& buildGrant, UnixMilliseconds now, uint64 requestTag )
    {
        IPlatformLoginProvider* pProvider = _registeredPlatformProvider.findByName( provider );
        if ( pProvider == nullptr )
        {
            pushImmediate( operation, requestTag, LoginResult::ProviderUnavailable, LoginGrant{} );
            return;
        }
        const bool bTicketOk = ticketBytes.empty() == false && ticketBytes.size() <= static_cast<size_t>( LoginConstant::kMaxPlatformTicketSize );
        if ( bTicketOk == false )
        {
            pushImmediate( operation, requestTag, LoginResult::ProviderRejected, LoginGrant{} );
            return;
        }
        string nonce;
        if ( pProvider->tryGetServerNonce( ticketBytes, nonce ) == false )
        {
            startVerification( operation, provider, ticketBytes, token, buildGrant, now, requestTag );
            return;
        }
        // 서버가 낸 nonce 를 먼저 지운다 — 지워졌으면(Ok) 처음 쓰는 것이다. 없으면 이미 썼거나 서버가 낸 적 없다. 휘발 저장소 하나라 서버 여럿에서 한 번이다(감사 O-13).
        if ( LoginNonce::isValidText( nonce ) == false || _pRouter == nullptr )
        {
            pushImmediate( operation, requestTag, LoginResult::ProviderRejected, LoginGrant{} );
            return;
        }
        StringBuilder<constant::buffer::kMax128> nonceKey;
        nonceKey.appendFormat( "%#%#", LoginLogicInternal::kNonceKeyPrefix, nonce );
        _pRouter->submit( CacheRequest::makeErase( nonceKey.view() ), _cacheReplyOwner, [this, operation, provider = string( provider ), ticketBytes, token, buildGrant, now, requestTag]( const CacheReply& reply )
        {
            if ( reply._result == ServiceStoreResult::Ok )
                startVerification( operation, provider, ticketBytes, token, buildGrant, now, requestTag );
            else if ( reply._result == ServiceStoreResult::NotFound )
                pushImmediate( operation, requestTag, LoginResult::ProviderRejected, LoginGrant{} ); // 다시 쓴 토큰이거나 지난 nonce 다
            else
                pushImmediate( operation, requestTag, LoginResult::ProviderUnavailable, LoginGrant{} ); // 캐시에 닿지 못했다 — 새 nonce 로 다시 한다
        } );
    }

    void LoginLogic::startVerification( LoginOperation operation, string_view provider, const SecretBytes& ticketBytes, const LoginSessionToken& token,
                                        const LoginGrant& buildGrant, UnixMilliseconds now, uint64 requestTag )
    {
        IPlatformLoginProvider* pProvider = _registeredPlatformProvider.findByName( provider );
        if ( pProvider == nullptr )
        {
            pushImmediate( operation, requestTag, LoginResult::ProviderUnavailable, LoginGrant{} );
            return;
        }
        PendingVerification pending;
        pending._token              = token;
        pending._provider           = string( provider );
        pending._storeURL           = buildGrant._storeURL;
        pending._requestTag         = requestTag;
        pending._now                = now;
        pending._operation          = operation;
        pending._bUpdateRecommended = buildGrant._bUpdateRecommended;
        const ProviderRequestKey key{ pProvider, pProvider->submitVerification( ticketBytes, now ) };
        if ( _verifications.track( key, 0, [this, pending = std::move( pending )]( const PlatformLoginVerification& verification )
        { finishVerification( pending, verification ); } ) == false )
            pushImmediate( operation, requestTag, LoginResult::ProviderUnavailable, LoginGrant{} ); // 제공자가 같은 확인 번호를 두 번 냈다
    }

    void LoginLogic::finishVerification( const PendingVerification& pending, const PlatformLoginVerification& verification )
    {
        if ( verification.isVerified() == false )
        {
            const LoginServiceResult result = verification._bUnavailable == SW_TRUE ? LoginResult::ProviderUnavailable : LoginResult::ProviderRejected;
            pushImmediate( pending._operation, pending._requestTag, result, LoginGrant{} );
            return;
        }
        LoginCallInput input      = makeCallInput( pending._operation, pending._requestTag, pending._now );
        input._token              = pending._token;
        input._provider           = pending._provider;
        input._subject            = verification._subject;
        input._displayNameHint    = verification._displayName;
        input._bUpdateRecommended = pending._bUpdateRecommended;
        input._storeURL           = pending._storeURL;
        if ( verification._linkSecret.empty() == false )
        {
            // 연동 비밀은 암호화해서만 저장한다. 도구가 없거나 암호화에 실패하면 비밀을 버린다(로그인은 성공이다 — 탈퇴 때 철회할 것이 없을 뿐이다).
            const bool bSealed = _pSecretVault != nullptr && _pSecretVault->isReady() && _pSecretVault->seal( verification._linkSecret.reveal(), pending._provider, input._listSealedLinkSecret );
            if ( bSealed == false )
            {
                input._listSealedLinkSecret.clear();
                SW_LOG_ERROR_ID( "LoginLogic.LoginProviderGaveLink", "login provider '%#' gave a link secret but the secret vault is not available - it is not stored", pending._provider.c_str() );
            }
        }
        submitCall( std::move( input ) );
    }

    void LoginLogic::removeIdentityIfOffline( AccountID accountID )
    {
        const auto identityIt = _mapAccountToIdentity.find( accountID );
        if ( identityIt == _mapAccountToIdentity.end() || _mapAccountToSession.find( accountID ) != _mapAccountToSession.end() )
            return;
        _mapNameKeyToAccount.erase( LoginLogicInternal::makeNameKey( identityIt->second._displayName ) );
        _mapAccountToIdentity.erase( identityIt );
    }
} // namespace sw
