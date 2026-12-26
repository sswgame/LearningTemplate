// TradeTypesTest — 거래 스냅샷의 쪽 찾기: 신청한 쪽이 0, 받은 쪽이 1, 거래 밖 계정과 무효 계정은 없음이다. 둘 다 확정해야 확정이다(nogpu).
// 클라이언트가 비추는 스냅샷은 지난 거래의 늦은 알림이 덮지 않는다. 서버 개체 슬롯의 거래 다리도 본다.
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTradeTypes )

using namespace sw;

/** @brief [TradeTypesTest] 쪽 번호는 계정으로 찾고, 거래 밖 · 무효 계정은 없음이다. 두 쪽이 모두 확정해야 확정이다 */
SW_TEST_CASE( TradeTypesTest, FindsSideByAccountAndNeedsBothConfirmations )
{
    TradeSnapshot snapshot;
    snapshot._arrSide[0]._accountID = 7;
    snapshot._arrSide[1]._accountID = 9;
    SW_EXPECT_EQUAL( 0, snapshot.findSideIndex( 7 ).value_or( -1 ) );
    SW_EXPECT_EQUAL( 1, snapshot.findSideIndex( 9 ).value_or( -1 ) );
    SW_EXPECT_FALSE( snapshot.findSideIndex( 8 ).has_value() );
    SW_EXPECT_FALSE( snapshot.findSideIndex( kInvalidAccountID ).has_value() );

    SW_EXPECT_FALSE( snapshot.isBothConfirmed() );
    snapshot._arrSide[0]._bConfirmed = SW_TRUE;
    SW_EXPECT_FALSE( snapshot.isBothConfirmed() );
    snapshot._arrSide[1]._bConfirmed = SW_TRUE;
    SW_EXPECT_TRUE( snapshot.isBothConfirmed() );
}

/**
 * @brief [TradeTypesTest] 새 거래를 비추는 클라이언트는 지난 거래의 늦은 닫힘 알림을 받아도 새 거래를 그대로 비춘다
 * @details 결함: 거래 id 가 다르기만 하면 덮어, 늦게 온 옛 거래가 진행 중인 거래를 화면에서 지웠다. 확정(`confirm`)도 이 스냅샷의 버전을 싣는다.
 */
SW_TEST_CASE( TradeTypesTest, LateUpdateOfAnOlderTradeDoesNotReplaceTheCurrentOne )
{
    const auto makeNotification = []( uint64 tradeID, int64 created, int64 updated, TradeState state )
    {
        TradeNotification notification;
        notification._snapshot._tradeID = tradeID;
        notification._snapshot._created = UnixMilliseconds{ created };
        notification._snapshot._updated = UnixMilliseconds{ updated };
        notification._snapshot._state   = state;
        return notification;
    };
    TradeClient client;
    client.onPush( TradeMethod::Update{}, makeNotification( 5, 1000, 1500, TradeState::Open ) );
    SW_EXPECT_EQUAL( uint64{ 5 }, client.getSnapshot()._tradeID );
    client.onPush( TradeMethod::Update{}, makeNotification( 6, 2000, 2000, TradeState::Open ) );
    SW_EXPECT_EQUAL( uint64{ 6 }, client.getSnapshot()._tradeID ); // 새 거래는 덮는다
    client.onPush( TradeMethod::Closed{}, makeNotification( 5, 1000, 2500, TradeState::Cancelled ) );
    SW_EXPECT_EQUAL( uint64{ 6 }, client.getSnapshot()._tradeID ); // 옛 거래가 더 늦게 갱신됐어도 먼저 만든 거래다
    client.onPush( TradeMethod::Update{}, makeNotification( 6, 2000, 1900, TradeState::Invited ) );
    SW_EXPECT_TRUE( client.getSnapshot()._state == TradeState::Open ); // 같은 거래는 갱신 시각으로 가린다
    client.onPush( TradeMethod::Closed{}, makeNotification( 6, 2000, 2600, TradeState::Settled ) );
    SW_EXPECT_TRUE( client.getSnapshot()._state == TradeState::Settled );
}

/** @brief [TradeTypesTest] 서버 개체 슬롯의 거래 다리는 개체 자산 id 양 1 이다. 서버 id 없이 상태만 있는 슬롯은 거래할 수 없다 */
SW_TEST_CASE( TradeTypesTest, ServerItemSlotTradesByInstanceAsset )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head"/></ItemCatalog>)", "TradeTypesTest" ) );
    Inventory     bag{ catalog, 2 };
    InventorySlot serverItem{};
    serverItem._itemID       = hashed_string( "core" );
    serverItem._count        = 1;
    serverItem._instanceID   = 0xab;
    serverItem._enhanceLevel = 3;
    InventorySlot localItem  = serverItem;
    localItem._instanceID    = 0;
    SW_REQUIRE_TRUE( bag.addStack( serverItem ) );
    SW_REQUIRE_TRUE( bag.addStack( localItem ) );
    const ItemAssetIDResolver toAssetID = []( const hashed_string& itemID, string& outAssetID )
    {
        outAssetID = "item.";
        outAssetID += itemID.c_str();
        return true;
    };

    vector<LedgerAssetAmount> listLeg;
    SW_EXPECT_TRUE( TradeClient::makeLegs( bag, { 0 }, toAssetID, listLeg ) == TradeResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLeg.size() );
    SW_EXPECT_TRUE( listLeg[0]._assetID == LedgerAssetID::parseOrEmpty( "item.core-00000000000000ab" ) );
    SW_EXPECT_TRUE( TradeClient::makeLegs( bag, { 1 }, toAssetID, listLeg ) == TradeResult::NotTradable );
}

SW_TEST_FILE_END()
