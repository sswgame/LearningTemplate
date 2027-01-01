// LoginLogicTest — 로그인 서비스(메모리 저장소, 가짜 암호 · 가짜 제공자): 시도 제한(가입 포함), 빌드 버전, 이벤트와 접속 테이블, 중복 로그인, 끊김과 재접속, 다른 서버가 민 세션,
// 외부 로그인과 연동, 디렉터리(접속한 계정만 · 이름 바뀜), 게임 티켓. 저장 규칙은 LoginStoreLogicTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Account/Server/FakeLoginCrypto.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Account/Server/FakePlatformLoginProvider.h"
#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceOperatorTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestLoginLogic )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr uint64           kClientKey = 77;

    /** @brief 테스트의 로그인 설정입니다. 해시 줄 상한 · nonce 수명은 키트 설정의 필수 칸이라 기본값이 없다. */
    LoginLogicDesc makeLoginLogicSettings()
    {
        LoginLogicDesc settings               = test::LoginTestUtil::makeBaseSettings();
        settings._accountLockout              = Duration::fromMilliseconds( 900000 );
        settings._maxAccountFailedCount       = 8; // 쌍 상한(5)보다 크다 — 한 주소의 공격은 쌍 창이 먼저 막는다
        settings._familiarLocationLifetime    = Duration::fromMilliseconds( 2592000000ll );
        settings._addressLockout              = Duration::fromMilliseconds( 3600000 );
        settings._maxAddressAttemptCount      = 300;
        settings._maxConcurrentPasswordHashes = 2;
        settings._maxQueuedPasswordHashes     = 64;
        settings._loginNonceLifetime          = Duration::fromMilliseconds( 60000 ); // 키트 설정의 필수 칸(`_loginNonceLifetime`) — 0 이면 nonce 를 내지 못한다
        settings._maxAppealCount              = 2;
        settings._appealSessionLifetime       = Duration::fromMilliseconds( 600000 );
        settings._attemptBurst                = 20;                                  // 주소마다 짧은 창은 10 번 · 20 초다. 시계를 밀지 않으니 테스트 하나의 예산이다
        settings._sharedAttemptLimit          = 1000;
        settings._sharedAttemptSpan           = Duration::fromSeconds( 60 );
        return settings;
    }

    constexpr Duration kHashWait = Duration::fromSeconds( 10 ); ///< 테스트가 해시 하나를 기다리는 상한(실패해도 멈추지 않게)

    /** @brief 로그인 서비스의 `PROPERTY( NoSave )` 개발 구성 칸을 읽습니다. */
    struct LoginLogicTestAccess
    {
        static constexpr const utf8* kSettingsField         = "_settings";
        static constexpr const utf8* kAccountToSessionField = "_mapAccountToSession";

        static const LoginLogicDesc& getSettings( const LoginLogic& logic ) { return test::ReflectedFieldRead::readReference<LoginLogicDesc>( logic, kSettingsField ); }
        /** @brief 이 프로세스에 접속해 있는 계정 수입니다. */
        static int32 getOnlineCount( const LoginLogic& logic ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<uint64, uint64>>( logic, kAccountToSessionField ).size() ); }
    };

    /** @brief 서버 하나입니다. 영속 데이터는 빌립니다 — 데이터를 같이 쓰면 "서버 둘" 입니다. 휘발 저장소도 @p pSharedCache 로 나눌 수 있습니다. */
    struct LoginFixture
    {
        test::MemoryCacheData           _ownCache;
        MemoryCacheStore                _cache;
        CacheStoreRouter                _router;
        MemoryServiceStore              _store;
        test::FakeLoginCrypto           _crypto;
        test::FakeWorkerHasher          _hasher;
        test::FakePlatformLoginProvider _provider;
        LoginLogic                      _service;
        uint64                          _nextTag{ 1 };

        explicit LoginFixture( MemoryServiceDatabase& database, const LoginLogicDesc& settings = makeLoginLogicSettings(), MemoryCacheDatabase* pSharedCache = nullptr )
            : _ownCache{}
            , _cache{ pSharedCache != nullptr ? pSharedCache : &_ownCache._database }
            , _router{}
            , _store{ &database }
            , _crypto{}
            , _hasher{}
            , _provider{ "fake" }
            , _service{}
        {
            const uint8 arrMasterKey[LoginTicketAuthority::kMasterKeySize]{ 1, 2, 3 };
            _router.initialize( _cache );
            SW_EXPECT_TRUE( _service.initialize( _store, _crypto, _hasher, *GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), settings, arrMasterKey ).has_value() );
            _service.attachCache( &_router );
            SW_EXPECT_TRUE( _service.registerPlatformProvider( &_provider ) );
        }

        ~LoginFixture()
        {
            poll();
            _store.shutdown();
            (void)_store.pollCompletions();
            _service.shutdown();
            _router.shutdown();
        }

        void poll()
        {
            for ( int32 round = 0; round < 10; ++round ) // 시도 창 다섯과 표지 읽기 하나(주소 짧은 창 → 긴 창 → (이름, 주소) 쌍 → 주소 비밀번호 창 → 낯익은 곳 표지 → 계정 창)가 한 번씩 돈다
            {
                (void)_router.poll();                                                                                 // 시도 창 답이 해시 줄에 맡긴다
                (void)test::LoginTestUtil::waitForPasswordHashes( *GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), kHashWait ); // 해시는 작업 풀에서 돈다 — 끝난 것을 다음 update 가 잇는다
                _service.update( kNow );
                while ( _store.pollCompletions() > 0 )
                {
                }
            }
        }

        LoginCompletion take( uint64 tag )
        {
            poll();
            return test::OnlineCompletionTestUtil::takeSingle<LoginCompletion>( _service, tag );
        }

        LoginServiceResult registerAccount( string_view name, uint64 clientKey = kClientKey )
        {
            const uint64 tag = _nextTag++;
            _service.registerAccount( LoginCredential{ string( name ), "password123" }, clientKey, kNow, tag );
            return take( tag )._result;
        }

        LoginCompletion login( string_view name, const AccountClientInfo& clientInfo = AccountClientInfo{}, uint64 clientKey = kClientKey, string_view password = "password123" )
        {
            const uint64 tag = _nextTag++;
            _service.login( LoginCredential{ string( name ), string( password ) }, clientInfo, clientKey, kNow, tag );
            return take( tag );
        }

        LoginCompletion platformLogin( string_view ticket )
        {
            const uint64 tag = _nextTag++;
            _service.platformLogin( "fake", SecretBytes( ticket.data(), ticket.size() ), AccountClientInfo{}, kClientKey, kNow, tag );
            return take( tag );
        }

        vector<LoginEvent> takeEvents()
        {
            poll();
            vector<LoginEvent> listEvent;
            _service.pollEvents( listEvent );
            return listEvent;
        }

        /** @brief 가입하고 로그인한 뒤 이벤트를 비웁니다. */
        LoginGrant signIn( string_view name )
        {
            SW_EXPECT_TRUE( registerAccount( name ) == LoginResult::Ok );
            const LoginCompletion loggedIn = login( name );
            SW_EXPECT_TRUE( loggedIn._result == LoginResult::Ok );
            (void)takeEvents();
            return loggedIn._grant;
        }
    };
} // namespace

/** @brief [LoginLogicTest] 시도 제한: 가입과 로그인이 주소의 짧은 창 하나를 쓰고, 넘치면 기다릴 시간과 함께 RateLimited 이며 저장소에 맡기지 않는다. 주소가 다르면 따로다 */
SW_TEST_CASE( LoginLogicTest, AttemptsAreLimitedPerClientIncludingRegister )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings = makeLoginLogicSettings();
    settings._attemptBurst         = 4; // 서버 전체 창은 2 번이다
    LoginFixture fixture( database, settings );

    SW_EXPECT_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
    const uint64 commitsBefore = MemoryServiceDatabaseTestAccess::getCommitCount( database );

    const uint64 tag = 90;
    fixture._service.registerAccount( LoginCredential{ "bob", "password123" }, kClientKey, kNow, tag );
    const LoginCompletion limited = fixture.take( tag );
    SW_EXPECT_TRUE( limited._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( limited._grant._retryAfter > sw::Duration::zero() );
    SW_EXPECT_EQUAL( commitsBefore, MemoryServiceDatabaseTestAccess::getCommitCount( database ) ); // 비싼 해시도 저장도 돌지 않았다

    SW_EXPECT_TRUE( fixture.login( "alice" )._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( fixture.registerAccount( "bob", kClientKey + 1 ) == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 공격 주소에서 남의 이름으로 틀린 비밀번호를 쌓으면 그 (이름, 주소) 쌍만 막히고(kRateLimited), 다른 주소의 본인은 들어온다. 쌍 창이 끊은 시도는 계정 창에 세지 않아 계정은 잠기지 않는다 */
SW_TEST_CASE( LoginLogicTest, PairLimitDoesNotLockTheOwnerOut )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    constexpr uint64      kAttackerKey = 9001;
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    for ( int32 attempt = 0; attempt < LoginLogicTestAccess::getSettings( fixture._service )._maxFailedCount; ++attempt )
    {
        SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, kAttackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    }
    const LoginCompletion blocked = fixture.login( "ALICE", AccountClientInfo{}, kAttackerKey, "password123" ); // 정규형이 같은 이름은 같은 쌍이다
    SW_EXPECT_TRUE( blocked._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( blocked._grant._retryAfter == LoginLogicTestAccess::getSettings( fixture._service )._lockout );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 있는 이름과 없는 이름은 틀릴 때도, 쌍이 막힐 때도 같은 답(결과 · 기다릴 시간)이다. 막힌 쌍이 있는 계정의 표시가 되지 않는다 */
SW_TEST_CASE( LoginLogicTest, KnownAndUnknownNamesAnswerAlike )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    constexpr uint64 kKnownKey   = 9101;
    constexpr uint64 kUnknownKey = 9102;
    for ( int32 attempt = 0; attempt <= LoginLogicTestAccess::getSettings( fixture._service )._maxFailedCount; ++attempt )
    {
        const LoginCompletion known   = fixture.login( "alice", AccountClientInfo{}, kKnownKey, "wrong pass!" );
        const LoginCompletion unknown = fixture.login( "nobody", AccountClientInfo{}, kUnknownKey, "wrong pass!" );
        SW_EXPECT_TRUE( known._result._result == unknown._result._result && known._result._errorCode == unknown._result._errorCode );
        SW_EXPECT_TRUE( known._grant._retryAfter == unknown._grant._retryAfter );
    }
    SW_EXPECT_TRUE( fixture.login( "nobody", AccountClientInfo{}, kUnknownKey, "wrong pass!" )._result.hasError( OnlineError::kRateLimited ) ); // 없는 이름도 센다
}

/** @brief [LoginLogicTest] 맞는 비밀번호로 들어오면 그 쌍의 셈이 지워진다. 같은 주소(NAT)의 본인이 앞선 오타 때문에 창 끝까지 막히지 않는다 */
SW_TEST_CASE( LoginLogicTest, SuccessfulLoginClearsThePairCount )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    const int32 maxFailedCount = LoginLogicTestAccess::getSettings( fixture._service )._maxFailedCount;
    for ( int32 attempt = 0; attempt + 1 < maxFailedCount; ++attempt )
    {
        SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, kClientKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    }
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, kClientKey, "wrong pass!" )._result == LoginResult::WrongCredentials ); // 지우지 않았으면 상한을 넘었다
}

/**
 * @brief [LoginLogicTest] 계정 창: 여러 주소로 나눈 추측도 이름 하나로 세어 `_maxAccountFailedCount` 를 넘으면 맞는 비밀번호도 kRateLimited(기다릴 시간 `_accountLockout`)다.
 *        없는 이름도 같은 셈 · 같은 답이고, 다른 계정은 그대로 들어온다
 * @details 변이: (이름, 주소) 쌍만 세던 때는 주소마다 쌍 상한 아래로 나눠 끝없이 추측했다.
 */
SW_TEST_CASE( LoginLogicTest, AccountLimitSpansAddresses )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( fixture.registerAccount( "bob", kClientKey + 1 ) == LoginResult::Ok );
    const LoginLogicDesc& settings          = LoginLogicTestAccess::getSettings( fixture._service );
    constexpr uint64      kFirstAttackerKey = 9301;
    for ( int32 attempt = 0; attempt < settings._maxAccountFailedCount; ++attempt )
    {
        const uint64 attackerKey = kFirstAttackerKey + static_cast<uint64>( attempt ); // 주소마다 한 번 — 쌍 창 · 주소 창은 걸리지 않는다
        SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, attackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
        SW_EXPECT_TRUE( fixture.login( "nobody", AccountClientInfo{}, attackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    }
    const LoginCompletion known   = fixture.login( "alice" );
    const LoginCompletion unknown = fixture.login( "nobody" );
    SW_EXPECT_TRUE( known._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( known._grant._retryAfter == settings._accountLockout );
    SW_EXPECT_TRUE( known._result._result == unknown._result._result && known._result._errorCode == unknown._result._errorCode );
    SW_EXPECT_TRUE( known._grant._retryAfter == unknown._grant._retryAfter );
    SW_EXPECT_TRUE( fixture.login( "bob", AccountClientInfo{}, kClientKey + 1 )._result == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 맞는 비밀번호로 들어오면 계정 창의 셈도 지워진다. 여러 주소의 오타 뒤에 본인이 들어오면 처음부터 다시 센다 */
SW_TEST_CASE( LoginLogicTest, SuccessfulLoginClearsTheAccountCount )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    const int32 maxAccountFailedCount = LoginLogicTestAccess::getSettings( fixture._service )._maxAccountFailedCount;
    for ( int32 attempt = 0; attempt + 1 < maxAccountFailedCount; ++attempt )
    {
        SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, 9401 + static_cast<uint64>( attempt ), "wrong pass!" )._result == LoginResult::WrongCredentials );
    }
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
    for ( int32 attempt = 0; attempt + 1 < maxAccountFailedCount; ++attempt )
    {
        SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, 9501 + static_cast<uint64>( attempt ), "wrong pass!" )._result == LoginResult::WrongCredentials ); // 지우지 않았으면 상한을 넘었다
    }
}

/**
 * @brief [LoginLogicTest] 스마트 잠금: 낯선 주소들의 틀린 비밀번호가 계정 창을 채워도 그 이름으로 들어온 적 있는 주소의 본인은 들어온다.
 *        처음 보는 주소는 맞는 비밀번호도 kRateLimited(기다릴 시간 `_accountLockout`)이고, 없는 이름의 답과 같다
 * @details 변이: 계정 창을 이름 하나로만 세던 때는 이름만 아는 남이 본인을 창 끝까지 잠갔다(`_accountLockout`).
 */
SW_TEST_CASE( LoginLogicTest, SmartLockoutKeepsTheOwnerAtAFamiliarAddress )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( fixture.login( "alice" )._result == LoginResult::Ok ); // kClientKey 가 alice 의 낯익은 곳이 된다
    const LoginLogicDesc& settings          = LoginLogicTestAccess::getSettings( fixture._service );
    constexpr uint64      kFirstAttackerKey = 9701;
    for ( int32 attempt = 0; attempt < settings._maxAccountFailedCount; ++attempt )
    {
        const uint64 attackerKey = kFirstAttackerKey + static_cast<uint64>( attempt ); // 주소마다 한 번 — 쌍 창 · 주소 창은 걸리지 않는다
        SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, attackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
        SW_EXPECT_TRUE( fixture.login( "nobody", AccountClientInfo{}, attackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    }
    constexpr uint64      kNewAddressKey = 9801;
    const LoginCompletion stranger       = fixture.login( "alice", AccountClientInfo{}, kNewAddressKey );
    const LoginCompletion unknown        = fixture.login( "nobody", AccountClientInfo{}, kNewAddressKey );
    SW_EXPECT_TRUE( stranger._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( stranger._grant._retryAfter == settings._accountLockout );
    SW_EXPECT_TRUE( stranger._result._result == unknown._result._result && stranger._result._errorCode == unknown._result._errorCode );
    SW_EXPECT_TRUE( stranger._grant._retryAfter == unknown._grant._retryAfter );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok ); // 낯익은 곳의 창은 따로 센다
}

/**
 * @brief [LoginLogicTest] 주소의 비밀번호 창: 한 주소가 이름을 바꿔 가며 `_maxAddressAttemptCount` 를 넘으면 kRateLimited(기다릴 시간 `_addressLockout`)다.
 *        그 주소의 맞는 로그인도 세고 지우지 않는다(제 계정 로그인을 섞어 셈을 비우지 못한다). 다른 주소는 그대로 들어온다
 */
SW_TEST_CASE( LoginLogicTest, AddressPasswordLimitSpansNames )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings   = makeLoginLogicSettings();
    settings._attemptBurst           = 100; // 짧은 시도 창은 걸리지 않고 주소의 비밀번호 창이 막는 것을 본다
    settings._maxAddressAttemptCount = 4;
    LoginFixture     fixture( database, settings );
    constexpr uint64 kAttackerKey = 9601;
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, kAttackerKey )._result == LoginResult::Ok );
    for ( const utf8* pName : { "bob_1", "bob_2", "bob_3" } )
    {
        SW_EXPECT_TRUE_MSG( fixture.login( pName, AccountClientInfo{}, kAttackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials, pName );
    }
    const LoginCompletion blocked = fixture.login( "alice", AccountClientInfo{}, kAttackerKey );
    SW_EXPECT_TRUE( blocked._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( blocked._grant._retryAfter == settings._addressLockout );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 한 주소가 이름을 바꿔 가며 훑으면 쌍마다 셈이 새로 시작해도 주소 창(서버 전체)이 막는다. 다른 주소는 그대로 들어온다 */
SW_TEST_CASE( LoginLogicTest, OneAddressCannotSweepNames )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings = makeLoginLogicSettings();
    settings._attemptBurst         = 100; // 짧은 시도 창은 걸리지 않고 주소 창이 막는 것을 본다
    settings._sharedAttemptLimit   = 3;
    settings._sharedAttemptSpan    = Duration::fromMilliseconds( 60000 );
    LoginFixture     fixture( database, settings );
    constexpr uint64 kAttackerKey = 9201;
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.login( "bob_1", AccountClientInfo{}, kAttackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( fixture.login( "bob_2", AccountClientInfo{}, kAttackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( fixture.login( "bob_3", AccountClientInfo{}, kAttackerKey, "wrong pass!" )._result == LoginResult::WrongCredentials );
    const LoginCompletion swept = fixture.login( "bob_4", AccountClientInfo{}, kAttackerKey, "wrong pass!" );
    SW_EXPECT_TRUE( swept._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( swept._grant._retryAfter == settings._sharedAttemptSpan );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 서버가 스스로 만드는 시드 계정은 시도 제한을 쓰지 않는다 — 많이 넣어도 빠지지 않는다 */
SW_TEST_CASE( LoginLogicTest, SeedAccountsAreNotLimited )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings = makeLoginLogicSettings();
    settings._attemptBurst         = 2; // 창 하나에 한 번
    LoginFixture fixture( database, settings );
    for ( int32 index = 0; index < 5; ++index )
    {
        const uint64                            tag = static_cast<uint64>( index ) + 1;
        StringBuilder<constant::buffer::kMax32> loginName;
        loginName.appendFormat( "seed%#", index );
        fixture._service.seedAccount( LoginCredential{ loginName.toString(), "password123" }, kNow, tag );
        SW_EXPECT_TRUE( fixture.take( tag )._result == LoginResult::Ok );
    }
}

/** @brief [LoginLogicTest] 빌드 버전: 최소 미만은 UpdateRequired 와 상점 주소이고 저장소에 맡기지 않는다. 권장 미만은 들어오되 권장 표시가 붙는다. 설정이 없으면 보지 않는다 */
SW_TEST_CASE( LoginLogicTest, ClientBuildIsChecked )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_EXPECT_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );

    RemoteConfig config;
    const auto   setText = [&]( string_view key, string_view text, int64 version )
    {
        RemoteConfigValue value;
        value._type = RemoteConfigValueType::Text;
        value._text = string( text );
        ServiceAuditEntry audit;
        audit._action  = "config.set";
        audit._subject = "config";
        audit._time    = UnixMilliseconds{ static_cast<int64>( version ) };
        config.submitSet( fixture._store, test::ServiceOperatorTestUtil::makeAllowed(), key, value, audit );
        fixture.poll();
    };
    setText( "account.minimum_build.windows", "1.2.0", 1 );
    setText( "account.recommended_build.windows", "1.4.0", 2 );
    setText( "account.store_url.windows", "https://store.example/x", 3 );
    fixture._service.setRemoteConfig( &config );

    AccountClientInfo clientInfo;
    clientInfo._platform         = "windows";
    clientInfo._build            = "1.1.9";
    const LoginCompletion tooOld = fixture.login( "alice", clientInfo );
    SW_EXPECT_TRUE( tooOld._result.hasError( OnlineError::kUpdateRequired ) );
    SW_EXPECT_EQUAL( string( "https://store.example/x" ), tooOld._grant._storeURL );

    clientInfo._build                 = "1.3.0";
    const LoginCompletion recommended = fixture.login( "alice", clientInfo );
    SW_EXPECT_TRUE( recommended._result == LoginResult::Ok );
    SW_EXPECT_TRUE( recommended._grant._bUpdateRecommended == SW_TRUE );
    SW_EXPECT_EQUAL( string( "https://store.example/x" ), recommended._grant._storeURL );

    clientInfo._build             = "1.4.0";
    const LoginCompletion current = fixture.login( "alice", clientInfo );
    SW_EXPECT_TRUE( current._result == LoginResult::Ok );
    SW_EXPECT_TRUE( current._grant._bUpdateRecommended == SW_FALSE );
    SW_EXPECT_TRUE( current._grant._storeURL.empty() );
}

/** @brief [LoginLogicTest] 접속 테이블과 디렉터리: 로그인하면 이벤트가 나고 이름 · 계정으로 찾을 수 있다(이름은 대소문자 무시). 로그아웃하면 찾을 수 없다 */
SW_TEST_CASE( LoginLogicTest, DirectoryKnowsOnlineAccountsOnly )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_EXPECT_TRUE( fixture.registerAccount( "Alice" ) == LoginResult::Ok );
    AccountIdentity identity;
    SW_EXPECT_FALSE( fixture._service.tryGetIdentityByDisplayName( "alice", identity ) ); // 가입만으로는 접속이 아니다

    const LoginGrant   grant     = fixture.login( "Alice" )._grant;
    vector<LoginEvent> listEvent = fixture.takeEvents();
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == LoginEvent::Type::LoggedIn );

    const AccountID accountID = grant._identity._accountID;
    SW_EXPECT_TRUE( fixture._service.isAccountOnline( accountID ) );
    SW_EXPECT_EQUAL( 1, LoginLogicTestAccess::getOnlineCount( fixture._service ) );
    SW_EXPECT_TRUE( fixture._service.findOnlineSessionID( accountID ) != 0 );
    SW_REQUIRE_TRUE( fixture._service.tryGetIdentityByDisplayName( "ALICE", identity ) );
    SW_EXPECT_EQUAL( accountID, identity._accountID );
    SW_REQUIRE_TRUE( fixture._service.tryGetIdentity( accountID, identity ) );

    fixture._service.logout( grant._token, kNow, 50 );
    SW_EXPECT_TRUE( fixture.take( 50 )._result == LoginResult::Ok );
    SW_EXPECT_FALSE( fixture._service.isAccountOnline( accountID ) );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentity( accountID, identity ) );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentityByDisplayName( "alice", identity ) );
    SW_EXPECT_EQUAL( 0, LoginLogicTestAccess::getOnlineCount( fixture._service ) );
}

/** @brief [LoginLogicTest] 신원 정리: 다른 계정의 로그아웃과 밀린 앞 세션의 해지는 세션이 남은 계정의 신원을 지우지 않고, 마지막 세션이 끝나야 이름 키까지 함께 사라진다 */
SW_TEST_CASE( LoginLogicTest, IdentityIsRemovedOnlyWhenTheLastSessionEnds )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      aliceFirst = fixture.signIn( "alice" );
    const LoginGrant      bob        = fixture.signIn( "bob" );
    const LoginGrant      aliceLast  = fixture.login( "alice" )._grant; // 앞 세션이 밀려 해지된다
    (void)fixture.takeEvents();

    const AccountID aliceID = aliceFirst._identity._accountID;
    AccountIdentity identity;
    SW_EXPECT_TRUE( fixture._service.tryGetIdentity( aliceID, identity ) );
    SW_EXPECT_TRUE( fixture._service.tryGetIdentityByDisplayName( "alice", identity ) );

    fixture._service.logout( bob._token, kNow, 60 );
    SW_EXPECT_TRUE( fixture.take( 60 )._result == LoginResult::Ok );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentity( bob._identity._accountID, identity ) );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentityByDisplayName( "bob", identity ) );
    SW_EXPECT_TRUE( fixture._service.tryGetIdentity( aliceID, identity ) ); // 다른 계정이 나가도 남는다

    fixture._service.logout( aliceLast._token, kNow, 61 );
    SW_EXPECT_TRUE( fixture.take( 61 )._result == LoginResult::Ok );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentity( aliceID, identity ) );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentityByDisplayName( "alice", identity ) );
}

/** @brief [LoginLogicTest] 중복 로그인: 새 로그인이 앞 세션을 민다. 앞 토큰은 Revoked 이고, 밀린 세션을 알리는 이벤트가 난다 */
SW_TEST_CASE( LoginLogicTest, SecondLoginRevokesFirst )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      first        = fixture.signIn( "alice" );
    const uint64          firstSession = fixture._service.findOnlineSessionID( first._identity._accountID );

    const LoginGrant         second    = fixture.login( "alice" )._grant;
    const vector<LoginEvent> listEvent = fixture.takeEvents();
    bool                     bRevoked  = false;
    for ( const LoginEvent& event : listEvent )
    {
        if ( event._type == LoginEvent::Type::Revoked && event._sessionID == firstSession )
        {
            bRevoked = true;
            SW_EXPECT_TRUE( event._reason == LoginRevokeReason::DuplicateLogin );
        }
    }
    SW_EXPECT_TRUE( bRevoked );
    SW_EXPECT_TRUE( fixture._service.findOnlineSessionID( first._identity._accountID ) != firstSession );
    SW_EXPECT_EQUAL( 1, LoginLogicTestAccess::getOnlineCount( fixture._service ) );

    fixture._service.validateSession( first._token, kNow, 50 );
    SW_EXPECT_TRUE( fixture.take( 50 )._result != LoginResult::Ok );
    fixture._service.validateSession( second._token, kNow, 51 );
    SW_EXPECT_TRUE( fixture.take( 51 )._result == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 끊김: 재접속 유예에 들어가 접속 테이블에서 빠지고, 유예 안에 토큰으로 돌아오면 같은 세션이다. 이전 토큰은 무효가 된다 */
SW_TEST_CASE( LoginLogicTest, DisconnectThenResume )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant     = fixture.signIn( "alice" );
    const AccountID       accountID = grant._identity._accountID;
    const uint64          sessionID = fixture._service.findOnlineSessionID( accountID );

    fixture._service.markDisconnected( sessionID, kNow );
    vector<LoginEvent> listEvent = fixture.takeEvents();
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == LoginEvent::Type::Disconnected );
    SW_EXPECT_FALSE( fixture._service.isAccountOnline( accountID ) );

    fixture._service.resumeSession( grant._token, AccountClientInfo{}, kClientKey, kNow + Duration::fromMilliseconds( 1 ), 50 );
    const LoginCompletion resumed = fixture.take( 50 );
    SW_EXPECT_TRUE( resumed._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( sessionID, fixture._service.findOnlineSessionID( accountID ) );
    listEvent = fixture.takeEvents();
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == LoginEvent::Type::Resumed );

    fixture._service.resumeSession( grant._token, AccountClientInfo{}, kClientKey, kNow + Duration::fromMilliseconds( 2 ), 51 );
    SW_EXPECT_TRUE( fixture.take( 51 )._result != LoginResult::Ok );
}

/** @brief [LoginLogicTest] 서버 둘: 다른 서버의 로그인이 민 세션은 버스 알림(또는 주기 읽기)으로 알아채 접속 테이블에서 뺀다. 지난 세션의 늦은 알림은 새 세션을 건드리지 않는다 */
SW_TEST_CASE( LoginLogicTest, RevocationOnAnotherServerIsNotified )
{
    MemoryServiceDatabase database;
    LoginFixture          rigA( database );
    LoginFixture          rigB( database );
    const LoginGrant      grantA    = rigA.signIn( "alice" );
    const AccountID       accountID = grantA._identity._accountID;
    const uint64          sessionA  = rigA._service.findOnlineSessionID( accountID );

    SW_EXPECT_TRUE( rigB.login( "alice" )._result == LoginResult::Ok );
    vector<LoginEvent> listRemote;
    rigB._service.pollRemoteRevocations( listRemote );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRemote.size() ); // B 는 자기 것이 아닌 세션을 밀었으니 버스로 알린다
    SW_EXPECT_EQUAL( sessionA, listRemote[0]._sessionID );

    rigA._service.recordRevokedElsewhere( accountID, sessionA + 1, LoginRevokeReason::DuplicateLogin ); // 다른 세션의 알림
    SW_EXPECT_TRUE( rigA._service.isAccountOnline( accountID ) );
    rigA._service.recordRevokedElsewhere( accountID, sessionA, LoginRevokeReason::DuplicateLogin );
    SW_EXPECT_FALSE( rigA._service.isAccountOnline( accountID ) );
    AccountIdentity identity;
    SW_EXPECT_FALSE( rigA._service.tryGetIdentity( accountID, identity ) );
    const vector<LoginEvent> listEvent = rigA.takeEvents();
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == LoginEvent::Type::Revoked );
}

/** @brief [LoginLogicTest] 버스 알림을 놓쳐도 주기 읽기가 밀린 세션을 찾아 뺀다 */
SW_TEST_CASE( LoginLogicTest, RefreshFindsMissedRevocation )
{
    MemoryServiceDatabase database;
    LoginFixture          rigA( database );
    LoginFixture          rigB( database );
    const AccountID       accountID = rigA.signIn( "alice" )._identity._accountID;
    SW_EXPECT_TRUE( rigB.login( "alice" )._result == LoginResult::Ok );
    SW_EXPECT_TRUE( rigA._service.isAccountOnline( accountID ) );

    rigA._service.refreshOnlineSessions( kNow, 10 );
    rigA.poll();
    SW_EXPECT_FALSE( rigA._service.isAccountOnline( accountID ) );
    SW_EXPECT_TRUE( rigB._service.isAccountOnline( accountID ) );
}

/** @brief [LoginLogicTest] 운영 조치: 세션을 끊으면 Administrative 로 알리고 토큰이 무효가 된다 */
SW_TEST_CASE( LoginLogicTest, RevokeByOperator )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant     = fixture.signIn( "alice" );
    const AccountID       accountID = grant._identity._accountID;
    fixture._service.revokeAccountSessions( accountID, LoginRevokeReason::Administrative, kNow, 50 );
    SW_EXPECT_TRUE( fixture.take( 50 )._result == LoginResult::Ok );
    const vector<LoginEvent> listEvent = fixture.takeEvents();
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._reason == LoginRevokeReason::Administrative );
    SW_EXPECT_FALSE( fixture._service.isAccountOnline( accountID ) );
    fixture._service.validateSession( grant._token, kNow, 51 );
    SW_EXPECT_TRUE( fixture.take( 51 )._result != LoginResult::Ok );
}

/** @brief [LoginLogicTest] 외부 로그인: 제공자 확인 뒤 들어오고 같은 주체는 같은 계정이다. 거절 · 닿지 못함 · 없는 제공자 · 빈 티켓을 나눠 답한다 */
SW_TEST_CASE( LoginLogicTest, PlatformLoginGoesThroughProvider )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginCompletion first = fixture.platformLogin( "subject:sub1:Hero" );
    SW_EXPECT_TRUE( first._result == LoginResult::Ok );
    SW_EXPECT_TRUE( first._grant._identity._accountID != kInvalidAccountID );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
    SW_EXPECT_EQUAL( first._grant._identity._accountID, fixture.platformLogin( "subject:sub1:Hero" )._grant._identity._accountID );
    SW_EXPECT_TRUE( fixture.platformLogin( "subject:sub2:Other" )._grant._identity._accountID != first._grant._identity._accountID );

    SW_EXPECT_TRUE( fixture.platformLogin( "garbage" )._result == LoginResult::ProviderRejected );
    SW_EXPECT_TRUE( fixture.platformLogin( "down" )._result == LoginResult::ProviderUnavailable );
    SW_EXPECT_TRUE( fixture.platformLogin( "" )._result == LoginResult::ProviderRejected );
    const uint8 arrTicket[1] = { 1 };
    fixture._service.platformLogin( "nope", SecretBytes( arrTicket, sizeof( arrTicket ) ), AccountClientInfo{}, kClientKey, kNow, 90 );
    SW_EXPECT_TRUE( fixture.take( 90 )._result == LoginResult::ProviderUnavailable );
}

/** @brief [LoginLogicTest] 연동으로 게스트가 이름을 얻으면 디렉터리가 새 이름으로 찾고 옛 이름으로는 못 찾는다 */
SW_TEST_CASE( LoginLogicTest, LinkingUpdatesTheDirectory )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const uint8           arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 9, 8, 7 };
    fixture._service.guestLogin( arrDeviceSecret, AccountClientInfo{}, kClientKey, kNow, 50 );
    const LoginCompletion guest = fixture.take( 50 );
    SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );
    const string guestName = guest._grant._identity._displayName;
    SW_EXPECT_TRUE( guest._grant._identity._bGuest == SW_TRUE );

    fixture._service.linkCredential( guest._grant._token, LoginCredential{ "newname", "password123" }, kClientKey, kNow, 51 );
    const LoginCompletion linked = fixture.take( 51 );
    SW_EXPECT_TRUE( linked._result == LoginResult::Ok );
    AccountIdentity identity;
    SW_REQUIRE_TRUE( fixture._service.tryGetIdentityByDisplayName( "newname", identity ) );
    SW_EXPECT_TRUE( identity._bGuest == SW_FALSE );
    SW_EXPECT_FALSE( fixture._service.tryGetIdentityByDisplayName( guestName, identity ) );
}

/** @brief [LoginLogicTest] 게임 티켓: 살아 있는 세션만 받는다 */
SW_TEST_CASE( LoginLogicTest, GameTicketNeedsLiveSession )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant = fixture.signIn( "alice" );
    fixture._service.issueGameTicket( grant._token, "game1", kNow, 50 );
    SW_EXPECT_TRUE( fixture.take( 50 )._result == LoginResult::Ok );
    fixture._service.logout( grant._token, kNow, 51 );
    (void)fixture.take( 51 );
    fixture._service.issueGameTicket( grant._token, "game1", kNow, 52 );
    SW_EXPECT_TRUE( fixture.take( 52 )._result != LoginResult::Ok );
}

/** @brief [LoginLogicTest] 티켓을 달라며 보낸 서버 id 는 전역 이름 표에 남지 않는다 — 요청마다 다른 글을 보내 서버 메모리를 끝없이 키울 수 없다 */
SW_TEST_CASE( LoginLogicTest, GameTicketServerIDIsNotInterned )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant = fixture.signIn( "alice" );
    fixture._service.issueGameTicket( grant._token, "forged-server-id-never-interned", kNow, 50 );
    SW_EXPECT_TRUE( fixture.take( 50 )._result == LoginResult::Ok );
    SW_EXPECT_TRUE( hashed_string::findInterned( "forged-server-id-never-interned" ).empty() );
}

/**
 * @brief [LoginLogicTest] 비밀번호가 있는 계정의 탈퇴는 비밀번호를 다시 확인한다 — 빈 값 · 틀린 값은 WrongCredentials 이고 세션이 산다. 맞는 값만 예약하고 세션을 끊는다. 해시는 작업 풀에서만 돈다
 * @details 변이: 서비스가 읽기 단계를 건너뛰고 토큰만으로 맡기면(`submitTokenCall`) 저장 규칙이 증명 없음으로 거절해 맞는 비밀번호도 WrongCredentials 가 된다.
 */
SW_TEST_CASE( LoginLogicTest, DeletionReauthenticatesWithThePassword )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant = fixture.signIn( "alice" );

    const auto deleteWith = [&fixture, &grant]( const SecretText& password, uint64 tag )
    {
        fixture._service.requestDeletion( grant._token, password, kClientKey, kNow, tag );
        fixture.poll(); // 읽기 단계가 하나 더 있어 로그인보다 단계가 많다 — 한 바퀴 더 돈다
        return fixture.take( tag );
    };
    SW_EXPECT_TRUE( deleteWith( SecretText{}, 60 )._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( deleteWith( "wrong pass!", 61 )._result == LoginResult::WrongCredentials );
    fixture._service.validateSession( grant._token, kNow, 62 );
    SW_EXPECT_TRUE( fixture.take( 62 )._result == LoginResult::Ok ); // 거절은 세션을 끊지 않았다

    const LoginCompletion deleted = deleteWith( "password123", 63 );
    SW_EXPECT_TRUE( deleted._result == LoginResult::Ok );
    SW_EXPECT_TRUE( deleted._grant._deletionDue > kNow );
    fixture._service.validateSession( grant._token, kNow + Duration::fromMilliseconds( 1 ), 64 );
    SW_EXPECT_TRUE( fixture.take( 64 )._result != LoginResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._hasher._offWorkerCount.load() );
}

/**
 * @brief [LoginLogicTest] 탈퇴 재인증의 틀린 비밀번호도 로그인과 같은 (이름, 주소) 쌍 창을 센다 — 훔친 세션으로 비밀번호를 추측해도 로그인 시도와 합쳐 상한을 넘으면 kRateLimited 이고, 맞는 비밀번호도 막힌다
 * @details 변이: 탈퇴가 시도 창을 거치지 않으면 상한 없이 추측할 수 있다.
 */
SW_TEST_CASE( LoginLogicTest, DeletionGuessesShareTheLoginAttemptWindow )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant          = fixture.signIn( "alice" );
    const int32           maxFailedCount = LoginLogicTestAccess::getSettings( fixture._service )._maxFailedCount;
    uint64                tag            = 70;
    for ( int32 attempt = 0; attempt < maxFailedCount; ++attempt )
    {
        fixture._service.requestDeletion( grant._token, "wrong pass!", kClientKey, kNow, tag );
        fixture.poll();
        SW_EXPECT_TRUE( fixture.take( tag )._result == LoginResult::WrongCredentials );
        ++tag;
    }
    fixture._service.requestDeletion( grant._token, "password123", kClientKey, kNow, tag );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.take( tag )._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result.hasError( OnlineError::kRateLimited ) ); // 같은 창이라 로그인도 막힌다
}

/** @brief [LoginLogicTest] 게스트(비밀번호 없음)는 비밀번호 없이 세션만으로 탈퇴한다 — 지울 권리를 막지 않는다. 해시는 돌지 않는다 */
SW_TEST_CASE( LoginLogicTest, GuestDeletionNeedsNoPassword )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const uint8           arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 3, 2, 1 };
    fixture._service.guestLogin( arrDeviceSecret, AccountClientInfo{}, kClientKey, kNow, 80 );
    const LoginCompletion guest = fixture.take( 80 );
    SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );

    fixture._service.requestDeletion( guest._grant._token, SecretText{}, kClientKey, kNow, 81 );
    const LoginCompletion deleted = fixture.take( 81 );
    SW_EXPECT_TRUE( deleted._result == LoginResult::Ok );
    SW_EXPECT_TRUE( deleted._grant._deletionDue > kNow );
    SW_EXPECT_EQUAL( 0, fixture._hasher._callCount.load() );
}

/** @brief [LoginLogicTest] 외부 로그인만 있는 계정도 비밀번호 없이 세션만으로 탈퇴한다. 게스트가 이름을 붙이면(비밀번호가 생기면) 그때부터는 비밀번호를 요구한다 */
SW_TEST_CASE( LoginLogicTest, PlatformAccountDeletionNeedsNoPasswordUntilItGetsOne )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginCompletion platform = fixture.platformLogin( "subject:sub5:Pia" );
    SW_REQUIRE_TRUE( platform._result == LoginResult::Ok );
    fixture._service.requestDeletion( platform._grant._token, SecretText{}, kClientKey, kNow, 120 );
    SW_EXPECT_TRUE( fixture.take( 120 )._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._hasher._callCount.load() );

    const uint8 arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 1, 1, 2 };
    fixture._service.guestLogin( arrDeviceSecret, AccountClientInfo{}, kClientKey, kNow, 121 );
    const LoginCompletion guest = fixture.take( 121 );
    SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );
    fixture._service.linkCredential( guest._grant._token, LoginCredential{ "newname", "password123" }, kClientKey, kNow, 122 );
    SW_REQUIRE_TRUE( fixture.take( 122 )._result == LoginResult::Ok );
    fixture._service.requestDeletion( guest._grant._token, SecretText{}, kClientKey, kNow, 123 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.take( 123 )._result == LoginResult::WrongCredentials ); // 이름 · 비밀번호가 생겼으니 세션만으로는 지우지 못한다
}

/** @brief [LoginLogicTest] 외부 연동 앞의 재인증: 비밀번호가 있는 계정은 빈 값 · 틀린 값이면 WrongCredentials 이고 제공자에 묻지 않아 붙지 않는다. 맞는 값만 붙고, 그 외부 계정으로 들어오면 그 계정이다 */
SW_TEST_CASE( LoginLogicTest, PlatformLinkNeedsThePasswordOfAPasswordAccount )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const LoginGrant      grant = fixture.signIn( "alice" );

    const auto linkWith = [&fixture, &grant]( string_view ticket, const SecretText& password, uint64 tag )
    {
        fixture._service.linkPlatform( grant._token, "fake", SecretBytes( ticket.data(), ticket.size() ), password, kClientKey, kNow, tag );
        fixture.poll(); // 읽기 · 비밀번호 확인 · 제공자 확인으로 단계가 많다 — 한 바퀴 더 돈다
        return fixture.take( tag );
    };
    SW_EXPECT_TRUE( linkWith( "subject:sub7:Hero", SecretText{}, 100 )._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( linkWith( "subject:sub7:Hero", "wrong pass!", 101 )._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( fixture.platformLogin( "subject:sub8:Other" )._grant._identity._accountID != grant._identity._accountID ); // 거절은 아무것도 붙이지 않았다

    SW_EXPECT_TRUE( linkWith( "subject:sub7:Hero", "password123", 102 )._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( grant._identity._accountID, fixture.platformLogin( "subject:sub7:Hero" )._grant._identity._accountID );
    SW_EXPECT_EQUAL( 0, fixture._hasher._offWorkerCount.load() );
}

/** @brief [LoginLogicTest] 게스트(비밀번호 없음)는 비밀번호 없이 외부 계정을 잇는다 — 해시는 돌지 않는다 */
SW_TEST_CASE( LoginLogicTest, GuestPlatformLinkNeedsNoPassword )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    const uint8           arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 6, 5, 4 };
    fixture._service.guestLogin( arrDeviceSecret, AccountClientInfo{}, kClientKey, kNow, 110 );
    const LoginCompletion guest = fixture.take( 110 );
    SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );

    const string_view ticket = "subject:sub9:Guest";
    fixture._service.linkPlatform( guest._grant._token, "fake", SecretBytes( ticket.data(), ticket.size() ), SecretText{}, kClientKey, kNow, 111 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.take( 111 )._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( guest._grant._identity._accountID, fixture.platformLogin( ticket )._grant._identity._accountID );
    SW_EXPECT_EQUAL( 0, fixture._hasher._callCount.load() );
}

/** @brief [LoginLogicTest] 저장소 실패: 로그인은 StoreUnavailable 이고 접속 테이블이 그대로다. 제공자 이름 규칙 · 겹침은 등록에서 거절한다 */
SW_TEST_CASE( LoginLogicTest, StoreFailureAndProviderRegistration )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "LoginLogic.PlatformLoginProviderNo" );
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_EXPECT_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    MemoryServiceDatabaseTestAccess::armFault( database, ServiceStoreFault::RejectRead );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 0, LoginLogicTestAccess::getOnlineCount( fixture._service ) );

    test::FakePlatformLoginProvider sameName( "fake" );
    SW_EXPECT_FALSE( fixture._service.registerPlatformProvider( &sameName ) );
    test::FakePlatformLoginProvider badName( "Bad Name" );
    SW_EXPECT_FALSE( fixture._service.registerPlatformProvider( &badName ) );
}

/** @brief [LoginLogicTest] 비밀번호 해시는 저장소 일이 아니라 작업 풀 워커에서만 돈다 — 가입 · 로그인 · 틀린 비밀번호 · 없는 이름 모두(감사 O-3) */
SW_TEST_CASE( LoginLogicTest, LoginHashNeverRunsOnAStoreWorker )
{
    SW_REQUIRE_NOT_NULL( GameInstanceSubsystem::findSubsystem<TaskSubsystem>() );
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_EXPECT_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.login( "alice" )._result == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.login( "alice", AccountClientInfo{}, kClientKey + 1, "wrong password" )._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( fixture.login( "nobody_here", AccountClientInfo{}, kClientKey + 2 )._result == LoginResult::WrongCredentials );
    SW_EXPECT_EQUAL( 4, fixture._hasher._callCount.load() );
    SW_EXPECT_EQUAL( 0, fixture._hasher._offWorkerCount.load() );
}

/** @brief [LoginLogicTest] 해시 줄 자리(돌기 1 + 기다리기 1)가 차면 다음 로그인은 저장소를 읽기 전에 kBusy 로 끝난다. 받은 요청은 끝까지 간다 */
SW_TEST_CASE( LoginLogicTest, LoginIsBusyWhenTheHashQueueIsFull )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings        = makeLoginLogicSettings();
    settings._maxConcurrentPasswordHashes = 1;
    settings._maxQueuedPasswordHashes     = 1;
    LoginFixture fixture( database, settings );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );

    // 셋을 한꺼번에 — 앞 둘이 자리를 잡고, 셋째는 해시 줄에 닿자마자 kBusy 다(해시를 거두기 전).
    for ( uint64 tag = 101; tag <= 103; ++tag )
    {
        fixture._service.login( LoginCredential{ "alice", "password123" }, AccountClientInfo{}, kClientKey + tag, kNow, tag );
    }
    vector<LoginCompletion> listImmediate;
    for ( int32 hop = 0; hop < 20 && listImmediate.empty(); ++hop )
    {
        (void)fixture._router.poll(); // 속도 창(주소 · 이름 · 계정)의 답이 차례로 와야 해시 줄에 맡긴다 — 단계 수에 기대지 않고 즉시 답이 날 때까지 돈다
        fixture._service.takeCompletions( listImmediate );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), listImmediate.size() );
    SW_EXPECT_EQUAL( uint64( 103 ), listImmediate[0]._requestTag );
    SW_EXPECT_TRUE( listImmediate[0]._result.hasError( OnlineError::kBusy ) );

    fixture.poll();
    vector<LoginCompletion> listDone;
    fixture._service.takeCompletions( listDone );
    SW_REQUIRE_EQUAL( size_t( 2 ), listDone.size() );
    for ( const LoginCompletion& done : listDone )
    {
        SW_EXPECT_TRUE( done._result == LoginResult::Ok );
    }
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [LoginLogicTest] 게스트 여럿의 이름 연동도 주소의 짧은 창을 쓴다 — 넘친 연동은 해시 줄에 닿기 전에 kRateLimited 이고, 다른 주소의 로그인은 kBusy 를 받지 않는다 */
SW_TEST_CASE( LoginLogicTest, GuestLinksCannotFillTheHashQueueForOthers )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings        = makeLoginLogicSettings();
    settings._attemptBurst                = 4; // 서버 전체 창은 2 번이다
    settings._maxConcurrentPasswordHashes = 1;
    settings._maxQueuedPasswordHashes     = 2; // 자리 셋
    LoginFixture     fixture( database, settings );
    constexpr uint64 kVictimKey   = kClientKey + 1;
    constexpr uint64 kAttackerKey = kClientKey + 99;
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice", kVictimKey ) == LoginResult::Ok );

    constexpr int32           kGuestCount = 5;
    vector<LoginSessionToken> listGuestToken;
    for ( int32 index = 0; index < kGuestCount; ++index )
    {
        const uint8  arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 40, static_cast<uint8>( index + 1 ) };
        const uint64 tag = 200 + static_cast<uint64>( index );
        fixture._service.guestLogin( arrDeviceSecret, AccountClientInfo{}, kClientKey + 10 + static_cast<uint64>( index ), kNow, tag );
        const LoginCompletion guest = fixture.take( tag );
        SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );
        listGuestToken.push_back( guest._grant._token );
    }

    // 한 주소에서 게스트마다 연동을 한꺼번에 보내고(거두기 전), 다른 주소가 로그인한다.
    for ( int32 index = 0; index < kGuestCount; ++index )
    {
        StringBuilder<constant::buffer::kMax32> loginName;
        loginName.appendFormat( "linkname%#", index );
        fixture._service.linkCredential( listGuestToken[static_cast<size_t>( index )], LoginCredential{ loginName.toString(), "password123" }, kAttackerKey,
                                     kNow, 300 + static_cast<uint64>( index ) );
    }
    constexpr uint64 kVictimTag = 400;
    fixture._service.login( LoginCredential{ "alice", "password123" }, AccountClientInfo{}, kVictimKey, kNow, kVictimTag );
    fixture.poll();
    vector<LoginCompletion> listDone;
    fixture._service.takeCompletions( listDone );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kGuestCount ) + 1, listDone.size() );
    int32 rateLimitedCount = 0;
    for ( const LoginCompletion& done : listDone )
    {
        SW_EXPECT_FALSE( done._result.hasError( OnlineError::kBusy ) );
        if ( done._result.hasError( OnlineError::kRateLimited ) )
            ++rateLimitedCount;
        if ( done._requestTag == kVictimTag )
            SW_EXPECT_TRUE( done._result == LoginResult::Ok );
    }
    SW_EXPECT_EQUAL( kGuestCount - SharedWindowLimit::fromBucket( settings._attemptBurst, settings._attemptRefill )._limit, rateLimitedCount );
}

/** @brief [LoginLogicTest] 비밀번호 없는 계정의 외부 연동도 외부 로그인처럼 주소의 짧은 창을 쓴다 — 한 주소의 연동이 한도를 넘으면 제공자에 묻기 전에 kRateLimited 이다 */
SW_TEST_CASE( LoginLogicTest, GuestPlatformLinksAreLimitedPerAddress )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings = makeLoginLogicSettings();
    settings._attemptBurst         = 4; // 창 하나에 두 번
    LoginFixture     fixture( database, settings );
    constexpr uint64 kAttackerKey = kClientKey + 99;
    constexpr int32  kGuestCount  = 3;

    vector<LoginSessionToken> listGuestToken;
    for ( int32 index = 0; index < kGuestCount; ++index )
    {
        const uint8  arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 50, static_cast<uint8>( index + 1 ) };
        const uint64 tag = 500 + static_cast<uint64>( index );
        fixture._service.guestLogin( arrDeviceSecret, AccountClientInfo{}, kClientKey + 10 + static_cast<uint64>( index ), kNow, tag ); // 게스트마다 다른 주소라 이 셈은 따로다
        const LoginCompletion guest = fixture.take( tag );
        SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );
        listGuestToken.push_back( guest._grant._token );
    }
    for ( int32 index = 0; index < kGuestCount; ++index )
    {
        StringBuilder<constant::buffer::kMax64> ticket;
        ticket.appendFormat( "subject:linksub%#:Guest%#", index, index );
        fixture._service.linkPlatform( listGuestToken[static_cast<size_t>( index )], "fake", SecretBytes( ticket.view().data(), ticket.view().size() ), SecretText{}, kAttackerKey, kNow,
                                   600 + static_cast<uint64>( index ) );
    }
    fixture.poll();
    vector<LoginCompletion> listDone;
    fixture._service.takeCompletions( listDone );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kGuestCount ), listDone.size() );
    int32 rateLimitedCount = 0;
    for ( const LoginCompletion& done : listDone )
    {
        if ( done._result.hasError( OnlineError::kRateLimited ) )
            ++rateLimitedCount;
        else
            SW_EXPECT_TRUE( done._result == LoginResult::Ok );
    }
    SW_EXPECT_EQUAL( kGuestCount - SharedWindowLimit::fromBucket( settings._attemptBurst, settings._attemptRefill )._limit, rateLimitedCount );
}

/** @brief [LoginLogicTest] 주소 단위 시도 창은 휘발 저장소에서 서버 사이에 나눈다 — 짧은 시도 창이 넉넉해도 두 서버 합이 상한을 넘으면 kRateLimited 다(감사 O-14). 다른 주소는 따로다 */
SW_TEST_CASE( LoginLogicTest, SharedAttemptWindowSpansServers )
{
    MemoryServiceDatabase database;
    LoginLogicDesc        settings = makeLoginLogicSettings();
    settings._attemptBurst         = 100; // 짧은 시도 창은 걸리지 않는다
    settings._sharedAttemptLimit   = 2;
    settings._sharedAttemptSpan    = Duration::fromMilliseconds( 60000 );
    LoginFixture serverA( database, settings );
    LoginFixture serverB( database, settings, &serverA._ownCache._database );

    SW_EXPECT_TRUE( serverA.registerAccount( "alice" ) == LoginResult::Ok ); // 가입도 센다
    SW_EXPECT_TRUE( serverB.login( "alice" )._result == LoginResult::Ok );   // 다른 서버의 둘째 시도
    const LoginCompletion limited = serverA.login( "alice" );
    SW_EXPECT_TRUE( limited._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( limited._grant._retryAfter > sw::Duration::zero() );
    SW_EXPECT_TRUE( serverB.registerAccount( "bob", kClientKey + 1 ) == LoginResult::Ok );
}

/** @brief [LoginLogicTest] 외부 로그인 nonce 는 서버가 내고 한 번만 쓴다 — 같은 티켓을 다시 쓰거나, 서버가 내지 않은 nonce · nonce 없는 티켓은 제공자에 닿기 전에 거절한다(감사 O-13) */
SW_TEST_CASE( LoginLogicTest, PlatformNonceIsServerIssuedAndUsedOnce )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    fixture._provider.requireServerNonce();
    fixture._service.issueLoginNonce( kClientKey, 50 );
    const LoginCompletion issued = fixture.take( 50 );
    SW_REQUIRE_TRUE( issued._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( size_t( LoginConstant::kLoginNonceTextSize ), issued._loginNonce.size() );

    fixed_string<constant::buffer::kMax128> ticket;
    formatstring( ticket, "subject:sub1:Hero|%#", issued._loginNonce );
    SW_EXPECT_TRUE( fixture.platformLogin( ticket.view() )._result == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.platformLogin( ticket.view() )._result == LoginResult::ProviderRejected ); // 다시 쓴 토큰
    fixed_string<constant::buffer::kMax128> spoofedTicket;
    formatstring( spoofedTicket, "subject:sub1:Hero|%#", string( static_cast<size_t>( LoginConstant::kLoginNonceTextSize ), 'a' ) );
    SW_EXPECT_TRUE( fixture.platformLogin( spoofedTicket.view() )._result == LoginResult::ProviderRejected );
    SW_EXPECT_TRUE( fixture.platformLogin( "subject:sub1:Hero" )._result == LoginResult::ProviderRejected );
    SW_EXPECT_EQUAL( 1, fixture._provider.getSubmittedCount() ); // 거절은 제공자에 닿지 않았다
}

/** @brief [LoginLogicTest] 캐시가 시도 창을 세지 못하면 로그인 · 가입 · nonce 를 받지 않는다(fail-closed). 저장소에도 맡기지 않는다 */
SW_TEST_CASE( LoginLogicTest, AttemptsAreRefusedWhenTheCacheCannotCount )
{
    MemoryServiceDatabase database;
    LoginFixture          fixture( database );
    SW_REQUIRE_TRUE( fixture.registerAccount( "alice" ) == LoginResult::Ok );
    const uint64 commitsBefore = MemoryServiceDatabaseTestAccess::getCommitCount( database );
    fixture._cache.shutdown(); // 이 뒤의 셈은 모두 Unavailable 로 돌아온다

    SW_EXPECT_TRUE( fixture.login( "alice" )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.registerAccount( "bob" ).hasError( OnlineError::kUnavailable ) );
    fixture._service.issueLoginNonce( kClientKey, 60 );
    SW_EXPECT_TRUE( fixture.take( 60 )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( commitsBefore, MemoryServiceDatabaseTestAccess::getCommitCount( database ) );
}

/**
 * @brief [LoginLogicTest] 철회 대기열 읽기는 앞 쪽의 마지막 키 뒤에서 잇는다.
 * @details 결함: 늘 처음부터 한 쪽만 읽어, 이 서버에 없는 제공자의 항목이 앞자리를 채우면 뒤 항목의 연동 비밀은 영영 철회되지 않았다.
 */
SW_TEST_CASE( LoginLogicTest, RevocationScanResumesAfterTheLastKey )
{
    SW_EXPECT_LOG( "LoginLogic.LoginRevokeQueueHolds" );
    test::FakeNetSecurityProvider security;
    security._bRandomOk = SW_TRUE;
    security._bAEADOk   = SW_TRUE;
    const uint8      arrVaultKey[LoginSecretVault::kKeySize]{ 9, 8, 7 };
    LoginSecretVault vault;
    vault.initialize( &security, arrVaultKey );

    MemoryServiceDatabase database;
    const hashed_string   revokeTable{ "login_revoke_queue" };
    vector<uint8>         listSealed;
    SW_REQUIRE_TRUE( vault.seal( "secret-3", "fake", listSealed ) );
    ServiceTransaction queue;
    ServiceStoreTestAccess::putBytes( queue, revokeTable, "aaa/0000000000000001", vector<uint8>{ 1 } ); // 이 서버에 없는 제공자 — 대기열에 남는다
    ServiceStoreTestAccess::putBytes( queue, revokeTable, "aaa/0000000000000002", vector<uint8>{ 2 } );
    ServiceStoreTestAccess::putBytes( queue, revokeTable, "fake/0000000000000003", listSealed );
    SW_REQUIRE_TRUE( database.commit( queue ) == ServiceStoreResult::Ok );

    LoginLogicDesc settings       = makeLoginLogicSettings();
    settings._revocationBatchSize = 2;
    LoginFixture fixture( database, settings );
    fixture._provider.enableRevocation();
    fixture._service.setSecretVault( &vault );
    const auto pollAt = [&fixture]( UnixMilliseconds now )
    {
        for ( int32 round = 0; round < 4; ++round )
        {
            fixture._service.update( now );
            while ( fixture._store.pollCompletions() > 0 )
            {
            }
        }
    };
    pollAt( kNow ); // 첫 읽기는 앞 두 자리(aaa/…)만 읽는다
    SW_EXPECT_TRUE( fixture._provider.getRevokedSecrets().empty() );

    pollAt( kNow + settings._revocationScan );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._provider.getRevokedSecrets().size() );
    SW_EXPECT_EQUAL( string( "secret-3" ), fixture._provider.getRevokedSecrets()[0] );
    SW_EXPECT_EQUAL( 2, database.countRecords( revokeTable ) ); // 철회한 항목만 지웠다
}

/**
 * @brief [LoginLogicTest] 제공자에 닿지 못한 철회는 대기열에 남고, 제공자가 돌아오면 다음 읽기가 다시 철회하고 지운다.
 * @details 닿지 못한 답(`_bUnavailable`)을 철회한 것으로 보고 지우면 연동 비밀이 철회되지 않은 채 대기열에서 사라진다.
 */
SW_TEST_CASE( LoginLogicTest, UnavailableRevocationStaysQueuedUntilTheProviderReturns )
{
    test::FakeNetSecurityProvider security;
    security._bRandomOk = SW_TRUE;
    security._bAEADOk   = SW_TRUE;
    const uint8      arrVaultKey[LoginSecretVault::kKeySize]{ 9, 8, 7 };
    LoginSecretVault vault;
    vault.initialize( &security, arrVaultKey );

    MemoryServiceDatabase database;
    const hashed_string   revokeTable{ "login_revoke_queue" };
    vector<uint8>         listSealed;
    SW_REQUIRE_TRUE( vault.seal( "secret-9", "fake", listSealed ) );
    ServiceTransaction queue;
    ServiceStoreTestAccess::putBytes( queue, revokeTable, "fake/0000000000000001", listSealed );
    SW_REQUIRE_TRUE( database.commit( queue ) == ServiceStoreResult::Ok );

    LoginLogicDesc settings = makeLoginLogicSettings();
    LoginFixture   fixture( database, settings );
    fixture._provider.enableRevocation();
    fixture._provider.setRevocationUnavailable( true );
    fixture._service.setSecretVault( &vault );
    const auto pollAt = [&fixture]( UnixMilliseconds now )
    {
        for ( int32 round = 0; round < 4; ++round )
        {
            fixture._service.update( now );
            while ( fixture._store.pollCompletions() > 0 )
            {
            }
        }
    };
    pollAt( kNow );
    SW_EXPECT_TRUE( fixture._provider.getRevokedSecrets().empty() );
    SW_EXPECT_EQUAL( 1, database.countRecords( revokeTable ) ); // 닿지 못했으니 대기열에 남는다

    fixture._provider.setRevocationUnavailable( false );
    pollAt( kNow + settings._revocationScan );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._provider.getRevokedSecrets().size() );
    SW_EXPECT_EQUAL( string( "secret-9" ), fixture._provider.getRevokedSecrets()[0] );
    SW_EXPECT_EQUAL( 0, database.countRecords( revokeTable ) );
}

SW_TEST_FILE_END()
