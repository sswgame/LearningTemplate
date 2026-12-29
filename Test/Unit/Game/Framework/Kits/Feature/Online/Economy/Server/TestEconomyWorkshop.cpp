// EconomyWorkshopTest — 장비 작업장 저장 규칙(메모리 저장소): 강화 · 진화 · 마모 · 수리를 서버가 판정하고, 같은 멱등 키의 재시도는 다시 굴리지도 값을 두 번 내지도 않으며,
// 남의 장비 · 없는 장비 · 범위 밖 값 · 다른 요청에 쓴 키는 아무것도 바꾸지 않는다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyWorkshopJob.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotencyTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestEconomyWorkshop )

using namespace sw;

namespace
{
    constexpr uint64           kSmith    = 42;
    constexpr uint64           kStranger = 43;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    constexpr const utf8* kCap   = "item.cap-0000000000000001";
    constexpr const utf8* kGlass = "item.glass-0000000000000002";
    constexpr const utf8* kCoin  = "item.coin-0000000000000003";

    constexpr const utf8* kItemXML = R"(<ItemCatalog>
  <Item id="cap" slot="Head" enhance="Sure" durability="40" transferLimit="3">
    <Evolve to="cap_elite" level="1" material="shard" materialCount="2" revertible="true"/>
  </Item>
  <Item id="cap_elite" slot="Head" enhance="Sure" durability="60" transferLimit="1"/>
  <Item id="glass" slot="Head" sockets="Gem" enhance="Glass"/>
  <Item id="coin" slot="Head" enhance="Half"/>
  <Item id="gem" socketType="Gem"/>
  <Item id="shard" maxStack="20"/>
  <EnhanceTable id="Sure"><Level success="1" gold="10"><Material item="shard" count="1"/></Level></EnhanceTable>
  <EnhanceTable id="Glass"><Level success="0" fail="Destroy"/></EnhanceTable>
  <EnhanceTable id="Half"><Level success="0.5" gold="1"/></EnhanceTable>
</ItemCatalog>)";

    /** @brief 작업장 하나와 장비 · 골드 100 · 조각 3 을 가진 kSmith 입니다. */
    struct WorkshopFixture
    {
        MemoryServiceDatabase   _database;
        CurrencyCatalog         _currencies;
        ItemCatalog             _items;
        EconomyWorkshopSettings _policy;
        EconomyWorkshopReply    _reply;

        WorkshopFixture()
        {
            SW_EXPECT_TRUE( _currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gold"/></CurrencyCatalog>)", "test" ) );
            SW_EXPECT_TRUE( _items.loadFromDetachedText( kItemXML, "test" ) );
            _policy._currency         = "cur.gold";
            _policy._repairPrice      = 1;
            _policy._maxWearPerReport = 20.0f;
            test::LedgerTestUtil::grant( _database, test::OpenLedgerPolicy::get(), kSmith, "cur.gold", 100, "test/grant/gold" );
            test::LedgerTestUtil::grant( _database, test::OpenLedgerPolicy::get(), kSmith, "item.shard", 3, "test/grant/shard" );
        }

        void mint( string_view assetID, const LedgerItemState& state, uint64 accountID = kSmith )
        {
            string journalKey = "test/mint/";
            journalKey += string( assetID );
            test::LedgerTestUtil::mintItem( _database, accountID, assetID, state, journalKey );
        }

        static LedgerItemState makeState( float32 durability )
        {
            LedgerItemState state;
            state._durability = durability;
            return state;
        }

        static EconomyWorkshopJob makeInput( EconomyWorkshopAction action, string_view assetID, uint64 keyLow, uint64 roll = 1 )
        {
            EconomyWorkshopJob input;
            input._request._assetID = LedgerAssetID::parseOrEmpty( assetID );
            input._request._action    = action;
            input._idempotencyKey   = NetIdempotencyKey{ 7, keyLow };
            input._journalKey       = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kSmith ), 7, keyLow );
            input._accountID        = kSmith;
            input._now              = kNow;
            input._randomRoll       = roll;
            input._bRandomReady     = SW_TRUE;
            return input;
        }

        EconomyServiceResult run( EconomyWorkshopJob input )
        {
            input._pItemCatalog = &_items;
            return input.execute( _database, _currencies, _policy, _reply );
        }

        EconomyServiceResult wear( string_view assetID, float32 amount, uint64 keyLow )
        {
            EconomyWorkshopJob input = makeInput( EconomyWorkshopAction::Wear, assetID, keyLow );
            input._request._wear       = amount;
            return run( input );
        }

        EconomyServiceResult evolve( string_view assetID, string_view targetID, uint64 keyLow, uint64 roll = 1 )
        {
            EconomyWorkshopJob input = makeInput( EconomyWorkshopAction::Evolve, assetID, keyLow, roll );
            input._request._targetID   = LedgerAssetID::parseOrEmpty( targetID );
            return run( input );
        }

        int64 getBalanceOf( string_view assetID ) { return test::LedgerTestUtil::readAccountBalance( _database, kSmith, assetID ); }

        LedgerItemState readState( string_view assetID )
        {
            LedgerItemState state;
            SW_EXPECT_TRUE( LedgerStore::readItem( _database, LedgerAssetID::parseOrEmpty( assetID ), state ) == ServiceStoreResult::Ok );
            return state;
        }
    };
} // namespace

/** @brief [EconomyWorkshopTest] 강화는 값 · 재료를 한 번 내고 단계를 올린다. 같은 키의 재시도는 저장된 답이고, 표의 끝에서는 거절한다 */
SW_TEST_CASE( EconomyWorkshopTest, EnhanceChargesOnce )
{
    WorkshopFixture fixture;
    fixture.mint( kCap, WorkshopFixture::makeState( 40.0f ) );
    SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCap, 1 ) ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture._reply._enhance == EnhanceResult::Success );
    SW_EXPECT_EQUAL( int32( 1 ), fixture._reply._item._state._enhanceLevel );
    SW_EXPECT_EQUAL( int32( 1 ), fixture.readState( kCap )._enhanceLevel );
    SW_EXPECT_EQUAL( int64( 90 ), fixture.getBalanceOf( "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 2 ), fixture.getBalanceOf( "item.shard" ) );

    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCap, 1, 99 ) ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture._reply._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( int32( 1 ), fixture._reply._item._state._enhanceLevel );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCap, 2 ) ) == EconomyResult::ActionNotAllowed );
    SW_EXPECT_EQUAL( hashAfterFirst, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
}

/**
 * @brief [EconomyWorkshopTest] 진 강화를 같은 키로 다시 보내도 다시 굴리지 않는다
 * @details 변이: 멱등 기록을 보기 전에 굴리면 새 난수가 오는 재시도 가운데 하나가 다른 결과를 낸다(이길 때까지 다시 보내기).
 */
SW_TEST_CASE( EconomyWorkshopTest, RetryNeverRollsAgain )
{
    WorkshopFixture fixture;
    fixture.mint( kCoin, {} );
    SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCoin, 1, 1 ) ) == EconomyResult::Ok );
    const EnhanceResult first          = fixture._reply._enhance;
    const uint64        hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    for ( uint64 roll = 2; roll < 34; ++roll )
    {
        SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCoin, 1, roll ) ) == EconomyResult::Ok );
        SW_EXPECT_TRUE( fixture._reply._enhance == first );
    }
    SW_EXPECT_EQUAL( hashAfterFirst, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
    SW_EXPECT_EQUAL( int64( 99 ), fixture.getBalanceOf( "cur.gold" ) );
}

/** @brief [EconomyWorkshopTest] 위조 요청: 남의 장비와 없는 장비는 같은 답이고, 개체가 아닌 id · 모르는 일 · 규칙 밖 마모 · 빈 키 · 고를 수 없는 진화 대상은 거절하며 아무것도 바뀌지 않는다 */
SW_TEST_CASE( EconomyWorkshopTest, ForgedRequestsChangeNothing )
{
    WorkshopFixture fixture;
    fixture.mint( kCap, WorkshopFixture::makeState( 40.0f ) );
    fixture.mint( kGlass, {}, kStranger );
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );

    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kGlass, 1 ) ) == EconomyResult::ItemNotOwned );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, "item.cap-00000000000000ff", 2 ) ) == EconomyResult::ItemNotOwned );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, "item.cap", 3 ) ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, "cur.gold", 4 ) ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Count, kCap, 5 ) ).hasError( OnlineError::kInvalidRequest ) );
    EconomyWorkshopJob noKey = WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCap, 6 );
    noKey._idempotencyKey      = NetIdempotencyKey{};
    SW_EXPECT_TRUE( fixture.run( noKey ).hasError( OnlineError::kInvalidRequest ) );

    for ( const float32 wear : { 0.0f, -5.0f, 20.5f, std::numeric_limits<float32>::infinity(), std::numeric_limits<float32>::quiet_NaN() } )
    {
        SW_EXPECT_TRUE( fixture.wear( kCap, wear, 7 ).hasError( OnlineError::kInvalidRequest ) );
    }
    SW_EXPECT_TRUE( fixture.evolve( kCap, "item.glass", 8 ) == EconomyResult::ActionNotAllowed );     // 분기가 없는 대상
    SW_EXPECT_TRUE( fixture.evolve( kCap, "item.cap_elite", 9 ) == EconomyResult::ActionNotAllowed ); // 서버가 아는 강화 단계가 모자라다
    SW_EXPECT_TRUE( fixture.evolve( kCap, "cur.gold", 10 ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Devolve, kCap, 11 ) ) == EconomyResult::ActionNotAllowed );
    EconomyWorkshopJob noRandom = WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kCap, 12 );
    noRandom._bRandomReady        = SW_FALSE;
    SW_EXPECT_TRUE( fixture.run( noRandom ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
}

/** @brief [EconomyWorkshopTest] 끝난 요청의 키를 다른 내용에 다시 쓰면 거절한다 — 앞 답을 돌려주지도 새 일을 하지도 않는다 */
SW_TEST_CASE( EconomyWorkshopTest, KeyReusedForAnotherRequestIsRefused )
{
    WorkshopFixture fixture;
    fixture.mint( kCap, WorkshopFixture::makeState( 40.0f ) );
    SW_REQUIRE_TRUE( fixture.wear( kCap, 5.0f, 1 ) == EconomyResult::Ok );
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_EXPECT_TRUE( fixture.wear( kCap, 6.0f, 1 ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Repair, kCap, 1 ) ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture._reply._item._assetID.isEmpty() );
    SW_EXPECT_EQUAL( hashAfterFirst, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
}

/** @brief [EconomyWorkshopTest] 마모는 내구도를 줄이기만 하고 0 에서 멈춘다. 수리는 모자란 만큼 값을 받고, 온전하거나 닳지 않는 장비 · 모자란 골드는 거절한다 */
SW_TEST_CASE( EconomyWorkshopTest, WearLowersAndRepairIsPaid )
{
    WorkshopFixture fixture;
    fixture.mint( kCap, WorkshopFixture::makeState( 40.0f ) );
    fixture.mint( kGlass, {} );
    SW_REQUIRE_TRUE( fixture.wear( kCap, 15.5f, 1 ) == EconomyResult::Ok );
    SW_EXPECT_NEAR( 24.5f, fixture.readState( kCap )._durability, 1.0e-6f );
    SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Repair, kCap, 2 ) ) == EconomyResult::Ok );
    SW_EXPECT_NEAR( 40.0f, fixture.readState( kCap )._durability, 1.0e-6f );
    SW_EXPECT_EQUAL( int64( 84 ), fixture.getBalanceOf( "cur.gold" ) ); // 15.5 를 올림해 16
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Repair, kCap, 3 ) ) == EconomyResult::ActionNotAllowed );
    SW_EXPECT_TRUE( fixture.wear( kGlass, 1.0f, 4 ) == EconomyResult::ActionNotAllowed );

    for ( uint64 report = 0; report < 3; ++report )
    {
        SW_REQUIRE_TRUE( fixture.wear( kCap, 20.0f, 10 + report ) == EconomyResult::Ok );
    }
    SW_EXPECT_NEAR( 0.0f, fixture.readState( kCap )._durability, 1.0e-6f );
    test::LedgerTestUtil::spend( fixture._database, kSmith, "cur.gold", 45, "test/spend/gold" ); // 39 남는다 — 수리는 40
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Repair, kCap, 20 ) ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
}

/** @brief [EconomyWorkshopTest] 부서진 장비는 소각되고 끼운 것은 돌아온다. 재시도는 같은 답이고 새 키로는 더 할 장비가 없다 */
SW_TEST_CASE( EconomyWorkshopTest, DestroyedItemIsBurnedOnce )
{
    WorkshopFixture             fixture;
    LedgerItemState state;
    state._socketedList = { LedgerAssetID::parseOrEmpty( "item.gem" ) };
    fixture.mint( kGlass, state );
    SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kGlass, 1 ) ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture._reply._enhance == EnhanceResult::Destroyed );
    SW_EXPECT_TRUE( fixture._reply._item._assetID.isEmpty() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kGlass ) );
    SW_EXPECT_EQUAL( int64( 1 ), fixture.getBalanceOf( "item.gem" ) );
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kGlass, 1, 9 ) ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture._reply._enhance == EnhanceResult::Destroyed );
    SW_EXPECT_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Enhance, kGlass, 2 ) ) == EconomyResult::ItemNotOwned );
    SW_EXPECT_EQUAL( hashAfterFirst, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
}

/**
 * @brief [EconomyWorkshopTest] 진화 · 되돌리기는 옛 개체를 소각하고 상태를 이어받은 새 개체 하나를 낸다. 귀속과 남은 이전 횟수는 더 좁은 쪽이 남고 재료는 돌아오지 않는다. 처음 개체의 id 로 언제나 지금 개체를 찾는다(환불 회수)
 * @details 변이: 새 정의의 이전 횟수로 다시 채우면 진화와 되돌리기를 오가며 거래 제한을 씻는다.
 */
SW_TEST_CASE( EconomyWorkshopTest, EvolutionKeepsTheNarrowerTransferRule )
{
    WorkshopFixture             fixture;
    LedgerItemState state = WorkshopFixture::makeState( 12.0f );
    state._enhanceLevel   = 1;
    state._transferLeft   = 3;
    state._bBound         = SW_TRUE;
    fixture.mint( kCap, state );
    SW_REQUIRE_TRUE( fixture.evolve( kCap, "item.cap_elite", 1, 5 ) == EconomyResult::Ok );
    const string evolvedID = fixture._reply._item._assetID.getText();
    SW_EXPECT_EQUAL( string( "item.cap_elite" ), fixture._reply._item._assetID.getDefinitionID().getText() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kCap ) );
    SW_EXPECT_EQUAL( int64( 1 ), fixture.getBalanceOf( evolvedID ) );
    SW_EXPECT_EQUAL( int64( 1 ), fixture.getBalanceOf( "item.shard" ) );
    const LedgerItemState evolved = fixture.readState( evolvedID );
    SW_EXPECT_EQUAL( int32( 1 ), evolved._enhanceLevel );
    SW_EXPECT_EQUAL( int32( 1 ), evolved._transferLeft );
    SW_EXPECT_TRUE( evolved._bBound == SW_TRUE );
    SW_EXPECT_NEAR( 60.0f, evolved._durability, 1.0e-6f );
    const LedgerAssetID cap = LedgerAssetID::parseOrEmpty( kCap );
    LedgerItemTrace     trace;
    SW_REQUIRE_TRUE( LedgerStore::readItemTrace( fixture._database, cap, trace ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( evolvedID, trace._currentID.getText() );
    SW_EXPECT_TRUE( trace._bModified == SW_TRUE );

    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_REQUIRE_TRUE( fixture.evolve( kCap, "item.cap_elite", 1, 6 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( evolvedID, fixture._reply._item._assetID.getText() ); // 재시도의 새 난수로 둘째 개체를 내지 않는다
    SW_EXPECT_EQUAL( hashAfterFirst, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );

    SW_REQUIRE_TRUE( fixture.run( WorkshopFixture::makeInput( EconomyWorkshopAction::Devolve, evolvedID, 2, 7 ) ) == EconomyResult::Ok );
    const string          revertedID = fixture._reply._item._assetID.getText();
    const LedgerItemState reverted   = fixture.readState( revertedID );
    SW_EXPECT_EQUAL( string( "item.cap" ), fixture._reply._item._assetID.getDefinitionID().getText() );
    SW_EXPECT_EQUAL( int32( 1 ), reverted._transferLeft );
    SW_EXPECT_TRUE( reverted._bBound == SW_TRUE );
    SW_EXPECT_TRUE( reverted._pastForms.empty() );
    SW_REQUIRE_TRUE( LedgerStore::readItemTrace( fixture._database, cap, trace ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( revertedID, trace._currentID.getText() );
    SW_EXPECT_EQUAL( int64( 1 ), fixture.getBalanceOf( "item.shard" ) );
    SW_EXPECT_EQUAL( 1, test::LedgerTestUtil::countAccountItems( fixture._database, kSmith ) );
}

/** @brief [EconomyWorkshopTest] 개체 상태 쓰기는 이전 규칙(귀속 · 남은 횟수)을 저장된 값으로 지키고, 마지막 주인이 아닌 계정과 없는 개체는 거절한다 */
SW_TEST_CASE( EconomyWorkshopTest, ItemStateWriteKeepsTransferRules )
{
    WorkshopFixture             fixture;
    LedgerItemState state;
    state._transferLeft = 2;
    state._bBound       = SW_TRUE;
    fixture.mint( kCap, state );
    LedgerItemState tampered;
    tampered._enhanceLevel = 1;
    tampered._transferLeft = LedgerItemState::kUnlimitedTransfer;
    ServiceTransaction  transaction;
    const LedgerAssetID cap = LedgerAssetID::parseOrEmpty( kCap );
    SW_EXPECT_TRUE( LedgerStore::stageItemState( fixture._database, kStranger, cap, tampered, transaction ) == ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( LedgerStore::stageItemState( fixture._database, kSmith, LedgerAssetID::parseOrEmpty( kGlass ), tampered, transaction ) == ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( transaction.isEmpty() );
    SW_REQUIRE_TRUE( LedgerStore::stageItemState( fixture._database, kSmith, cap, tampered, transaction ) == ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( fixture._database.commit( transaction ) == ServiceStoreResult::Ok );
    const LedgerItemState stored = fixture.readState( kCap );
    SW_EXPECT_EQUAL( int32( 1 ), stored._enhanceLevel );
    SW_EXPECT_EQUAL( int32( 2 ), stored._transferLeft );
    SW_EXPECT_TRUE( stored._bBound == SW_TRUE );
}

/** @brief [EconomyWorkshopTest] 설정이 없는 서버는 작업장을 열지 않는다. 탈퇴한 계정의 응답 기록은 지워진다 */
SW_TEST_CASE( EconomyWorkshopTest, ClosedWorkshopAndAccountDeletion )
{
    WorkshopFixture fixture;
    fixture.mint( kCap, WorkshopFixture::makeState( 40.0f ) );
    SW_REQUIRE_TRUE( fixture.wear( kCap, 5.0f, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
    fixture._policy = EconomyWorkshopSettings{};
    SW_EXPECT_TRUE( fixture.wear( kCap, 5.0f, 2 ) == EconomyResult::WorkshopClosed );
    SW_REQUIRE_TRUE( EconomyStoreLogic::deleteAccount( fixture._database, kSmith, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
}

SW_TEST_FILE_END()
