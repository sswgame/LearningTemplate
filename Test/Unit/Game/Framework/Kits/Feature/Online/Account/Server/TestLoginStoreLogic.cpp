// LoginStoreLogicTest — 로그인 저장 규칙(메모리 저장소, 결정적인 가짜 암호): 가입 · 로그인 · 틀린 비밀번호(없는 계정과 구분하지 않는다) · 잠금(실패 상한) ·
// 이름 겹침(대소문자 무시) · 이름 형식 · 세션 이어 받기 · 로그아웃 뒤 토큰 · 게스트에 이름 붙이기 · 마지막 로그인 수단 · 탈퇴 유예와 취소 · 판이 오른 탈퇴 훅 다시 돌기 · 묘비 백필. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Hash/Hash.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginStoreLogic.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Account/Server/FakeLoginCrypto.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestLoginStoreLogic )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    /** @brief 탈퇴 뒤 키트 훅의 가짜입니다. 처음 @p _conflictCount 번은 Conflict(덜 지움)를 내고 그 뒤 Ok 이며, 받은 계정을 적습니다. 판은 @p _version 입니다. */
    class FakeAccountDeletionListener final : public IAccountDeletionListener
    {
    public:
        mutable vector<AccountID> _listAccountID{};
        mutable int32             _conflictCount{ 1 };
        uint32                    _version{ IAccountDeletionListener::kFirstVersion };

        ServiceStoreResult onAccountDeleted( IServiceStoreConnection& /*connection*/, AccountID accountID, UnixMilliseconds /*now*/ ) const override
        {
            _listAccountID.push_back( accountID );
            if ( _conflictCount > 0 )
            {
                --_conflictCount;
                return ServiceStoreResult::Conflict;
            }
            return ServiceStoreResult::Ok;
        }
        uint32 getVersion() const override { return _version; }
    };

    /** @brief 판이 오른 훅이 다 돌 때까지 다시 돌기를 거듭 부르고 부른 수를 돌려줍니다. 끝나지 않으면 @p maxCallCount 에서 멈춘다. */
    int32 replayUntilDone( MemoryServiceDatabase& database, const vector<AccountDeletionListenerEntry>& listEntry, int32 maxCount, int32 maxCallCount )
    {
        int32                 callCount = 0;
        ServiceBackfillReport report;
        while ( report._bDone == false && callCount < maxCallCount )
        {
            const ServiceStoreResult replayed = LoginStoreLogic::replayAccountDeletionListener( database, listEntry, maxCount, Duration::zero(), kNow, report );
            ++callCount;
            SW_EXPECT_TRUE( replayed == ServiceStoreResult::Ok );
            if ( replayed != ServiceStoreResult::Ok )
                break;
        }
        return callCount;
    }

    /** @brief 계정 키트가 계정 @p accountID 에 남기는 꼴의 감사 줄(대상은 그 계정의 감사 이름, 고유 값 앞 칸은 계정 id)을 붙입니다. 프로필이 지워진 뒤에도 남는 것이 이 줄이다. */
    void stageAccountAudit( ServiceTransaction& inoutTransaction, AccountID accountID, const utf8* pAction )
    {
        ServiceAuditEntry entry;
        entry._instigator = ServiceAuditLog::kSystemInstigator;
        entry._action     = pAction;
        entry._subject    = ServiceAuditLog::makeAccountInstigator( accountID );
        entry._time       = kNow;
        ServiceAuditLog::stageEntry( inoutTransaction, entry, accountID, 0 );
    }

    /** @brief 결정적인 가짜 비밀번호 해시입니다. 부른 수를 셉니다 — 저장 규칙은 해시를 하지 않고 해시를 마친 값만 받는다(감사 O-3). */
    class FakeLoginHasher final : public IPasswordHasher
    {
    public:
        int32 _callCount{ 0 };

        bool tryComputePasswordHash( string_view password, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& /*params*/, uint8* pOut, int32 outSize ) override
        {
            ++_callCount;
            return test::FakeLoginCrypto::fill( reinterpret_cast<const uint8*>( password.data() ), static_cast<int32>( password.size() ), pSalt, saltSize, pOut, outSize );
        }
    };

    struct Fixture
    {
        MemoryServiceDatabase database;
        test::FakeLoginCrypto crypto;
        FakeLoginHasher       hasher;
        LoginLogicDesc        settings;
        LoginTicketAuthority  ticketAuthority;

        Fixture()
        {
            settings = test::LoginTestUtil::makeBaseSettings();
            const uint8 arrMasterKey[LoginTicketAuthority::kMasterKeySize]{ 1, 2, 3 };
            ticketAuthority.initialize( &crypto, arrMasterKey );
        }

        /** @brief 해시 줄이 하는 일(새 솔트 · 설정 매개변수로 해시)을 흉내 냅니다. */
        LoginStoreLogic::PasswordHashRecord prepare( string_view password )
        {
            LoginStoreLogic::PasswordHashRecord prepared;
            PasswordHashParams& input = prepared._hashParams;
            input._params             = settings._passwordHashParams;
            SW_EXPECT_TRUE( crypto.fillRandom( input._arrSalt, LoginConstant::kSaltSize ) );
            SW_EXPECT_TRUE( hasher.tryComputePasswordHash( password, input._arrSalt, LoginConstant::kSaltSize, input._params, prepared._arrHash, LoginConstant::kPasswordHashSize ) );
            return prepared;
        }

        LoginServiceResult registerAccount( string_view name, string_view password, uint64 seedAccountID = 0, uint64* pOutAccountID = nullptr )
        {
            const LoginCredential    credential{ string( name ), string( password ) };
            const LoginServiceResult valid = LoginStoreLogic::validateNewCredential( credential ); // 서비스가 해시를 맡기기 전에 본다
            if ( valid != LoginResult::Ok )
                return valid;
            LoginStoreResult result;
            LoginStoreLogic  logic( database, crypto, settings, ticketAuthority, result );
            return logic.registerAccount( credential, prepare( password ), pOutAccountID, seedAccountID );
        }

        /** @brief 읽기 단계의 문제를 해시합니다(해시 줄의 몫). */
        LoginStoreLogic::PasswordHashResult hashChallenge( const LoginStoreLogic::PasswordHashChallenge& challenge, string_view password )
        {
            LoginStoreLogic::PasswordHashResult hashResult;
            SW_EXPECT_TRUE( hasher.tryComputePasswordHash( password, challenge._hashParams._arrSalt, LoginConstant::kSaltSize, challenge._hashParams._params, hashResult._arrHash, LoginConstant::kPasswordHashSize ) );
            if ( challenge._bRehash == SW_TRUE )
            {
                hashResult._rehash     = prepare( password );
                hashResult._bHasRehash = SW_TRUE;
            }
            return hashResult;
        }

        /** @brief 비밀번호 로그인의 세 단계(읽기 → 해시 → 커밋)를 차례로 합니다. */
        LoginServiceResult login( string_view name, string_view password, LoginGrant& outGrant, UnixMilliseconds now = kNow )
        {
            LoginStoreResult         result;
            LoginStoreLogic          logic( database, crypto, settings, ticketAuthority, result );
            LoginStoreLogic::PasswordHashChallenge challenge;
            const LoginServiceResult read = logic.readLoginChallenge( name, challenge );
            if ( read != LoginResult::Ok )
                return read;
            const LoginStoreLogic::PasswordHashResult hashResult = hashChallenge( challenge, password );
            bool                     bHashStale = false;
            return logic.passwordLogin( challenge, hashResult, now, outGrant, bHashStale );
        }

        /** @brief 탈퇴 예약의 세 단계(읽기 → 해시 → 커밋)를 차례로 합니다. 비밀번호가 없는 계정은 읽기가 알려 주고 해시를 하지 않는다. */
        LoginServiceResult requestDeletion( const LoginSessionToken& token, string_view password, UnixMilliseconds& outDue, UnixMilliseconds now = kNow )
        {
            LoginStoreResult         result;
            LoginStoreLogic          logic( database, crypto, settings, ticketAuthority, result );
            LoginStoreLogic::PasswordHashChallenge challenge;
            const LoginServiceResult read = logic.readSessionChallenge( token, now, challenge );
            if ( read != LoginResult::Ok )
                return read;
            const LoginStoreLogic::PasswordHashResult hashResult = hashChallenge( challenge, password );
            bool                     bHashStale = false;
            return logic.requestDeletion( token, LoginStoreLogic::PasswordProof{ &challenge, &hashResult }, now, outDue, bHashStale );
        }
    };
} // namespace

/** @brief [LoginStoreLogicTest] 가입한 이름 · 비밀번호로 들어오고, 이름은 대소문자를 가리지 않고 겹칠 수 없으며 형식 밖 이름은 받지 않는다 */
SW_TEST_CASE( LoginStoreLogicTest, RegisterThenLogin )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Alice_01", "correct horse" ) == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.registerAccount( "alice_01", "another pass" ) == LoginResult::NameTaken );
    SW_EXPECT_TRUE( fixture.registerAccount( "x", "correct horse" ) == LoginResult::InvalidName );
    SW_EXPECT_TRUE( fixture.registerAccount( "Bob_02", "short" ) == LoginResult::InvalidPassword );

    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "ALICE_01", "correct horse", grant ) == LoginResult::Ok );
    SW_EXPECT_TRUE( grant._token.isEmpty() == false );
    SW_EXPECT_TRUE( grant._expiresAt > kNow );
}

/** @brief [LoginStoreLogicTest] 시드 계정은 정한 id 로 만들어지고, 이미 쓰는 id 는 새 무작위 id 로 바꾸지 않고 거절한다 */
SW_TEST_CASE( LoginStoreLogicTest, SeedAccountKeepsItsID )
{
    Fixture fixture;
    uint64  accountID = 0;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Seed_01", "correct horse", 9001, &accountID ) == LoginResult::Ok );
    SW_EXPECT_EQUAL( 9001u, accountID );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.registerAccount( "Seed_02", "correct horse", 9001 )._errorCode );
}

/** @brief [LoginStoreLogicTest] 틀린 비밀번호와 없는 계정은 같은 결과(WrongCredentials)다 — 어느 쪽인지 알리지 않는다 */
SW_TEST_CASE( LoginStoreLogicTest, WrongPasswordLooksLikeUnknownAccount )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Carol_03", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_EXPECT_TRUE( fixture.login( "Carol_03", "wrong horse!", grant ) == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( fixture.login( "Nobody_04", "correct horse", grant ) == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( grant._token.isEmpty() );
}

/** @brief [LoginStoreLogicTest] 틀린 비밀번호는 계정 레코드에 아무것도 쓰지 않는다. 몇 번을 틀려도 맞는 비밀번호는 바로 들어온다(저장 규칙에는 계정 잠금이 없다 — 시도 제한은 서비스의 휘발 저장소 창(쌍 · 주소 · 계정)이 맡는다) */
SW_TEST_CASE( LoginStoreLogicTest, FailuresDoNotTouchTheAccount )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Dave_05", "correct horse" ) == LoginResult::Ok );
    const uint64 commitsBefore = MemoryServiceDatabaseTestAccess::getCommitCount( fixture.database );
    LoginGrant   grant;
    for ( int32 attempt = 0; attempt < fixture.settings._maxFailedCount * 2; ++attempt )
    {
        SW_EXPECT_TRUE( fixture.login( "Dave_05", "wrong horse!", grant ) == LoginResult::WrongCredentials );
    }
    SW_EXPECT_EQUAL( commitsBefore, MemoryServiceDatabaseTestAccess::getCommitCount( fixture.database ) );
    SW_EXPECT_TRUE( fixture.login( "Dave_05", "correct horse", grant ) == LoginResult::Ok );
}

/** @brief [LoginStoreLogicTest] 받은 토큰으로 세션을 이어 받고, 로그아웃한 토큰은 더 쓰지 못한다 */
SW_TEST_CASE( LoginStoreLogicTest, TokenResumesUntilLogout )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Erin_06", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Erin_06", "correct horse", grant ) == LoginResult::Ok );
    {
        LoginStoreResult result;
        LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
        AccountIdentity  identity;
        SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow + Duration::fromMilliseconds( 1000 ), identity ) == LoginResult::Ok );
        SW_EXPECT_TRUE( logic.logout( grant._token, kNow + Duration::fromMilliseconds( 2000 ) ) == LoginResult::Ok );
    }
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    AccountIdentity  identity;
    SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow + Duration::fromMilliseconds( 3000 ), identity ) != LoginResult::Ok );
}

/** @brief [LoginStoreLogicTest] 게스트에 이름을 붙이면 그 이름으로 들어온다. 두 번째 이름 · 남의 이름은 AlreadyLinked 다 */
SW_TEST_CASE( LoginStoreLogicTest, GuestLinksCredentialOnce )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Frank_07", "correct horse" ) == LoginResult::Ok );
    const uint8 arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 7, 7, 7 };
    LoginGrant  guestGrant;
    {
        LoginStoreResult result;
        LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
        SW_REQUIRE_TRUE( logic.guestLogin( arrDeviceSecret, kNow, guestGrant ) == LoginResult::Ok );
        AccountLinkSummary summary;
        SW_REQUIRE_TRUE( logic.listLinks( guestGrant._token, kNow + Duration::fromMilliseconds( 1 ), summary ) == LoginResult::Ok );
        SW_EXPECT_TRUE( summary._bGuest == SW_TRUE && summary._bHasCredential == SW_FALSE );

        AccountIdentity identity;
        SW_EXPECT_TRUE( logic.linkCredential( guestGrant._token, LoginCredential{ "frank_07", "other horse" }, fixture.prepare( "other horse" ), kNow + Duration::fromMilliseconds( 2 ), identity ) == LoginResult::AlreadyLinked );
        SW_REQUIRE_TRUE( logic.linkCredential( guestGrant._token, LoginCredential{ "Grace_08", "correct horse" }, fixture.prepare( "correct horse" ), kNow + Duration::fromMilliseconds( 3 ), identity ) == LoginResult::Ok );
        SW_EXPECT_TRUE( logic.linkCredential( guestGrant._token, LoginCredential{ "Grace_09", "correct horse" }, fixture.prepare( "correct horse" ), kNow + Duration::fromMilliseconds( 4 ), identity ) == LoginResult::AlreadyLinked );
        SW_REQUIRE_TRUE( logic.listLinks( guestGrant._token, kNow + Duration::fromMilliseconds( 5 ), summary ) == LoginResult::Ok );
        SW_EXPECT_TRUE( summary._bGuest == SW_FALSE && summary._bHasCredential == SW_TRUE );
    }
    LoginGrant grant;
    SW_EXPECT_TRUE( fixture.login( "Grace_08", "correct horse", grant, kNow + Duration::fromMilliseconds( 10 ) ) == LoginResult::Ok );
}

/** @brief [LoginStoreLogicTest] 외부 계정만 있는 계정은 그것을 떼지 못하고(LastLoginMethod), 이름을 붙인 뒤에는 뗀다. 붙지 않은 제공자는 NotLinked 다 */
SW_TEST_CASE( LoginStoreLogicTest, LastLoginMethodStays )
{
    Fixture          fixture;
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginGrant       grant;
    SW_REQUIRE_TRUE( logic.platformLogin( "steam", "76561190000000001", "Heidi", nullptr, kNow, grant ) == LoginResult::Ok );
    SW_EXPECT_TRUE( grant._bCreated == SW_TRUE );
    SW_EXPECT_TRUE( logic.unlinkPlatform( grant._token, "steam", kNow + Duration::fromMilliseconds( 1 ) ) == LoginResult::LastLoginMethod );
    SW_EXPECT_TRUE( logic.unlinkPlatform( grant._token, "epic", kNow + Duration::fromMilliseconds( 2 ) ) == LoginResult::NotLinked );

    AccountIdentity identity;
    SW_REQUIRE_TRUE( logic.linkCredential( grant._token, LoginCredential{ "Heidi_10", "correct horse" }, fixture.prepare( "correct horse" ), kNow + Duration::fromMilliseconds( 3 ), identity ) == LoginResult::Ok );
    SW_EXPECT_TRUE( logic.unlinkPlatform( grant._token, "steam", kNow + Duration::fromMilliseconds( 4 ) ) == LoginResult::Ok );
    AccountLinkSummary summary;
    SW_REQUIRE_TRUE( logic.listLinks( grant._token, kNow + Duration::fromMilliseconds( 5 ), summary ) == LoginResult::Ok );
    SW_EXPECT_TRUE( summary._listProvider.empty() );
}

/**
 * @brief [LoginStoreLogicTest] 연동 비밀의 봉인은 계정에 묶인다 — 다른 계정의 대기열 항목으로 옮기면 풀리지 않는다. 계정에 묶기 전에 쓴 봉인은 그대로 푼다
 * @details 결함: 문맥이 제공자 이름뿐이라, 저장소에서 한 계정의 봉인을 다른 계정의 줄로 옮기면 그 계정의 연동 해제가 남의 토큰을 철회했다.
 */
SW_TEST_CASE( LoginStoreLogicTest, LinkSecretIsBoundToItsAccount )
{
    test::FakeNetSecurityProvider security;
    security._bRandomOk = SW_TRUE;
    security._bAEADOk   = SW_TRUE;
    const uint8      arrVaultKey[LoginSecretVault::kKeySize]{ 9, 8, 7 };
    LoginSecretVault vault;
    vault.initialize( &security, arrVaultKey );

    Fixture          fixture;
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    for ( const string_view name : { string_view( "Kate_12" ), string_view( "Liam_13" ) } )
    {
        LoginGrant            grant;
        const LoginLinkSecret linkSecret{ SecretText( name ), &vault };
        SW_REQUIRE_TRUE( logic.platformLogin( "apple", name, name, &linkSecret, kNow, grant ) == LoginResult::Ok );
        AccountIdentity identity;
        SW_REQUIRE_TRUE( logic.linkCredential( grant._token, LoginCredential{ string( name ), "correct horse" }, fixture.prepare( "correct horse" ), kNow, identity ) == LoginResult::Ok );
        SW_REQUIRE_TRUE( logic.unlinkPlatform( grant._token, "apple", kNow ) == LoginResult::Ok ); // 비밀이 철회 대기열로 간다
    }
    ServiceScanPage<LoginRevocationEntry> page;
    SW_REQUIRE_TRUE( LoginStoreLogic::listRevocations( fixture.database, "", 10, page ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), page._listItem.size() );
    LoginRevocationEntry&       first  = page._listItem[0];
    const LoginRevocationEntry& second = page._listItem[1];
    SecretText                  firstSecret;
    SecretText                  secondSecret;
    SW_EXPECT_TRUE( LoginStoreLogic::openRevocationSecret( vault, first, firstSecret ) );
    SW_EXPECT_TRUE( LoginStoreLogic::openRevocationSecret( vault, second, secondSecret ) );
    SW_EXPECT_FALSE( firstSecret.reveal() == secondSecret.reveal() );

    first._sealedSecret = second._sealedSecret;
    SW_EXPECT_FALSE( LoginStoreLogic::openRevocationSecret( vault, first, firstSecret ) );
    SW_EXPECT_TRUE( firstSecret.empty() );

    SW_REQUIRE_TRUE( vault.seal( "old-token", "apple", first._sealedSecret ) );
    SW_EXPECT_TRUE( LoginStoreLogic::openRevocationSecret( vault, first, firstSecret ) );
    SW_EXPECT_TRUE( firstSecret.reveal() == "old-token" );
}

/** @brief [LoginStoreLogicTest] 생성한 표시 이름의 꼬리는 계정 id 전체(16진 16 자리)라 계정마다 다르다. 뒤 4 · 6 자리만 쓰면 수백 명에서 겹쳐 이름 찾기 · 귓속말이 다른 계정으로 간다 */
SW_TEST_CASE( LoginStoreLogicTest, GeneratedDisplayNamesCarryTheWholeAccountID )
{
    Fixture          fixture;
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginGrant       first;
    LoginGrant       second;
    SW_REQUIRE_TRUE( logic.platformLogin( "apple", "subject-1", "", nullptr, kNow, first ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( logic.platformLogin( "apple", "subject-2", "", nullptr, kNow, second ) == LoginResult::Ok );
    string expectedFirst( "Player-" );
    expectedFirst += ServiceKeyUtil::makeHex64( first._identity._accountID );
    string expectedSecond( "Player-" );
    expectedSecond += ServiceKeyUtil::makeHex64( second._identity._accountID );
    SW_EXPECT_EQUAL( expectedFirst, first._identity._displayName );
    SW_EXPECT_EQUAL( expectedSecond, second._identity._displayName );
    SW_EXPECT_TRUE( static_cast<int32>( first._identity._displayName.size() ) <= LoginConstant::kMaxDisplayNameSize );
}

/** @brief [LoginStoreLogicTest] 연동 조회: 그 계정 · 그 제공자 · 그 주체일 때만 true 다. 연동이 없거나 틀린 제공자 이름도 저장소 오류가 아니라 false 이고, 떼면 false 가 된다(영수증 구매자 대조가 쓴다) */
SW_TEST_CASE( LoginStoreLogicTest, ReadIsLinkedMatchesOnlyTheLinkedSubject )
{
    Fixture          fixture;
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginGrant       grant;
    SW_REQUIRE_TRUE( logic.platformLogin( "steam", "76561190000000001", "Heidi", nullptr, kNow, grant ) == LoginResult::Ok );
    const uint64 accountID = grant._identity._accountID;

    const auto isLinked = [&fixture]( uint64 account, string_view provider, string_view subject )
    {
        bool bLinked = false;
        SW_EXPECT_TRUE( LoginStoreLogic::readIsLinked( fixture.database, fixture.crypto, account, provider, subject, bLinked ) == ServiceStoreResult::Ok );
        return bLinked;
    };
    SW_EXPECT_TRUE( isLinked( accountID, "steam", "76561190000000001" ) );
    SW_EXPECT_FALSE( isLinked( accountID, "steam", "76561190000000002" ) );
    SW_EXPECT_FALSE( isLinked( accountID, "epic", "76561190000000001" ) );
    SW_EXPECT_FALSE( isLinked( accountID + 1, "steam", "76561190000000001" ) );
    SW_EXPECT_FALSE( isLinked( accountID, "Not A Token", "76561190000000001" ) );
    SW_EXPECT_FALSE( isLinked( accountID, "steam", "" ) );

    AccountIdentity identity;
    SW_REQUIRE_TRUE( logic.linkCredential( grant._token, LoginCredential{ "Heidi_11", "correct horse" }, fixture.prepare( "correct horse" ), kNow + Duration::fromMilliseconds( 1 ), identity ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( logic.unlinkPlatform( grant._token, "steam", kNow + Duration::fromMilliseconds( 2 ) ) == LoginResult::Ok );
    SW_EXPECT_FALSE( isLinked( accountID, "steam", "76561190000000001" ) );
}

/** @brief [LoginStoreLogicTest] 탈퇴 예약은 세션을 끊고 유예 시각을 정한다. 유예 안에 다시 들어와 취소하면 지우지 않고, 취소하지 않으면 시각이 지난 뒤 지워 그 이름으로 들어오지 못한다 */
SW_TEST_CASE( LoginStoreLogicTest, DeletionWaitsForGraceAndCanBeCancelled )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Ivan_11", "correct horse" ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( fixture.registerAccount( "Judy_12", "correct horse" ) == LoginResult::Ok );
    const UnixMilliseconds due = kNow + fixture.settings._deletionGrace;
    vector<uint64>         listAccountID;
    for ( const string_view name : { string_view( "Ivan_11" ), string_view( "Judy_12" ) } )
    {
        LoginGrant grant;
        SW_REQUIRE_TRUE( fixture.login( name, "correct horse", grant ) == LoginResult::Ok );
        listAccountID.push_back( grant._identity._accountID );
        string journalKey = LedgerJournalKey::makeAccountScope( grant._identity._accountID );
        journalKey += "/test.grant";
        test::LedgerTestUtil::grant( fixture.database, test::OpenLedgerPolicy::get(), grant._identity._accountID, "cur.gold", 50, journalKey, kNow );
        LoginStoreResult result;
        LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
        UnixMilliseconds outDue{ 0 };
        SW_REQUIRE_TRUE( fixture.requestDeletion( grant._token, "correct horse", outDue ) == LoginResult::Ok );
        SW_EXPECT_TRUE( due == outDue );
        AccountIdentity identity;
        SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow + Duration::fromMilliseconds( 1 ), identity ) != LoginResult::Ok ); // 예약이 세션을 끊었다
    }

    FakeAccountDeletionListener                listener;
    const vector<AccountDeletionListenerEntry> listListener{
        AccountDeletionListenerEntry{ &listener, "fake" }
    };
    LoginGrant ivanGrant;
    SW_REQUIRE_TRUE( fixture.login( "Ivan_11", "correct horse", ivanGrant, kNow + Duration::fromMilliseconds( 1000 ) ) == LoginResult::Ok ); // 유예 안이면 들어온다
    SW_EXPECT_EQUAL( due.count(), ivanGrant._deletionDue.count() );
    {
        LoginStoreResult result;
        LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
        SW_REQUIRE_TRUE( logic.cancelDeletion( ivanGrant._token, kNow + Duration::fromMilliseconds( 2000 ) ) == LoginResult::Ok );
        SW_EXPECT_EQUAL( 1, logic.deleteDueAccounts( due + Duration::fromMilliseconds( 1 ), 8, listListener ) ); // Judy 만
        SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( due + Duration::fromMilliseconds( 2 ), 8, listListener ) ); // 훅이 처음엔 덜 지웠다(Conflict) — 대기열에 남아 다음 회차에 다시 부른다
        SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( due + Duration::fromMilliseconds( 3 ), 8, listListener ) ); // 다 지운 계정은 대기열에서 빠져 다시 부르지 않는다
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listener._listAccountID.size() );
    SW_EXPECT_EQUAL( listAccountID[1], listener._listAccountID[0] );
    SW_EXPECT_EQUAL( listAccountID[1], listener._listAccountID[1] );
    LoginGrant grant;
    SW_EXPECT_TRUE( fixture.login( "Ivan_11", "correct horse", grant, due + Duration::fromMilliseconds( 2 ) ) == LoginResult::Ok );
    SW_EXPECT_EQUAL( int64{ 0 }, grant._deletionDue.count() );
    SW_EXPECT_TRUE( fixture.login( "Judy_12", "correct horse", grant, due + Duration::fromMilliseconds( 3 ) ) == LoginResult::WrongCredentials );

    // 지운 Judy 의 잔액은 같은 정리에서 소각됐고 묘비가 남는다. 취소한 Ivan 의 잔액은 그대로다(감사 P0-7)
    SW_EXPECT_EQUAL( int64{ 50 }, test::LedgerTestUtil::readAccountBalance( fixture.database, listAccountID[0], "cur.gold" ) );
    SW_EXPECT_EQUAL( int64{ 0 }, test::LedgerTestUtil::readAccountBalance( fixture.database, listAccountID[1], "cur.gold" ) );
    ServiceRecord tombstone;
    SW_EXPECT_TRUE( fixture.database.readRecord( LedgerStore::getTombstoneTable(), LedgerHolder::makeAccountKey( listAccountID[1] ), tombstone ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( fixture.database.readRecord( LedgerStore::getTombstoneTable(), LedgerHolder::makeAccountKey( listAccountID[0] ), tombstone ) == ServiceStoreResult::NotFound );
}

/** @brief [LoginStoreLogicTest] 계정의 세션 연결을 읽지 못하는 동안은 탈퇴 계정을 지우지 않고 대기열에 남긴다 — 지우면 세션 레코드가 남는다 */
SW_TEST_CASE( LoginStoreLogicTest, DeletionWaitsWhileTheSessionLinkCannotBeRead )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Ken_13", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Ken_13", "correct horse", grant ) == LoginResult::Ok );
    UnixMilliseconds due{ 0 };
    SW_REQUIRE_TRUE( fixture.requestDeletion( grant._token, "correct horse", due ) == LoginResult::Ok );

    UnreliableStoreConnection connection( fixture.database );
    connection._unreadableTable = hashed_string( "login_account_session" );
    LoginStoreResult result;
    LoginStoreLogic  logic( connection, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( due + Duration::fromMilliseconds( 1 ), 8, {} ) );
    connection._unreadableTable = hashed_string{};
    SW_EXPECT_EQUAL( 1, logic.deleteDueAccounts( due + Duration::fromMilliseconds( 2 ), 8, {} ) );
}

/**
 * @brief [LoginStoreLogicTest] 비밀번호가 있는 계정의 탈퇴는 세션 토큰만으로 되지 않는다. 증명이 없거나 틀리면 WrongCredentials 이고 세션 · 예약은 그대로이며, 맞는 비밀번호만 예약한다
 * @details 변이: 저장 규칙이 `profile._nameKey` 를 보지 않으면 증명 없는 호출이 Ok 가 된다. 틀린 해시를 견주지 않으면 틀린 비밀번호가 Ok 가 된다.
 */
SW_TEST_CASE( LoginStoreLogicTest, DeletionNeedsThePasswordOfAPasswordAccount )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Nina_16", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Nina_16", "correct horse", grant ) == LoginResult::Ok );

    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    UnixMilliseconds due{ 0 };
    bool             bHashStale = true;
    SW_EXPECT_TRUE( logic.requestDeletion( grant._token, LoginStoreLogic::PasswordProof{}, kNow, due, bHashStale ) == LoginResult::WrongCredentials ); // 증명이 없다
    SW_EXPECT_FALSE( bHashStale );
    SW_EXPECT_TRUE( fixture.requestDeletion( grant._token, "wrong horse", due ) == LoginResult::WrongCredentials );
    SW_EXPECT_EQUAL( int64{ 0 }, due.count() );
    AccountIdentity identity;
    SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow, identity ) == LoginResult::Ok ); // 거절은 세션을 끊지 않았다

    SW_REQUIRE_TRUE( fixture.requestDeletion( grant._token, "correct horse", due ) == LoginResult::Ok );
    SW_EXPECT_EQUAL( ( kNow + fixture.settings._deletionGrace ).count(), due.count() );
    SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow + Duration::fromMilliseconds( 1 ), identity ) != LoginResult::Ok );
}

/** @brief [LoginStoreLogicTest] 확인한 해시가 낡았으면(그사이 비밀번호의 솔트가 바뀌었다) 탈퇴를 예약하지 않고 outbHashStale 로 알린다 — 부른 쪽이 읽기부터 다시 한다 */
SW_TEST_CASE( LoginStoreLogicTest, DeletionAfterSaltChangeAsksForANewHash )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Omar_17", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Omar_17", "correct horse", grant ) == LoginResult::Ok );

    LoginStoreResult         result;
    LoginStoreLogic          logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginStoreLogic::PasswordHashChallenge challenge;
    const LoginServiceResult read = logic.readSessionChallenge( grant._token, kNow, challenge );
    SW_REQUIRE_TRUE( read == LoginResult::Ok );
    SW_REQUIRE_TRUE( challenge._bKnownAccount == SW_TRUE );
    LoginStoreLogic::PasswordHashResult hashResult = fixture.hashChallenge( challenge, "correct horse" );
    challenge._hashParams._arrSalt[0] = static_cast<uint8>( ~challenge._hashParams._arrSalt[0] ); // 읽은 뒤 계정의 솔트가 바뀐 셈이다
    UnixMilliseconds due{ 0 };
    bool             bHashStale = false;
    SW_EXPECT_TRUE( logic.requestDeletion( grant._token, LoginStoreLogic::PasswordProof{ &challenge, &hashResult }, kNow, due, bHashStale ) != LoginResult::Ok );
    SW_EXPECT_TRUE( bHashStale );
    SW_EXPECT_EQUAL( int64{ 0 }, due.count() );
}

/**
 * @brief [LoginStoreLogicTest] 비밀번호가 없는 계정(게스트)은 세션만으로 탈퇴한다(지울 권리). 읽기는 비밀번호가 없다고 알리고 해시가 필요 없으며, 증명이 없어도 예약된다
 * @details 사용자 결정이 아니라 상용 서비스 기준: Apple 은 앱 안 계정 삭제를 요구하고, 게스트에는 다시 확인할 비밀이 없다. 장치 비밀을 가진 쪽이 곧 세션을 연 쪽이다.
 */
SW_TEST_CASE( LoginStoreLogicTest, GuestDeletesWithItsSession )
{
    Fixture          fixture;
    const uint8      arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 4, 5, 6 };
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginGrant       grant;
    SW_REQUIRE_TRUE( logic.guestLogin( arrDeviceSecret, kNow, grant ) == LoginResult::Ok );

    LoginStoreLogic::PasswordHashChallenge challenge;
    SW_REQUIRE_TRUE( logic.readSessionChallenge( grant._token, kNow, challenge ) == LoginResult::Ok );
    SW_EXPECT_TRUE( challenge._bKnownAccount == SW_FALSE ); // 확인할 비밀번호가 없다
    UnixMilliseconds due{ 0 };
    bool             bHashStale = false;
    SW_REQUIRE_TRUE( logic.requestDeletion( grant._token, LoginStoreLogic::PasswordProof{}, kNow, due, bHashStale ) == LoginResult::Ok );
    SW_EXPECT_EQUAL( ( kNow + fixture.settings._deletionGrace ).count(), due.count() );
}

/** @brief [LoginStoreLogicTest] 외부 연동 앞의 비밀번호 확인은 상태를 바꾸지 않고 맞는지만 본다 — 비밀번호가 있는 계정은 증명이 없거나 틀리면 WrongCredentials 이고, 비밀번호가 없는 게스트는 증명 없이 Ok 다 */
SW_TEST_CASE( LoginStoreLogicTest, ConfirmPasswordChecksOnlyPasswordAccounts )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Quin_19", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Quin_19", "correct horse", grant ) == LoginResult::Ok );

    LoginStoreResult      result;
    LoginStoreLogic       logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    bool                  bHashStale = false;
    LoginStoreLogic::PasswordHashChallenge challenge;
    SW_REQUIRE_TRUE( logic.readSessionChallenge( grant._token, kNow, challenge ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( challenge._bKnownAccount == SW_TRUE );
    const LoginStoreLogic::PasswordHashResult right = fixture.hashChallenge( challenge, "correct horse" );
    const LoginStoreLogic::PasswordHashResult wrong = fixture.hashChallenge( challenge, "wrong horse" );
    SW_EXPECT_TRUE( logic.confirmPassword( grant._token, LoginStoreLogic::PasswordProof{}, kNow, bHashStale ) == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( logic.confirmPassword( grant._token, LoginStoreLogic::PasswordProof{ &challenge, &wrong }, kNow, bHashStale ) == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( logic.confirmPassword( grant._token, LoginStoreLogic::PasswordProof{ &challenge, &right }, kNow, bHashStale ) == LoginResult::Ok );
    AccountIdentity identity;
    SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow, identity ) == LoginResult::Ok ); // 확인은 세션을 건드리지 않는다

    const uint8 arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 7, 8, 9 };
    LoginGrant  guestGrant;
    SW_REQUIRE_TRUE( logic.guestLogin( arrDeviceSecret, kNow, guestGrant ) == LoginResult::Ok );
    SW_EXPECT_TRUE( logic.confirmPassword( guestGrant._token, LoginStoreLogic::PasswordProof{}, kNow, bHashStale ) == LoginResult::Ok );
}

/**
 * @brief [LoginStoreLogicTest] 탈퇴 재인증의 읽기도 세션을 확인한다 — 끝난 세션은 문제를 주지 않는다
 */
SW_TEST_CASE( LoginStoreLogicTest, DeletionChallengeNeedsALiveSession )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Pia_18", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Pia_18", "correct horse", grant ) == LoginResult::Ok );
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    SW_REQUIRE_TRUE( logic.logout( grant._token, kNow ) == LoginResult::Ok );
    LoginStoreLogic::PasswordHashChallenge challenge;
    SW_EXPECT_TRUE( logic.readSessionChallenge( grant._token, kNow, challenge ) != LoginResult::Ok );
    UnixMilliseconds due{ 0 };
    SW_EXPECT_TRUE( fixture.requestDeletion( grant._token, "correct horse", due ) != LoginResult::Ok );
}

/**
 * @brief [LoginStoreLogicTest] 탈퇴 대기열 · 탈퇴 뒤 훅 대기열의 머리에 처리할 수 없는 항목(깨진 키)이 상한만큼 있어도 뒤의 계정을 지우고 훅을 부른다
 * @details 변이: 앞 `maxCount` 개만 읽으면(옛 코드) 상한 1 의 회차를 깨진 키가 채워 계정을 영영 지우지 못하고 훅도 부르지 않는다.
 */
SW_TEST_CASE( LoginStoreLogicTest, DeletionQueuesSkipStuckHeadEntries )
{
    SW_EXPECT_LOG( "LoginStoreLogic.AccountDeletionKeyMalformed" );
    SW_EXPECT_LOG( "LoginStoreLogic.AccountDeletionKeyMalformed" );
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Kim_13", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Kim_13", "correct horse", grant ) == LoginResult::Ok );
    const UnixMilliseconds due = kNow + fixture.settings._deletionGrace;
    {
        UnixMilliseconds outDue{ 0 };
        SW_REQUIRE_TRUE( fixture.requestDeletion( grant._token, "correct horse", outDue ) == LoginResult::Ok );
    }
    // 저장소 키 글자(`ServiceTransaction::isValidKey`) 가운데 `-` 는 16 진 키보다 앞에 놓이고, 16 진으로 읽히지 않는다
    ServiceTransaction stuck;
    stuck.put( ServiceIndexTable{ "account_deletion" }, "-malformed" );
    stuck.put( ServiceIndexTable{ "account_after_delete" }, "-malformed" );
    SW_REQUIRE_TRUE( fixture.database.commit( stuck ) == ServiceStoreResult::Ok );

    FakeAccountDeletionListener listener;
    listener._conflictCount = 0;
    const vector<AccountDeletionListenerEntry> listListener{
        AccountDeletionListenerEntry{ &listener, "fake" }
    };
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    SW_EXPECT_EQUAL( 1, logic.deleteDueAccounts( due + Duration::fromMilliseconds( 1 ), 1, listListener ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listener._listAccountID.size() );
    SW_EXPECT_EQUAL( grant._identity._accountID, listener._listAccountID[0] );
    SW_EXPECT_TRUE( fixture.login( "Kim_13", "correct horse", grant, due + Duration::fromMilliseconds( 2 ) ) == LoginResult::WrongCredentials );
}

/**
 * @brief [LoginStoreLogicTest] 판을 올린 탈퇴 훅만 탈퇴를 마친(묘비 선) 계정 모두에 다시 부른다. 판 1 훅 · 살아 있는 계정 · 유예 중인 탈퇴 예약 계정은 부르지 않는다
 * @details 상한 1 로 나눠도 끝까지 가고, 끝 표지 뒤 다시 돌려도 부르지 않는다. 훅이 Conflict 면 그 쪽 진행을 적지 않아 다음 호출이 같은 계정부터 다시 부른다.
 *          판을 또 올리면 처음부터 한 번 더 돈다. 변이: 진행에 커서를 적지 않으면 상한 1 에서 첫 계정만 거듭 불러 끝나지 않고, 판을 보지 않으면 판 1 훅도 불린다.
 */
SW_TEST_CASE( LoginStoreLogicTest, RaisedDeletionListenerRunsAgainForDeletedAccounts )
{
    Fixture             fixture;
    constexpr AccountID kDeletedLow  = 0x11;
    constexpr AccountID kDeletedHigh = 0x22;
    ServiceTransaction  deletion;
    LedgerStore::stageAccountDeletion( kDeletedLow, kNow.count(), deletion );
    LedgerStore::stageAccountDeletion( kDeletedHigh, kNow.count(), deletion );
    SW_REQUIRE_TRUE( fixture.database.commit( deletion ) == ServiceStoreResult::Ok );
    // 살아 있는 계정과 유예 중인 탈퇴 예약 계정은 묘비가 없다
    SW_REQUIRE_TRUE( fixture.registerAccount( "Liam_14", "correct horse" ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( fixture.registerAccount( "Mona_15", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Mona_15", "correct horse", grant ) == LoginResult::Ok );
    {
        UnixMilliseconds due{ 0 };
        SW_REQUIRE_TRUE( fixture.requestDeletion( grant._token, "correct horse", due ) == LoginResult::Ok );
    }

    FakeAccountDeletionListener raised; // 처음 부른 계정에 Conflict 를 낸다
    raised._version = IAccountDeletionListener::kFirstVersion + 1;
    FakeAccountDeletionListener unchanged;
    unchanged._conflictCount = 0;
    const vector<AccountDeletionListenerEntry> listEntry{
        AccountDeletionListenerEntry{&unchanged, "unchanged"},
        AccountDeletionListenerEntry{   &raised,    "raised"}
    };

    ServiceBackfillReport report;
    report._bDone = true;
    SW_EXPECT_TRUE( LoginStoreLogic::replayAccountDeletionListener( fixture.database, listEntry, 1, Duration::zero(), kNow, report ) == ServiceStoreResult::Conflict );
    SW_EXPECT_FALSE( report._bDone );
    SW_EXPECT_EQUAL( 3, replayUntilDone( fixture.database, listEntry, 1, 8 ) ); // 계정 둘과 끝 확인
    SW_REQUIRE_EQUAL( size_t{ 3 }, raised._listAccountID.size() );
    SW_EXPECT_EQUAL( kDeletedLow, raised._listAccountID[0] );
    SW_EXPECT_EQUAL( kDeletedLow, raised._listAccountID[1] ); // Conflict 를 낸 계정부터 다시 불렀다
    SW_EXPECT_EQUAL( kDeletedHigh, raised._listAccountID[2] );
    SW_EXPECT_TRUE( unchanged._listAccountID.empty() );

    SW_EXPECT_EQUAL( 1, replayUntilDone( fixture.database, listEntry, 1, 8 ) ); // 끝 표지가 섰다 — 읽기만 한다
    SW_EXPECT_EQUAL( size_t{ 3 }, raised._listAccountID.size() );

    raised._version = IAccountDeletionListener::kFirstVersion + 2;
    SW_EXPECT_EQUAL( 1, replayUntilDone( fixture.database, listEntry, 8, 8 ) ); // 쪽 하나에 둘이 다 든다
    SW_EXPECT_EQUAL( size_t{ 5 }, raised._listAccountID.size() );
    SW_EXPECT_TRUE( unchanged._listAccountID.empty() );
}

/**
 * @brief [LoginStoreLogicTest] 묘비보다 먼저 탈퇴한 계정(탈퇴 감사 줄만 남고 프로필 · 묘비가 없다)에 탈퇴 정리가 묘비를 세우고, 키트 훅을 부르고, 남은 잔액을 소각한다
 * @details 불린 채팅 훅이 그 계정의 받기만 한 귓속말 채널과 색인보다 먼저 쓴 채널을 지우는 것은 `ChatLogicTest.AccountDeletionErasesReceivedOnlyWhispers` ·
 *          `AccountDeletionWaitsForParticipantBackfill` 이 본다(채팅 · 계정 키트는 다른 모듈 이미지라 한 테스트로 잇지 못한다).
 *          묘비가 이미 선 탈퇴, 탈퇴 줄이 아닌 감사 줄만 남은 id, 탈퇴 줄에 올랐어도 프로필이 있는 계정은 손대지 않는다. 백필 쪽은 탈퇴 정리 상한(2)과 따로라 감사 줄 한 쪽(127 줄)씩 끝까지 가고 끝 표지 뒤에는 다시 부르지 않는다.
 *          변이: 백필을 빼면 훅이 불리지 않고 잔액이 남는다. 동작 코드를 보지 않으면 연동 줄만 남은 id 에, 프로필을 보지 않으면 살아 있는 계정에 묘비가 선다.
 *          진행에 커서를 적지 않으면 첫 쪽만 거듭 읽어 둘째 쪽의 계정에 닿지 않는다. 백필 쪽 크기를 탈퇴 상한(2)에 맞추면 둘째 호출까지 그 계정에 닿지 않는다.
 */
SW_TEST_CASE( LoginStoreLogicTest, AccountDeletedBeforeTombstonesGetsDeletionListeners )
{
    Fixture             fixture;
    constexpr AccountID kNewDeleted = 0x11; // 묘비가 생긴 뒤의 탈퇴
    constexpr AccountID kLinkedOnly = 0x22; // 탈퇴 줄이 아닌 감사 줄만 남았다
    constexpr AccountID kOldDeleted = 0x10000; // 묘비보다 먼저 탈퇴했다. 채움 줄 뒤에 온다
    constexpr AccountID kAlive      = 0x44; // 탈퇴 줄에 올랐지만 프로필이 있다
    SW_REQUIRE_TRUE( fixture.registerAccount( "Sara_24", "correct horse", kAlive ) == LoginResult::Ok );
    ServiceTransaction past; // 감사 줄의 키는 대상(계정 id) 순서다
    stageAccountAudit( past, kNewDeleted, "account.delete" );
    LedgerStore::stageAccountDeletion( kNewDeleted, kNow.count(), past );
    stageAccountAudit( past, kLinkedOnly, "account.link.credential" );
    constexpr int32 kFillerCount = 130; // 백필 한 쪽(127 줄)을 넘겨 kOldDeleted 가 둘째 쪽에 온다
    for ( int32 i = 0; i < kFillerCount; ++i )
    {
        stageAccountAudit( past, AccountID{ 0x100 } + static_cast<AccountID>( i ), "account.link.credential" );
        if ( past.getWrites().size() == static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
        {
            SW_REQUIRE_TRUE( fixture.database.commit( past ) == ServiceStoreResult::Ok );
            past.clear();
        }
    }
    stageAccountAudit( past, kOldDeleted, "account.delete" );
    stageAccountAudit( past, kAlive, "account.delete" );
    SW_REQUIRE_TRUE( fixture.database.commit( past ) == ServiceStoreResult::Ok );
    string journalKey = LedgerJournalKey::makeAccountScope( kOldDeleted );
    journalKey += "/test.grant";
    test::LedgerTestUtil::grant( fixture.database, test::OpenLedgerPolicy::get(), kOldDeleted, "cur.gold", 50, journalKey, kNow ); // 묘비 전 탈퇴는 잔액도 남겼다

    FakeAccountDeletionListener listener;
    listener._conflictCount = 0;
    const vector<AccountDeletionListenerEntry> listListener{
        AccountDeletionListenerEntry{ &listener, "fake" }
    };
    LoginStoreResult result;
    LoginStoreLogic  logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( kNow, 2, listListener ) ); // 첫 쪽(kNewDeleted · kLinkedOnly · kAlive · 채움 줄)에는 세울 묘비가 없다
    SW_EXPECT_TRUE( listener._listAccountID.empty() );
    SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( kNow, 2, listListener ) ); // 둘째 쪽이 kOldDeleted 를 대기열에 올리고 같은 회차가 훅을 부른다
    SW_REQUIRE_EQUAL( size_t{ 1 }, listener._listAccountID.size() );
    SW_EXPECT_EQUAL( kOldDeleted, listener._listAccountID[0] );
    SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( kNow, 2, listListener ) ); // 빈 쪽을 읽고 끝 표지를 세운다
    SW_EXPECT_EQUAL( 0, logic.deleteDueAccounts( kNow, 2, listListener ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listener._listAccountID.size() ); // 다 돈 계정은 대기열에서 빠졌고 백필은 다시 훑지 않는다

    SW_EXPECT_EQUAL( int64{ 0 }, test::LedgerTestUtil::readAccountBalance( fixture.database, kOldDeleted, "cur.gold" ) );
    ServiceRecord tombstone;
    SW_EXPECT_TRUE( fixture.database.readRecord( LedgerStore::getTombstoneTable(), LedgerHolder::makeAccountKey( kOldDeleted ), tombstone ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( fixture.database.readRecord( LedgerStore::getTombstoneTable(), LedgerHolder::makeAccountKey( kLinkedOnly ), tombstone ) == ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( fixture.database.readRecord( LedgerStore::getTombstoneTable(), LedgerHolder::makeAccountKey( kAlive ), tombstone ) == ServiceStoreResult::NotFound );
    LoginGrant grant;
    SW_EXPECT_TRUE( fixture.login( "Sara_24", "correct horse", grant ) == LoginResult::Ok ); // 살아 있는 계정은 그대로다
    SW_EXPECT_EQUAL( kAlive, grant._identity._accountID );
}

/**
 * @brief [LoginStoreLogicTest] 계정 id 는 다시 쓰지 않는다: 지운 계정과 같은 id 가 뽑히면 묘비가 막아 새 id 로 만든다(지운 계정의 원장 묘비가 새 계정을 막지 않는다)
 * @details 가짜 암호의 난수는 세는 값이라 새 고정 장치 둘은 같은 id 를 뽑는다. 둘째 장치에 그 id 의 묘비를 먼저 세운다. 변이: `requireNoTombstone` 을 빼면 같은 id 로 만들어져 진다.
 */
SW_TEST_CASE( LoginStoreLogicTest, DeletedAccountIDIsNeverReused )
{
    uint64 firstID = 0;
    {
        Fixture          first;
        LoginStoreResult result;
        LoginStoreLogic  logic( first.database, first.crypto, first.settings, first.ticketAuthority, result );
        SW_REQUIRE_TRUE( logic.registerAccount( LoginCredential{ "Kate_13", "correct horse" }, first.prepare( "correct horse" ), &firstID ) == LoginResult::Ok );
    }
    Fixture            second;
    ServiceTransaction deletion;
    LedgerStore::stageAccountDeletion( firstID, kNow.count(), deletion );
    SW_REQUIRE_TRUE( second.database.commit( deletion ) == ServiceStoreResult::Ok );
    uint64           secondID = 0;
    LoginStoreResult result;
    LoginStoreLogic  logic( second.database, second.crypto, second.settings, second.ticketAuthority, result );
    SW_REQUIRE_TRUE( logic.registerAccount( LoginCredential{ "Kate_13", "correct horse" }, second.prepare( "correct horse" ), &secondID ) == LoginResult::Ok );
    SW_EXPECT_TRUE( secondID != 0 );
    SW_EXPECT_TRUE( secondID != firstID );
}

/** @brief [LoginStoreLogicTest] 없는 이름 · 형식 밖 이름도 해시를 한 번 치르는 같은 길이다 — 응답 시간으로 계정 유무가 드러나지 않는다(감사 O-3) */
SW_TEST_CASE( LoginStoreLogicTest, UnknownNameStillPaysOneHash )
{
    Fixture     fixture;
    LoginGrant  grant;
    const int32 before = fixture.hasher._callCount;
    SW_EXPECT_TRUE( fixture.login( "Nobody_20", "correct horse", grant ) == LoginResult::WrongCredentials );
    SW_EXPECT_EQUAL( before + 1, fixture.hasher._callCount );
    SW_EXPECT_TRUE( fixture.login( "x", "correct horse", grant ) == LoginResult::WrongCredentials ); // 형식 밖 이름
    SW_EXPECT_EQUAL( before + 2, fixture.hasher._callCount );
}

/**
 * @brief [LoginStoreLogicTest] 읽기와 커밋 사이에 다른 로그인이 세션을 바꿔 커밋이 Conflict 여도 솔트 · 매개변수가 같으면 계산한 해시를 그대로 쓴다 — 다시 해시하지 않는다
 */
SW_TEST_CASE( LoginStoreLogicTest, ConflictAfterHashReusesTheVerifiedHash )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Liam_21", "correct horse" ) == LoginResult::Ok );
    LoginStoreResult      result;
    LoginStoreLogic       logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginGrant            grant;
    LoginStoreLogic::PasswordHashChallenge challenge;
    SW_REQUIRE_TRUE( logic.readLoginChallenge( "Liam_21", challenge ) == LoginResult::Ok );
    SW_REQUIRE_TRUE( challenge._bKnownAccount == SW_TRUE );
    const LoginStoreLogic::PasswordHashResult hashResult = fixture.hashChallenge( challenge, "correct horse" );

    LoginGrant other;
    SW_EXPECT_TRUE( fixture.login( "Liam_21", "correct horse", other ) == LoginResult::Ok ); // 그사이 계정의 세션 연결이 바뀐다
    const int32 hashCount  = fixture.hasher._callCount;
    bool        bHashStale = true;
    SW_EXPECT_TRUE( logic.passwordLogin( challenge, hashResult, kNow, grant, bHashStale ) == LoginResult::Ok );
    SW_EXPECT_FALSE( bHashStale );
    SW_EXPECT_EQUAL( hashCount, fixture.hasher._callCount ); // 커밋은 해시하지 않는다
    SW_EXPECT_TRUE( grant._token.isEmpty() == false );
}

/** @brief [LoginStoreLogicTest] 해시하는 사이 솔트가 바뀌면(매개변수가 바뀐 계정을 다른 로그인이 다시 해시했다) 커밋은 그 해시를 쓰지 않고 다시 해시하라고 답한다 */
SW_TEST_CASE( LoginStoreLogicTest, CommitAfterSaltChangeAsksForANewHash )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Mia_22", "correct horse" ) == LoginResult::Ok );
    fixture.settings._passwordHashParams._iterationCount += 1; // 설정이 바뀌었다 — 다음 로그인이 새 솔트로 다시 해시한다
    LoginStoreResult      result;
    LoginStoreLogic       logic( fixture.database, fixture.crypto, fixture.settings, fixture.ticketAuthority, result );
    LoginGrant            grant;
    LoginStoreLogic::PasswordHashChallenge challenge;
    SW_REQUIRE_TRUE( logic.readLoginChallenge( "Mia_22", challenge ) == LoginResult::Ok );
    SW_EXPECT_TRUE( challenge._bRehash == SW_TRUE );
    const LoginStoreLogic::PasswordHashResult hashResult = fixture.hashChallenge( challenge, "correct horse" );

    LoginGrant other;
    SW_REQUIRE_TRUE( fixture.login( "Mia_22", "correct horse", other ) == LoginResult::Ok ); // 다른 로그인이 먼저 새 솔트로 바꿨다
    bool bHashStale = false;
    SW_EXPECT_TRUE( logic.passwordLogin( challenge, hashResult, kNow, grant, bHashStale ) != LoginResult::Ok );
    SW_EXPECT_TRUE( bHashStale );
}

/** @brief [LoginStoreLogicTest] 재접속이 충돌에 거듭 지면 kBusy 다 — InvalidToken 이면 클라이언트가 멀쩡한 세션을 죽은 것으로 보고 로그아웃한다. 충돌이 풀리면 같은 토큰으로 들어온다 */
SW_TEST_CASE( LoginStoreLogicTest, ResumeUnderConflictsIsBusyAndKeepsTheToken )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Frank_07", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Frank_07", "correct horse", grant ) == LoginResult::Ok );
    const LoginSessionToken token = grant._token;

    UnreliableStoreConnection unreliable( fixture.database );
    LoginStoreResult          storeResult;
    LoginStoreLogic           logic( unreliable, fixture.crypto, fixture.settings, fixture.ticketAuthority, storeResult );
    unreliable._conflictCount = 1000;
    SW_EXPECT_TRUE( logic.resumeSession( token, kNow, grant ).hasError( OnlineError::kBusy ) );
    unreliable._conflictCount = 2; // 이만큼은 시도 안에서 풀린다
    SW_EXPECT_TRUE( logic.resumeSession( token, kNow, grant ) == LoginResult::Ok );
    SW_EXPECT_TRUE( logic.resumeSession( token, kNow, grant ) == LoginResult::InvalidToken ); // 비밀이 바뀌었다 — 이제야 죽은 토큰이다
}

/** @brief [LoginStoreLogicTest] 끊김 표시가 충돌에 거듭 지면 알리고, 몇 번의 충돌은 이겨 유예를 시작한다 — 예전에는 말없이 넘어가 유예가 시작되지 않았다 */
SW_TEST_CASE( LoginStoreLogicTest, DisconnectGraceSurvivesConflictsOrIsReported )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    SW_EXPECT_LOG( "LoginStoreLogic.SessionCouldNotStart" );
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Grace_08", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Grace_08", "correct horse", grant ) == LoginResult::Ok );

    UnreliableStoreConnection unreliable( fixture.database );
    LoginStoreResult          storeResult;
    LoginStoreLogic           logic( unreliable, fixture.crypto, fixture.settings, fixture.ticketAuthority, storeResult );
    unreliable._conflictCount = 1000;
    logic.markDisconnected( grant._token._sessionID, kNow );
    SW_EXPECT_EQUAL( size_t{ 1 }, storeResult._listDisconnected.size() ); // 거듭 시도해도 한 번만 알린다
    const UnixMilliseconds afterGrace = kNow + fixture.settings._reconnectGrace;
    AccountIdentity        identity;
    unreliable._conflictCount = 0;
    SW_EXPECT_TRUE( logic.validateSession( grant._token, afterGrace, identity ) == LoginResult::Ok ); // 유예가 시작되지 않았다
    unreliable._conflictCount = 2;
    logic.markDisconnected( grant._token._sessionID, kNow );
    SW_EXPECT_TRUE( logic.validateSession( grant._token, afterGrace, identity ) == LoginResult::Expired );
}

/** @brief [LoginStoreLogicTest] 로그아웃이 충돌하면 다시 지운다 — 지우지 않고 Ok 로 답하면 로그아웃한 토큰이 살아 있다 */
SW_TEST_CASE( LoginStoreLogicTest, LogoutUnderConflictErasesTheSession )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture.registerAccount( "Heidi_09", "correct horse" ) == LoginResult::Ok );
    LoginGrant grant;
    SW_REQUIRE_TRUE( fixture.login( "Heidi_09", "correct horse", grant ) == LoginResult::Ok );
    UnreliableStoreConnection unreliable( fixture.database );
    LoginStoreResult          storeResult;
    LoginStoreLogic           logic( unreliable, fixture.crypto, fixture.settings, fixture.ticketAuthority, storeResult );
    unreliable._conflictCount = 1;
    SW_EXPECT_TRUE( logic.logout( grant._token, kNow ) == LoginResult::Ok );
    AccountIdentity identity;
    SW_EXPECT_TRUE( logic.validateSession( grant._token, kNow, identity ) == LoginResult::InvalidToken );
}

/** @brief [LoginStoreLogicTest] 로그인이 충돌에 거듭 지면 kBusy 다 — 쓰지 않았으므로 멱등 키 없이도 클라이언트가 다시 보낸다(kUnavailable 이면 다시 보내지 않는다) */
SW_TEST_CASE( LoginStoreLogicTest, LoginUnderConflictsIsBusy )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    Fixture                   fixture;
    UnreliableStoreConnection unreliable( fixture.database );
    unreliable._conflictCount = 1000;
    LoginStoreResult storeResult;
    LoginStoreLogic  logic( unreliable, fixture.crypto, fixture.settings, fixture.ticketAuthority, storeResult );
    const uint8      arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 9, 9, 9 };
    LoginGrant       grant;
    SW_EXPECT_TRUE( logic.guestLogin( arrDeviceSecret, kNow, grant ).hasError( OnlineError::kBusy ) );
    SW_EXPECT_TRUE( grant._token.isEmpty() );
}

SW_TEST_FILE_END()
