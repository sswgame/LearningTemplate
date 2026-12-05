#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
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
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct LoginLogicInternal
        {
            static constexpr utf8 kMinimumBuildKey[]     = "account.minimum_build.";
            static constexpr utf8 kRecommendedBuildKey[] = "account.recommended_build.";
            static constexpr utf8 kStoreURLKey[]         = "account.store_url.";
            static constexpr utf8 kAttemptKeyPrefix[]    = "login/attempt/";
            static constexpr utf8 kPairKeyPrefix[]       = "login/pair/";
            static constexpr utf8 kNonceKeyPrefix[]      = "login/nonce/";
            static constexpr utf8 kLimitSaltLabel[]      = "sw-login-limit-salt-v1";

            static constexpr const utf8* kAfterDeleteReplayJobID          = "account.after_delete_replay";
            static constexpr int32       kAfterDeleteReplayAccountsPerRun = 32;                                                              ///< 저장소 일 하나가 다시 부르는 계정 상한. 훅 하나가 계정마다 표를 훑을 수 있어(채팅은 귓속말 채널) 작게 잡고, 남으면 다음 틱에 다시 맡겨 로그인 일이 사이에 낀다
            static constexpr Duration    kAfterDeleteReplayInterval       = Duration::fromSeconds( 10 * constant::time::kSecondsPerMinute ); ///< 저장소 문제로 멈추면 다음 회차가 잇는다

            /** @brief 돌아가며 다시 읽는 차례가 해시 맵의 순서에 기대지 않게(결정적이게) 계정 id 로 정렬합니다. */
            struct SessionRefLess
            {
                bool operator()( const LoginSessionRef& left, const LoginSessionRef& right ) const { return left._accountID < right._accountID; }
            };

            static string makeNameKey( string_view displayName ) { return StringUtil::toLower( displayName ); }

            static string makeConfigKey( const utf8* pPrefix, string_view platform )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%#%#", pPrefix, platform );
                return string( key.view() );
            }
        };
    } // namespace

    /** @brief 로그인 요청 하나의 입력입니다. 저장소 스레드가 읽는 값 복사이고, 돈 뒤 비밀(비밀번호 · 장치 비밀 · 외부 주체)을 지운다. */
    struct LoginCallInput
    {
        LoginCredential   _credential{};
        LoginSessionToken _token{};
        hashed_string     _serverID{};
        string            _provider{};
        string            _subject{};
        string            _displayNameHint{};
        string            _storeURL{};
        vector<uint8>     _listSealedLinkSecret{}; ///< 외부 로그인이 준 연동 비밀(이미 암호화됨). 없으면 비어 있다
        uint64            _accountID{ 0 };
        uint64            _requestTag{ 0 };
        UnixMilliseconds  _now{ 0 };
        LoginOperation    _operation{ LoginOperation::Login };
        LoginRevokeReason _revokeReason{ LoginRevokeReason::Administrative };
        Secret32          _deviceSecret{};
        string            _attemptPairKey{}; ///< 비밀번호 로그인의 (이름, 주소) 시도 키. 서비스 스레드만 쓰고, 로그인이 되면 지운다
        uint8             _bUpdateRecommended{ SW_FALSE };
    };

    /** @brief 끊김, 세션 다시 읽기, 탈퇴 정리의 입력입니다. 완료가 없고 부작용만 있습니다. */
    struct LoginMaintenanceInput
    {
        vector<LoginSessionRef>         _listOnline{};
        uint64                          _disconnectedSessionID{ 0 };
        UnixMilliseconds                _now{ 0 };
        int32                           _deleteCount{ 0 };
        vector<AfterDeleteAccountEntry> _listAfterDeleteAccount{}; ///< 탈퇴 정리가 부를 키트 훅(정리 일에만 싣는다)
    };

    /**
     * @brief 진행 중인 비밀번호 요청 하나입니다(가입 · 로그인 · 이름 연동). 서비스 스레드만 만지고, 단계 사이에 입력 · 해시 줄 자리 · 로그인 문제를 듭니다.
     * @details 비밀번호는 로그인만 끝날 때까지 든다(커밋이 "그사이 바뀌었다" 고 하면 다시 해시한다). 가입 · 연동은 해시를 맡기며 지운다. 저장소 일로는 가지 않는다.
     */
    struct LoginPasswordCall
    {
        LoginCallInput               _input{};
        optional<PasswordHashTicket> _ticket{};    ///< 해시 줄 자리 — 해시를 맡기면 줄이 가져간다
        PasswordHashChallenge        _challenge{}; ///< 로그인의 읽기 단계가 낸 문제
        PasswordHashRecord           _prepared{};  ///< 가입 · 연동의 새 비밀번호, 로그인의 다시 해시(새 솔트 · 설정 매개변수)
        int32                        _restartCount{ 0 };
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
        struct LoginChallengeRead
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
        struct LoginStoreRun
        {
            static LoginCallResult runCall( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings, const LoginTicketAuthority& authority,
                                            LoginCallInput& inoutInput )
            {
                LoginCallInput& input = inoutInput;
                LoginCallResult done;
                done._completion._operation  = input._operation;
                done._completion._requestTag = input._requestTag;
                runOperation( connection, crypto, settings, authority, input, done );
                // 워커를 떠나면 비밀번호, 장치 비밀, 외부 주체를 보관하지 않는다. 별도로 지우기(secureZero)는 하지 않으며 서버의 관례를 따른다.
                input._credential._password.secureZero();
                input._subject.clear();
                input._deviceSecret.secureZero();
                return done;
            }

            static void runOperation( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings, const LoginTicketAuthority& authority,
                                      LoginCallInput& input, LoginCallResult& done )
            {
                LoginCompletion&       completion = done._completion;
                LoginStoreLogic        logic{ connection, crypto, settings, authority, done._serviceResult };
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
                        completion._result = logic.requestDeletion( input._token, now, completion._grant._deletionDue );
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
                }
                if ( completion._result == LoginResult::Ok && input._bUpdateRecommended == SW_TRUE )
                {
                    completion._grant._bUpdateRecommended = SW_TRUE;
                    completion._grant._storeURL           = input._storeURL;
                }
            }

            static LoginStoreResult runMaintenance( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings, const LoginTicketAuthority& authority,
                                                    const LoginMaintenanceInput& input )
            {
                LoginStoreResult serviceResult;
                LoginStoreLogic  logic{ connection, crypto, settings, authority, serviceResult };
                if ( input._disconnectedSessionID != 0 )
                    logic.markDisconnected( input._disconnectedSessionID, input._now );
                if ( input._listOnline.empty() == false )
                    logic.refreshSessions( input._listOnline, input._now );
                if ( input._deleteCount > 0 )
                    (void)logic.deleteDueAccounts( input._now, input._deleteCount, input._listAfterDeleteAccount );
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

            /** @brief 비밀번호 로그인의 읽기 단계입니다(저장소 스레드). 비밀번호는 오지 않는다. */
            static LoginChallengeRead runReadChallenge( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings,
                                                        const LoginTicketAuthority& authority, const string& loginName )
            {
                LoginStoreResult   unused;
                LoginStoreLogic    logic{ connection, crypto, settings, authority, unused };
                LoginChallengeRead read;
                read._result = logic.readLoginChallenge( loginName, read._challenge );
                return read;
            }

            /** @brief 가입 · 이름 연동의 커밋 단계입니다(저장소 스레드). @p input 의 비밀번호는 이미 지웠다 — 해시를 마친 @p prepared 만 쓴다. */
            static LoginCallResult runPasswordRegisterOrLink( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings,
                                                              const LoginTicketAuthority& authority, const LoginCallInput& input, const PasswordHashRecord& prepared )
            {
                LoginCallResult done;
                done._completion._operation  = input._operation;
                done._completion._requestTag = input._requestTag;
                LoginStoreLogic logic{ connection, crypto, settings, authority, done._serviceResult };
                if ( input._operation == LoginOperation::Register )
                {
                    uint64 accountID                        = 0;
                    done._completion._result                = logic.registerAccount( input._credential, prepared, &accountID );
                    done._completion._identity._accountID   = accountID;
                    done._completion._identity._displayName = input._credential._loginName;
                    return done;
                }
                done._completion._result = logic.linkCredential( input._token, input._credential, prepared, input._now, done._completion._identity );
                return done;
            }

            /** @brief 비밀번호 로그인의 커밋 단계입니다(저장소 스레드). */
            static PasswordLoginResult runPasswordLogin( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings, const LoginTicketAuthority& authority,
                                                         const LoginCallInput& input, const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult )
            {
                PasswordLoginResult commit;
                commit._done._completion._operation  = input._operation;
                commit._done._completion._requestTag = input._requestTag;
                LoginStoreLogic logic{ connection, crypto, settings, authority, commit._done._serviceResult };
                bool            bHashStale       = false;
                commit._done._completion._result = logic.passwordLogin( challenge, hashResult, input._now, commit._done._completion._grant, bHashStale );
                commit._bHashStale               = bHashStale ? SW_TRUE : SW_FALSE;
                return commit;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    LoginLogic::LoginLogic()
        : _eventBuffer{}
        , _remoteRevokeBuffer{}
        , _completionBuffer{}
        , _ticketAuthority{}
        , _limitSalt{}
        , _settings{}
        , _registeredPlatformProvider{ "LoginLogicPlatformProvider", RegistrationOrder::Insertion, true }
        , _verifications{}
        , _listVerificationScratch{}
        , _listRevocationScratch{}
        , _revocations{}
        , _mapAccountToSession{}
        , _mapAccountToIdentity{}
        , _mapNameKeyToAccount{}
        , _mapClientToAttemptBucket{}
        , _pCrypto{ nullptr }
        , _pRemoteConfig{ nullptr }
        , _pSecretVault{ nullptr }
        , _refreshCursor{ 0 }
        , _revocationScanJob{}
        , _afterDeleteReplayJob{}
        , _store{}
        , _listAfterDeleteAccount{}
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
        const string rangeError = ConfigRangeUtil::describeRangeErrors( static_cast<const LoginPolicy&>( settings ) );
        if ( rangeError.empty() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the login service refused its operating values (account kit _login)", rangeError } );
        PasswordHashQueueDesc hashSettings;
        hashSettings._maxConcurrentPasswordHashes = settings._maxConcurrentPasswordHashes;
        hashSettings._maxQueuedPasswordHashes     = settings._maxQueuedPasswordHashes;
        expected<void> queued                     = _hashQueue.initialize( taskManager, hasher, hashSettings );
        if ( queued.has_value() == false )
            return queued;
        _store.linkStore( &store );
        _pCrypto  = &crypto;
        _settings = settings;
        _revocationScanJob.setPeriod( settings._revocationScanMs );
        _ticketAuthority.initialize( &crypto, arrTicketMasterKey );
        // 시도 키의 주소 소금은 티켓 주 키에서 뽑는다. 서버 모두 같은 주 키를 가지므로 같은 주소가 같은 캐시 키로 모인다.
        if ( crypto.computeKeyedHash( arrTicketMasterKey, LoginTicketAuthority::kMasterKeySize, reinterpret_cast<const uint8*>( LoginLogicInternal::kLimitSaltLabel ),
                                      static_cast<int32>( sizeof( LoginLogicInternal::kLimitSaltLabel ) - 1 ), _limitSalt.reveal(), Secret32::kSize ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "the login service could not derive the login attempt key salt" } );
        _mapClientToAttemptBucket.initialize( settings._attemptBurst, settings._attemptRefillMs, kMaxTrackedClientCount );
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
        _afterDeleteReplayJob.finish();
    }

    bool LoginLogic::registerPlatformProvider( IPlatformLoginProvider* pProvider )
    {
        if ( pProvider == nullptr || AccountUtil::isValidLowerToken( pProvider->getName(), LoginConstant::kMaxProviderNameSize ) == false )
        {
            SW_LOG_ERROR_ID( "LoginLogic.PlatformLoginProviderNo", "platform login provider has no valid name" );
            return false;
        }
        return _registeredPlatformProvider.addLogged( pProvider, "Platform login provider", pProvider->getName() ) == RegistrationResult::Added;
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
        if ( _store.hasStore() && _afterDeleteReplayJob.tryStart( now ) )
            startAfterDeleteReplay( now );
    }

    bool LoginLogic::setAfterDeleteAccount( vector<AfterDeleteAccountEntry> listEntry, ServiceScheduler* pScheduler )
    {
        bool bReplay = false;
        for ( const AfterDeleteAccountEntry& entry : listEntry )
        {
            // 진행 레코드 키가 키트 이름이다. 받지 못할 이름은 판을 올린 뒤에야 다시 돌기가 멈춰 드러나므로 기동에서 막는다
            const uint32 version = entry._pHook->getVersion();
            if ( version < IAfterDeleteAccount::kFirstVersion || ServiceTransaction::isValidKey( entry._kitName ) == false )
            {
                SW_LOG_ERROR_ID( "LoginLogic.AfterDeleteHookInvalid", "LoginLogic: the after-delete hook of kit '%#' needs a version of 1 or more and a kit name usable as a store key",
                                 entry._kitName.c_str() );
                return false;
            }
            bReplay = bReplay || version > IAfterDeleteAccount::kFirstVersion;
        }
        _listAfterDeleteAccount = std::move( listEntry );
        if ( bReplay == false )
            return true;
        if ( pScheduler == nullptr )
        {
            SW_LOG_ERROR_ID( "LoginLogic.AfterDeleteReplayNeedsScheduler", "LoginLogic: an after-delete hook raised its version but there is no scheduler to run it again" );
            return false;
        }
        // 회차를 차지한 서버 하나가 돈다. 서버마다 돌리면 같은 묘비를 겹쳐 훑고 진행 레코드 쓰기가 서로 Conflict 로 진다
        ScheduleDef schedule;
        schedule._jobID    = LoginLogicInternal::kAfterDeleteReplayJobID;
        schedule._kind     = ScheduleKind::Interval;
        schedule._interval = LoginLogicInternal::kAfterDeleteReplayInterval;
        if ( pScheduler->registerJob( schedule, SW_DELEGATE_METHOD( ScheduledJobFunction, &LoginLogic::onAfterDeleteReplayRun, this ) ) == false )
        {
            SW_LOG_ERROR_ID( "LoginLogic.AfterDeleteReplayNotScheduled", "LoginLogic: the after-delete hook replay job could not be scheduled" );
            return false;
        }
        _pScheduler = pScheduler;
        return true;
    }

    void LoginLogic::onAfterDeleteReplayRun( const ScheduledRun& run )
    {
        if ( _bAfterDeleteReplayDone == SW_TRUE )
        {
            _pScheduler->completeRun( run, true );
            return;
        }
        _afterDeleteReplayJob.holdRun( run );
    }

    void LoginLogic::startAfterDeleteReplay( UnixMilliseconds now )
    {
        _store.submit( [listEntry = _listAfterDeleteAccount, now]( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<bool> read;
            read._value  = false;
            read._result = LoginStoreLogic::replayAfterDeleteAccount( connection, listEntry, LoginLogicInternal::kAfterDeleteReplayAccountsPerRun, now, read._value );
            return read;
        }, [this]( const ServiceStoreRead<bool>& read, ServiceStoreCompletion completion )
        { applyAfterDeleteReplay( read._result, read._value, completion ); } );
    }

    void LoginLogic::applyAfterDeleteReplay( ServiceStoreResult result, bool bDone, ServiceStoreCompletion completion )
    {
        _afterDeleteReplayJob.finish();
        if ( result == ServiceStoreResult::Ok && bDone == false )
        {
            _afterDeleteReplayJob.request(); // 쪽 하나를 돌았다. 같은 회차를 들고 다음 틱에 잇는다
            return;
        }
        if ( bDone )
            _bAfterDeleteReplayDone = SW_TRUE;
        if ( result != ServiceStoreResult::Ok && completion.isCancelled() == false ) // 종료 때문에 취소된 일은 경고하지 않는다
        {
            SW_LOG_WARNING_ID( "LoginLogic.AfterDeleteReplayStopped", "LoginLogic: running the raised after-delete hooks again stopped (store result %#) - the next scheduled run continues",
                               static_cast<int32>( result ) );
        }
        ScheduledRun run;
        if ( _afterDeleteReplayJob.takeHeldRun( run ) )
            _pScheduler->completeRun( run, result == ServiceStoreResult::Ok );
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
        _store.submit( [maxCount]( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<vector<LoginRevocationEntry>> read;
            read._result = LoginStoreLogic::listRevocations( connection, maxCount, read._value );
            return read;
        }, [this, now]( ServiceStoreRead<vector<LoginRevocationEntry>>& read )
        { applyRevocationScan( std::move( read._value ), read.isOk(), now ); } );
    }

    void LoginLogic::applyRevocationScan( vector<LoginRevocationEntry>&& listEntry, bool bReadOk, UnixMilliseconds now )
    {
        _revocationScanJob.finish();
        if ( bReadOk == false || _pSecretVault == nullptr )
            return; // 저장소에 문제가 있으므로 다음 주기에 다시 읽는다
        for ( LoginRevocationEntry& entry : listEntry )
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
                                   []() {} );
                }
            } );
        }
    }

    int32 LoginLogic::getPendingCount() const
    {
        const int32 cacheCount = _pRouter != nullptr ? _pRouter->getPendingCount( _cacheReplyOwner ) : 0;
        return _store.getOpenCount() + _verifications.getOpenCount() + cacheCount + _hashQueue.getOpenCount();
    }

    void LoginLogic::attachCache( CacheStoreRouter* pRouter )
    {
        SW_ASSERT( pRouter != nullptr );
        _pRouter         = pRouter;
        _cacheReplyOwner = pRouter->openReplyOwner();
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
        if ( _pCrypto->computeKeyedHash( _limitSalt.reveal(), Secret32::kSize, arrInfo, static_cast<int32>( sizeof( uint64 ) + nameKey.size() ), arrDigest, sizeof( arrDigest ) ) == false )
            return false;
        ByteReader                              digest( arrDigest, sizeof( arrDigest ) );
        const uint64                            digestHigh = digest.readUint64();
        const uint64                            digestLow  = digest.readUint64();
        StringBuilder<constant::buffer::kMax64> key;
        key.appendFormat( "%#%#%#", pPrefix, ServiceKeyUtil::makeHex64( digestHigh ), ServiceKeyUtil::makeHex64( digestLow ) );
        outKey = string( key.view() );
        return true;
    }

    template <typename TContinue>
    void LoginLogic::recordAttemptInWindow( const string& key, int32 limit, Duration window, LoginOperation operation, uint64 requestTag, const LoginGrant& grant, TContinue&& onAllowed )
    {
        _pRouter->submit( CacheRequest::makeIncrement( key, 1, window ), _cacheReplyOwner, [this, limit, window, operation, requestTag, grant, onAllowed = std::forward<TContinue>( onAllowed )]( const CacheReply& reply ) mutable
        {
            const bool bOverLimit = reply._result == ServiceStoreResult::Ok && reply._integer > limit;
            if ( bOverLimit == false )
            {
                onAllowed(); // 캐시에 닿지 못했으면(Unavailable) 이 서버의 버킷만으로 막는다
                return;
            }
            LoginGrant limited    = grant;
            limited._retryAfterMs = window; // 창이 끝날 때까지 — 위 끝이다
            pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), limited );
        } );
    }

    template <typename TContinue>
    void LoginLogic::validateSharedAttempt( uint64 clientKey, LoginOperation operation, uint64 requestTag, const LoginGrant& grant, TContinue&& onAllowed )
    {
        if ( _pRouter == nullptr || _settings._sharedAttemptLimit <= 0 )
        {
            onAllowed();
            return;
        }
        string key;
        if ( tryMakeLimitKey( LoginLogicInternal::kAttemptKeyPrefix, clientKey, string_view{}, key ) == false )
        {
            pushImmediate( operation, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), grant );
            return;
        }
        recordAttemptInWindow( key, _settings._sharedAttemptLimit, _settings._sharedAttemptWindow, operation, requestTag, grant, std::forward<TContinue>( onAllowed ) );
    }

    void LoginLogic::issueLoginNonce( uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginGrant limited;
        if ( consumeAttempt( clientKey, now, limited ) == false )
        {
            pushImmediate( LoginOperation::IssueLoginNonce, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), limited );
            return;
        }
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
        LoginGrant                            limited; // 가입도 비싼 비밀번호 해시를 돌린다 - 로그인과 같은 버킷으로 막지 않으면 해시로 서버를 묶을 수 있다
        const optional<PasswordHashAdmission> admission = consumePasswordAttempt( clientKey, now, limited );
        if ( admission.has_value() == false )
        {
            pushImmediate( LoginOperation::Register, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), limited );
            return;
        }
        validateSharedAttempt( clientKey, LoginOperation::Register, requestTag, limited, [this, admission = *admission, credential, now, requestTag]()
        { submitRegistration( admission, credential, now, requestTag ); } );
    }

    void LoginLogic::seedAccount( const LoginCredential& credential, UnixMilliseconds now, uint64 requestTag )
    {
        submitRegistration( PasswordHashAdmission{}, credential, now, requestTag ); // 서버가 만드는 시드 — 클라이언트 요청이 아니라 시도 제한을 쓰지 않는다
    }

    void LoginLogic::submitRegistration( const PasswordHashAdmission& admission, const LoginCredential& credential, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::Register, requestTag, now );
        input._credential    = credential;
        if ( submitPasswordCall( admission, std::move( input ) ) == false && requestTag == 0 )
            SW_LOG_WARNING_ID( "LoginLogic.SeedAccountBusy", "seed account '%#' was not registered - the password hash queue is full (raise _maxQueuedPasswordHashes)", credential._loginName.c_str() );
    }

    void LoginLogic::login( const LoginCredential& credential, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginGrant               buildGrant;
        const LoginServiceResult build = evaluateClientBuild( clientInfo, buildGrant );
        if ( build != LoginResult::Ok )
        {
            pushImmediate( LoginOperation::Login, requestTag, build, buildGrant );
            return;
        }
        const optional<PasswordHashAdmission> admission = consumePasswordAttempt( clientKey, now, buildGrant );
        if ( admission.has_value() == false )
        {
            pushImmediate( LoginOperation::Login, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), buildGrant );
            return;
        }
        LoginCallInput input      = makeCallInput( LoginOperation::Login, requestTag, now );
        input._credential         = credential;
        input._bUpdateRecommended = buildGrant._bUpdateRecommended;
        input._storeURL           = buildGrant._storeURL;
        // (이름, 주소) 쌍마다 `_lockoutMs` 창에 `_maxFailedCount` 번까지 해시한다. 계정을 잠그지 않으므로 다른 주소의 본인은 막히지 않고,
        // 없는 이름도 같은 셈 · 같은 답(kRateLimited)이라 계정 열거가 안 된다. 한 주소가 이름을 바꿔 가며 훑는 것은 주소 버킷 · 주소 창이 막는다.
        string nameKey;
        if ( LoginStoreLogic::normalizeLoginName( credential._loginName, nameKey ) == false )
            nameKey.clear(); // 규칙 밖 이름은 저장소가 없는 이름으로 답한다. 주소마다 한 셈으로 모은다
        if ( _pRouter != nullptr && tryMakeLimitKey( LoginLogicInternal::kPairKeyPrefix, clientKey, nameKey, input._attemptPairKey ) == false )
        {
            input._credential._password.secureZero();
            pushImmediate( LoginOperation::Login, requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), buildGrant );
            return;
        }
        validateSharedAttempt( clientKey, LoginOperation::Login, requestTag, buildGrant, [this, admission = *admission, buildGrant, requestTag, input = std::move( input )]() mutable
        {
            if ( input._attemptPairKey.empty() )
            {
                (void)submitPasswordCall( admission, std::move( input ) ); // 캐시 없는 단위 테스트 구성이다(키트는 캐시를 요구한다)
                return;
            }
            const string pairKey = input._attemptPairKey;
            recordAttemptInWindow( pairKey, _settings._maxFailedCount, _settings._lockoutMs, LoginOperation::Login, requestTag, buildGrant,
                                   [this, admission, input = std::move( input )]() mutable
            { (void)submitPasswordCall( admission, std::move( input ) ); } ); // 해시 자리가 없으면 kBusy 완료를 이미 쌓았다
        } );
    }

    void LoginLogic::guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize], const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now,
                                 uint64 requestTag )
    {
        LoginGrant               buildGrant;
        const LoginServiceResult build = evaluateClientBuild( clientInfo, buildGrant );
        if ( build != LoginResult::Ok )
        {
            pushImmediate( LoginOperation::GuestLogin, requestTag, build, buildGrant );
            return;
        }
        if ( consumeAttempt( clientKey, now, buildGrant ) == false )
        {
            pushImmediate( LoginOperation::GuestLogin, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), buildGrant );
            return;
        }
        LoginCallInput input = makeCallInput( LoginOperation::GuestLogin, requestTag, now );
        Memory::copy( input._deviceSecret.reveal(), arrDeviceSecret, LoginConstant::kDeviceSecretSize );
        input._bUpdateRecommended = buildGrant._bUpdateRecommended;
        input._storeURL           = buildGrant._storeURL;
        validateSharedAttempt( clientKey, LoginOperation::GuestLogin, requestTag, buildGrant, [this, input = std::move( input )]() mutable
        { submitCall( std::move( input ) ); } );
    }

    void LoginLogic::platformLogin( string_view provider, const SecretBytes& ticketBytes, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now,
                                    uint64 requestTag )
    {
        LoginGrant               buildGrant;
        const LoginServiceResult build = evaluateClientBuild( clientInfo, buildGrant );
        if ( build != LoginResult::Ok )
        {
            pushImmediate( LoginOperation::PlatformLogin, requestTag, build, buildGrant );
            return;
        }
        if ( consumeAttempt( clientKey, now, buildGrant ) == false )
        {
            pushImmediate( LoginOperation::PlatformLogin, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), buildGrant );
            return;
        }
        validateSharedAttempt( clientKey, LoginOperation::PlatformLogin, requestTag, buildGrant, [this, provider = string( provider ), ticketBytes, buildGrant, now, requestTag]()
        { prepareVerification( LoginOperation::PlatformLogin, provider, ticketBytes, LoginSessionToken{}, buildGrant, now, requestTag ); } );
    }

    void LoginLogic::resumeSession( const LoginSessionToken& token, const AccountClientInfo& clientInfo, uint64 clientKey, UnixMilliseconds now, uint64 requestTag )
    {
        LoginGrant               buildGrant;
        const LoginServiceResult build = evaluateClientBuild( clientInfo, buildGrant );
        if ( build != LoginResult::Ok )
        {
            pushImmediate( LoginOperation::Resume, requestTag, build, buildGrant );
            return;
        }
        if ( consumeAttempt( clientKey, now, buildGrant ) == false )
        {
            pushImmediate( LoginOperation::Resume, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), buildGrant );
            return;
        }
        LoginCallInput input      = makeCallInput( LoginOperation::Resume, requestTag, now );
        input._token              = token;
        input._bUpdateRecommended = buildGrant._bUpdateRecommended;
        input._storeURL           = buildGrant._storeURL;
        validateSharedAttempt( clientKey, LoginOperation::Resume, requestTag, buildGrant, [this, input = std::move( input )]() mutable
        { submitCall( std::move( input ) ); } );
    }

    void LoginLogic::validateSession( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::Validate, requestTag, now );
        input._token         = token;
        submitCall( std::move( input ) );
    }

    void LoginLogic::logout( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::Logout, requestTag, now );
        input._token         = token;
        submitCall( std::move( input ) );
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
        LoginGrant                            limited;
        const optional<PasswordHashAdmission> admission = consumePasswordAttempt( clientKey, now, limited );
        if ( admission.has_value() == false )
        {
            pushImmediate( LoginOperation::LinkCredential, requestTag, LoginServiceResult::fail( OnlineError::kRateLimited ), limited );
            return;
        }
        LoginCallInput input = makeCallInput( LoginOperation::LinkCredential, requestTag, now );
        input._token         = token;
        input._credential    = credential;
        validateSharedAttempt( clientKey, LoginOperation::LinkCredential, requestTag, limited, [this, admission = *admission, input = std::move( input )]() mutable
        { (void)submitPasswordCall( admission, std::move( input ) ); } ); // 자리가 없으면 kBusy 완료를 이미 쌓았다
    }

    void LoginLogic::linkPlatform( const LoginSessionToken& token, string_view provider, const SecretBytes& ticketBytes, UnixMilliseconds now, uint64 requestTag )
    {
        prepareVerification( LoginOperation::LinkPlatform, provider, ticketBytes, token, LoginGrant{}, now, requestTag );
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
        LoginCallInput input = makeCallInput( LoginOperation::ListLinks, requestTag, now );
        input._token         = token;
        submitCall( std::move( input ) );
    }

    void LoginLogic::requestDeletion( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::RequestDeletion, requestTag, now );
        input._token         = token;
        submitCall( std::move( input ) );
    }

    void LoginLogic::cancelDeletion( const LoginSessionToken& token, UnixMilliseconds now, uint64 requestTag )
    {
        LoginCallInput input = makeCallInput( LoginOperation::CancelDeletion, requestTag, now );
        input._token         = token;
        submitCall( std::move( input ) );
    }

    void LoginLogic::deleteDueAccounts( UnixMilliseconds now, int32 maxCount )
    {
        if ( maxCount <= 0 )
            return;
        LoginMaintenanceInput input;
        input._now                    = now;
        input._deleteCount            = maxCount;
        input._listAfterDeleteAccount = _listAfterDeleteAccount;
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
        removeOfflineIdentities();
    }

    bool LoginLogic::findIdentity( AccountID accountID, AccountIdentity& outIdentity ) const
    {
        const auto identityIt = _mapAccountToIdentity.find( accountID );
        if ( identityIt == _mapAccountToIdentity.end() )
            return false;
        outIdentity = identityIt->second;
        return true;
    }

    bool LoginLogic::findIdentityByDisplayName( string_view displayName, AccountIdentity& outIdentity ) const
    {
        const auto nameIt = _mapNameKeyToAccount.find( LoginLogicInternal::makeNameKey( displayName ) );
        return nameIt != _mapNameKeyToAccount.end() && findIdentity( nameIt->second, outIdentity );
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
        ILoginCrypto*               pCrypto    = _pCrypto;
        const LoginTicketAuthority* pAuthority = &_ticketAuthority; // 저장소 스레드는 읽기만 한다
        _store.submit( [pCrypto, pAuthority, settings = _settings, input = std::move( input )]( IServiceStoreConnection& connection ) mutable
        { return LoginStoreRun::runCall( connection, *pCrypto, settings, *pAuthority, input ); },
                       [this]( LoginCallResult& done )
        { applyCompletion( std::move( done._completion ), done._serviceResult ); } );
    }

    bool LoginLogic::submitPasswordCall( const PasswordHashAdmission& admission, LoginCallInput&& input )
    {
        (void)admission; // 형식으로만 쓴다 — 시도 제한을 지난 경로만 부를 수 있다
        if ( isAbandoned( input._requestTag ) )
        {
            input._credential._password.secureZero();
            pushImmediate( input._operation, input._requestTag, LoginServiceResult::fail( OnlineError::kUnavailable ), LoginGrant{} );
            return true; // 해시 자리 부족이 아니다 — 연결이 닫혀 해시 · 커밋을 하지 않는다
        }
        // 자리부터 잡는다 — 없으면 읽기 전에 kBusy(다시 시도, 멱등 응답으로 기억하지 않는다). 계정이 있든 없든 같은 답이다.
        optional<PasswordHashTicket> ticket = _hashQueue.tryReserve();
        if ( ticket.has_value() == false )
        {
            input._credential._password.secureZero();
            pushImmediate( input._operation, input._requestTag, LoginServiceResult::fail( OnlineError::kBusy ), LoginGrant{} );
            return false;
        }
        if ( input._operation != LoginOperation::Login )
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
        if ( call._input._operation == LoginOperation::Login )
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
        ILoginCrypto*               pCrypto    = _pCrypto;
        const LoginTicketAuthority* pAuthority = &_ticketAuthority;
        const string                loginName  = callIt->second->_input._credential._loginName; // 비밀번호는 저장소 일로 가지 않는다
        _store.submit( [pCrypto, pAuthority, settings = _settings, loginName]( IServiceStoreConnection& connection )
        { return LoginStoreRun::runReadChallenge( connection, *pCrypto, settings, *pAuthority, loginName ); },
                       [this, callID]( LoginChallengeRead& read )
        {
            const auto readIt = _mapPasswordCall.find( callID );
            if ( readIt == _mapPasswordCall.end() )
                return; // 서비스를 내렸다
            LoginPasswordCall& call = *readIt->second;
            if ( read._result != LoginResult::Ok || isAbandoned( call._input._requestTag ) )
            {
                LoginCompletion completion = LoginStoreRun::makePasswordCompletion( call );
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
        if ( call._input._operation == LoginOperation::Login )
        {
            request._arrHashParams[0]._params = call._challenge._params;
            Memory::copy( request._arrHashParams[0]._arrSalt, call._challenge._arrSalt, LoginConstant::kSaltSize );
            request._hashCount = 1;
            if ( call._challenge._bRehash == SW_TRUE )
            {
                // 매개변수가 바뀐 계정 — 비밀번호를 아는 지금 새 솔트 · 설정 매개변수로도 계산해 둔다(커밋이 바꾼다).
                call._prepared._params            = _settings._passwordHashParams;
                bSaltFilled                       = _pCrypto->fillRandom( call._prepared._arrSalt, LoginConstant::kSaltSize );
                request._arrHashParams[1]._params = call._prepared._params;
                Memory::copy( request._arrHashParams[1]._arrSalt, call._prepared._arrSalt, LoginConstant::kSaltSize );
                request._hashCount = 2;
            }
        }
        else
        {
            call._prepared._params            = _settings._passwordHashParams;
            bSaltFilled                       = _pCrypto->fillRandom( call._prepared._arrSalt, LoginConstant::kSaltSize );
            request._arrHashParams[0]._params = call._prepared._params;
            Memory::copy( request._arrHashParams[0]._arrSalt, call._prepared._arrSalt, LoginConstant::kSaltSize );
            request._hashCount = 1;
            call._input._credential._password.secureZero(); // 가입 · 연동은 다시 해시할 일이 없다 — 줄에 넘긴 사본만 남는다
        }
        if ( bSaltFilled == false )
        {
            request._password.secureZero();
            LoginCompletion completion = LoginStoreRun::makePasswordCompletion( call );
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
            LoginCompletion failed = LoginStoreRun::makePasswordCompletion( call );
            failed._result         = LoginServiceResult::fail( OnlineError::kUnavailable );
            finishPasswordCall( callID, std::move( failed ), LoginStoreResult{} );
            return;
        }
        ILoginCrypto*               pCrypto    = _pCrypto;
        const LoginTicketAuthority* pAuthority = &_ticketAuthority;
        LoginCallInput              input      = call._input;
        input._credential._password.secureZero(); // 커밋은 해시만 쓴다 — 비밀번호는 저장소 일로 가지 않는다
        if ( call._input._operation != LoginOperation::Login )
        {
            Memory::copy( call._prepared._arrHash, completion._arrHash[0], LoginConstant::kPasswordHashSize );
            _store.submit( [pCrypto, pAuthority, settings = _settings, input = std::move( input ), prepared = call._prepared]( IServiceStoreConnection& connection )
            { return LoginStoreRun::runPasswordRegisterOrLink( connection, *pCrypto, settings, *pAuthority, input, prepared ); },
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
        _store.submit( [pCrypto, pAuthority, settings = _settings, input = std::move( input ), challenge = call._challenge, hashResult]( IServiceStoreConnection& connection )
        { return LoginStoreRun::runPasswordLogin( connection, *pCrypto, settings, *pAuthority, input, challenge, hashResult ); },
                       [this, callID]( PasswordLoginResult& commit )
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
                LoginCompletion busy = LoginStoreRun::makePasswordCompletion( pending );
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
        if ( completion._result == LoginResult::Ok && call._input._bUpdateRecommended == SW_TRUE )
        {
            completion._grant._bUpdateRecommended = SW_TRUE;
            completion._grant._storeURL           = call._input._storeURL;
        }
        call._input._credential._password.secureZero();
        // 맞는 비밀번호로 들어왔으면 그 쌍의 셈을 지운다. 같은 주소(NAT)의 본인이 앞선 오타 때문에 창 끝까지 막히지 않게 한다.
        if ( completion._result == LoginResult::Ok && call._input._attemptPairKey.empty() == false && _pRouter != nullptr )
            _pRouter->submit( CacheRequest::makeErase( call._input._attemptPairKey ), _cacheReplyOwner, []( const CacheReply& ) {} );
        _mapPasswordCall.erase( callIt );
        applyCompletion( std::move( completion ), serviceResult );
    }

    void LoginLogic::submitMaintenance( LoginMaintenanceInput&& input )
    {
        ILoginCrypto*               pCrypto    = _pCrypto;
        const LoginTicketAuthority* pAuthority = &_ticketAuthority;
        _store.submit( [pCrypto, pAuthority, settings = _settings, input = std::move( input )]( IServiceStoreConnection& connection )
        { return LoginStoreRun::runMaintenance( connection, *pCrypto, settings, *pAuthority, input ); },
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

    void LoginLogic::applyCompletion( LoginCompletion&& completion, const LoginStoreResult& serviceResult )
    {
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
        const bool bGrantOperation = completion._operation == LoginOperation::Login || completion._operation == LoginOperation::Resume ||
                                     completion._operation == LoginOperation::GuestLogin || completion._operation == LoginOperation::PlatformLogin;
        const bool bLinkOperation = completion._operation == LoginOperation::LinkCredential || completion._operation == LoginOperation::LinkPlatform;
        const bool bRegisterGrant = completion._result == LoginResult::Ok && bGrantOperation && completion._grant._identity._accountID != kInvalidAccountID;
        if ( bRegisterGrant )
        {
            const AccountIdentity& identity                                                = completion._grant._identity;
            _mapAccountToIdentity[identity._accountID]                                     = identity;
            _mapNameKeyToAccount[LoginLogicInternal::makeNameKey( identity._displayName )] = identity._accountID;
        }
        const bool bUpdateLinkedIdentity = completion._result == LoginResult::Ok && bLinkOperation && isAccountOnline( completion._identity._accountID );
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
        removeOfflineIdentities();
        if ( completion._requestTag != 0 )
        {
            _uniqueSetAbandonedTag.erase( completion._requestTag );
            _completionBuffer.push( std::move( completion ) );
        }
    }

    bool LoginLogic::consumeAttempt( uint64 clientKey, UnixMilliseconds now, LoginGrant& outLimited )
    {
        Duration   retryAfter;
        const bool bAllowed = _mapClientToAttemptBucket.tryConsume( clientKey, now, retryAfter );
        if ( bAllowed == false )
            outLimited._retryAfterMs = retryAfter;
        return bAllowed;
    }

    optional<LoginLogic::PasswordHashAdmission> LoginLogic::consumePasswordAttempt( uint64 clientKey, UnixMilliseconds now, LoginGrant& outLimited )
    {
        if ( consumeAttempt( clientKey, now, outLimited ) == false )
            return nullopt;
        return PasswordHashAdmission{};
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
        if ( AccountUtil::isValidLowerToken( clientInfo._platform, LoginConstant::kMaxPlatformTextSize ) == false )
            return LoginResult::Ok; // 플랫폼을 모르면 빌드 버전을 확인할 수 없다. 온라인 스키마 해시(Hello)가 따로 막는다
        string minimumBuild;
        string recommendedBuild;
        (void)_pRemoteConfig->findText( LoginLogicInternal::makeConfigKey( LoginLogicInternal::kStoreURLKey, clientInfo._platform ), outGrant._storeURL ); // 선택 값이다 — 없으면 비워 둔다
        const bool bMinimum     = _pRemoteConfig->findText( LoginLogicInternal::makeConfigKey( LoginLogicInternal::kMinimumBuildKey, clientInfo._platform ), minimumBuild );
        const bool bRecommended = _pRemoteConfig->findText( LoginLogicInternal::makeConfigKey( LoginLogicInternal::kRecommendedBuildKey, clientInfo._platform ),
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
        if ( pProvider->findServerNonce( ticketBytes, nonce ) == false )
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

    void LoginLogic::removeOfflineIdentities()
    {
        for ( auto identityIt = _mapAccountToIdentity.begin(); identityIt != _mapAccountToIdentity.end(); )
        {
            if ( _mapAccountToSession.find( identityIt->first ) != _mapAccountToSession.end() )
            {
                ++identityIt;
                continue;
            }
            _mapNameKeyToAccount.erase( LoginLogicInternal::makeNameKey( identityIt->second._displayName ) );
            identityIt = _mapAccountToIdentity.erase( identityIt );
        }
    }
} // namespace sw
