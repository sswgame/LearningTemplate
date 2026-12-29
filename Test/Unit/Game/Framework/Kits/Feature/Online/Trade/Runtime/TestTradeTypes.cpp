// TradeTypesTest — 거래 스냅샷의 쪽 찾기: 신청한 쪽이 0, 받은 쪽이 1, 거래 밖 계정과 무효 계정은 없음이다. 둘 다 확정해야 확정이다(nogpu).
// 클라이언트가 비추는 스냅샷은 지난 거래의 늦은 알림이 덮지 않는다. 서버 개체 슬롯의 거래 다리도 본다.
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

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
    client.onPush( NetMessageKey<TradeUpdatePush>{}, makeNotification( 5, 1000, 1500, TradeState::Open ) );
    SW_EXPECT_EQUAL( uint64{ 5 }, client.getSnapshot()._tradeID );
    client.onPush( NetMessageKey<TradeUpdatePush>{}, makeNotification( 6, 2000, 2000, TradeState::Open ) );
    SW_EXPECT_EQUAL( uint64{ 6 }, client.getSnapshot()._tradeID ); // 새 거래는 덮는다
    client.onPush( NetMessageKey<TradeClosedPush>{}, makeNotification( 5, 1000, 2500, TradeState::Cancelled ) );
    SW_EXPECT_EQUAL( uint64{ 6 }, client.getSnapshot()._tradeID ); // 옛 거래가 더 늦게 갱신됐어도 먼저 만든 거래다
    client.onPush( NetMessageKey<TradeUpdatePush>{}, makeNotification( 6, 2000, 1900, TradeState::Invited ) );
    SW_EXPECT_TRUE( client.getSnapshot()._state == TradeState::Open ); // 같은 거래는 갱신 시각으로 가린다
    client.onPush( NetMessageKey<TradeClosedPush>{}, makeNotification( 6, 2000, 2600, TradeState::Settled ) );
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

/**
 * @brief [TradeTypesTest] 품질 묶음은 거래에 올릴 수 없다 — 원장은 id 와 수량만 옮겨, 올리면 받는 쪽에서 보통 묶음이 된다. 같은 아이템의 보통 묶음은 올라간다
 * @details 변이: `TradeClient::makeLegs` 의 품질 조건(`_quality != 0`)을 지우면 품질 2 묶음이 `item.ore` 다리로 올라가 첫 단언이 진다.
 *          가방의 칸이 원장 다리가 되는 길은 이 함수 하나라, 이 거절이 품질 묶음과 원장 사이의 경계다.
 */
SW_TEST_CASE( TradeTypesTest, QualityStackIsNotTradable )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="ore" maxStack="9"/></ItemCatalog>)", "TradeTypesTest" ) );
    Inventory           bag{ catalog, 2 };
    const hashed_string ore( "ore" );
    SW_REQUIRE_EQUAL( 2, bag.addItem( ore, 2, 2 ) ); // 0 번 칸: 품질 2
    SW_REQUIRE_EQUAL( 3, bag.addItem( ore, 3 ) );    // 1 번 칸: 보통
    const ItemAssetIDResolver toAssetID = []( const hashed_string& itemID, string& outAssetID )
    {
        outAssetID = "item.";
        outAssetID += itemID.c_str();
        return true;
    };

    vector<LedgerAssetAmount> listLeg;
    SW_EXPECT_TRUE( TradeClient::makeLegs( bag, { 0 }, toAssetID, listLeg ) == TradeResult::NotTradable );
    SW_EXPECT_TRUE( TradeClient::makeLegs( bag, { 1, 0 }, toAssetID, listLeg ) == TradeResult::NotTradable ); // 한 칸이라도 품질 묶음이면 올리지 못한다
    SW_REQUIRE_TRUE( TradeClient::makeLegs( bag, { 1 }, toAssetID, listLeg ) == TradeResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLeg.size() );
    SW_EXPECT_TRUE( listLeg[0]._assetID == LedgerAssetID::parseOrEmpty( "item.ore" ) );
    SW_EXPECT_TRUE( listLeg[0]._amount == 3 );
}

SW_TEST_FILE_END()
