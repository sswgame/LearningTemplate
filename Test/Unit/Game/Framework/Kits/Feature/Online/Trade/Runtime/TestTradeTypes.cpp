// TradeTypesTest — 거래 스냅샷의 쪽 찾기: 신청한 쪽이 0, 받은 쪽이 1, 거래 밖 계정과 무효 계정은 없음이다. 둘 다 확정해야 확정이다(nogpu).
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
