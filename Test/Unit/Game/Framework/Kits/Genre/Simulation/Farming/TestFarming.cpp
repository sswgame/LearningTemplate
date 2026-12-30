#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillageGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/CropCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmField.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestFarming )

// FarmingTest — 농사 키트: 밭 행동의 거절 이유, 물 준 날만 자람, 비 · 다시 자라는 작물, 계절이 지나 시듦, 상태 왕복,
// 출하함 정산(수확물 판매가 · 씨앗은 절반 · 모르는 아이템 0). 카탈로그는 글로 준다. 키트 Game_Farming(nogpu).

namespace
{
    constexpr const utf8* kCropXML = R"(<CropCatalog currency="Copper">
  <Crop id="turnip" name="Turnip" seed="turnip_seed" produce="turnip" days="2" seasons="Spring" seedPrice="20" sellPrice="60"/>
  <Crop id="tomato" name="Tomato" seed="tomato_seed" produce="tomato" days="3" regrow="2" seasons="Spring,Summer" seedPrice="30" sellPrice="40" harvest="2"/>
</CropCatalog>)";

    const sw::hashed_string kSpring{ "Spring" };
    const sw::hashed_string kSummer{ "Summer" };
    const sw::hashed_string kFall{ "Fall" };
    const sw::hashed_string kTurnip{ "turnip" };
    const sw::hashed_string kTurnipSeed{ "turnip_seed" };
    const sw::hashed_string kTomato{ "tomato" };
    const sw::hashed_string kTomatoSeed{ "tomato_seed" };

    /** @brief `FarmField::writeState` 의 타일 한 칸짜리 밭을 꾸밉니다. 깃발은 갈았음 1, 물 2, 다 자람 4, 시듦 8 입니다. */
    struct FarmFixtureTile
    {
        sw::hashed_string _cropID{};
        int32             _growth{ 0 };
        uint8             _flags{ 1 };
        uint8             _dryDays{ 0 };

        bool readInto( sw::FarmField& inoutField ) const
        {
            sw::Archive written;
            written << static_cast<int32>( 1 );
            written << static_cast<int32>( 1 );
            sw::StateIO::writeName( written, _cropID );
            written << _growth;
            written << _flags;
            written << _dryDays;
            return sw::StateBytesTestUtil::readFrom( written, inoutField );
        }
    };

    /** @brief 결정성 검사가 쓰는 밭 꾸러미입니다. 밭은 기본 생성자가 없어 `setup` 이 연다. */
    struct FarmFieldRun
    {
        sw::optional<sw::FarmField> _field{};

        SW_DECLARE_STATE_IO( sw::StateReadMode::InPlace )
        {
            io.value( *_field );
        }
    };
} // namespace

/**
 * @brief [FarmingTest] 밭 행동은 밭 밖 · 갈지 않음 · 이미 갊 · 모르는 씨앗 · 계절 밖 · 작물 있음 · 이미 물 줌 · 작물 없음 · 덜 자람을 이유로 거절한다
 */
SW_TEST_CASE( FarmingTest, FieldActionsReportWhyTheyFail )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField field{ 3, 2, catalog };

    SW_EXPECT_TRUE( field.till( 3, 0 ) == sw::FarmActionResult::OutOfBounds );
    SW_EXPECT_TRUE( field.water( 0, 0 ) == sw::FarmActionResult::NotTilled );
    SW_EXPECT_TRUE( field.plant( 0, 0, kTurnipSeed, kSpring ) == sw::FarmActionResult::NotTilled );
    SW_EXPECT_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::Done );
    SW_EXPECT_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::AlreadyTilled );
    SW_EXPECT_TRUE( field.plant( 0, 0, sw::hashed_string( "rock" ), kSpring ) == sw::FarmActionResult::UnknownSeed );
    SW_EXPECT_TRUE( field.plant( 0, 0, kTomatoSeed, kFall ) == sw::FarmActionResult::OutOfSeason );
    SW_EXPECT_TRUE( field.plant( 0, 0, kTurnipSeed, kSpring ) == sw::FarmActionResult::Done );
    SW_EXPECT_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::Occupied );
    SW_EXPECT_TRUE( field.plant( 0, 0, kTurnipSeed, kSpring ) == sw::FarmActionResult::Occupied );
    SW_EXPECT_TRUE( field.water( 0, 0 ) == sw::FarmActionResult::Done );
    SW_EXPECT_TRUE( field.water( 0, 0 ) == sw::FarmActionResult::AlreadyWatered );

    sw::hashed_string produce;
    int32             count = -1;
    SW_EXPECT_TRUE( field.harvest( 1, 0, produce, count ) == sw::FarmActionResult::NoCrop );
    SW_EXPECT_TRUE( field.harvest( 0, 0, produce, count ) == sw::FarmActionResult::NotReady );
    SW_EXPECT_EQUAL( 0, count );
    SW_EXPECT_EQUAL( 1u, field.getCropCount() );
}

/**
 * @brief [FarmingTest] 스프링클러는 상하좌우의 갈아 둔 칸에만 물을 준다
 */
SW_TEST_CASE( FarmingTest, SprinklerWatersTheFourNeighbours )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField field{ 3, 3, catalog };
    SW_REQUIRE_TRUE( field.till( 1, 0 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( field.till( 2, 1 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::Done );

    field.waterAround( sw::int2{ 1, 1 } );

    SW_EXPECT_TRUE( field.water( 1, 0 ) == sw::FarmActionResult::AlreadyWatered );
    SW_EXPECT_TRUE( field.water( 2, 1 ) == sw::FarmActionResult::AlreadyWatered );
    SW_EXPECT_TRUE( field.water( 0, 0 ) == sw::FarmActionResult::Done ); // 대각선은 젖지 않는다
    SW_EXPECT_TRUE( field.water( 0, 1 ) == sw::FarmActionResult::NotTilled );
}

/**
 * @brief [FarmingTest] 어제 물을 받은 작물만 하루 자라고, 자란 날이 `days` 에 닿으면 거둘 수 있다. 한 번 거두는 작물은 거두면 치워진다
 */
SW_TEST_CASE( FarmingTest, CropsGrowOnlyOnWateredDays )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField field{ 2, 2, catalog };
    SW_REQUIRE_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( field.plant( 0, 0, kTurnipSeed, kSpring ) == sw::FarmActionResult::Done );

    SW_REQUIRE_TRUE( field.water( 0, 0 ) == sw::FarmActionResult::Done );
    field.advanceDay( kSpring, false );
    SW_EXPECT_EQUAL( 1, field.findTile( 0, 0 )->_growth );
    SW_EXPECT_NEAR( 0.5f, field.computeGrowthRatio( 0, 0 ), 1.0e-6f );
    SW_EXPECT_TRUE( field.findTile( 0, 0 )->_bWatered == SW_FALSE ); // 물은 마른다

    field.advanceDay( kSpring, false ); // 물을 주지 않은 날은 자라지 않는다
    SW_EXPECT_EQUAL( 1, field.findTile( 0, 0 )->_growth );

    SW_REQUIRE_TRUE( field.water( 0, 0 ) == sw::FarmActionResult::Done );
    field.advanceDay( kSpring, false );
    SW_EXPECT_EQUAL( 1u, field.getReadyCount() );
    SW_EXPECT_NEAR( 1.0f, field.computeGrowthRatio( 0, 0 ), 1.0e-6f );

    sw::hashed_string produce;
    int32             count = 0;
    SW_REQUIRE_TRUE( field.harvest( 0, 0, produce, count ) == sw::FarmActionResult::Done );
    SW_EXPECT_EQUAL( kTurnip, produce );
    SW_EXPECT_EQUAL( 1, count );
    SW_EXPECT_EQUAL( 0u, field.getCropCount() );
    SW_EXPECT_TRUE( field.findTile( 0, 0 )->_bTilled == SW_TRUE ); // 거둬도 간 땅은 남는다
}

/**
 * @brief [FarmingTest] 비 오는 날은 갈아 둔 타일이 젖은 채 시작하고, 다시 자라는 작물은 거둔 뒤 남아 `regrow` 일 뒤 또 거둔다
 */
SW_TEST_CASE( FarmingTest, RainWatersAndRegrowingCropsStay )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField field{ 2, 1, catalog };
    SW_REQUIRE_TRUE( field.till( 1, 0 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( field.plant( 1, 0, kTomatoSeed, kSpring ) == sw::FarmActionResult::Done );

    field.advanceDay( kSpring, true ); // 어제 물이 없어 자라지 않고, 비로 젖는다
    SW_EXPECT_EQUAL( 0, field.findTile( 1, 0 )->_growth );
    SW_EXPECT_TRUE( field.findTile( 1, 0 )->_bWatered == SW_TRUE );
    SW_EXPECT_TRUE( field.findTile( 0, 0 )->_bWatered == SW_FALSE ); // 갈지 않은 땅은 젖지 않는다
    for ( int32 day = 0; day < 3; ++day )
    {
        field.advanceDay( kSummer, true );
    }
    SW_REQUIRE_EQUAL( 1u, field.getReadyCount() );

    sw::hashed_string produce;
    int32             count = 0;
    SW_REQUIRE_TRUE( field.harvest( 1, 0, produce, count ) == sw::FarmActionResult::Done );
    SW_EXPECT_EQUAL( kTomato, produce );
    SW_EXPECT_EQUAL( 2, count );
    SW_EXPECT_EQUAL( 1u, field.getCropCount() );
    SW_EXPECT_EQUAL( 1, field.findTile( 1, 0 )->_growth ); // days 3 - regrow 2

    field.advanceDay( kSummer, true );
    SW_EXPECT_EQUAL( 0u, field.getReadyCount() );
    field.advanceDay( kSummer, true );
    SW_EXPECT_EQUAL( 1u, field.getReadyCount() );
}

/**
 * @brief [FarmingTest] 결함: 가방이 차면 거둔 작물이 밭에서도 사라졌다. 다 담을 자리가 없으면 작물을 두고 `BagFull`, 비우면 거둔다. 시든 작물은 가방과 상관없이 치운다
 */
SW_TEST_CASE( FarmingTest, FullBagLeavesTheCropOnTheField )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::ItemCatalog items;
    catalog.fillItemCatalog( items, 2 );
    sw::Inventory bag{ items, 1 };
    SW_REQUIRE_EQUAL( 1, bag.addItem( kTomato, 1 ) ); // 한 개 자리만 남았다. 토마토는 두 개씩 거둔다
    sw::FarmField field{ 1, 1, catalog };
    SW_REQUIRE_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( field.plant( 0, 0, kTomatoSeed, kSpring ) == sw::FarmActionResult::Done );
    for ( int32 day = 0; day < 4; ++day )
    {
        field.advanceDay( kSpring, true );
    }
    SW_REQUIRE_EQUAL( 1u, field.getReadyCount() );

    sw::hashed_string produce;
    int32             count = -1;
    SW_EXPECT_TRUE( field.harvest( 0, 0, produce, count, &bag ) == sw::FarmActionResult::BagFull );
    SW_EXPECT_EQUAL( 0, count );
    SW_EXPECT_EQUAL( 1u, field.getReadyCount() );

    SW_REQUIRE_TRUE( bag.consumeItem( kTomato, 1 ) );
    SW_EXPECT_TRUE( field.harvest( 0, 0, produce, count, &bag ) == sw::FarmActionResult::Done );
    SW_EXPECT_EQUAL( 2, count );

    SW_REQUIRE_EQUAL( 2, bag.addItem( kTomato, 2 ) );
    field.advanceDay( kFall, false );
    SW_EXPECT_TRUE( field.harvest( 0, 0, produce, count, &bag ) == sw::FarmActionResult::Done );
    SW_EXPECT_EQUAL( 0u, field.getCropCount() );
}

/**
 * @brief [FarmingTest] 수확 품질은 자라는 동안 물을 거른 날 수가 정한다: 하루도 거르지 않으면 2, 하루 거르면 1, 더 거르면 보통. 단계 줄이 없는 카탈로그는 늘 보통이다.
 *        다시 자라는 작물은 거둔 뒤의 날만 다시 센다. 거른 날은 저장을 넘긴다
 */
SW_TEST_CASE( FarmingTest, DryDaysDecideTheHarvestQuality )
{
    constexpr const utf8* kQualityXML = R"(<CropCatalog currency="Copper">
  <Crop id="turnip" name="Turnip" seed="turnip_seed" produce="turnip" days="2" seasons="Spring" seedPrice="20" sellPrice="60"/>
  <Crop id="tomato" name="Tomato" seed="tomato_seed" produce="tomato" days="3" regrow="2" seasons="Spring,Summer" seedPrice="30" sellPrice="40" harvest="2"/>
  <HarvestQuality quality="1" maxDryDays="1"/>
  <HarvestQuality quality="2" maxDryDays="0"/>
</CropCatalog>)";
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kQualityXML, "FarmingTest" ) );
    SW_EXPECT_EQUAL( 2, catalog.findHarvestQuality( 0 ) );
    SW_EXPECT_EQUAL( 1, catalog.findHarvestQuality( 1 ) );
    SW_EXPECT_EQUAL( 0, catalog.findHarvestQuality( 2 ) );
    sw::CropCatalog plain;
    SW_REQUIRE_TRUE( plain.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    SW_EXPECT_EQUAL( 0, plain.findHarvestQuality( 0 ) );

    // 칸 0 은 날마다 물을 주고, 칸 1 은 하루, 칸 2 는 이틀 거른다(순무는 물 받은 이틀이면 다 자란다)
    sw::FarmField field{ 3, 1, catalog };
    for ( int32 x = 0; x < 3; ++x )
    {
        SW_REQUIRE_TRUE( field.till( x, 0 ) == sw::FarmActionResult::Done );
        SW_REQUIRE_TRUE( field.plant( x, 0, kTurnipSeed, kSpring ) == sw::FarmActionResult::Done );
    }
    for ( int32 day = 0; day < 4; ++day )
    {
        for ( int32 x = 0; x < 3; ++x )
        {
            if ( day >= x && field.findTile( x, 0 )->_bReady == SW_FALSE )
                SW_REQUIRE_TRUE( field.water( x, 0 ) == sw::FarmActionResult::Done );
        }
        field.advanceDay( kSpring, false );
    }
    SW_REQUIRE_EQUAL( 3u, field.getReadyCount() );
    SW_EXPECT_EQUAL( 0, field.computeHarvestQuality( 2, 0 ) );
    SW_EXPECT_EQUAL( 1, field.computeHarvestQuality( 1, 0 ) );
    SW_EXPECT_EQUAL( 2, field.computeHarvestQuality( 0, 0 ) );

    // 저장을 넘긴 밭도 같은 품질을 낸다
    sw::Archive written;
    field.writeState( written );
    sw::FarmField restored{ 3, 1, catalog };
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::readFrom( written, restored ) );
    SW_EXPECT_EQUAL( 1, restored.computeHarvestQuality( 1, 0 ) );

    // 품질 2 는 보통 순무와 다른 칸에 쌓인다. 자리가 없으면 `BagFull` 이다
    sw::ItemCatalog items;
    catalog.fillItemCatalog( items, 99 );
    sw::Inventory bag{ items, 1 };
    SW_REQUIRE_EQUAL( 1, bag.addItem( kTurnip, 1 ) );
    sw::hashed_string produce;
    int32             count = 0;
    SW_EXPECT_TRUE( field.harvest( 0, 0, produce, count, &bag ) == sw::FarmActionResult::BagFull );
    SW_EXPECT_TRUE( field.harvest( 2, 0, produce, count, &bag ) == sw::FarmActionResult::Done ); // 보통 순무는 같은 칸에 겹친다
    SW_EXPECT_EQUAL( 0, field.computeHarvestQuality( 2, 0 ) );                                    // 거둔 칸은 비었다

    // 다시 자라는 토마토: 첫 수확까지 하루 거르고(품질 1), 거둔 뒤 이틀은 거르지 않는다(품질 2)
    sw::FarmField regrow{ 1, 1, catalog };
    SW_REQUIRE_TRUE( regrow.till( 0, 0 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( regrow.plant( 0, 0, kTomatoSeed, kSpring ) == sw::FarmActionResult::Done );
    regrow.advanceDay( kSpring, true ); // 심은 날은 물을 받지 못했다
    for ( int32 day = 0; day < 3; ++day )
    {
        regrow.advanceDay( kSpring, true );
    }
    SW_REQUIRE_EQUAL( 1u, regrow.getReadyCount() );
    SW_EXPECT_EQUAL( 1, regrow.computeHarvestQuality( 0, 0 ) );
    SW_REQUIRE_TRUE( regrow.harvest( 0, 0, produce, count ) == sw::FarmActionResult::Done );
    regrow.advanceDay( kSpring, true );
    regrow.advanceDay( kSpring, true );
    SW_REQUIRE_EQUAL( 1u, regrow.getReadyCount() );
    SW_EXPECT_EQUAL( 2, regrow.computeHarvestQuality( 0, 0 ) );
}

/**
 * @brief [FarmingTest] 새 계절에 자라지 않는 작물은 다 자랐어도 시들고, 거두면 아무것도 없이 치워진다
 */
SW_TEST_CASE( FarmingTest, CropsWitherOutOfSeason )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField field{ 1, 1, catalog };
    SW_REQUIRE_TRUE( field.till( 0, 0 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( field.plant( 0, 0, kTurnipSeed, kSpring ) == sw::FarmActionResult::Done );
    field.advanceDay( kSpring, true );
    field.advanceDay( kSpring, true );
    field.advanceDay( kSpring, true );
    SW_REQUIRE_EQUAL( 1u, field.getReadyCount() );

    field.advanceDay( kSummer, false );
    SW_EXPECT_TRUE( field.findTile( 0, 0 )->_bWithered == SW_TRUE );
    SW_EXPECT_EQUAL( 0u, field.getReadyCount() );

    sw::hashed_string produce;
    int32             count = -1;
    SW_REQUIRE_TRUE( field.harvest( 0, 0, produce, count ) == sw::FarmActionResult::Done );
    SW_EXPECT_TRUE( produce.empty() );
    SW_EXPECT_EQUAL( 0, count );
    SW_EXPECT_EQUAL( 0u, field.getCropCount() );
}

/**
 * @brief [FarmingTest] 밭 상태는 작물 · 자람 · 상태 깃발을 그대로 되살린다. 밭이 커진 설정은 같은 좌표로 읽고, 줄어 밖에 작물이 남으면 거절하고 그대로다(감사 A-6)
 */
SW_TEST_CASE( FarmingTest, FieldStateRoundTrips )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField original{ 2, 2, catalog };
    SW_REQUIRE_TRUE( original.till( 1, 1 ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( original.plant( 1, 1, kTomatoSeed, kSpring ) == sw::FarmActionResult::Done );
    SW_REQUIRE_TRUE( original.water( 1, 1 ) == sw::FarmActionResult::Done );
    original.advanceDay( kSpring, true );

    sw::Archive written;
    original.writeState( written );
    sw::FarmField restored{ 2, 2, catalog };
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    const sw::FarmField::Tile* pTile = restored.findTile( 1, 1 );
    SW_REQUIRE_TRUE( pTile != nullptr );
    SW_EXPECT_EQUAL( kTomato, pTile->_cropID );
    SW_EXPECT_EQUAL( 1, pTile->_growth );
    SW_EXPECT_TRUE( pTile->_bTilled == SW_TRUE );
    SW_EXPECT_TRUE( pTile->_bWatered == SW_TRUE );
    SW_EXPECT_TRUE( restored.findTile( 0, 0 )->_bTilled == SW_FALSE );

    sw::FarmField wider{ 3, 2, catalog };
    sw::Archive again( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( wider.readState( again ) );
    SW_REQUIRE_TRUE( wider.findTile( 1, 1 ) != nullptr );
    SW_EXPECT_EQUAL( kTomato, wider.findTile( 1, 1 )->_cropID );
    SW_EXPECT_TRUE( wider.findTile( 2, 1 )->hasCrop() == false );

    sw::FarmField narrower{ 1, 1, catalog };
    sw::Archive third( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( narrower.readState( third ) ); // (1, 1) 의 토마토가 줄어든 밭 밖이다 — 버리지 않는다
    SW_EXPECT_EQUAL( 0u, narrower.getCropCount() );
}

/**
 * @brief [FarmingTest] 출하함은 가방에 있는 만큼만 받고, 하루 끝에 수확물은 판매가 · 씨앗은 씨앗값의 절반으로 팔아 지갑에 더한 뒤 빈다
 */
SW_TEST_CASE( FarmingTest, ShippingBinSellsAtCatalogPrices )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::ItemCatalog items;
    catalog.fillItemCatalog( items, 99 );
    sw::Inventory bag{ items, 4 };
    SW_REQUIRE_EQUAL( 3, bag.addItem( kTurnip, 3 ) );
    SW_REQUIRE_EQUAL( 2, bag.addItem( kTurnipSeed, 2 ) );

    sw::FarmShippingBin bin;
    SW_EXPECT_TRUE( bin.shipItem( bag, kTurnip, 3 ) );
    SW_EXPECT_FALSE( bin.shipItem( bag, kTurnip, 1 ) ); // 가방에 남은 것이 없다
    SW_EXPECT_FALSE( bin.shipItem( bag, kTurnipSeed, 0 ) );
    SW_EXPECT_TRUE( bin.shipItem( bag, kTurnipSeed, 2 ) );
    SW_EXPECT_EQUAL( 5, bin.getShippedItemCount() );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( kTurnip ) );

    sw::Wallet wallet;
    SW_EXPECT_EQUAL( int64( 3 * 60 + 2 * 10 ), bin.settleShipping( catalog, wallet ) );
    SW_EXPECT_EQUAL( int64( 200 ), wallet.getBalance( sw::hashed_string( "Copper" ) ) );
    SW_EXPECT_EQUAL( 0, bin.getShippedItemCount() );
    SW_EXPECT_EQUAL( int64( 0 ), bin.settleShipping( catalog, wallet ) );
    SW_EXPECT_EQUAL( 0, catalog.findSellPrice( sw::hashed_string( "rock" ) ) );
}

/**
 * @brief [FarmingTest] 결함: 밭 상태가 음수 자람만 보았다. 모르는 작물(타일이 영영 막힌다), 자란 날 없이 다 자란 표시, 다 자란 날을 넘는 자람, 갈지 않은 땅의 작물 · 물, 작물 없는 표시, 모르는 깃발을 거절하고 밭을 둔다
 */
SW_TEST_CASE( FarmingTest, FieldStateRefusesImpossibleTiles )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmField field{ 1, 1, catalog };

    SW_REQUIRE_TRUE( ( FarmFixtureTile{ kTurnip, 1, 1 } ).readInto( field ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 1, field.findTile( 0, 0 )->_growth );
    SW_REQUIRE_TRUE( ( FarmFixtureTile{ kTurnip, 2, 1 | 4 } ).readInto( field ) ); // 다 자랐다
    SW_REQUIRE_TRUE( ( FarmFixtureTile{ kTurnip, 1, 1 } ).readInto( field ) );

    SW_EXPECT_FALSE( ( FarmFixtureTile{ sw::hashed_string( "rock" ), 0, 1 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ kTurnip, -1, 1 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ kTurnip, 3, 1 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ kTurnip, 1, 1 | 4 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ kTurnip, 2, 1 | 4 | 8 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ kTurnip, 1, 0 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ {}, 0, 2 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ {}, 1, 1 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ {}, 0, 1 | 4 } ).readInto( field ) );
    SW_EXPECT_FALSE( ( FarmFixtureTile{ {}, 0, 16 } ).readInto( field ) );
    SW_EXPECT_EQUAL( kTurnip, field.findTile( 0, 0 )->_cropID );
    SW_EXPECT_EQUAL( 1, field.findTile( 0, 0 )->_growth );
}

/**
 * @brief [FarmingTest] 결함: 출하함이 같은 아이템의 줄 둘을 합쳐 int32 를 넘겼고, 정산이 값 x 개수를 32 비트로 곱해 넘쳤다. 조각은 합치지 않고, 상태를 지난 큰 개수도 64 비트로 정산한다
 */
SW_TEST_CASE( FarmingTest, ShippingBinKeepsLargeStacksApartAndSettlesIn64Bits )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    sw::FarmShippingBin bin;
    bin.addItem( kTurnip, 0x7FFFFFFF );
    bin.addItem( kTurnip, 0x7FFFFFFF );
    bin.addItem( kTurnip, 0 );     // 넣지 않는다
    bin.addItem( kTurnip, 1, -1 ); // 음수 품질도 넣지 않는다
    SW_EXPECT_EQUAL( 0x7FFFFFFF, bin.getShippedItemCount() ); // 합은 int32 상한에서 멈춘다

    sw::Archive written;
    bin.writeState( written );
    sw::FarmShippingBin restored;
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    sw::Wallet  wallet;
    const int64 expected = int64( 0x7FFFFFFF ) * 60 * 2;
    SW_EXPECT_EQUAL( expected, restored.settleShipping( catalog, wallet ) );
    SW_EXPECT_EQUAL( expected, wallet.getBalance( sw::hashed_string( "Copper" ) ) );
}

/**
 * @brief [FarmingTest] 출하함은 가방에서 꺼낸 묶음의 품질을 싣고, 상태를 지난 뒤에도 품질별 값(`<HarvestQuality sellPercent>`)으로 판다. 배율을 적지 않은 품질은 판매가 그대로다
 * @details 변이: `FarmShippingBin::shipItem` 이 `consumeItem` 으로 빼고 id · 수만 적으면 품질 2 순무도 60 에 팔려 정산이 360 이다.
 */
SW_TEST_CASE( FarmingTest, ShippingBinPaysByTheStackQuality )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CropCatalog currency="Copper">
  <Crop id="turnip" name="Turnip" seed="turnip_seed" produce="turnip" days="2" seasons="Spring" seedPrice="20" sellPrice="60"/>
  <HarvestQuality quality="2" maxDryDays="0" sellPercent="150"/>
  <HarvestQuality quality="1" maxDryDays="1"/>
</CropCatalog>)",
                                                   "FarmingTest" ) );
    SW_EXPECT_EQUAL( 150, catalog.findSellPercent( 2 ) );
    SW_EXPECT_EQUAL( 100, catalog.findSellPercent( 1 ) );
    SW_EXPECT_EQUAL( 100, catalog.findSellPercent( 0 ) ); // 줄이 없는 품질
    sw::ItemCatalog items;
    catalog.fillItemCatalog( items, 99 );
    sw::Inventory bag{ items, 4 };
    SW_REQUIRE_EQUAL( 2, bag.addItem( kTurnip, 2 ) );
    SW_REQUIRE_EQUAL( 3, bag.addItem( kTurnip, 3, 2 ) );
    SW_REQUIRE_EQUAL( 1, bag.addItem( kTurnip, 1, 1 ) );

    sw::FarmShippingBin bin;
    SW_REQUIRE_TRUE( bin.shipItem( bag, kTurnip, 6 ) );
    SW_EXPECT_EQUAL( 6, bin.getShippedItemCount() );
    sw::Archive written;
    bin.writeState( written );
    sw::FarmShippingBin restored;
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    sw::Wallet wallet;
    SW_EXPECT_EQUAL( int64( 2 * 60 + 3 * 90 + 1 * 60 ), restored.settleShipping( catalog, wallet ) );
    SW_EXPECT_EQUAL( 0, restored.getShippedItemCount() );
}

/**
 * @brief [FarmingTest] 출하함 상태에 빈 조각이 실려 있으면 거절하고 든 것을 그대로 둔다. 같은 꼴에 찬 조각을 실으면 읽힌다
 * @details 변이: `FarmShippingBin::serializeState` 의 빈 조각 검사 줄을 지우면 빈 조각 바이트가 읽혀 든 것이 0 개가 된다.
 */
SW_TEST_CASE( FarmingTest, ShippingBinStateRefusesAnEmptyPiece )
{
    const auto makeState = []( const sw::InventorySlot& piece, sw::Archive& outWritten )
    {
        outWritten << static_cast<int32>( 1 ); // 조각 하나
        sw::StateIO       io( outWritten );
        sw::InventorySlot written = piece;
        sw::Inventory::serializeSlot( io, written );
    };
    sw::InventorySlot filled;
    filled._itemID = kTurnip;
    filled._count  = 3;
    sw::Archive filledBytes;
    makeState( filled, filledBytes );
    sw::Archive emptyBytes;
    makeState( sw::InventorySlot{}, emptyBytes );

    sw::FarmShippingBin bin;
    bin.addItem( kTurnip, 2 );
    SW_EXPECT_FALSE( sw::StateBytesTestUtil::readFrom( emptyBytes, bin ) );
    SW_EXPECT_EQUAL( 2, bin.getShippedItemCount() );
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::readFrom( filledBytes, bin ) ); // 손으로 꾸민 꼴 자체는 맞다
    SW_EXPECT_EQUAL( 3, bin.getShippedItemCount() );
}

/**
 * @brief [FarmingTest] 결정성: 칸마다 갈기 · 심기 · 물 · 거두기를 걸음 번호로 돌리고 비와 계절(봄 → 여름 → 가을)을 넘긴 밭은 같은 바이트를 내고, 중간에 쓰고 읽은 밭도 같게 이어 돈다
 */
SW_TEST_CASE( FarmingTest, FieldDeterminism )
{
    sw::CropCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCropXML, "FarmingTest" ) );
    constexpr int32 kWidth  = 4;
    constexpr int32 kHeight = 3;
    const auto      setup   = [&catalog, kWidth, kHeight]( FarmFieldRun& run )
    {
        run._field.emplace( kWidth, kHeight, catalog );
        return true;
    };
    const auto step = []( FarmFieldRun& run, int32 stepIndex )
    {
        sw::FarmField& field = *run._field;
        const sw::hashed_string& season = stepIndex < 30 ? kSpring : ( stepIndex < 60 ? kSummer : kFall );
        for ( int32 y = 0; y < kHeight; ++y )
        {
            for ( int32 x = 0; x < kWidth; ++x )
            {
                sw::hashed_string produce;
                int32             count = 0;
                switch ( ( stepIndex + x + y * kWidth ) % 6 )
                {
                    case 0:
                        (void)field.till( x, y );
                        break;
                    case 1:
                        (void)field.plant( x, y, x % 2 == 0 ? kTurnipSeed : kTomatoSeed, season );
                        break;
                    case 2:
                    case 3:
                        if ( stepIndex % 3 != 0 )
                            (void)field.water( x, y );
                        break;
                    case 4:
                        (void)field.harvest( x, y, produce, count );
                        break;
                    default:
                        break;
                }
            }
        }
        field.advanceDay( season, stepIndex % 7 == 0 );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<FarmFieldRun>( setup, step, 90 ) );
}

/**
 * @brief [FarmingTest] 말 걸기는 반경(3 m, 높이 무시) 안의 가장 가까운 마을 사람의 일정에 끼어들고, 아무도 없으면 아무 일도 없다
 */
SW_TEST_CASE( FarmingTest, TalkInterruptsTheNearestVillagerInReach )
{
    sw::ScheduleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<Schedules><Place id="home" position="0 0 0"/><Interrupt id="Talk" priority="10" timeout="20"/>
  <NPC id="far" home="home" speed="10"><Routine id="r"><Block start="9:00" end="10:00" activity="GoTo" place="home"/></Routine></NPC>
  <NPC id="near" home="home" speed="10"><Routine id="r"><Block start="9:00" end="10:00" activity="GoTo" place="home"/></Routine></NPC></Schedules>)",
                                                   "FarmTalk" ) );
    sw::GameObjectManager             manager;
    sw::GameObject*                   pObject  = manager.createGameObject( sw::hashed_string( "Farm" ) );
    sw::FarmVillageGameModeComponent* pVillage = pObject->addComponent<sw::FarmVillageGameModeComponent>();
    SW_REQUIRE_TRUE( pVillage != nullptr );
    sw::ScheduleSimulation& schedule = sw::test::ReflectedFieldRead::edit<sw::ScheduleSimulation>( *pVillage, "_schedule" );
    SW_REQUIRE_TRUE( schedule.initialize( catalog, sw::ScheduleSimulationRules{}, 6 * 60 ) );
    const int32             farIndex     = schedule.findNPCIndex( sw::hashed_string( "far" ) ).value();
    const int32             nearIndex    = schedule.findNPCIndex( sw::hashed_string( "near" ) ).value();
    sw::vector<sw::float3>& listPosition = sw::test::ReflectedFieldRead::edit<sw::vector<sw::float3>>( *pVillage, "_listPosition" );
    listPosition.assign( 2, sw::float3{} );
    listPosition[static_cast<size_t>( farIndex )]  = sw::float3{ 2.8f, 0.0f, 0.0f };
    listPosition[static_cast<size_t>( nearIndex )] = sw::float3{ 2.0f, 5.0f, 0.0f };

    SW_EXPECT_FALSE( pVillage->talkToVillager( sw::float3{ 100.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( schedule.getInterruptions( nearIndex ).empty() );
    SW_EXPECT_EQUAL( 0, sw::test::ReflectedFieldRead::read<int32>( *pVillage, "_talkCount" ) );

    SW_EXPECT_TRUE( pVillage->talkToVillager( sw::float3{} ) );
    SW_EXPECT_EQUAL( size_t( 1 ), schedule.getInterruptions( nearIndex ).size() );
    SW_EXPECT_TRUE( schedule.getInterruptions( farIndex ).empty() );
    SW_EXPECT_EQUAL( 1, sw::test::ReflectedFieldRead::read<int32>( *pVillage, "_talkCount" ) );
}

SW_TEST_FILE_END()
