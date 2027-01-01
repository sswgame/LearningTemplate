// TradeLogicTest — 거래 저장과 서비스(메모리 저장소 + 원장): 초대의 바쁨 · 지연 만료, 정산은 양쪽을 한 분개로 옮기고 한 번만(응답을 잃어도), 잠금 · 정산의 잔액 확인, 실패 닫기, 닫힌 거래,
// 계정이 떠날 때, 시한 · 저장소 실패 뒤 다시 시도, 기동 복구, 알림. 상태 기계 표는 TradeStateMachineTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeLogic.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStateMachine.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStoreLogic.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Trade/Server/TradeTestPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestTradeLogic )

using namespace sw;

namespace
{
    constexpr AccountID        kAlice  = 11;
    constexpr AccountID        kBob    = 12;
    constexpr AccountID        kCarol  = 13;
    constexpr uint64           kServer = 1;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    /** @brief `cur.gem` 만 이전 불가인 정책입니다(유료 재화). 거래 접두어(`cur.`)는 허용한다. */
    class PaidGemPolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view assetID ) const override { return assetID != "cur.gem"; }
    };

    /** @brief 서버 하나입니다. 영속 데이터는 빌립니다 — 같은 데이터로 둘째를 만들면 "다시 뜬 서버" 입니다. */
    struct TradeFixture
    {
        MemoryServiceStore    _store;
        test::TradeTestPolicy _policy;
        const ILedgerPolicy&  _ledgerPolicy;
        TradeLogic            _service;
        TradeSessionSettings        _settings;
        UnixMilliseconds      _now{ kNow };
        uint64                _nextTag{ 1 };

        explicit TradeFixture( MemoryServiceDatabase& database, const ILedgerPolicy& ledgerPolicy = test::OpenLedgerPolicy::get() )
            : _store{ &database }
            , _policy{}
            , _ledgerPolicy{ ledgerPolicy }
            , _service{}
            , _settings{}
        {
            _settings._inviteTimeout = Duration::fromMilliseconds( 30000 ); // 키트 설정의 필수 칸 — 견본 값
            _settings._idleTimeout   = Duration::fromMilliseconds( 300000 );
            _service.initialize( _store, _policy, _ledgerPolicy, kServer, _settings );
        }

        void poll()
        {
            while ( _store.pollCompletions() > 0 )
            {
            }
        }

        TradeCompletion take( uint64 tag )
        {
            poll();
            return test::OnlineCompletionTestUtil::takeSingle<TradeCompletion>( _service, tag );
        }

        TradeCompletion invite( AccountID fromID, AccountID toID )
        {
            const uint64 tag = _nextTag++;
            _service.invite( fromID, toID, _now, tag );
            return take( tag );
        }

        TradeCompletion respond( AccountID accountID, uint64 tradeID, bool bAccept = true )
        {
            const uint64 tag = _nextTag++;
            _service.respondInvite( accountID, tradeID, bAccept, _now, tag );
            return take( tag );
        }

        TradeCompletion offer( AccountID accountID, uint64 tradeID, string_view assetID, int64 amount )
        {
            LedgerAssetAmount leg;
            leg._assetID     = sw::LedgerAssetID::parseOrEmpty( string( assetID ) );
            leg._amount      = amount;
            const uint64 tag = _nextTag++;
            _service.setOffer( accountID, tradeID, vector<LedgerAssetAmount>{ leg }, _now, tag );
            return take( tag );
        }

        TradeCompletion lock( AccountID accountID, uint64 tradeID )
        {
            const uint64 tag = _nextTag++;
            _service.lock( accountID, tradeID, _now, tag );
            return take( tag );
        }

        TradeCompletion confirm( AccountID accountID, const TradeSnapshot& trade )
        {
            const int32  sideIndex = trade.findSideIndex( accountID ).value();
            const uint64 tag       = _nextTag++;
            _service.confirm( accountID, trade._tradeID, trade._arrSide[sideIndex]._offerRevision, trade._arrSide[1 - sideIndex]._offerRevision, _now, tag );
            return take( tag );
        }

        /** @brief 앨리스 금 @p gold ↔ 밥 보석 @p gem 을 제시하고 양쪽이 잠근 거래입니다. */
        TradeSnapshot makeLockedTrade( int64 gold, int64 gem )
        {
            const uint64 tradeID = invite( kAlice, kBob )._snapshot._tradeID;
            SW_EXPECT_TRUE( respond( kBob, tradeID )._result == TradeResult::Ok );
            SW_EXPECT_TRUE( offer( kAlice, tradeID, "cur.gold", gold )._result == TradeResult::Ok );
            SW_EXPECT_TRUE( offer( kBob, tradeID, "cur.gem", gem )._result == TradeResult::Ok );
            SW_EXPECT_TRUE( lock( kAlice, tradeID )._result == TradeResult::Ok );
            const TradeCompletion locked = lock( kBob, tradeID );
            SW_EXPECT_TRUE( locked._result == TradeResult::Ok );
            return locked._snapshot;
        }

        vector<TradeSnapshot> takeUpdates()
        {
            poll();
            vector<TradeSnapshot> listUpdate;
            _service.pollUpdates( listUpdate );
            return listUpdate;
        }
    };

    /** @brief 원장 데이터와 서버 하나의 묶음입니다. */
    struct TradeWorld
    {
        MemoryServiceDatabase _database;
        TradeFixture          _rig;

        TradeWorld()
            : _database{}
            , _rig{ _database }
        {
            grant( kAlice, "cur.gold", 100 );
            grant( kBob, "cur.gem", 50 );
        }

        void grant( AccountID accountID, string_view assetID, int64 amount )
        {
            StringBuilder<constant::buffer::kMax128> journalKey;
            journalKey.appendFormat( "test/grant/%#/%#", accountID, assetID );
            test::LedgerTestUtil::grant( _database, test::OpenLedgerPolicy::get(), accountID, assetID, amount, journalKey.view() );
        }

        void spend( AccountID accountID, string_view assetID, int64 amount )
        {
            StringBuilder<constant::buffer::kMax128> journalKey;
            journalKey.appendFormat( "test/spend/%#/%#", accountID, assetID );
            test::LedgerTestUtil::spend( _database, accountID, assetID, amount, journalKey.view() );
        }

        int64 getBalanceOf( AccountID accountID, string_view assetID ) { return test::LedgerTestUtil::readAccountBalance( _database, accountID, assetID ); }
    };

    constexpr string_view kSocketedBlade  = "item.blade_rune-0000000000000001";
    constexpr string_view kBoundBlade = "item.blade_master-0000000000000002";

    /** @brief 장비 개체 하나를 발행하는 요청을 원장에 넣습니다. @p pState 가 nullptr 이면 상태 없이 발행합니다. */
    LedgerResult mintEquipment( TradeWorld& world, AccountID accountID, string_view assetID, const LedgerItemState* pState, string_view journalKey, bool* pOutReplayed = nullptr )
    {
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        const LedgerAssetID   asset   = LedgerAssetID::parseOrEmpty( assetID );
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( accountID ), asset, 1 );
        if ( pState != nullptr )
            request._listMintItem.push_back( LedgerItem{ asset, *pState } );
        request._journalKey = string( journalKey );
        request._reason     = "test.mint";
        LedgerTransferResult result;
        const LedgerResult   moved = LedgerStore::executeTransfer( world._database, request, result );
        if ( pOutReplayed != nullptr )
            *pOutReplayed = result._bReplayed == SW_TRUE;
        return moved;
    }

    LedgerItemState makeSocketedState()
    {
        LedgerItemState state;
        state._enhanceLevel = 2;
        state._listSocketed = { LedgerAssetID::parseOrEmpty( "item.gem_nova" ), LedgerAssetID::parseOrEmpty( "item.gem_ward" ) };
        return state;
    }
} // namespace

/**
 * @brief [TradeLogicTest] 결함: 신청만으로 상대의 자리를 잡아, 신청을 되풀이하면 상대가 아무와도 거래하지 못했다. 자리는 수락이 잡고, 받은 신청이 여럿이어도 하나만 열린다
 */
SW_TEST_CASE( TradeLogicTest, InviteDoesNotOccupyThePeer )
{
    TradeWorld    world;
    TradeFixture& fixture = world._rig;
    const uint64  aliceID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    const uint64  carolID = fixture.invite( kCarol, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( aliceID != 0 && carolID != 0 );

    SW_EXPECT_TRUE( fixture.respond( kBob, carolID )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.respond( kBob, aliceID )._result == TradeResult::AlreadyTrading );
    SW_EXPECT_TRUE( fixture.respond( kBob, aliceID, false )._result == TradeResult::Ok ); // 거절이 밥의 다른 거래 자리를 지우지 않는다
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob )._result == TradeResult::PeerBusy );
    SW_EXPECT_TRUE( fixture.invite( kBob, kAlice )._result == TradeResult::AlreadyTrading );

    fixture._service.cancel( kBob, carolID, fixture._now, 90 );
    SW_EXPECT_TRUE( fixture.take( 90 )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.invite( kBob, kAlice )._result == TradeResult::Ok );
}

/** @brief [TradeLogicTest] 결함: 거래가 제재를 보지 않았다. 거래 제한이 걸린 계정은 신청 · 수락 · 확정을 못 하지만 거절 · 취소로 나올 수는 있다 */
SW_TEST_CASE( TradeLogicTest, TradeBannedAccountCannotTrade )
{
    TradeWorld          world;
    TradeFixture&       fixture = world._rig;
    const TradeSnapshot locked  = fixture.makeLockedTrade( 40, 20 );
    const uint64        carolID = fixture.invite( kCarol, kBob )._snapshot._tradeID; // 밥이 바빠 열리지 않는다
    SW_EXPECT_EQUAL( uint64( 0 ), carolID );

    ServiceSanctionState banned;
    banned._arrUntilByType[ServiceSanctionType::TradeBan] = kNow + Duration::fromHours( 1 );
    ServiceTransaction sanction;
    ServiceSanctionStore::stageWrite( sanction, kBob, banned );
    SW_REQUIRE_TRUE( world._database.commit( sanction ) == ServiceStoreResult::Ok );

    SW_EXPECT_TRUE( fixture.confirm( kBob, locked )._result.hasError( OnlineError::kForbidden ) );
    fixture._service.cancel( kBob, locked._tradeID, fixture._now, 90 );
    SW_EXPECT_TRUE( fixture.take( 90 )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.invite( kBob, kAlice )._result.hasError( OnlineError::kForbidden ) );
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBob, tradeID )._result.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture.respond( kBob, tradeID, false )._result == TradeResult::Ok );
}

/** @brief [TradeLogicTest] 초대: 자신 · 0 은 Invalid, 이미 거래 중이면 AlreadyTrading · PeerBusy 이고, 거절하면 다시 초대할 수 있다 */
SW_TEST_CASE( TradeLogicTest, InviteRules )
{
    TradeWorld    world;
    TradeFixture& fixture = world._rig;
    SW_EXPECT_TRUE( fixture.invite( kAlice, kAlice )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kInvalidAccountID )._result.hasError( OnlineError::kInvalidRequest ) );

    const TradeCompletion invited = fixture.invite( kAlice, kBob );
    SW_EXPECT_TRUE( invited._result == TradeResult::Ok );
    SW_EXPECT_TRUE( invited._snapshot._state == TradeState::Invited );
    SW_EXPECT_TRUE( invited._snapshot._tradeID != 0 );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol )._result == TradeResult::AlreadyTrading );
    SW_EXPECT_TRUE( fixture.invite( kCarol, kAlice )._result == TradeResult::PeerBusy ); // 앨리스는 신청을 보내 두었다

    SW_EXPECT_TRUE( fixture.respond( kCarol, invited._snapshot._tradeID )._result == TradeResult::NotParty );
    const TradeCompletion declined = fixture.respond( kBob, invited._snapshot._tradeID, false );
    SW_EXPECT_TRUE( declined._result == TradeResult::Ok );
    SW_EXPECT_TRUE( declined._snapshot.isClosed() );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol )._result == TradeResult::Ok );

    SW_EXPECT_TRUE( fixture.respond( kBob, 999 )._result.hasError( OnlineError::kNotFound ) );
}

/** @brief [TradeLogicTest] 정산: 양쪽이 확정하면 재화가 서로에게 옮겨지고, 닫힌 뒤 또 확정해도 결과만 돌려주며 두 번 옮기지 않는다 */
SW_TEST_CASE( TradeLogicTest, SettlementSwapsBothSidesOnce )
{
    TradeWorld          world;
    TradeFixture&       fixture    = world._rig;
    const TradeSnapshot locked = fixture.makeLockedTrade( 40, 20 );

    const TradeCompletion firstConfirm = fixture.confirm( kAlice, locked );
    SW_EXPECT_TRUE( firstConfirm._result == TradeResult::Ok );
    SW_EXPECT_FALSE( firstConfirm._snapshot.isClosed() );
    SW_EXPECT_EQUAL( int64( 100 ), world.getBalanceOf( kAlice, "cur.gold" ) ); // 한쪽 확정으로는 옮기지 않는다

    const TradeCompletion settled = fixture.confirm( kBob, firstConfirm._snapshot );
    SW_EXPECT_TRUE( settled._result == TradeResult::Ok );
    SW_EXPECT_TRUE( settled._snapshot._state == TradeState::Settled );
    SW_EXPECT_EQUAL( int64( 60 ), world.getBalanceOf( kAlice, "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 20 ), world.getBalanceOf( kAlice, "cur.gem" ) );
    SW_EXPECT_EQUAL( int64( 40 ), world.getBalanceOf( kBob, "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 30 ), world.getBalanceOf( kBob, "cur.gem" ) );

    SW_EXPECT_TRUE( fixture.confirm( kBob, firstConfirm._snapshot )._result == TradeResult::Ok ); // 응답을 잃은 재시도
    SW_EXPECT_EQUAL( int64( 60 ), world.getBalanceOf( kAlice, "cur.gold" ) );

    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob )._result == TradeResult::Ok ); // 끝난 거래의 링크는 남지 않는다
}

/** @brief [TradeLogicTest] 원장이 이전 불가로 답한 자산(유료 재화)은 거래 접두어가 허용해도 제시할 수 없다 — NotTradable 이고 제시 · 원장이 그대로다 */
SW_TEST_CASE( TradeLogicTest, NonTransferableAssetCannotBeOffered )
{
    TradeWorld          world;
    const PaidGemPolicy paidGem;
    TradeFixture        fixture{ world._database, paidGem };
    const uint64        tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    const TradeCompletion refused = fixture.offer( kBob, tradeID, "cur.gem", 10 );
    SW_EXPECT_TRUE( refused._result == TradeResult::NotTradable );
    SW_EXPECT_TRUE( refused._snapshot._arrSide[1]._listLeg.empty() );
    SW_EXPECT_TRUE( fixture.offer( kAlice, tradeID, "cur.gold", 10 )._result == TradeResult::Ok ); // 이전 가능한 재화는 그대로 거래한다
    SW_EXPECT_EQUAL( int64( 50 ), world.getBalanceOf( kBob, "cur.gem" ) );
}

/**
 * @brief [TradeLogicTest] 정산 직전에 서버가 제시를 원장 정책으로 다시 본다 — 정책이 바뀌기 전에 잠근 거래라도 이전 불가 자산이 있으면 NotTradable 이고 원장이 그대로다.
 * @details 클라이언트가 보낸 제시를 믿지 않는다. 변이: 정산의 재검사를 빼면 보석이 앨리스에게 옮겨져 진다.
 */
SW_TEST_CASE( TradeLogicTest, SettlementRefusesNonTransferableAsset )
{
    TradeWorld          world;
    TradeFixture&       before = world._rig; // 모든 자산이 이전 가능인 정책으로 잠갔다
    const TradeSnapshot locked = before.makeLockedTrade( 40, 20 );
    const TradeSnapshot first  = before.confirm( kAlice, locked )._snapshot;
    const uint64        hash   = MemoryServiceDatabaseTestAccess::computeContentHash( world._database );

    const PaidGemPolicy   paidGem;
    TradeFixture          after{ world._database, paidGem };
    const TradeCompletion refused = after.confirm( kBob, first );
    SW_EXPECT_TRUE( refused._result == TradeResult::NotTradable );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( world._database ), hash );
    SW_EXPECT_EQUAL( int64( 100 ), world.getBalanceOf( kAlice, "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 0 ), world.getBalanceOf( kAlice, "cur.gem" ) );
    SW_EXPECT_EQUAL( int64( 50 ), world.getBalanceOf( kBob, "cur.gem" ) );
}

/** @brief [TradeLogicTest] 거래 키트는 원장 정책(경제 키트)을 필수로 받는다 — 경제 키트 없는 설정은 기동 오류다. 정책 없이 서면 유료 재화도 정산된다 */
SW_TEST_CASE( TradeLogicTest, TradeKitWithoutEconomyKitStopsStartup )
{
    const string failure = test::OnlineRuntimeFixture::describeStartupFailure( R"({ "trade": {} })", kNow );
    SW_EXPECT_TRUE( failure.find( "needs economy" ) != string::npos );
}

/** @brief [TradeLogicTest] 정산 커밋의 응답을 잃어도 원장이 가려 Settled 로 끝나고 한 번만 옮긴다 */
SW_TEST_CASE( TradeLogicTest, LostSettlementReplyMovesOnce )
{
    TradeWorld          world;
    TradeFixture&       fixture    = world._rig;
    const TradeSnapshot locked = fixture.makeLockedTrade( 40, 20 );
    const TradeSnapshot first  = fixture.confirm( kAlice, locked )._snapshot;

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::LoseCommitReply );
    const TradeCompletion settled = fixture.confirm( kBob, first );
    SW_EXPECT_TRUE( settled._result == TradeResult::Ok );
    SW_EXPECT_TRUE( settled._snapshot._state == TradeState::Settled );
    SW_EXPECT_EQUAL( int64( 60 ), world.getBalanceOf( kAlice, "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 40 ), world.getBalanceOf( kBob, "cur.gold" ) );
    const vector<TradeSnapshot> listUpdate = fixture.takeUpdates();
    SW_REQUIRE_FALSE( listUpdate.empty() );
    SW_EXPECT_TRUE( listUpdate.back()._state == TradeState::Settled ); // 답을 잃었어도 정산은 두 당사자에게 알린다
}

/** @brief [TradeLogicTest] 잔액: 잠글 때 모자라면 거절하고, 잠근 뒤 써 버렸으면 정산이 Failed 로 닫히며 아무도 재화를 잃지 않는다 */
SW_TEST_CASE( TradeLogicTest, FundsAreCheckedAtLockAndSettlement )
{
    TradeWorld    world;
    TradeFixture& fixture     = world._rig;
    const uint64  tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.offer( kAlice, tradeID, "cur.gold", 101 )._result == TradeResult::Ok ); // 제시는 잔액을 보지 않는다
    SW_EXPECT_TRUE( fixture.lock( kAlice, tradeID )._result.hasError( OnlineError::kInsufficientFunds ) );
    fixture._service.cancel( kAlice, tradeID, fixture._now, 90 );
    SW_EXPECT_TRUE( fixture.take( 90 )._result == TradeResult::Ok );

    const TradeSnapshot locked = fixture.makeLockedTrade( 40, 20 );
    const TradeSnapshot first  = fixture.confirm( kAlice, locked )._snapshot;
    world.spend( kAlice, "cur.gold", 90 ); // 잠근 뒤 다른 곳에서 썼다

    const TradeCompletion failed = fixture.confirm( kBob, first );
    SW_EXPECT_TRUE( failed._result.hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( failed._snapshot._state == TradeState::Failed );
    SW_EXPECT_TRUE( failed._snapshot._closeReason == TradeCloseReason::InsufficientFunds );
    SW_EXPECT_EQUAL( int64( 10 ), world.getBalanceOf( kAlice, "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 50 ), world.getBalanceOf( kBob, "cur.gem" ) );

    SW_EXPECT_TRUE( fixture.confirm( kBob, first )._result.hasError( OnlineError::kInsufficientFunds ) ); // 재시도도 같은 답이다
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob )._result == TradeResult::Ok );
}

/** @brief [TradeLogicTest] 낸 뒤 제시가 바뀌면 옛 내용을 본 확정은 StaleOffer 다 — 바뀐 조건으로 정산되지 않는다 */
SW_TEST_CASE( TradeLogicTest, ConfirmOfStaleOfferIsRefused )
{
    TradeWorld          world;
    TradeFixture&       fixture    = world._rig;
    const TradeSnapshot locked = fixture.makeLockedTrade( 40, 20 );
    SW_EXPECT_TRUE( fixture.offer( kBob, locked._tradeID, "cur.gem", 1 )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.lock( kAlice, locked._tradeID )._result == TradeResult::Ok );
    const TradeSnapshot relocked = fixture.lock( kBob, locked._tradeID )._snapshot;
    SW_EXPECT_TRUE( fixture.confirm( kAlice, locked )._result == TradeResult::StaleOffer );
    SW_EXPECT_TRUE( fixture.confirm( kAlice, relocked )._result == TradeResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), world.getBalanceOf( kAlice, "cur.gold" ) );
}

/** @brief [TradeLogicTest] 시한이 지난 거래: 명령을 내면 닫히며 WrongState 이고, 새 초대는 남은 링크를 정리하고 진행한다 */
SW_TEST_CASE( TradeLogicTest, ExpiredTradesCloseLazily )
{
    TradeWorld    world;
    TradeFixture& fixture     = world._rig;
    const uint64  tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;

    fixture._now += fixture._settings._inviteTimeout;
    const TradeCompletion late = fixture.respond( kBob, tradeID );
    SW_EXPECT_TRUE( late._result == TradeResult::WrongState );
    SW_EXPECT_TRUE( late._snapshot._closeReason == TradeCloseReason::Timeout );

    const uint64 secondID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_EXPECT_TRUE( secondID != 0 );
    fixture._now += fixture._settings._inviteTimeout;
    const TradeCompletion replaced = fixture.invite( kAlice, kCarol ); // 앨리스의 묵은 신청을 닫고 진행한다
    SW_EXPECT_TRUE( replaced._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.respond( kBob, secondID )._result == TradeResult::WrongState );
    SW_EXPECT_TRUE( fixture.invite( kBob, kAlice )._result == TradeResult::PeerBusy );
}

/** @brief [TradeLogicTest] 서비스 시한: update 가 시한이 된 거래를 닫고 알린다. 활동이 있으면 시한이 밀린다 */
SW_TEST_CASE( TradeLogicTest, UpdateExpiresIdleTrades )
{
    TradeWorld    world;
    TradeFixture& fixture     = world._rig;
    const uint64  tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    (void)fixture.takeUpdates();

    fixture._service.update( kNow - Duration::fromMilliseconds( 1 ) + fixture._settings._inviteTimeout );
    SW_EXPECT_TRUE( fixture.takeUpdates().empty() );

    fixture._now += fixture._settings._inviteTimeout - Duration::fromMilliseconds( 1 );
    SW_EXPECT_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    (void)fixture.takeUpdates();
    fixture._service.update( kNow + fixture._settings._inviteTimeout ); // 수락으로 밀렸다
    SW_EXPECT_TRUE( fixture.takeUpdates().empty() );

    fixture._service.update( fixture._now + fixture._settings._idleTimeout );
    const vector<TradeSnapshot> listClosed = fixture.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_TRUE( listClosed[0]._closeReason == TradeCloseReason::Timeout );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [TradeLogicTest] 시한이 이른 거래가 뒤에 열려도 제때 닫고, 먼저 열린 거래의 시한도 잊지 않는다(틱이 훑지 않는 것은 `DeadlineQueueTest` 가 본다) */
SW_TEST_CASE( TradeLogicTest, LaterTradeWithEarlierDeadlineClosesFirst )
{
    TradeWorld    world;
    TradeFixture& fixture     = world._rig;
    const uint64  firstID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, firstID )._result == TradeResult::Ok ); // 시한이 긴 거래다(300 초)
    fixture._service.update( kNow + fixture._settings._inviteTimeout );                 // 신청 때의 시한은 수락으로 밀렸다
    SW_EXPECT_EQUAL( 1, fixture._service.getOpenTradeCount() );

    fixture._now              = kNow + Duration::fromSeconds( 60 );
    const uint64 secondID = fixture.invite( kCarol, kCarol + 1 )._snapshot._tradeID; // 뒤에 열렸지만 시한은 앞이다(90 초)
    (void)fixture.takeUpdates();
    fixture._service.update( kNow + Duration::fromSeconds( 90 ) );
    vector<TradeSnapshot> listClosed = fixture.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_EQUAL( secondID, listClosed[0]._tradeID );
    fixture._service.update( kNow + fixture._settings._idleTimeout );
    listClosed = fixture.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_EQUAL( firstID, listClosed[0]._tradeID );
    SW_EXPECT_EQUAL( 0, fixture._service.getOpenTradeCount() );
}

/** @brief [TradeLogicTest] 벽시계가 되돌아가도 거래 시한은 그대로다 — 저장소가 마지막 변경 시각으로 판정하므로 일찍 꺼내면 닫지 못할 일만 맡긴다 */
SW_TEST_CASE( TradeLogicTest, ClockStepBackKeepsTheTradeDeadline )
{
    TradeWorld    world;
    TradeFixture& fixture = world._rig;
    (void)fixture.invite( kAlice, kBob );
    (void)fixture.takeUpdates();

    const UnixMilliseconds stepped = kNow - Duration::fromSeconds( 3600 );
    fixture._service.update( kNow );
    fixture._service.update( stepped );
    fixture._service.update( stepped + fixture._settings._inviteTimeout ); // 시한을 당겼다면 여기서 닫기를 맡긴다
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
    SW_EXPECT_EQUAL( 1, fixture._service.getOpenTradeCount() );

    fixture._service.update( kNow + fixture._settings._inviteTimeout );
    const vector<TradeSnapshot> listClosed = fixture.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_TRUE( listClosed[0]._closeReason == TradeCloseReason::Timeout );
}

/** @brief [TradeLogicTest] 시한 처리가 저장소 실패로 지면 잊지 않고 다시 시도해 닫는다 */
SW_TEST_CASE( TradeLogicTest, ExpiryRetriesAfterStoreFailure )
{
    TradeWorld    world;
    TradeFixture& fixture = world._rig;
    (void)fixture.invite( kAlice, kBob );
    (void)fixture.takeUpdates();
    const UnixMilliseconds deadline = kNow + fixture._settings._inviteTimeout;

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    fixture._service.update( deadline );
    SW_EXPECT_TRUE( fixture.takeUpdates().empty() );

    fixture._service.update( deadline + TradeConstant::kExpiryRetry );
    const vector<TradeSnapshot> listClosed = fixture.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_TRUE( listClosed[0]._closeReason == TradeCloseReason::Timeout );
}

/** @brief [TradeLogicTest] 계정이 떠나면 그 거래가 닫히고 알림이 간다. 거래가 없으면 아무 일도 없다 */
SW_TEST_CASE( TradeLogicTest, CloseForAccountWhenLeaving )
{
    TradeWorld    world;
    TradeFixture& fixture = world._rig;
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    (void)fixture.takeUpdates();

    fixture._service.closeForAccount( kCarol, TradeCloseReason::PartyLeft, kNow );
    SW_EXPECT_TRUE( fixture.takeUpdates().empty() );

    fixture._service.closeForAccount( kBob, TradeCloseReason::PartyLeft, kNow );
    const vector<TradeSnapshot> listClosed = fixture.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_TRUE( listClosed[0]._closeReason == TradeCloseReason::PartyLeft );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol )._result == TradeResult::Ok );
}

/** @brief [TradeLogicTest] TTL 규칙: 거절된(닫힌) 거래는 닫은 뒤 기간이 지나면 지우고, 열린 거래는 남긴다(감사 O-9) */
SW_TEST_CASE( TradeLogicTest, ClosedTradesExpireByRetention )
{
    TradeWorld    world;
    TradeFixture& fixture = world._rig;
    for ( int32 index = 0; index < 3; ++index )
    {
        const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
        SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID, false )._result == TradeResult::Ok );
    }
    SW_REQUIRE_TRUE( fixture.invite( kAlice, kBob )._result == TradeResult::Ok ); // 열린 거래다
    SW_REQUIRE_EQUAL( 4, world._database.countRecords( TradeStoreLogic::getSessionTable() ) );
    SW_EXPECT_EQUAL( 3, world._database.countRecords( TradeStoreLogic::getSessionExpiryTable() ) );

    ServiceTTLRule        rule = TradeStoreLogic::makeTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, rule, kNow + Duration::fromMilliseconds( 500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 4, world._database.countRecords( TradeStoreLogic::getSessionTable() ) ); // 아직 기간 안이다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, rule, kNow + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 3, report._deletedCount );
    SW_EXPECT_EQUAL( 1, world._database.countRecords( TradeStoreLogic::getSessionTable() ) );
    SW_EXPECT_EQUAL( 0, world._database.countRecords( TradeStoreLogic::getSessionExpiryTable() ) );
}

/** @brief [TradeLogicTest] 기동 복구: 다시 뜬 서버는 자기가 연 열린 거래를 닫아 당사자를 풀어 준다. 재화는 그대로다 */
SW_TEST_CASE( TradeLogicTest, RestartRecoversOwnedTrades )
{
    TradeWorld          world;
    const TradeSnapshot locked = world._rig.makeLockedTrade( 40, 20 );

    TradeFixture restarted( world._database );
    restarted._service.recoverOwnedTrades( kNow );
    const vector<TradeSnapshot> listClosed = restarted.takeUpdates();
    SW_REQUIRE_EQUAL( size_t( 1 ), listClosed.size() );
    SW_EXPECT_EQUAL( locked._tradeID, listClosed[0]._tradeID );
    SW_EXPECT_TRUE( listClosed[0]._closeReason == TradeCloseReason::ServerRestart );
    SW_EXPECT_EQUAL( int64( 100 ), world.getBalanceOf( kAlice, "cur.gold" ) );
    SW_EXPECT_TRUE( restarted.invite( kAlice, kBob )._result == TradeResult::Ok );
    (void)restarted.takeUpdates();

    restarted._service.recoverOwnedTrades( kNow ); // 다시 돌아도 닫힌 것은 그대로다 — 방금 연 거래만 닫는다
    SW_EXPECT_EQUAL( size_t( 1 ), restarted.takeUpdates().size() );
    restarted._service.recoverOwnedTrades( kNow );
    SW_EXPECT_TRUE( restarted.takeUpdates().empty() );
}

/** @brief [TradeLogicTest] 저장소 실패: 명령은 Unavailable 이고 거래 내용이 그대로다 */
SW_TEST_CASE( TradeLogicTest, StoreFailureLeavesTradeIntact )
{
    TradeWorld    world;
    TradeFixture& fixture     = world._rig;
    const uint64  tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.respond( kBob, tradeID )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
}

/**
 * @brief [TradeLogicTest] 기동 복구는 한 쪽(256)보다 많은 열린 거래도 끝까지 닫는다 — 한 쪽만 닫으면 뒤의 거래 당사자는 주인 서버 없는 거래에 묶여 남았다
 */
SW_TEST_CASE( TradeLogicTest, RestartRecoversEveryOwnedTradePastOnePage )
{
    TradeWorld      world;
    constexpr int32 kTradeCount = 300;
    for ( int32 index = 0; index < kTradeCount; ++index )
    {
        const AccountID fromID = 1000 + static_cast<AccountID>( index ) * 2;
        SW_REQUIRE_TRUE( world._rig.invite( fromID, fromID + 1 )._result == TradeResult::Ok );
    }
    (void)world._rig.takeUpdates();

    TradeFixture restarted( world._database );
    restarted._service.recoverOwnedTrades( kNow );
    SW_EXPECT_EQUAL( size_t( kTradeCount ), restarted.takeUpdates().size() );
    restarted._service.recoverOwnedTrades( kNow );
    SW_EXPECT_TRUE( restarted.takeUpdates().empty() ); // 남은 열린 거래가 없다
}

/** @brief [TradeLogicTest] 기동 복구가 충돌에 거듭 지면 kBusy 이고 거래는 열려 있다 — Ok 로 넘기면 닫지 못한 거래가 주인 서버 없이 남는다. 충돌이 풀리면 닫는다 */
SW_TEST_CASE( TradeLogicTest, RecoveryUnderConflictsIsBusyNotDone )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    MemoryServiceDatabase database;
    TradeFixture          fixture( database );
    const TradeCompletion invited = fixture.invite( kAlice, kBob );
    SW_REQUIRE_TRUE( invited._result == TradeResult::Ok );

    UnreliableStoreConnection unreliable( database );
    TradeStoreLogic           logic( unreliable, fixture._policy, fixture._ledgerPolicy, kServer, fixture._settings );
    unreliable._conflictCount = 1000;
    vector<TradeSnapshot> listClosed;
    SW_EXPECT_TRUE( logic.recoverOwned( kNow, listClosed ).hasError( OnlineError::kBusy ) );
    SW_EXPECT_TRUE( listClosed.empty() );
    unreliable._conflictCount = 1;
    SW_EXPECT_TRUE( logic.recoverOwned( kNow, listClosed ) == TradeResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listClosed.size() );
    SW_EXPECT_TRUE( listClosed[0].isClosed() );
}

/** @brief [TradeLogicTest] 초대가 충돌에 거듭 지면 kBusy 다 — 쓰지 않았으므로 다시 해도 된다 */
SW_TEST_CASE( TradeLogicTest, InviteUnderConflictsIsBusy )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    MemoryServiceDatabase     database;
    TradeFixture              fixture( database );
    UnreliableStoreConnection unreliable( database );
    unreliable._conflictCount = 1000;
    TradeStoreLogic logic( unreliable, fixture._policy, fixture._ledgerPolicy, kServer, fixture._settings );
    TradeSnapshot   snapshot;
    SW_EXPECT_TRUE( logic.invite( kAlice, kBob, 1, kNow, nullptr, snapshot ).hasError( OnlineError::kBusy ) );
    unreliable._conflictCount = 0;
    SW_EXPECT_TRUE( logic.invite( kAlice, kBob, 1, kNow, nullptr, snapshot ) == TradeResult::Ok );
}

/**
 * @brief [TradeLogicTest] 신청의 차단: 상대가 나를 막았으면 막음을 드러내지 않고 PeerOffline 이며 거래가 열리지 않는다(상대에게 신청이 가지 않는다). 내가 막은 상대는 YouBlocked 다.
 *        막지 않은 상대는 그대로 열리고, 차단을 읽지 못하면 막지 않은 것으로 읽지 않고 kUnavailable 이다
 * @details 변이: 차단을 보지 않던 때는 막은 상대에게도 거래 신청이 갔다.
 */
SW_TEST_CASE( TradeLogicTest, InviteHonorsTheBlockList )
{
    TradeWorld                 world;
    TradeFixture&              fixture = world._rig;
    test::FakeAccountBlockList blockList;
    blockList._listBlocked.push_back( pair<AccountID, AccountID>{ kBob, kAlice } ); // 밥이 앨리스를 막았다
    fixture._service.setBlockList( &blockList );

    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob )._result == TradeResult::PeerOffline );
    SW_EXPECT_TRUE( fixture.takeUpdates().empty() );
    SW_EXPECT_EQUAL( 0, world._database.countRecords( TradeStoreLogic::getSessionTable() ) );
    SW_EXPECT_TRUE( fixture.invite( kBob, kAlice )._result == TradeResult::YouBlocked );

    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob )._result == TradeResult::AlreadyTrading ); // 바쁜 앨리스는 막지 않았을 때와 같은 답이다(답으로 막음을 알아내지 못한다)
    blockList._bReadFails = true;
    SW_EXPECT_TRUE( fixture.invite( kBob, kCarol + 1 )._result.hasError( OnlineError::kUnavailable ) ); // 캐럴은 앨리스와 거래 중이라 바쁘지 않은 상대다
}

/** @brief [TradeLogicTest] 기동 복구가 저장소 실패로 지면 재시도 간격 뒤의 update 가 다시 해 거래를 닫는다 */
SW_TEST_CASE( TradeLogicTest, FailedRecoveryRunsAgainFromUpdate )
{
    TradeWorld world;
    SW_REQUIRE_TRUE( world._rig.invite( kAlice, kBob )._result == TradeResult::Ok );
    TradeFixture restarted( world._database );
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectCommit );
    restarted._service.recoverOwnedTrades( kNow );
    SW_EXPECT_TRUE( restarted.takeUpdates().empty() );
    restarted._service.update( kNow - Duration::fromMilliseconds( 1 ) + TradeConstant::kExpiryRetry );
    SW_EXPECT_TRUE( restarted.takeUpdates().empty() ); // 아직 간격 전이다
    restarted._service.update( kNow + TradeConstant::kExpiryRetry );
    SW_EXPECT_EQUAL( size_t( 1 ), restarted.takeUpdates().size() );
}

/** @brief [TradeLogicTest] 장비 개체: 거래 창에 서버의 상태가 실리고, 정산 뒤 개체와 상태가 그대로 상대에게 간다 */
SW_TEST_CASE( TradeLogicTest, EquipmentTradeKeepsItsState )
{
    TradeWorld            world;
    TradeFixture&         fixture   = world._rig;
    const LedgerItemState state = makeSocketedState();
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &state, "test/mint/rune" ) == LedgerResult::Ok );
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );

    const TradeCompletion offered = fixture.offer( kAlice, tradeID, kSocketedBlade, 1 );
    SW_REQUIRE_TRUE( offered._result == TradeResult::Ok );
    const vector<LedgerItem>& listShown = offered._snapshot._arrSide[0]._listItem;
    SW_REQUIRE_TRUE( listShown.size() == 1 );
    SW_EXPECT_EQUAL( int32( 2 ), listShown[0]._state._enhanceLevel );
    SW_EXPECT_TRUE( listShown[0]._state._listSocketed == state._listSocketed );
    SW_REQUIRE_TRUE( fixture.offer( kBob, tradeID, "cur.gem", 20 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.lock( kAlice, tradeID )._result == TradeResult::Ok );
    const TradeCompletion locked = fixture.lock( kBob, tradeID );
    SW_REQUIRE_TRUE( locked._result == TradeResult::Ok );
    const TradeCompletion first = fixture.confirm( kAlice, locked._snapshot );
    SW_EXPECT_TRUE( fixture.confirm( kBob, first._snapshot )._snapshot._state == TradeState::Settled );
    SW_EXPECT_TRUE( fixture.confirm( kBob, first._snapshot )._result == TradeResult::Ok ); // 재시도는 두 번 옮기지 않는다

    SW_EXPECT_EQUAL( int64( 0 ), world.getBalanceOf( kAlice, kSocketedBlade ) );
    SW_EXPECT_EQUAL( int64( 1 ), world.getBalanceOf( kBob, kSocketedBlade ) );
    LedgerItemState stored;
    SW_REQUIRE_TRUE( LedgerStore::readItem( world._database, LedgerAssetID::parseOrEmpty( kSocketedBlade ), stored ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int32( 2 ), stored._enhanceLevel );
    SW_EXPECT_TRUE( stored._listSocketed == state._listSocketed );
}

/** @brief [TradeLogicTest] 장비 개체 거절: 남의 것 · 정의를 바꿔 적은 id 는 InsufficientFunds, 귀속은 NotTradable, 수량 2 는 거절이고 앞 제시가 그대로다 */
SW_TEST_CASE( TradeLogicTest, EquipmentOfferRefusals )
{
    TradeWorld            world;
    TradeFixture&         fixture   = world._rig;
    const LedgerItemState state = makeSocketedState();
    LedgerItemState       bound;
    bound._bBound = SW_TRUE;
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &state, "test/mint/rune" ) == LedgerResult::Ok );
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kBoundBlade, &bound, "test/mint/bound" ) == LedgerResult::Ok );
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    const TradeCompletion gold = fixture.offer( kAlice, tradeID, "cur.gold", 10 );
    SW_REQUIRE_TRUE( gold._result == TradeResult::Ok );

    SW_EXPECT_TRUE( fixture.offer( kBob, tradeID, kSocketedBlade, 1 )._result.hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( fixture.offer( kAlice, tradeID, "item.blade_master-0000000000000001", 1 )._result.hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_FALSE( fixture.offer( kAlice, tradeID, kSocketedBlade, 2 )._result == TradeResult::Ok );
    const TradeCompletion refused = fixture.offer( kAlice, tradeID, kBoundBlade, 1 );
    SW_EXPECT_TRUE( refused._result == TradeResult::NotTradable );
    SW_REQUIRE_TRUE( refused._snapshot._arrSide[0]._listLeg.size() == 1 );
    SW_EXPECT_EQUAL( sw::string( "cur.gold" ), refused._snapshot._arrSide[0]._listLeg[0]._assetID.getText() );
    SW_EXPECT_EQUAL( gold._snapshot._arrSide[0]._offerRevision, refused._snapshot._arrSide[0]._offerRevision );
}

/** @brief [TradeLogicTest] 장비 개체 이중 사용: 잠근 뒤 다른 길로 넘긴 개체는 정산이 실패하고 상대의 재화가 움직이지 않는다 */
SW_TEST_CASE( TradeLogicTest, EquipmentMovedAfterLockFailsTheSettlement )
{
    TradeWorld            world;
    TradeFixture&         fixture   = world._rig;
    const LedgerItemState state = makeSocketedState();
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &state, "test/mint/rune" ) == LedgerResult::Ok );
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.offer( kAlice, tradeID, kSocketedBlade, 1 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.offer( kBob, tradeID, "cur.gem", 20 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.lock( kAlice, tradeID )._result == TradeResult::Ok );
    const TradeCompletion locked = fixture.lock( kBob, tradeID );
    SW_REQUIRE_TRUE( locked._result == TradeResult::Ok );
    const TradeCompletion first = fixture.confirm( kAlice, locked._snapshot );
    world.spend( kAlice, kSocketedBlade, 1 ); // 잠근 뒤 다른 곳에서 썼다

    const TradeCompletion failed = fixture.confirm( kBob, first._snapshot );
    SW_EXPECT_TRUE( failed._result.hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( failed._snapshot._state == TradeState::Failed );
    SW_EXPECT_EQUAL( int64( 50 ), world.getBalanceOf( kBob, "cur.gem" ) );
    SW_EXPECT_EQUAL( int64( 0 ), world.getBalanceOf( kBob, kSocketedBlade ) );
}

/** @brief [TradeLogicTest] 이전 횟수가 바닥난 장비: 올릴 때 NotTradable 이고, 잠근 뒤 남에게 넘겨 바닥났으면 확정이 거래를 실패로 닫는다(열린 채 묶이지 않는다) */
SW_TEST_CASE( TradeLogicTest, EquipmentWithoutTransfersLeftClosesTheTrade )
{
    TradeWorld      world;
    TradeFixture&   fixture = world._rig;
    LedgerItemState spent;
    spent._transferLeft  = 0;
    LedgerItemState last = spent;
    last._transferLeft   = 1;
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kBoundBlade, &spent, "test/mint/spent" ) == LedgerResult::Ok );
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &last, "test/mint/last" ) == LedgerResult::Ok );
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.offer( kAlice, tradeID, kBoundBlade, 1 )._result == TradeResult::NotTradable );
    SW_REQUIRE_TRUE( fixture.offer( kAlice, tradeID, kSocketedBlade, 1 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.offer( kBob, tradeID, "cur.gem", 20 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.lock( kAlice, tradeID )._result == TradeResult::Ok );
    const TradeCompletion locked = fixture.lock( kBob, tradeID );
    SW_REQUIRE_TRUE( locked._result == TradeResult::Ok );
    const TradeCompletion first = fixture.confirm( kAlice, locked._snapshot );

    LedgerTransferRequest handOver = LedgerTransferRequest::makeWithoutPolicy();
    handOver.addPosting( LedgerHolder::makeAccount( kAlice ), LedgerHolder::makeAccount( kCarol ), LedgerAssetID::parseOrEmpty( kSocketedBlade ), 1 );
    handOver._journalKey = "test/move/last";
    handOver._reason     = "test.move";
    LedgerTransferResult moved;
    SW_REQUIRE_TRUE( LedgerStore::executeTransfer( world._database, handOver, moved ) == LedgerResult::Ok );

    const TradeCompletion failed = fixture.confirm( kBob, first._snapshot );
    SW_EXPECT_TRUE( failed._result == TradeResult::NotTradable );
    SW_EXPECT_TRUE( failed._snapshot._state == TradeState::Failed );
    SW_EXPECT_EQUAL( int64( 50 ), world.getBalanceOf( kBob, "cur.gem" ) );
    SW_EXPECT_TRUE( fixture.invite( kBob, kCarol )._result == TradeResult::Ok ); // 두 사람이 풀렸다
}

/** @brief [TradeLogicTest] 계정의 장비 개체 수 상한: 상한까지는 받고 하나 더는 CapExceeded 다(지갑 응답 하나에 다 싣는다) */
SW_TEST_CASE( TradeLogicTest, EquipmentCountIsCappedPerAccount )
{
    TradeWorld world;
    uint64     nextID   = 1;
    const auto mintMany = [&]( int32 count )
    {
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        for ( int32 index = 0; index < count; ++index )
        {
            const LedgerAssetID asset = LedgerAssetID::makeItemInstance( "blade_rune", nextID++ ).value();
            request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kAlice ), asset, 1 );
            request._listMintItem.push_back( LedgerItem{ asset, LedgerItemState{} } );
        }
        StringBuilder<constant::buffer::kMax64> journalKey;
        journalKey.appendFormat( "test/mint/many.%#", nextID );
        request._journalKey = journalKey.toString();
        request._reason     = "test.mint";
        LedgerTransferResult result;
        return LedgerStore::executeTransfer( world._database, request, result );
    };
    static_assert( LedgerConstant::kMaxItemInstancesPerAccount % LedgerConstant::kMaxPostingCount == 0, "한 요청에 다리 상한만큼 발행해 상한에 딱 맞춘다" );
    for ( int32 issued = 0; issued < LedgerConstant::kMaxItemInstancesPerAccount; issued += LedgerConstant::kMaxPostingCount )
    {
        SW_REQUIRE_TRUE( mintMany( LedgerConstant::kMaxPostingCount ) == LedgerResult::Ok );
    }
    SW_EXPECT_TRUE( mintMany( 1 ) == LedgerResult::CapExceeded );
}

/** @brief [TradeLogicTest] 장비 개체 발행: 상태 없이 · 같은 id 를 다시 · 한 요청에 두 번은 거절하고, 같은 분개 키는 재생이며 내용이 다르면 거절이다. 귀속은 계정 사이를 건너지 못한다 */
SW_TEST_CASE( TradeLogicTest, EquipmentIsMintedOnceWithState )
{
    TradeWorld            world;
    const LedgerItemState state = makeSocketedState();
    SW_EXPECT_TRUE( mintEquipment( world, kAlice, kSocketedBlade, nullptr, "test/mint/none" ) == LedgerResult::Invalid );
    bool bReplayed = true;
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &state, "test/mint/rune", &bReplayed ) == LedgerResult::Ok );
    SW_EXPECT_FALSE( bReplayed );
    SW_EXPECT_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &state, "test/mint/rune", &bReplayed ) == LedgerResult::Ok );
    SW_EXPECT_TRUE( bReplayed );
    LedgerItemState tampered = state;
    tampered._enhanceLevel   = 9;
    SW_EXPECT_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &tampered, "test/mint/rune" ) == LedgerResult::JournalKeyReused );
    SW_EXPECT_TRUE( mintEquipment( world, kBob, kSocketedBlade, &tampered, "test/mint/again" ) == LedgerResult::Invalid );
    SW_EXPECT_EQUAL( int64( 0 ), world.getBalanceOf( kBob, kSocketedBlade ) );
    LedgerItemState currencySocket;
    currencySocket._listSocketed = { LedgerAssetID::parseOrEmpty( "cur.gem" ) }; // 아이템 정의가 아닌 것은 끼울 수 없다
    SW_EXPECT_TRUE( mintEquipment( world, kAlice, kBoundBlade, &currencySocket, "test/mint/socket" ) == LedgerResult::Invalid );

    // 두 계정에 한 요청으로 — 둘 다 "레코드 없음" 을 읽는 길
    const LedgerAssetID   twin    = LedgerAssetID::parseOrEmpty( "item.blade_rune-0000000000000003" );
    LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
    request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kAlice ), twin, 1 );
    request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kBob ), twin, 1 );
    request._listMintItem = { LedgerItem{ twin, state }, LedgerItem{ twin, state } };
    request._journalKey   = "test/mint/twin";
    request._reason       = "test.mint";
    LedgerTransferResult result;
    SW_EXPECT_TRUE( LedgerStore::executeTransfer( world._database, request, result ) == LedgerResult::Invalid );

    LedgerItemState bound;
    bound._bBound = SW_TRUE;
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kBoundBlade, &bound, "test/mint/bound" ) == LedgerResult::Ok );
    LedgerTransferRequest handOver = LedgerTransferRequest::makeWithoutPolicy();
    handOver.addPosting( LedgerHolder::makeAccount( kAlice ), LedgerHolder::makeAccount( kBob ), LedgerAssetID::parseOrEmpty( kBoundBlade ), 1 );
    handOver._journalKey = "test/move/bound";
    handOver._reason     = "test.move";
    SW_EXPECT_TRUE( LedgerStore::executeTransfer( world._database, handOver, result ) == LedgerResult::Invalid );
    world.spend( kAlice, kBoundBlade, 1 ); // 소각은 된다
}

/** @brief [TradeLogicTest] 장비 바꿔치기: 상대가 보고 확정한 뒤 상태가 바뀐 장비(마모 · 수리)는 정산하지 않고 거래를 실패로 닫는다. 상대의 재화는 그대로다 */
SW_TEST_CASE( TradeLogicTest, EquipmentChangedAfterTheOfferIsNotSettled )
{
    TradeWorld      world;
    TradeFixture&   fixture   = world._rig;
    LedgerItemState state = makeSocketedState();
    state._durability     = 40.0f;
    SW_REQUIRE_TRUE( mintEquipment( world, kAlice, kSocketedBlade, &state, "test/mint/rune" ) == LedgerResult::Ok );
    const uint64 tradeID = fixture.invite( kAlice, kBob )._snapshot._tradeID;
    SW_REQUIRE_TRUE( fixture.respond( kBob, tradeID )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.offer( kAlice, tradeID, kSocketedBlade, 1 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.offer( kBob, tradeID, "cur.gem", 20 )._result == TradeResult::Ok );
    SW_REQUIRE_TRUE( fixture.lock( kAlice, tradeID )._result == TradeResult::Ok );
    const TradeCompletion locked = fixture.lock( kBob, tradeID );
    SW_REQUIRE_TRUE( locked._result == TradeResult::Ok );
    const TradeCompletion first = fixture.confirm( kBob, locked._snapshot );

    state._durability = 1.0f;
    ServiceTransaction wear;
    SW_REQUIRE_TRUE( LedgerStore::stageItemState( world._database, kAlice, LedgerAssetID::parseOrEmpty( kSocketedBlade ), state, wear ) == ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( world._database.commit( wear ) == ServiceStoreResult::Ok );

    const TradeCompletion failed = fixture.confirm( kAlice, first._snapshot );
    SW_EXPECT_TRUE( failed._result == TradeResult::NotTradable );
    SW_EXPECT_TRUE( failed._snapshot._state == TradeState::Failed );
    SW_EXPECT_EQUAL( int64( 50 ), world.getBalanceOf( kBob, "cur.gem" ) );
    SW_EXPECT_EQUAL( int64( 1 ), world.getBalanceOf( kAlice, kSocketedBlade ) );
}

SW_TEST_FILE_END()
