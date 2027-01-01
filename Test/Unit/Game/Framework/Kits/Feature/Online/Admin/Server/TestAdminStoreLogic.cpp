// AdminStoreLogicTest — GM 명령 저장 규칙(메모리 저장소): 등급이 모자라면 Forbidden 이고 아무것도 바꾸지 않으며, 지급 · 회수는 같은 멱등 키로 한 번만 적용되고,
// 회수는 잔액 아래로 내려가지 않으며(kInsufficientFunds), 상태를 바꾸는 명령은 메모와 멱등 키가 필수다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IUserContentModeration.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Admin/Server/AdminTestAudit.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotencyTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestAdminStoreLogic )

using namespace sw;

namespace
{
    constexpr AccountID        kSecondSuper = 5;
    constexpr AccountID        kSuper       = 6;
    constexpr AccountID        kOperator    = 7;
    constexpr AccountID        kViewer      = 8;
    constexpr AccountID        kPlayer      = 99;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    using RoleLimit = test::AdminTestRoleLimit;

    /** @brief kPlayer 와 운영자 계정이 있는 계정 이름 색인입니다(대상 계정 확인). 운영자 자기 대상 명령이 계정 확인 전에 막히는지 보려고 운영자도 둔다. */
    class StoreLogicNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view /*displayName*/, AccountIdentity& /*outIdentity*/ ) const override
        {
            return ServiceStoreResult::NotFound;
        }

        ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            const bool bKnown = accountID == kPlayer || accountID == kSuper || accountID == kSecondSuper || accountID == kOperator;
            if ( bKnown == false )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = accountID;
            return ServiceStoreResult::Ok;
        }
    };

    const StoreLogicNameIndex kStoreLogicNameIndex{};

    AdminCommand makeAdjust( AccountID adminID, int64 amount, uint64 keyLow )
    {
        AdminCommand command{ test::OpenLedgerPolicy::get() };
        command._roleLimit                  = RoleLimit::make();
        command._pNameIndex                 = &kStoreLogicNameIndex;
        command._method                      = AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>();
        command._adminID                     = adminID;
        command._keyHigh                     = 1;
        command._keyLow                      = keyLow;
        command._now                         = kNow;
        command._request._accountID          = kPlayer;
        command._request._assetID            = sw::LedgerAssetID::parseOrEmpty( "cur.gold" );
        command._request._amount             = amount;
        command._request._memo               = "ticket-123";
        return command;
    }

    AdminCommand makeSetRole( AccountID adminID, AccountID target, AdminRole role, uint64 keyLow )
    {
        AdminCommand command        = makeAdjust( adminID, 0, keyLow );
        command._method             = AdminProtocol::Table::getIDOf<AdminSetRoleMethod>();
        command._request._accountID = target;
        command._request._role      = role;
        return command;
    }

    int64 getGoldOf( MemoryServiceDatabase& database, AccountID accountID = kPlayer )
    {
        return test::LedgerTestUtil::readAccountBalance( database, accountID, "cur.gold" );
    }

    AdminRole getRoleOf( MemoryServiceDatabase& database, AccountID accountID )
    {
        AdminRole role    = AdminRole::None;
        uint64    version = 0;
        SW_EXPECT_TRUE( AdminStoreLogic::readRole( database, accountID, role, version ) == ServiceStoreResult::Ok );
        return role;
    }

    /** @brief 운영자 @p adminID 의 등급을 @p role 로 내립니다(다른 운영자의 강등이 끼어든 것). */
    void setRole( MemoryServiceDatabase& database, AccountID adminID, AdminRole role )
    {
        ServiceTransaction transaction;
        transaction.put( AdminStoreLogic::getRoleTable(), ServiceKeyUtil::makeHex64( adminID ), AdminRoleRecord{ role, {} } );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
    }

    /**
     * @brief 첫 커밋 바로 앞에 운영자 강등을 한 번 끼워 넣는 연결입니다.
     * @details 메모리 저장소는 호출마다 직렬이라 "읽기와 커밋 사이" 의 강등이 저절로 나지 않는다. 이 연결이 그 틈을 만든다.
     */
    class InterleavingConnection final : public IServiceStoreConnection
    {
    public:
        InterleavingConnection( MemoryServiceDatabase& database, AccountID adminID, AdminRole demotedRole = AdminRole::Viewer )
            : _database{ database }
            , _adminID{ adminID }
            , _demotedRole{ demotedRole }
        {
        }

        ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override { return _database.readRecord( table, key, outRecord ); }

    protected:
        ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _database, table, query, outListRecord );
        }
        ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
        {
            if ( _cutCount == 0 )
            {
                ++_cutCount;
                setRole( _database, _adminID, _demotedRole );
            }
            return ServiceCommitRunner::commitOnce( _database, transaction, pOutInfo );
        }

    private:
        MemoryServiceDatabase& _database;
        AccountID              _adminID;
        AdminRole              _demotedRole;
        int32                  _cutCount{ 0 };
    };

    /** @brief kPlayer 의 kNow 앞 한 시간부터 지금(kNow + 10 초)까지를 고른 롤백 명령입니다. */
    AdminCommand makeRollback( AccountID adminID, uint16 method, uint64 keyLow, uint64 previewDigest = 0 )
    {
        AdminCommand command           = makeAdjust( adminID, 0, keyLow );
        command._method                = method;
        command._now                   = kNow + Duration::fromSeconds( 10 );
        command._request._assetID      = sw::LedgerAssetID{};
        command._request._start        = kNow - Duration::fromHours( 1 );
        command._request._end          = command._now;
        command._request._previewDigest = previewDigest;
        return command;
    }

    /** @brief 시각 kNow + @p secondsAfter 에 kOperator 가 kPlayer 의 금화를 @p amount 만큼 바꿉니다. */
    void adjustAt( MemoryServiceDatabase& database, int64 amount, uint64 keyLow, int32 secondsAfter )
    {
        AdminCommand command = makeAdjust( kOperator, amount, keyLow );
        command._now         = kNow + Duration::fromSeconds( secondsAfter );
        AdminReply reply;
        SW_EXPECT_TRUE( AdminStoreLogic::execute( database, command, reply ) == AdminResult::Ok );
    }

    constexpr const utf8* kContentKey = "voxel_island/1/2";

    /** @brief kPlayer 가 올린 콘텐츠 `kContentKey` 하나를 아는 콘텐츠 키트입니다. 부른 수를 센다(지우는 규칙은 UserContentStoreLogicTest 가 본다). */
    class FakeContentModeration final : public IUserContentModeration
    {
    public:
        ServiceStoreResult _missResult{ ServiceStoreResult::NotFound };
        mutable int32      _callCount{ 0 };

        ServiceStoreResult stageTakeDown( IServiceStoreConnection& /*connection*/, string_view contentKey, ServiceTransaction& /*inoutTransaction*/, AccountID& outAuthorID ) const override
        {
            ++_callCount;
            if ( contentKey != kContentKey )
                return _missResult;
            outAuthorID = kPlayer;
            return ServiceStoreResult::Ok;
        }
    };

    AdminCommand makeTakeDown( AccountID adminID, const FakeContentModeration& moderation, uint64 keyLow, string_view contentKey = kContentKey )
    {
        AdminCommand command         = makeAdjust( adminID, 0, keyLow );
        command._method              = AdminProtocol::Table::getIDOf<AdminTakeDownContentMethod>();
        command._pContentModeration  = &moderation;
        command._request._accountID  = kInvalidAccountID;
        command._request._assetID    = sw::LedgerAssetID{};
        command._request._contentKey = string( contentKey );
        return command;
    }

    /** @brief kPlayer 를 대상으로 남은 콘텐츠 내리기 감사 줄 수입니다. */
    int32 countTakeDownAudit( MemoryServiceDatabase& database )
    {
        return test::ServiceAuditTestCount::countAction( database, ServiceAuditLog::makeAccountInstigator( kPlayer ), "admin.content" );
    }

    struct Fixture
    {
        MemoryServiceDatabase database;

        Fixture()
        {
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( database, kSuper, AdminRole::Super, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( database, kOperator, AdminRole::Operator, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( database, kViewer, AdminRole::Viewer, kNow ) == AdminResult::Ok );
        }
    };

    AdminCommand makeEquipmentGrant( AccountID adminID, int64 amount, uint64 keyLow, uint64 issueSeed )
    {
        AdminCommand command      = makeAdjust( adminID, amount, keyLow );
        command._request._assetID = LedgerAssetID::parseOrEmpty( test::OpenLedgerPolicy::kInstanceOnlyAsset );
        command._issueSeed        = issueSeed;
        return command;
    }
} // namespace

/** @brief [AdminStoreLogicTest] 조회 등급(Viewer)은 지급할 수 없다 — Forbidden 이고 원장은 그대로이며 거절 감사 줄이 남는다. 등급이 없는 계정도 같다 */
SW_TEST_CASE( AdminStoreLogicTest, ViewerCannotAdjustAssets )
{
    Fixture    fixture;
    AdminReply reply;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kViewer, 100, 1 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kPlayer, 100, 2 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( getGoldOf( fixture.database ), int64( 0 ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kViewer ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kPlayer ) );
}

/** @brief [AdminStoreLogicTest] 운영 등급의 지급은 같은 멱등 키로 다시 보내도 한 번만 적용된다(감사 기록도 하나) */
SW_TEST_CASE( AdminStoreLogicTest, AdjustIsIdempotent )
{
    Fixture    fixture;
    AdminReply reply;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, 100, 3 ), reply ) == AdminResult::Ok );
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, 100, 3 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashAfterFirst );
    SW_EXPECT_EQUAL( getGoldOf( fixture.database ), int64( 100 ) );
}

/** @brief [AdminStoreLogicTest] 회수는 잔액 아래로 내려가지 않는다 — 넘치는 회수는 kInsufficientFunds 이고 잔액은 그대로다 */
SW_TEST_CASE( AdminStoreLogicTest, RevokeCannotGoNegative )
{
    Fixture    fixture;
    AdminReply reply;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, 50, 4 ), reply ) == AdminResult::Ok );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, -80, 5 ), reply ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_EQUAL( getGoldOf( fixture.database ), int64( 50 ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, -50, 6 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( getGoldOf( fixture.database ), int64( 0 ) );
}

/** @brief [AdminStoreLogicTest] 상태를 바꾸는 명령은 메모(티켓)와 멱등 키가 필수다 — 없으면 InvalidRequest 이고 아무것도 바꾸지 않는다 */
SW_TEST_CASE( AdminStoreLogicTest, MutationsNeedMemoAndKey )
{
    Fixture      fixture;
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    AdminReply   reply;
    AdminCommand noMemo = makeAdjust( kOperator, 10, 7 );
    noMemo._request._memo.clear();
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, noMemo, reply ).hasError( OnlineError::kInvalidRequest ) );
    AdminCommand noKey = makeAdjust( kOperator, 10, 0 );
    noKey._keyHigh     = 0;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, noKey, reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBefore );
}

/** @brief [AdminStoreLogicTest] 계정 삭제 → GM 키트에 그 계정의 레코드 0: 등급(`admin_role`)이 지워지고 다른 계정의 등급은 남는다(감사 P0-7) */
SW_TEST_CASE( AdminStoreLogicTest, AccountDeletionErasesTheRole )
{
    MemoryServiceDatabase database;
    ServiceTransaction    seed;
    seed.put( AdminStoreLogic::getRoleTable(), ServiceKeyUtil::makeHex64( 7 ), AdminRoleRecord{ AdminRole::Viewer, {} } );
    seed.put( AdminStoreLogic::getRoleTable(), ServiceKeyUtil::makeHex64( 8 ), AdminRoleRecord{ AdminRole::Viewer, {} } );
    SW_REQUIRE_TRUE( database.commit( seed ) == ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( AdminStoreLogic::deleteAccount( database, 7, UnixMilliseconds{ 0 } ) == ServiceStoreResult::Ok );
    ServiceRecord record;
    SW_EXPECT_TRUE( database.readRecord( AdminStoreLogic::getRoleTable(), ServiceKeyUtil::makeHex64( 7 ), record ) == ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( database.readRecord( AdminStoreLogic::getRoleTable(), ServiceKeyUtil::makeHex64( 8 ), record ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( AdminStoreLogic::deleteAccount( database, 7, UnixMilliseconds{ 0 } ) == ServiceStoreResult::Ok ); // 멱등
}

/** @brief [AdminStoreLogicTest] 운영자 계정을 지우면 그가 낸 명령의 멱등 기록과 만료 색인 줄도 지워진다(기록 키의 주인이 운영자다) */
SW_TEST_CASE( AdminStoreLogicTest, AccountDeletionErasesCommandIdempotency )
{
    Fixture    fixture;
    AdminReply reply;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, 100, 11 ), reply ) == AdminResult::Ok );
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kSuper, 100, 12 ), reply ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 2, fixture.database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
    SW_REQUIRE_TRUE( AdminStoreLogic::deleteAccount( fixture.database, kOperator, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture.database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) ); // 다른 운영자의 기록은 남는다
    SW_EXPECT_EQUAL( 1, fixture.database.countRecords( ServiceIdempotencyTestAccess::getExpiryTable().getName() ) );
}

/** @brief [AdminStoreLogicTest] 없는 계정에 지급하면 UnknownAccount 이고 아무것도 쓰지 않는다. 계정 색인이 없으면 확인할 수 없어 Unavailable 이다(감사 O-16) */
SW_TEST_CASE( AdminStoreLogicTest, AdjustToUnknownAccountIsRefused )
{
    Fixture      fixture;
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    AdminReply   reply;
    AdminCommand typo        = makeAdjust( kOperator, 100, 8 );
    typo._request._accountID = kPlayer + 1;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, typo, reply ) == AdminResult::UnknownAccount );
    AdminCommand noIndex = makeAdjust( kOperator, 100, 9 );
    noIndex._pNameIndex  = nullptr;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, noIndex, reply ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBefore );
}

/** @brief [AdminStoreLogicTest] 등급을 읽은 뒤 커밋 전에 강등된 운영자의 지급은 들어가지 않는다 — 등급 읽기가 커밋 조건이라 다시 읽고 Forbidden 이다(감사 "다음 할 일" 5 번) */
SW_TEST_CASE( AdminStoreLogicTest, DemotionBetweenReadAndCommitRefusesTheCommand )
{
    Fixture reference;
    setRole( reference.database, kOperator, AdminRole::Viewer ); // 강등만 들어간 저장소 — 지급은 남지 않아야 한다
    Fixture                fixture;
    AdminReply             reply;
    InterleavingConnection connection( fixture.database, kOperator );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( connection, makeAdjust( kOperator, 100, 9 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( getGoldOf( fixture.database ), getGoldOf( reference.database ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kOperator ) );
}

/** @brief [AdminStoreLogicTest] 라이브 운영 쓰기의 등급 가드는 쓰는 일 안에서 등급을 읽어 커밋 조건으로 건다 — 읽기와 커밋 사이에 강등되면 커밋이 충돌하고, 실행기의 다음 시도가 강등된 등급을 읽어 Forbidden 이다(감사 "다음 할 일" 5 번) */
SW_TEST_CASE( AdminStoreLogicTest, OperatorWriteFailsWhenDemotedBeforeCommit )
{
    Fixture             fixture;
    ServiceAuditedWrite write;
    write._pGuard = AdminStoreLogic::makeRoleGuard( kOperator, AdminRole::Operator );
    write._change.put( AdminStoreLogic::getRoleTable(), "spring.sale", AdminRoleRecord{ AdminRole::Viewer, {} } ); // 가드 판정만 본다 — 어느 표의 값이든 같다
    write._auditEntry._instigator = ServiceAuditLog::makeOperatorInstigator( kOperator );
    write._auditEntry._action     = "liveops.event.put";
    write._auditEntry._subject    = "liveops/spring.sale";
    write._auditEntry._memo       = "ticket-1";
    write._auditEntry._time       = kNow;

    InterleavingConnection   interleaving( fixture.database, kOperator );
    ServiceReadSetConnection readSet( interleaving ); // 저장소 입구(`ServiceStoreJob::execute`)가 거는 것과 같은 포장
    SW_EXPECT_TRUE( write.commit( readSet ) == ServiceAuditedWriteResult::Forbidden );
    SW_EXPECT_TRUE( write.commit( fixture.database ) == ServiceAuditedWriteResult::Forbidden );
    ServiceRecord record;
    SW_EXPECT_TRUE( fixture.database.readRecord( AdminStoreLogic::getRoleTable(), "spring.sale", record ) == ServiceStoreResult::NotFound );
}

/**
 * @brief [AdminStoreLogicTest] 등급의 지급 상한은 시도마다 다시 읽은 등급으로 본다 — 읽은 뒤 커밋 전에 Super 에서 Operator 로 내려가면 Operator 상한을 넘는 지급은 Forbidden 이다
 * @details 변이: 상한을 시도 밖에서 처음 읽은 등급으로 보면 강등된 Super 의 큰 지급이 들어간다.
 */
SW_TEST_CASE( AdminStoreLogicTest, DemotedSuperIsHeldToTheOperatorLimit )
{
    Fixture                fixture;
    AdminReply             reply;
    InterleavingConnection connection( fixture.database, kSuper, AdminRole::Operator );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( connection, makeAdjust( kSuper, RoleLimit::kOperatorMaxGrant + 1, 11 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( int64( 0 ), getGoldOf( fixture.database ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kSuper ) );

    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, RoleLimit::kOperatorMaxGrant, 12 ), reply ) == AdminResult::Ok ); // 상한까지는 된다
    SW_EXPECT_EQUAL( RoleLimit::kOperatorMaxGrant, getGoldOf( fixture.database ) );
}

/**
 * @brief [AdminStoreLogicTest] Super 는 다른 Super 를 강등할 수 있고 자기 등급은 바꾸지 못한다(Forbidden, 거절 감사 줄). 그래서 마지막 Super 는 남는다
 * @details 변이: 자기 등급 거절이 감사 줄 없이 나가던 때는 거절 감사 수가 0 이었다.
 */
SW_TEST_CASE( AdminStoreLogicTest, SuperDemotesAnotherSuperButNeverItself )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( AdminStoreLogic::seedRole( fixture.database, kSecondSuper, AdminRole::Super, kNow ) == AdminResult::Ok );
    AdminReply reply;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeSetRole( kSuper, kSecondSuper, AdminRole::Operator, 21 ), reply ) == AdminResult::Ok );
    SW_EXPECT_TRUE( getRoleOf( fixture.database, kSecondSuper ) == AdminRole::Operator );
    SW_EXPECT_EQUAL( 0, test::AdminTestAudit::countDenied( fixture.database, kSuper ) );

    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeSetRole( kSuper, kSuper, AdminRole::Operator, 22 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( getRoleOf( fixture.database, kSuper ) == AdminRole::Super );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kSuper ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeSetRole( kSecondSuper, kSuper, AdminRole::None, 23 ), reply ).hasError( OnlineError::kForbidden ) ); // 강등된 쪽은 SetRole 을 내지 못한다
    SW_EXPECT_TRUE( getRoleOf( fixture.database, kSuper ) == AdminRole::Super );
}

/**
 * @brief [AdminStoreLogicTest] 두 Super 가 서로를 함께 강등하면 둘 다 들어가지 않는다 — 뒤에 커밋하는 쪽은 자기 강등을 다시 읽고 Forbidden 이라 Super 하나가 남는다
 * @details 앞 커밋(상대가 나를 Operator 로)을 끼워 넣은 연결로 뒤 커밋을 본다. 변이: 시도마다 내 등급을 다시 읽지 않으면 두 강등이 모두 들어가 Super 가 0 이 된다.
 */
SW_TEST_CASE( AdminStoreLogicTest, MutualSuperDemotionLeavesOneSuper )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( AdminStoreLogic::seedRole( fixture.database, kSecondSuper, AdminRole::Super, kNow ) == AdminResult::Ok );
    AdminReply             reply;
    InterleavingConnection connection( fixture.database, kSuper, AdminRole::Operator );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( connection, makeSetRole( kSuper, kSecondSuper, AdminRole::Operator, 24 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( getRoleOf( fixture.database, kSecondSuper ) == AdminRole::Super );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kSuper ) );
}

/**
 * @brief [AdminStoreLogicTest] 운영자는 자기 계정에 지급하지 못한다(Forbidden, 거절 감사 줄, 잔액 그대로). 같은 운영자의 다른 계정 지급은 된다
 * @details 변이: 자기 지급을 보지 않던 때는 Operator 가 상한까지 자기 계정에 재화를 찍었다.
 */
SW_TEST_CASE( AdminStoreLogicTest, OperatorCannotGrantToItself )
{
    Fixture      fixture;
    AdminReply   reply;
    AdminCommand selfGrant        = makeAdjust( kOperator, 100, 25 );
    selfGrant._request._accountID = kOperator;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, selfGrant, reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( int64( 0 ), getGoldOf( fixture.database, kOperator ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kOperator ) );

    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeAdjust( kOperator, 100, 26 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), getGoldOf( fixture.database ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture.database, kOperator ) );
}

/** @brief [AdminStoreLogicTest] 설정이 영구 정지를 Operator 에게 열어도 상한이 있는 등급은 영구 정지를 걸지 못한다(저장할 값으로 상한을 본다). 제재 등급이 Support 미만이면 상한이 갖춰지지 않은 것이다 */
SW_TEST_CASE( AdminStoreLogicTest, PermanentBanIsHeldToTheRoleCap )
{
    Fixture      fixture;
    AdminReply   reply;
    AdminCommand command                    = makeAdjust( kOperator, 0, 31 );
    command._method                         = AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>();
    command._request._sanctionType          = ServiceSanctionType::Ban;
    command._request._until                 = UnixMilliseconds{ 1 };
    command._roleLimit._sanctionRole[ServiceSanctionType::Ban]      = AdminRole::Operator;
    command._roleLimit._sanctionRole[ServiceSanctionType::MatchBan] = AdminRole::Support;
    SW_EXPECT_TRUE( command._roleLimit.isSet() );
    SW_EXPECT_TRUE( command._roleLimit.getMaxSanction( AdminRole::Support, ServiceSanctionType::MatchBan ) == Duration::fromDays( 1 ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, command, reply ).hasError( OnlineError::kForbidden ) );

    command._roleLimit._sanctionRole[ServiceSanctionType::ChatMute] = AdminRole::Viewer;
    SW_EXPECT_FALSE( command._roleLimit.isSet() );
}

/** @brief [AdminStoreLogicTest] 채널 운영자 지정은 Super 만 하고, 범위 제재는 GM 등급 상한 안에서만 걸린다. 위 등급이 건 긴 제재는 낮은 등급이 덮지 못한다 */
SW_TEST_CASE( AdminStoreLogicTest, ChannelOperatorNeedsSuperAndScopedSanctionKeepsCap )
{
    Fixture      fixture;
    AdminReply   reply;
    AdminCommand assign              = makeAdjust( kOperator, 0, 61 );
    assign._method                   = AdminProtocol::Table::getIDOf<AdminSetChannelOperatorMethod>();
    assign._request._channelNumber   = 1;
    assign._request._bAssign         = SW_TRUE;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, assign, reply ).hasError( OnlineError::kForbidden ) );

    ServiceChannelOperatorRecord record;
    uint64                       version = 0;
    SW_EXPECT_TRUE( ServiceSanctionStore::readOperator( fixture.database, assign._request._accountID, record, version ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( record._listChannel.empty() );

    assign._adminID         = kSuper;
    assign._keyLow          = 62;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, assign, reply ) == AdminResult::Ok );
    SW_EXPECT_TRUE( ServiceSanctionStore::readOperator( fixture.database, assign._request._accountID, record, version ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), record._listChannel.size() );
    // 맡는 채널 수는 채널 설정과 함께 는다 — 옛 상한 16 을 넘어도 모두 맡는다
    constexpr uint32 kChannelCount = 40;
    for ( uint32 number = 2; number <= kChannelCount; ++number )
    {
        assign._keyLow                 = 1000 + number;
        assign._request._channelNumber = number;
        SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, assign, reply ) == AdminResult::Ok );
    }
    SW_EXPECT_TRUE( ServiceSanctionStore::readOperator( fixture.database, assign._request._accountID, record, version ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t{ kChannelCount }, record._listChannel.size() );

    // 범위 제재 — Operator 상한(픽스처) 안은 되고, Super 가 건 더 긴 제재는 Operator 가 못 줄인다
    AdminCommand ban              = makeAdjust( kSuper, 0, 63 );
    ban._method                   = AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>();
    ban._request._sanctionScope   = "channel.1";
    ban._request._scopedType      = ServiceScopedSanctionType::EntryBan;
    ban._request._until           = kNow + Duration::fromDays( 3650 );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, ban, reply ) == AdminResult::Ok );
    AdminCommand lift          = ban;
    lift._adminID              = kOperator;
    lift._keyLow               = 64;
    lift._request._until       = UnixMilliseconds{ 0 };
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, lift, reply ).hasError( OnlineError::kForbidden ) );
    AdminCommand bad               = ban;
    bad._keyLow                    = 65;
    bad._request._sanctionScope    = "world";
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, bad, reply ).hasError( OnlineError::kInvalidRequest ) );
}

/**
 * @brief [AdminStoreLogicTest] 롤백은 분개를 거꾸로 적고 원 분개를 남긴다. 같은 쪽을 다시 적용하거나 다른 운영자가 겹쳐 돌려도 두 번 되돌리지 않는다
 * @details 변이: 되돌림 키를 운영자 · 요청마다 다르게 만들면 잔액이 음수 요청이 되거나 두 번 빠진다.
 */
SW_TEST_CASE( AdminStoreLogicTest, RollbackRevertsOnce )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( AdminStoreLogic::seedRole( fixture.database, kSecondSuper, AdminRole::Super, kNow ) == AdminResult::Ok );
    adjustAt( fixture.database, 100, 40, 0 );
    adjustAt( fixture.database, -30, 41, 1 );

    AdminReply preview;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), 42 ), preview ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( preview._listRollback.size() ) );
    SW_EXPECT_TRUE( preview._listRollback[0]._status == AdminRollbackStatus::Ready );
    SW_EXPECT_TRUE( preview._listRollback[1]._status == AdminRollbackStatus::Ready );
    SW_EXPECT_EQUAL( int64( 70 ), getGoldOf( fixture.database ) );

    AdminReply applied;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>(), 43, preview._previewDigest ), applied ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), getGoldOf( fixture.database ) );
    LedgerJournalEntry original;
    SW_EXPECT_TRUE( LedgerStore::findJournal( fixture.database, preview._listRollback[0]._journalKey, original ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( LedgerStore::findJournal( fixture.database, LedgerStore::makeRevertKey( original._journalKey ), original ) == ServiceStoreResult::Ok );

    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    AdminReply   again;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kSecondSuper, AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>(), 44, preview._previewDigest ), again ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( again._listRollback.size() ) );
    SW_EXPECT_TRUE( again._listRollback[0]._status == AdminRollbackStatus::AlreadyReverted );
    SW_EXPECT_TRUE( again._listRollback[1]._status == AdminRollbackStatus::AlreadyReverted );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashAfterFirst );
}

/** @brief [AdminStoreLogicTest] 롤백 등급 아래(Operator)이거나 설정이 비면 Forbidden 이고 원장은 그대로다 */
SW_TEST_CASE( AdminStoreLogicTest, RollbackNeedsTheConfiguredRole )
{
    Fixture fixture;
    adjustAt( fixture.database, 100, 45, 0 );
    AdminReply reply;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kOperator, AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), 46 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kOperator, AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>(), 47 ), reply ).hasError( OnlineError::kForbidden ) );
    AdminCommand unset             = makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), 48 );
    unset._roleLimit._rollbackRole = AdminRole::None;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, unset, reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( int64( 100 ), getGoldOf( fixture.database ) );
}

/** @brief [AdminStoreLogicTest] 콘텐츠 내리기는 설정한 등급부터 되고, 올린 계정에 감사 줄 하나를 남기며, 같은 멱등 키로는 한 번만 한다 */
SW_TEST_CASE( AdminStoreLogicTest, TakeDownContentIsAuditedOnce )
{
    Fixture                     fixture;
    const FakeContentModeration moderation{};
    AdminReply                  reply;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kOperator, moderation, 70 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( 1, countTakeDownAudit( fixture.database ) );
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kOperator, moderation, 70 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( SW_TRUE, reply._bReplayed );
    SW_EXPECT_EQUAL( 1, moderation._callCount );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashAfterFirst );
}

/** @brief [AdminStoreLogicTest] 콘텐츠 내리기: 등급이 모자라거나 설정이 비면 Forbidden 이고 콘텐츠 키트를 부르지 않는다 */
SW_TEST_CASE( AdminStoreLogicTest, TakeDownContentNeedsTheConfiguredRole )
{
    Fixture               fixture;
    FakeContentModeration moderation;
    AdminReply            reply;
    setRole( fixture.database, kViewer, AdminRole::Support );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kViewer, moderation, 71 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kPlayer, moderation, 72 ), reply ).hasError( OnlineError::kForbidden ) );
    AdminCommand unset                    = makeTakeDown( kSuper, moderation, 73 );
    unset._roleLimit._contentTakeDownRole = AdminRole::None;
    SW_EXPECT_FALSE( unset._roleLimit.isSet() );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, unset, reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 0, moderation._callCount );

    AdminCommand allowed                    = makeTakeDown( kViewer, moderation, 74 ); // 등급은 데이터다. 설정을 Support 로 낮추면 된다
    allowed._roleLimit._contentTakeDownRole = AdminRole::Support;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, allowed, reply ) == AdminResult::Ok );
}

/** @brief [AdminStoreLogicTest] 콘텐츠 내리기: 없는 콘텐츠는 NotFound, 빈 키 · 틀린 키 · 빈 메모는 InvalidRequest, 콘텐츠 키트가 없으면 Unavailable 이고 감사 줄이 없다 */
SW_TEST_CASE( AdminStoreLogicTest, TakeDownContentRefusals )
{
    Fixture               fixture;
    FakeContentModeration moderation;
    AdminReply            reply;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kOperator, moderation, 75, "voxel_island/9/9" ), reply ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kOperator, moderation, 76, "" ), reply ).hasError( OnlineError::kInvalidRequest ) );
    moderation._missResult = ServiceStoreResult::Invalid;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeTakeDown( kOperator, moderation, 77, "broken" ), reply ).hasError( OnlineError::kInvalidRequest ) );
    AdminCommand noMemo   = makeTakeDown( kOperator, moderation, 78 );
    noMemo._request._memo = "";
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, noMemo, reply ).hasError( OnlineError::kInvalidRequest ) );
    AdminCommand noKit        = makeTakeDown( kOperator, moderation, 79 );
    noKit._pContentModeration = nullptr;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, noKit, reply ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 0, countTakeDownAudit( fixture.database ) );
}

/** @brief [AdminStoreLogicTest] 미리 본 뒤 대상이 늘면 적용하지 않는다(PreviewChanged) */
SW_TEST_CASE( AdminStoreLogicTest, RollbackRefusesAStalePreview )
{
    Fixture fixture;
    adjustAt( fixture.database, 100, 49, 0 );
    AdminReply preview;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), 50 ), preview ) == AdminResult::Ok );
    adjustAt( fixture.database, 5, 51, 1 );
    AdminReply reply;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>(), 52, preview._previewDigest ), reply ) == AdminResult::PreviewChanged );
    SW_EXPECT_EQUAL( int64( 105 ), getGoldOf( fixture.database ) );
}

/** @brief [AdminStoreLogicTest] 이미 쓴 재화는 빚을 만들어 되돌리지 않는다. 그 분개만 InsufficientFunds 로 남는다 */
SW_TEST_CASE( AdminStoreLogicTest, RollbackNeverCreatesDebt )
{
    Fixture fixture;
    adjustAt( fixture.database, 100, 53, 0 );
    adjustAt( fixture.database, -80, 54, 1 );
    AdminCommand previewCommand  = makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), 55 );
    previewCommand._request._end = kNow + Duration::fromSeconds( 1 ); // 지급만 고른다(회수는 끝 시각이라 빠진다)
    AdminReply preview;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, previewCommand, preview ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( preview._listRollback.size() ) );
    SW_EXPECT_TRUE( preview._listRollback[0]._status == AdminRollbackStatus::InsufficientFunds );

    AdminCommand applyCommand  = makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>(), 56, preview._previewDigest );
    applyCommand._request._end = previewCommand._request._end;
    AdminReply applied;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, applyCommand, applied ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( applied._listRollback.size() ) );
    SW_EXPECT_TRUE( applied._listRollback[0]._status == AdminRollbackStatus::InsufficientFunds );
    SW_EXPECT_EQUAL( int64( 20 ), getGoldOf( fixture.database ) );
}

/** @brief [AdminStoreLogicTest] 맡김 다리와 롤백이 적은 분개, 작업장 분개는 거꾸로 적지 않는다 */
SW_TEST_CASE( AdminStoreLogicTest, EscrowAndRollbackJournalsAreNotReversible )
{
    LedgerJournalEntry entry;
    SW_EXPECT_TRUE( LedgerStore::findRevertBlock( entry ) == LedgerRevertBlockReason::None );
    LedgerPosting& posting = entry._listPosting.emplace_back();
    posting._to._type      = LedgerHolderType::Escrow;
    SW_EXPECT_TRUE( LedgerStore::findRevertBlock( entry ) == LedgerRevertBlockReason::Escrow );
    entry._reason = LedgerStore::kRevertReason;
    SW_EXPECT_TRUE( LedgerStore::findRevertBlock( entry ) == LedgerRevertBlockReason::Rollback );
    LedgerJournalEntry workshop; // 강화 값만 돌려주면 올린 단계가 공짜로 남는다
    workshop._reason = "item.enhance";
    SW_EXPECT_TRUE( LedgerStore::findRevertBlock( workshop ) == LedgerRevertBlockReason::ItemInstance );
}

/** @brief [AdminStoreLogicTest] 막힌 분개는 미리 보기 · 적용 모두 Blocked 와 원장의 까닭을 싣고 원장은 그대로다 */
SW_TEST_CASE( AdminStoreLogicTest, BlockedRollbackCarriesTheLedgerReason )
{
    Fixture fixture;
    adjustAt( fixture.database, 100, 57, 0 );
    LedgerTransferRequest escrow = LedgerTransferRequest::makeWithoutPolicy();
    escrow._journalKey           = "test/escrow/1";
    escrow._reason               = "test.escrow";
    escrow._time                 = kNow + Duration::fromSeconds( 2 );
    escrow.addPosting( LedgerHolder::makeAccount( kPlayer ), LedgerHolder::makeEscrow( "mail", "tok1" ), LedgerAssetID::parseOrEmpty( "cur.gold" ), 40 );
    LedgerTransferResult moved;
    SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture.database, escrow, moved ) == LedgerResult::Ok );

    AdminCommand command    = makeRollback( kSuper, AdminProtocol::Table::getIDOf<AdminPreviewRollbackMethod>(), 58 );
    command._request._start = kNow + Duration::fromSeconds( 1 ); // 맡김만 고른다
    AdminReply preview;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, command, preview ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( preview._listRollback.size() ) );
    SW_EXPECT_TRUE( preview._listRollback[0]._status == AdminRollbackStatus::Blocked );
    SW_EXPECT_TRUE( preview._listRollback[0]._blockReason == LedgerRevertBlockReason::Escrow );

    command._method                 = AdminProtocol::Table::getIDOf<AdminApplyRollbackMethod>();
    command._keyLow                 = 59;
    command._request._previewDigest = preview._previewDigest;
    AdminReply applied;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, command, applied ) == AdminResult::Ok );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( applied._listRollback.size() ) );
    SW_EXPECT_TRUE( applied._listRollback[0]._status == AdminRollbackStatus::Blocked );
    SW_EXPECT_TRUE( applied._listRollback[0]._blockReason == LedgerRevertBlockReason::Escrow );
    SW_EXPECT_EQUAL( int64( 60 ), getGoldOf( fixture.database ) );
}

/** @brief [AdminStoreLogicTest] GM 장비 지급은 개체를 발행한다. 새 난수를 뽑은 재전송은 같은 답이고 개체가 늘지 않는다 */
SW_TEST_CASE( AdminStoreLogicTest, EquipmentGrantIssuesInstancesOnce )
{
    Fixture    fixture;
    AdminReply reply;
    SW_REQUIRE_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kOperator, RoleLimit::kOperatorMaxEquipment, 70, 5 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( static_cast<int32>( RoleLimit::kOperatorMaxEquipment ), test::LedgerTestUtil::countAccountItems( fixture.database, kPlayer ) );
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kOperator, RoleLimit::kOperatorMaxEquipment, 70, 6 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( hashAfterFirst, MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ) );
}

/** @brief [AdminStoreLogicTest] 장비 지급의 거절: 권한 없는 등급 · 등급의 장비 상한을 넘는 수량은 Forbidden, 난수 없는 명령은 InvalidRequest 이고 개체가 생기지 않는다 */
SW_TEST_CASE( AdminStoreLogicTest, EquipmentGrantRefusals )
{
    Fixture    fixture;
    AdminReply reply;
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kViewer, 1, 71, 5 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kOperator, RoleLimit::kOperatorMaxEquipment + 1, 72, 5 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kSuper, RoleLimit::kSuperMaxEquipment + 1, 73, 5 ), reply ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kOperator, 1, 74, 0 ), reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( 0, test::LedgerTestUtil::countAccountItems( fixture.database, kPlayer ) );
    SW_EXPECT_TRUE( AdminStoreLogic::execute( fixture.database, makeEquipmentGrant( kSuper, RoleLimit::kSuperMaxEquipment, 75, 5 ), reply ) == AdminResult::Ok );
    SW_EXPECT_EQUAL( static_cast<int32>( RoleLimit::kSuperMaxEquipment ), test::LedgerTestUtil::countAccountItems( fixture.database, kPlayer ) );
}

SW_TEST_FILE_END()
