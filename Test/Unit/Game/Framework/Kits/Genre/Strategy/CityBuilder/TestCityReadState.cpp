#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CityCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CitySimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCityReadState )
using namespace sw;

namespace
{
    /** @struct CitySimulationTestAccess @brief `CitySimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CitySimulationTestAccess
    {
        static constexpr const utf8* kIsHouseServed = "isHouseServed";

        static bool isHouseServed( const CitySimulation& self, const CitySimulation::Building& house, int32 serviceIndex ) { return test::ReflectedMethod<bool( const CitySimulation::Building&, int32 )>::call( self, kIsHouseServed, house, serviceIndex ); }
    };
} // namespace

// CityReadStateTest — 도시 상태 바이트의 신뢰 경계: 타일 · 건물 · 일꾼이 서로 맞지 않는 값과 범위 밖 값을 거절하고 도시를 그대로 둔다.
// 꾸민 바이트의 리플렉션 칸은 도시 하나의 칸을 바꿔 코덱으로 쓰고, 타일 · 건물 · 일꾼 · 타이머 손 본문만 `writeState` 형식을 손으로 적는다. 칸마다 맞는 값을 기본으로 두고 한 칸씩 망가뜨린다.

namespace
{
    // CitySimulation 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const char* kFieldStepCount = "_stepCount";

    sw::CityStepCount getStepCount( const sw::CitySimulation& city )
    {
        return sw::test::ReflectedFieldRead::readReference<sw::CityStepCount>( city, kFieldStepCount );
    }

    constexpr int32       kCitySize   = 4;
    constexpr const utf8* kCatalogXML = R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="2.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="1.5" immigrationJobMargin="4" immigrationMaxIdleRatio="0.25" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="3" wagePerWorkerPerMonth="0.5" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Service id="Water" name="Water" color="0.25,0.5,0.95,1"/>
  <Service id="Tax" name="Tax" color="0.95,0.55,0.15,1" tax="true"/>
  <Good id="grain" name="Grain"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="garden" name="Garden" type="Decoration" size="2" cost="1"/>
  <HouseLevel name="Hut" population="5"/>
</CityCatalog>)";

    /** @brief 도로 (0,0) (1,0), 집 (1,1), 집에서 나온 일꾼 하나인 도시를 꾸밉니다. */
    struct CityFixture
    {
        const sw::CityCatalog*       _pCatalog{ nullptr };
        sw::vector<sw::CitySimulation::Tile>     _listTile{};
        sw::vector<sw::CitySimulation::Building> _listBuilding{};
        sw::vector<sw::CityWalker>   _listWalker{};
        uint64                       _stepTicks{ 20 };
        sw::optional<uint64>         _waterServedTicks{}; ///< 첫 서비스 행(Water)을 받은 걸음
        float32                      _floodFertility{ 0.8f };
        float32                      _wageDebt{ 0.5f };
        int32                        _workforce{ 2 };
        int32                        _employed{ 1 };
        uint8                        _bRoadsDirty{ SW_FALSE };

        static size_t toIndex( int32 x, int32 y ) { return sw::MathUtil::multiplySize( y, kCitySize ) + static_cast<size_t>( x ); }

        explicit CityFixture( const sw::CityCatalog& catalog )
            : _pCatalog{ &catalog }
            , _listTile{}
        {
            _listTile.resize( static_cast<size_t>( kCitySize * kCitySize ), sw::CitySimulation::Tile{} );
            _listTile[toIndex( 0, 0 )]._bRoad         = SW_TRUE;
            _listTile[toIndex( 0, 0 )]._roadComponent = 0;
            _listTile[toIndex( 1, 0 )]._bRoad         = SW_TRUE;
            _listTile[toIndex( 1, 0 )]._roadComponent = 0;
            _listTile[toIndex( 1, 1 )]._buildingIndex = 0;

            sw::CitySimulation::Building hut;
            hut._pDef       = catalog.findBuilding( "hut" );
            hut._origin     = sw::int2{ 1, 1 };
            hut._accessTile = sw::int2{ 1, 0 };
            hut._population = 3;
            _listBuilding.push_back( hut );

            sw::CityWalker walker;
            walker._tile         = sw::int2{ 1, 0 };
            walker._nextTile     = sw::int2{ 0, 0 };
            walker._homeBuilding = 0;
            walker._stepsLeft    = 4;
            _listWalker.push_back( walker );
        }

        /** @brief 행 id 목록(땅 · 서비스)입니다 — 도시가 행 번호로 든 값 앞에 온다. */
        template <typename TDef>
        static void writeRows( sw::Archive& outArchive, const sw::vector<TDef>& listDef )
        {
            outArchive << static_cast<uint32>( listDef.size() );
            for ( const TDef& def : listDef )
            {
                sw::StateIO::writeName( outArchive, def._id );
            }
        }

        static void writeTiles( sw::Archive& outArchive, const sw::vector<sw::int2>& listTile )
        {
            outArchive << static_cast<uint32>( listTile.size() );
            for ( const sw::int2& tile : listTile )
            {
                sw::StateIOTestAccess::writeInt2( outArchive, tile );
            }
        }

        bool readInto( sw::CitySimulation& inoutCity ) const
        {
            sw::Archive written;
            written << kCitySize;
            written << kCitySize;
            writeRows( written, _pCatalog->getTerrainRows() );
            writeRows( written, _pCatalog->getServiceRows() );
            writeRows( written, _pCatalog->getZones() );
            for ( const sw::CitySimulation::Tile& tile : _listTile )
            {
                written << tile._buildingIndex;
                written << tile._roadComponent;
                written << tile._desirability;
                written << tile._terrain;
                written << tile._bRoad;
                written << tile._zone;
            }
            written << static_cast<uint32>( _listBuilding.size() );
            for ( const sw::CitySimulation::Building& building : _listBuilding )
            {
                sw::StateIO::writeName( written, building._pDef != nullptr ? building._pDef->_id : sw::hashed_string{} );
                building._stock.writeState( written );
                sw::StateIOTestAccess::writeInt2( written, building._origin );
                sw::StateIOTestAccess::writeInt2( written, building._accessTile );
                written << building._efficiency;
                written << building._walkerTimer._remaining;
                written << building._productionProgress;
                for ( size_t serviceIndex = 0; serviceIndex < _pCatalog->getServiceRows().size(); ++serviceIndex )
                {
                    const bool bServed = serviceIndex == 0 && _waterServedTicks.has_value();
                    written << static_cast<uint8>( bServed ? SW_TRUE : SW_FALSE );
                    if ( bServed )
                        written << *_waterServedTicks;
                }
                written << building._evolveTimer;
                written << building._devolveTimer;
                written << building._immigrationTimer._remaining;
                written << building._assignedWorkers;
                written << building._activeWalkerCount;
                written << building._level;
                written << building._population;
                written << building._bAlive;
            }
            written << static_cast<uint32>( _listWalker.size() );
            for ( const sw::CityWalker& walker : _listWalker )
            {
                writeTiles( written, walker._listPath );
                writeTiles( written, walker._listVisited );
                sw::StateIO::writeName( written, walker._cargoGood );
                sw::StateIOTestAccess::writeInt2( written, walker._tile );
                sw::StateIOTestAccess::writeInt2( written, walker._previousTile );
                sw::StateIOTestAccess::writeInt2( written, walker._nextTile );
                written << walker._progress;
                written << walker._homeBuilding;
                written << walker._targetBuilding;
                written << walker._stepsLeft;
                written << walker._cargoAmount;
                written << static_cast<uint8>( walker._type );
                written << walker._service;
                written << walker._bReturning;
                written << walker._bAlive;
            }
            // 도시 수 칸은 리플렉션 상태 칸이라 도시 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다(머리 · 칸 순서를 베끼지 않는다). 걸음 타이머 · 난수도 그 칸에 든다
            sw::Wallet                       wallet{};
            sw::optional<sw::CitySimulation> made = sw::CitySimulation::make( *_pCatalog, kCitySize, kCitySize, wallet );
            if ( made.has_value() == false )
                return false;
            sw::CitySimulation&       reflected                                                 = *made;
            sw::test::ReflectedFieldRead::edit<sw::CityStepCount>( reflected, "_stepCount" )   = sw::CityStepCount{ _stepTicks };
            sw::test::ReflectedFieldRead::edit<float32>( reflected, "_floodFertility" )   = _floodFertility;
            sw::test::ReflectedFieldRead::edit<float32>( reflected, "_wageDebt" )         = _wageDebt;
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_monthIncome" )        = 0;
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_workforce" )          = _workforce;
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_employed" )           = _employed;
            sw::test::ReflectedFieldRead::edit<uint8>( reflected, "_bRoadsDirty" )        = _bRoadsDirty;
            sw::test::ReflectedFieldRead::edit<uint8>( reflected, "_bDesirabilityDirty" ) = SW_FALSE;
            sw::test::ReflectedFieldRead::edit<sw::DeterministicRandom32>( reflected, "_random" ).setSeed( 9u );
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, inoutCity );
        }
    };

    /** @brief 결정성 테스트의 판 하나입니다. 도시와 빌려 준 지갑을 함께 싣는다 — 지갑은 도시 밖이라 도시 바이트에 없다. */
    struct CityRun
    {
        sw::unique_ptr<sw::Wallet>       _pWallet{ sw::make_unique<sw::Wallet>() }; ///< 도시가 주소를 빌리므로 힙에 둔다(`CityRun` 을 옮겨도 그대로다)
        sw::optional<sw::CitySimulation> _city{};

        SW_DECLARE_STATE_IO( StateReadMode::InPlace )
        {
            if ( io.validate( _city.has_value() ) == false )
                return;
            io.value( *_city );
            io.value( *_pWallet );
        }
    };

    struct CityReadStateTest
    {
        sw::CityCatalog                  _catalog{};
        sw::Wallet                       _wallet{};
        sw::optional<sw::CitySimulation> _city{};

        CityReadStateTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kCatalogXML, "CityReadStateTest" ) );
            _wallet.add( _catalog.getRules()._currency, 1000 );
            _city = open();
            SW_REQUIRE_TRUE( _city.has_value() );
        }

        sw::optional<sw::CitySimulation> open() { return sw::CitySimulation::make( _catalog, kCitySize, kCitySize, _wallet ); }
    };

    /** @brief 땅 · 서비스 행을 바꿔 끼우는 도시 카탈로그입니다. 그늘(Shade)은 이 데이터에만 있는 서비스이고 둘째 집 단계가 그것을 바란다. */
    struct CityRowTestUtil
    {
        static constexpr int32 kSize = 6;

        static sw::string makeXML( sw::string_view rows )
        {
            sw::StringBuilder<sw::constant::buffer::kMax4096> text;
            text.append( R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="2.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="1.5" immigrationJobMargin="4" immigrationMaxIdleRatio="0.25" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="3" wagePerWorkerPerMonth="0.5" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
)" );
            text.append( rows );
            text.append( R"(
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="tree" name="Shade Tree" type="Service" service="Shade" delivery="Radius" range="3" size="1" cost="1"/>
  <HouseLevel name="Hut" population="5"/>
  <HouseLevel name="Shaded Hut" population="7" services="Shade"/>
</CityCatalog>)" );
            return text.toString();
        }

        /** @brief 도로 · 집 · 나무를 놓고 열 초를 돕니다. */
        static void populate( sw::CitySimulation& city )
        {
            SW_REQUIRE_TRUE( city.placeRoad( 0, 0 ) == sw::CityPlaceResult::Ok );
            SW_REQUIRE_TRUE( city.placeBuilding( "hut", 0, 1 ) == sw::CityPlaceResult::Ok );
            SW_REQUIRE_TRUE( city.placeBuilding( "tree", 1, 1 ) == sw::CityPlaceResult::Ok );
            for ( int32 frame = 0; frame < 40; ++frame )
            {
                (void)city.update( sw::GameSeconds{ 0.25f }, 1.0f );
            }
        }
    };

    constexpr const utf8* kShadeRows = R"(
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Terrain id="Mud" name="Mud" color="0.3,0.2,0.1,1" blocked="true"/>
  <Service id="Shade" name="Shade" color="0.1,0.4,0.1,1" culture="true"/>)";
} // namespace

/**
 * @brief [CityReadStateTest] 돌아간 실제 도시는 왕복하고, 형식에 맞게 꾸민 도시도 읽힌다
 */
SW_TEST_CASE_F( CityReadStateTest, RealAndCraftedStatesRead )
{
    SW_REQUIRE_TRUE( _city->placeRoad( 0, 0 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( _city->placeRoad( 1, 0 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( _city->placeBuilding( "hut", 1, 1 ) == sw::CityPlaceResult::Ok );
    for ( int32 frame = 0; frame < 40; ++frame )
    {
        (void)_city->update( sw::GameSeconds{ 0.25f }, 1.0f );
    }

    sw::Archive written;
    _city->writeState( written );
    sw::optional<sw::CitySimulation> restoredMade = open();
    SW_REQUIRE_TRUE( restoredMade.has_value() );
    sw::CitySimulation& restored = *restoredMade;
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( _city->getPopulation(), restored.getPopulation() );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getBuildings().size() );

    SW_REQUIRE_TRUE( CityFixture( _catalog ).readInto( restored ) );
    SW_EXPECT_EQUAL( 3, restored.getPopulation() );
}

/**
 * @brief [CityReadStateTest] 결정성: 도로 · 집 · 정원을 걸음 번호로 짓고 허물며 달 결산까지 돈 도시는 같은 바이트를 내고, 중간에 쓰고 읽은 도시도 같게 이어 돈다
 */
SW_TEST_CASE_F( CityReadStateTest, CityDeterminism )
{
    constexpr int32 kSize = 12;
    const auto      make  = [this]()
    {
        sw::optional<CityRun> run;
        run.emplace();
        run->_pWallet->add( _catalog.getRules()._currency, 1000 );
        run->_city = sw::CitySimulation::make( _catalog, kSize, kSize, *run->_pWallet );
        if ( run->_city.has_value() == false )
            return sw::optional<CityRun>{};
        return run;
    };
    const auto step = []( CityRun& run, int32 stepIndex )
    {
        sw::CitySimulation& city = *run._city;
        if ( stepIndex == 0 )
            (void)city.placeRoadLine( sw::int2{ 0, 0 }, sw::int2{ kSize - 1, 0 } );
        if ( stepIndex % 10 == 1 && stepIndex < 10 * kSize )
            (void)city.placeBuilding( "hut", stepIndex / 10, 1 );
        if ( stepIndex % 50 == 25 )
            (void)city.placeBuilding( "garden", ( stepIndex / 50 ) * 3, 3 );
        if ( stepIndex == 130 )
            (void)city.demolish( 3, 1 );
        if ( stepIndex % 40 == 39 )
            city.settleMonth( stepIndex % 160 == 159 );
        (void)city.update( sw::GameSeconds{ 0.25f }, 1.0f );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministicMade<CityRun>( make, step, 200 ) );
}

/**
 * @brief [CitySimulationTest] 집 아흔둘의 이주 · 단계 오르내림은 한 스레드로 돌든 워커로 나누든 걸음마다 상태 바이트가 같고 단계가 실제로 오르내린다
 */
SW_TEST_CASE( CitySimulationTest, WorkersGiveTheSameStateBytes )
{
    constexpr int32 kSize = 12;
    sw::CityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( CityRowTestUtil::makeXML( kShadeRows ), "CitySimulationTest" ) );
    CityRun serial;
    CityRun worker;
    for ( CityRun* pRun : { &serial, &worker } )
    {
        pRun->_pWallet->add( catalog.getRules()._currency, 1000 );
        pRun->_city = sw::CitySimulation::make( catalog, kSize, kSize, *pRun->_pWallet );
        SW_REQUIRE_TRUE( pRun->_city.has_value() );
        for ( int32 y = 0; y < kSize; ++y )
        {
            if ( y % 3 == 0 )
                SW_REQUIRE_EQUAL( kSize, pRun->_city->placeRoadLine( sw::int2{ 0, y }, sw::int2{ kSize - 1, y } ) );
            for ( int32 x = 0; x < kSize && y % 3 != 0; ++x )
            {
                const bool bTree = x == 5 && y % 3 == 1;
                SW_REQUIRE_TRUE( pRun->_city->placeBuilding( sw::hashed_string( bTree ? "tree" : "hut" ), x, y ) == sw::CityPlaceResult::Ok );
            }
        }
    }
    const auto countEvolved = []( const sw::CitySimulation& city )
    {
        int32 count = 0;
        for ( const sw::CitySimulation::Building& building : city.getBuildings() )
        {
            count += building._level > 0 ? 1 : 0;
        }
        return count;
    };
    constexpr int32 kStepCount   = 320;
    constexpr int32 kFellStep    = 120; // 나무를 베어 그늘(30 초 유지)을 잃게 한다
    int32           evolvedCount = 0;
    for ( int32 stepIndex = 0; stepIndex < kStepCount; ++stepIndex )
    {
        if ( stepIndex == kFellStep )
        {
            evolvedCount = countEvolved( *serial._city );
            for ( int32 y = 1; y < kSize; y += 3 )
            {
                (void)serial._city->demolish( 5, y );
                (void)worker._city->demolish( 5, y );
            }
        }
        (void)serial._city->update( sw::GameSeconds{ 0.25f }, 1.0f );
        {
            const sw::ScopedParallelForWrapper wrapper{ &sw::ParallelForTestUtil::runOnWorkers };
            (void)worker._city->update( sw::GameSeconds{ 0.25f }, 1.0f );
        }
        SW_REQUIRE_TRUE( sw::StateBytesTestUtil::hasSameState( *serial._city, *worker._city ) );
    }
    SW_EXPECT_TRUE( evolvedCount > 0 );
    SW_EXPECT_TRUE( countEvolved( *serial._city ) < evolvedCount );
}

/**
 * @brief [CitySimulationTest] 연 거래만 달 결산에서 움직인다. 수입은 창고에 받고 값을 내며, 수출은 재고를 팔아 값을 받고, 모두 열면 다음 누름이 닫는다
 */
SW_TEST_CASE( CitySimulationTest, NeighbourTradeMovesGoodsAndMoney )
{
    constexpr const utf8* kTradeCatalogXML = R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="2.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="1.5" immigrationJobMargin="4" immigrationMaxIdleRatio="0.25" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="3" wagePerWorkerPerMonth="0.5" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Good id="grain" name="Grain"/>
  <Trade id="buy" neighbor="Reed Delta" good="grain" direction="Import" amount="6" price="12"/>
  <Trade id="sell" neighbor="Stone Ford" good="grain" direction="Export" amount="4" price="9"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="yard" name="Yard" type="Storage" goods="grain" capacity="100" size="1" cost="1"/>
  <HouseLevel name="Hut" population="5"/>
</CityCatalog>)";
    sw::CityCatalog       catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTradeCatalogXML, "CitySimulationTest" ) );
    sw::Wallet wallet;
    wallet.add( catalog.getRules()._currency, 100 );
    sw::optional<sw::CitySimulation> cityMade = sw::CitySimulation::make( catalog, 4, 4, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    sw::CitySimulation& city = *cityMade;
    SW_REQUIRE_TRUE( city.placeBuilding( "yard", 0, 0 ) == sw::CityPlaceResult::Ok );

    city.settleMonth( false );
    SW_EXPECT_EQUAL( 0, city.getTradeUnitCount() );

    SW_REQUIRE_TRUE( city.stepTrade() ); // 수입만 연다
    city.settleMonth( false );
    const sw::CitySimulation::Building* pStorage = city.findBuildingAt( 0, 0 );
    SW_REQUIRE_TRUE( pStorage != nullptr );
    SW_EXPECT_EQUAL( 6, pStorage->_stock.getItemCount( sw::hashed_string( "grain" ) ) );
    SW_EXPECT_EQUAL( 6, city.getTradeUnitCount() );
    SW_EXPECT_EQUAL( int64{ 100 - 1 - 72 }, wallet.getBalance( city.getCurrency() ) );

    SW_REQUIRE_TRUE( city.stepTrade() ); // 수출도 연다
    city.settleMonth( false );
    // 남은 27 로 2 개를 들여오고(빚을 지지 않는다) 8 개 가운데 4 개를 36 에 판다
    SW_EXPECT_EQUAL( 4, city.findBuildingAt( 0, 0 )->_stock.getItemCount( sw::hashed_string( "grain" ) ) );
    SW_EXPECT_EQUAL( 12, city.getTradeUnitCount() );
    SW_EXPECT_EQUAL( int64{ 27 - 24 + 36 }, wallet.getBalance( city.getCurrency() ) );

    SW_REQUIRE_TRUE( city.stepTrade() ); // 모두 열려 있어 닫는다
    SW_EXPECT_EQUAL( 0, city.getOpenTradeCount() );
}

/**
 * @brief [CitySimulationTest] 결함: 허문 창고로 가던 수레를 지울 때 생산자의 일꾼 수를 내리지 않아, 창고를 다시 지어도 생산자가 수레를 다시는 내보내지 않았다
 */
SW_TEST_CASE( CitySimulationTest, DemolishedStorageFreesProducerCart )
{
    constexpr const utf8* kCartCatalogXML = R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="2.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="1.5" immigrationJobMargin="4" immigrationMaxIdleRatio="0.25" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="3" wagePerWorkerPerMonth="0.5" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Good id="grain" name="Grain"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="farm" name="Farm" type="Producer" goods="grain" production="1" amount="4" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="yard" name="Yard" type="Storage" goods="grain" capacity="100" size="1" cost="1"/>
  <HouseLevel name="Hut" population="5"/>
</CityCatalog>)";
    sw::CityCatalog       catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCartCatalogXML, "CitySimulationTest" ) );
    sw::Wallet wallet;
    wallet.add( catalog.getRules()._currency, 100 );
    sw::optional<sw::CitySimulation> cityMade = sw::CitySimulation::make( catalog, 6, 3, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    sw::CitySimulation& city = *cityMade;
    SW_REQUIRE_EQUAL( 6, city.placeRoadLine( sw::int2{ 0, 0 }, sw::int2{ 5, 0 } ) );
    SW_REQUIRE_TRUE( city.placeBuilding( "farm", 0, 1 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "yard", 5, 1 ) == sw::CityPlaceResult::Ok );

    // 첫 짐은 1 초에 나온다. 수레가 다섯 칸(2 초)을 가는 동안 창고를 허문다.
    for ( int32 frame = 0; frame < 8 && city.getWalkers().empty(); ++frame )
    {
        (void)city.update( sw::GameSeconds{ 0.25f }, 1.0f );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), city.getWalkers().size() );
    SW_REQUIRE_TRUE( city.demolish( 5, 1 ) );
    SW_EXPECT_EQUAL( 0, city.findBuildingAt( 0, 1 )->_activeWalkerCount );

    SW_REQUIRE_TRUE( city.placeBuilding( "yard", 3, 1 ) == sw::CityPlaceResult::Ok );
    for ( int32 frame = 0; frame < 40; ++frame )
    {
        (void)city.update( sw::GameSeconds{ 0.25f }, 1.0f );
    }
    const sw::CitySimulation::Building* pStorage = city.findBuildingAt( 3, 1 );
    SW_REQUIRE_TRUE( pStorage != nullptr );
    SW_EXPECT_TRUE( pStorage->_stock.getItemCount( sw::hashed_string( "grain" ) ) > 0 );
}

/**
 * @brief [CitySimulationTest] 길 위의 수레가 창고 자리를 차지한다. 꽉 찰 창고로는 두 번째 수레가 나서지 않고, 중간에 쓰고 읽은 도시도 그렇다. 우물은 반경 안의 집에만 닿는다
 */
SW_TEST_CASE( CitySimulationTest, CartsReserveStorageAndWellsServeTheirRadius )
{
    constexpr const utf8* kXML = R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="0.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="1.5" immigrationJobMargin="4" immigrationMaxIdleRatio="0.25" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="3" wagePerWorkerPerMonth="0.5" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Good id="grain" name="Grain"/>
  <Service id="Water" name="Water" color="0.1,0.4,0.9,1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="farm" name="Farm" type="Producer" goods="grain" production="1" amount="4" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="yard" name="Yard" type="Storage" goods="grain" capacity="4" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="well" name="Well" type="Service" service="Water" delivery="Radius" range="2" size="1" cost="1"/>
  <HouseLevel name="Hut" population="5"/>
</CityCatalog>)";
    sw::CityCatalog       catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kXML, "CitySimulationTest" ) );
    sw::Wallet wallet;
    wallet.add( catalog.getRules()._currency, 100 );
    sw::optional<sw::CitySimulation> cityMade = sw::CitySimulation::make( catalog, 8, 6, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    sw::CitySimulation& city = *cityMade;
    SW_REQUIRE_EQUAL( 8, city.placeRoadLine( sw::int2{ 0, 0 }, sw::int2{ 7, 0 } ) );
    SW_REQUIRE_TRUE( city.placeBuilding( "farm", 0, 1 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "farm", 1, 1 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "yard", 7, 1 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "well", 3, 3 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "hut", 5, 5 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "hut", 6, 3 ) == sw::CityPlaceResult::Ok );
    const auto run = []( sw::CitySimulation& target, int32 stepCount )
    {
        for ( int32 step = 0; step < stepCount; ++step )
        {
            (void)target.update( sw::GameSeconds{ 0.25f }, 1.0f );
        }
    };
    run( city, 12 ); // 첫 짐은 1 초, 수레는 일곱 칸을 14 초에 간다
    SW_EXPECT_EQUAL( size_t( 1 ), city.getWalkers().size() );
    SW_EXPECT_EQUAL( 4, city.findBuildingAt( 7, 1 )->_incomingCargo );
    SW_EXPECT_TRUE( CitySimulationTestAccess::isHouseServed( city, *city.findBuildingAt( 5, 5 ), 0 ) );
    SW_EXPECT_FALSE( CitySimulationTestAccess::isHouseServed( city, *city.findBuildingAt( 6, 3 ), 0 ) );

    sw::Archive written;
    city.writeState( written );
    sw::optional<sw::CitySimulation> restoredMade = sw::CitySimulation::make( catalog, 8, 6, wallet );
    SW_REQUIRE_TRUE( restoredMade.has_value() );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restoredMade->readState( reading ) );
    run( *restoredMade, 4 );
    SW_EXPECT_EQUAL( size_t( 1 ), restoredMade->getWalkers().size() );

    SW_REQUIRE_TRUE( city.demolish( 0, 1 ) ); // 보낸 쪽이 허물리면 수레와 잡아 둔 자리가 함께 풀린다
    SW_EXPECT_EQUAL( 0, city.findBuildingAt( 7, 1 )->_incomingCargo );
}

/**
 * @brief [CityReadStateTest] 결함: 타일의 건물 번호를 타일 수로만 막아 건물 목록의 범위 밖을 읽었고, 살아 있는데 정의가 없는 건물은 `_pDef` 를 바로 찔렀고, 격자 밖 건물은 `demolish` 가 범위 밖에 썼다. 거절하고 도시를 둔다
 */
SW_TEST_CASE_F( CityReadStateTest, RefusesTilesAndBuildingsThatDoNotMatch )
{
    SW_REQUIRE_TRUE( CityFixture( _catalog ).readInto( *_city ) );

    CityFixture indexOutside( _catalog );
    indexOutside._listTile[0]                                           = sw::CitySimulation::Tile{};
    indexOutside._listTile[CityFixture::toIndex( 2, 2 )]._buildingIndex = 1;
    SW_EXPECT_FALSE( indexOutside.readInto( *_city ) );

    CityFixture indexBroken( _catalog );
    indexBroken._listTile[CityFixture::toIndex( 2, 2 )]._buildingIndex = -2;
    SW_EXPECT_FALSE( indexBroken.readInto( *_city ) );

    CityFixture tileToDead( _catalog );
    tileToDead._listWalker.clear();
    tileToDead._listBuilding[0]._bAlive = SW_FALSE;
    SW_EXPECT_FALSE( tileToDead.readInto( *_city ) );

    CityFixture footprintMissing( _catalog );
    footprintMissing._listTile[CityFixture::toIndex( 1, 1 )]._buildingIndex = -1;
    SW_EXPECT_FALSE( footprintMissing.readInto( *_city ) );

    CityFixture strayTile( _catalog );
    strayTile._listTile[CityFixture::toIndex( 3, 3 )]._buildingIndex = 0;
    SW_EXPECT_FALSE( strayTile.readInto( *_city ) );

    CityFixture roadUnderBuilding( _catalog );
    roadUnderBuilding._listTile[CityFixture::toIndex( 1, 1 )]._bRoad = SW_TRUE;
    SW_EXPECT_FALSE( roadUnderBuilding.readInto( *_city ) );

    CityFixture roadBroken( _catalog );
    roadBroken._listTile[0]._bRoad = 2;
    SW_EXPECT_FALSE( roadBroken.readInto( *_city ) );

    CityFixture terrainOutside( _catalog );
    terrainOutside._listTile[0]._terrain = static_cast<uint8>( _catalog.getTerrainRows().size() );
    SW_EXPECT_FALSE( terrainOutside.readInto( *_city ) );

    CityFixture componentBroken( _catalog );
    componentBroken._listTile[0]._roadComponent = -2;
    SW_EXPECT_FALSE( componentBroken.readInto( *_city ) );
    componentBroken._listTile[0]._roadComponent = 1 << 30; // 조각 수만큼 공급망 표를 잡으므로 타일 수를 넘는 번호는 깨진 상태다
    SW_EXPECT_FALSE( componentBroken.readInto( *_city ) );

    CityFixture aliveNoDef( _catalog );
    aliveNoDef._listBuilding[0]._pDef = nullptr;
    SW_EXPECT_FALSE( aliveNoDef.readInto( *_city ) );

    CityFixture originOutside( _catalog );
    originOutside._listBuilding[0]._origin = sw::int2{ kCitySize, 0 };
    SW_EXPECT_FALSE( originOutside.readInto( *_city ) );

    CityFixture footprintOver( _catalog );
    footprintOver._listBuilding[0]._pDef       = _catalog.findBuilding( "garden" );
    footprintOver._listBuilding[0]._origin     = sw::int2{ 3, 3 }; // 두 칸짜리가 격자 끝을 넘는다
    footprintOver._listBuilding[0]._population = 0;
    SW_EXPECT_FALSE( footprintOver.readInto( *_city ) );

    CityFixture accessOutside( _catalog );
    accessOutside._listBuilding[0]._accessTile = sw::int2{ kCitySize, 0 };
    SW_EXPECT_FALSE( accessOutside.readInto( *_city ) );

    CityFixture accessBroken( _catalog );
    accessBroken._listBuilding[0]._accessTile = sw::int2{ -2, 0 };
    SW_EXPECT_FALSE( accessBroken.readInto( *_city ) );

    SW_EXPECT_EQUAL( 3, _city->getPopulation() );
    SW_REQUIRE_TRUE( _city->findBuildingAt( 1, 1 ) != nullptr );
}

/**
 * @brief [CityReadStateTest] 결함: 건물 값의 범위를 보지 않았다. 범위 밖 효율, 음수 타이머, 정의보다 많은 일꾼, 음수 일꾼 수, 없는 집 단계, 음수 인구, 집 아닌 건물의 인구, 깨진 표시를 거절하고 도시를 둔다
 */
SW_TEST_CASE_F( CityReadStateTest, RefusesBuildingValuesOutOfRange )
{
    SW_REQUIRE_TRUE( CityFixture( _catalog ).readInto( *_city ) );

    CityFixture efficiencyOver( _catalog );
    efficiencyOver._listBuilding[0]._efficiency = 1.5f;
    SW_EXPECT_FALSE( efficiencyOver.readInto( *_city ) );

    CityFixture efficiencyNegative( _catalog );
    efficiencyNegative._listBuilding[0]._efficiency = -0.5f;
    SW_EXPECT_FALSE( efficiencyNegative.readInto( *_city ) );

    CityFixture timerNegative( _catalog );
    timerNegative._listBuilding[0]._evolveTimer = -1.0f; // 간격 시계(Countdown)는 늦음을 음수로 실으므로 지속 시계로 본다
    SW_EXPECT_FALSE( timerNegative.readInto( *_city ) );

    CityFixture productionNegative( _catalog );
    productionNegative._listBuilding[0]._productionProgress = -1.0f;
    SW_EXPECT_FALSE( productionNegative.readInto( *_city ) );

    CityFixture assignedOver( _catalog );
    assignedOver._listBuilding[0]._assignedWorkers = 1; // 집은 일꾼이 필요 없다
    SW_EXPECT_FALSE( assignedOver.readInto( *_city ) );

    CityFixture activeNegative( _catalog );
    activeNegative._listBuilding[0]._activeWalkerCount = -1;
    SW_EXPECT_FALSE( activeNegative.readInto( *_city ) );

    CityFixture levelOver( _catalog );
    levelOver._listBuilding[0]._level = 1;
    SW_EXPECT_FALSE( levelOver.readInto( *_city ) );

    CityFixture levelNegative( _catalog );
    levelNegative._listBuilding[0]._level = -1;
    SW_EXPECT_FALSE( levelNegative.readInto( *_city ) );

    CityFixture populationNegative( _catalog );
    populationNegative._listBuilding[0]._population = -1;
    SW_EXPECT_FALSE( populationNegative.readInto( *_city ) );

    CityFixture aliveBroken( _catalog );
    aliveBroken._listBuilding[0]._bAlive = 2;
    SW_EXPECT_FALSE( aliveBroken.readInto( *_city ) );

    SW_EXPECT_EQUAL( 3, _city->getPopulation() );
}

/**
 * @brief [CityReadStateTest] 결함: 일꾼의 목적지를 보지 않아 건물 목록의 범위 밖을 읽었고, 집이 없는 일꾼은 `startReturn` 이 -1 을 찔렀으며, 터무니없는 진행은 `updateWalkers` 를 끝나지 않게 했다. 거절하고 도시를 둔다
 */
SW_TEST_CASE_F( CityReadStateTest, RefusesBrokenWalkers )
{
    SW_REQUIRE_TRUE( CityFixture( _catalog ).readInto( *_city ) );

    CityFixture targetOutside( _catalog );
    targetOutside._listWalker[0]._targetBuilding = 1;
    SW_EXPECT_FALSE( targetOutside.readInto( *_city ) );

    CityFixture homeless( _catalog );
    homeless._listWalker[0]._homeBuilding = -1;
    SW_EXPECT_FALSE( homeless.readInto( *_city ) );

    CityFixture homeOutside( _catalog );
    homeOutside._listWalker[0]._homeBuilding = 1;
    SW_EXPECT_FALSE( homeOutside.readInto( *_city ) );

    CityFixture      homeDead( _catalog );
    sw::CitySimulation::Building dead;
    dead._bAlive = SW_FALSE;
    homeDead._listBuilding.push_back( dead );
    homeDead._listWalker[0]._homeBuilding = 1;
    SW_EXPECT_FALSE( homeDead.readInto( *_city ) );

    CityFixture targetDead( _catalog );
    targetDead._listBuilding.push_back( dead );
    targetDead._listWalker[0]._targetBuilding = 1;
    SW_EXPECT_FALSE( targetDead.readInto( *_city ) );

    CityFixture progressHuge( _catalog );
    progressHuge._listWalker[0]._progress = 1.0e30f;
    SW_EXPECT_FALSE( progressHuge.readInto( *_city ) );

    CityFixture progressNegative( _catalog );
    progressNegative._listWalker[0]._progress = -1.0f;
    SW_EXPECT_FALSE( progressNegative.readInto( *_city ) );

    CityFixture tileOutside( _catalog );
    tileOutside._listWalker[0]._tile = sw::int2{ kCitySize, 0 };
    SW_EXPECT_FALSE( tileOutside.readInto( *_city ) );

    CityFixture nextOutside( _catalog );
    nextOutside._listWalker[0]._nextTile = sw::int2{ 0, -1 };
    SW_EXPECT_FALSE( nextOutside.readInto( *_city ) );

    CityFixture previousOutside( _catalog );
    previousOutside._listWalker[0]._previousTile = sw::int2{ kCitySize, 0 };
    SW_EXPECT_FALSE( previousOutside.readInto( *_city ) );

    CityFixture pathOutside( _catalog );
    pathOutside._listWalker[0]._listPath = {
        sw::int2{ kCitySize, 0 }
    };
    SW_EXPECT_FALSE( pathOutside.readInto( *_city ) );

    CityFixture visitedOutside( _catalog );
    visitedOutside._listWalker[0]._listVisited = {
        sw::int2{ -1, 0 }
    };
    SW_EXPECT_FALSE( visitedOutside.readInto( *_city ) );

    CityFixture cargoNegative( _catalog );
    cargoNegative._listWalker[0]._cargoAmount = -1;
    SW_EXPECT_FALSE( cargoNegative.readInto( *_city ) );

    CityFixture serviceOutside( _catalog );
    serviceOutside._listWalker[0]._service = static_cast<int32>( _catalog.getServiceRows().size() );
    SW_EXPECT_FALSE( serviceOutside.readInto( *_city ) );

    CityFixture returningBroken( _catalog );
    returningBroken._listWalker[0]._bReturning = 2;
    SW_EXPECT_FALSE( returningBroken.readInto( *_city ) );

    SW_REQUIRE_EQUAL( size_t( 1 ), _city->getWalkers().size() );
    SW_EXPECT_EQUAL( 0, _city->getWalkers()[0]._homeBuilding );
}

/**
 * @brief [CityReadStateTest] 결함: 도시 전체 값의 범위를 보지 않았다. 지금 걸음보다 뒤에 받은 서비스, 범위 밖 비옥함 · 임금 빚, 음수 노동력, 노동력을 넘는 고용, 깨진 표시를 거절하고 도시를 둔다
 */
SW_TEST_CASE_F( CityReadStateTest, RefusesCityValuesOutOfRange )
{
    CityFixture servedNow( _catalog );
    servedNow._waterServedTicks = servedNow._stepTicks;
    SW_REQUIRE_TRUE( servedNow.readInto( *_city ) );
    SW_EXPECT_TRUE( CitySimulationTestAccess::isHouseServed( *_city, _city->getBuildings()[0], 0 ) );
    SW_EXPECT_FALSE( CitySimulationTestAccess::isHouseServed( *_city, _city->getBuildings()[0], 1 ) );
    SW_REQUIRE_TRUE( CityFixture( _catalog ).readInto( *_city ) );

    CityFixture servedLater( _catalog );
    servedLater._waterServedTicks = servedLater._stepTicks + 1;
    SW_EXPECT_FALSE( servedLater.readInto( *_city ) );

    CityFixture fertilityOver( _catalog );
    fertilityOver._floodFertility = 1.5f;
    SW_EXPECT_FALSE( fertilityOver.readInto( *_city ) );

    CityFixture debtNegative( _catalog );
    debtNegative._wageDebt = -1.0f;
    SW_EXPECT_FALSE( debtNegative.readInto( *_city ) );

    CityFixture debtHuge( _catalog );
    debtHuge._wageDebt = 1.0e20f;
    SW_EXPECT_FALSE( debtHuge.readInto( *_city ) );

    CityFixture workforceNegative( _catalog );
    workforceNegative._workforce = -1;
    workforceNegative._employed  = -1;
    SW_EXPECT_FALSE( workforceNegative.readInto( *_city ) );

    CityFixture employedOver( _catalog );
    employedOver._employed = 3;
    SW_EXPECT_FALSE( employedOver.readInto( *_city ) );

    CityFixture dirtyBroken( _catalog );
    dirtyBroken._bRoadsDirty = 2;
    SW_EXPECT_FALSE( dirtyBroken.readInto( *_city ) );

    SW_EXPECT_EQUAL( uint64{ 20 }, getStepCount( *_city ).getTicks() );
    SW_EXPECT_EQUAL( 2, _city->getWorkforce() );
}

/** @brief [CityCatalogTest] 규칙(`<Rules>`) 없는 도시 카탈로그는 로드가 실패한다 — 도시가 C++ 기본값으로 열리지 않는다(감사 K-4) */
SW_TEST_CASE( CityCatalogTest, CatalogWithoutRulesIsRefused )
{
    // 땅 · 집 단계는 적어서 빠진 것은 규칙 하나뿐이다(땅이 없으면 CityCatalog.TerrainCount 도 함께 난다)
    SW_EXPECT_LOG( "Xml.RequiredElementMissing" );
    sw::CityCatalog bare;
    SW_EXPECT_FALSE( bare.loadFromDetachedText( R"(<CityCatalog roadCost="1"><Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/><Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/><HouseLevel name="Hut" population="5"/></CityCatalog>)", "CityCatalogTest" ) );
}

/** @brief [CityCatalogTest] 땅 · 서비스를 더하는 일은 데이터다 — 코드가 모르는 서비스로 집이 자라고 문화 평가에 들며, 지을 수 없는 땅에는 도로를 놓지 못한다 */
SW_TEST_CASE( CityCatalogTest, TerrainAndServiceRowsAreData )
{
    using Util = CityRowTestUtil;
    sw::CityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::makeXML( kShadeRows ), "CityCatalogTest" ) );
    sw::Wallet wallet;
    wallet.add( catalog.getRules()._currency, 100 );
    sw::optional<sw::CitySimulation> cityMade = sw::CitySimulation::make( catalog, Util::kSize, Util::kSize, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    sw::CitySimulation&       city = *cityMade;
    const sw::optional<int32> dirt = city.findTerrainIndex( sw::hashed_string( "Mud" ) );
    SW_REQUIRE_TRUE( dirt.has_value() );
    city.setTerrain( 5, 5, *dirt );
    SW_EXPECT_TRUE( city.placeRoad( 5, 5 ) == sw::CityPlaceResult::BadTerrain );
    Util::populate( city );
    SW_REQUIRE_TRUE( city.findBuildingAt( 0, 1 ) != nullptr );
    SW_EXPECT_EQUAL( 1, city.findBuildingAt( 0, 1 )->_level );
    SW_EXPECT_NEAR( 1.0f, city.computeCultureCoverage(), 1.0e-5f );

    // 같은 도시라도 서비스 행이 문화가 아니면 평가에 들지 않는다.
    sw::string plainRows{ kShadeRows };
    plainRows.replace( plainRows.find( " culture=\"true\"" ), sw::string_view( " culture=\"true\"" ).size(), "" );
    sw::CityCatalog plainCatalog;
    SW_REQUIRE_TRUE( plainCatalog.loadFromDetachedText( Util::makeXML( plainRows ), "CityCatalogTest" ) );
    sw::optional<sw::CitySimulation> plainCityMade = sw::CitySimulation::make( plainCatalog, Util::kSize, Util::kSize, wallet );
    SW_REQUIRE_TRUE( plainCityMade.has_value() );
    sw::CitySimulation& plainCity = *plainCityMade;
    Util::populate( plainCity );
    SW_EXPECT_EQUAL( 1, plainCity.findBuildingAt( 0, 1 )->_level );
    SW_EXPECT_NEAR( 0.0f, plainCity.computeCultureCoverage(), 1.0e-5f );
}

/** @brief [CityCatalogTest] 건물의 색은 건물 행이 적는다 — 종류가 같아도 행마다 다르고, 빠지면 로드가 실패한다(종류별 기본색이 없다) */
SW_TEST_CASE( CityCatalogTest, BuildingColorsAreRowData )
{
    using Util                      = CityRowTestUtil;
    const sw::string      xml       = Util::makeXML( kShadeRows );
    const sw::string_view treeColor = R"(blockColor="0.5,0.4,0.3,1" id="tree")";
    SW_REQUIRE_TRUE( xml.find( treeColor ) != sw::string::npos );
    sw::string colored = xml;
    colored.replace( colored.find( treeColor ), treeColor.size(), R"(blockColor="0.1,0.2,0.3,1" id="tree")" );
    sw::CityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( colored, "CityCatalogTest" ) );
    SW_EXPECT_NEAR( 0.2f, catalog.findBuilding( "tree" )->_blockColor._g, 1.0e-5f );
    SW_EXPECT_NEAR( 0.4f, catalog.findBuilding( "hut" )->_blockColor._g, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, catalog.findBuilding( "hut" )->_modelTint._g, 1.0e-5f );

    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    sw::string withoutColor = xml;
    withoutColor.replace( withoutColor.find( treeColor ), treeColor.size(), R"(id="tree")" );
    sw::CityCatalog refused;
    SW_EXPECT_FALSE( refused.loadFromDetachedText( withoutColor, "CityCatalogTest" ) );
}

/** @brief [CityCatalogTest] 행이 늘거나 자리가 바뀐 카탈로그에서도 저장된 땅 · 서비스는 id 로 제자리를 찾고, 없어진 땅은 거절하고 도시를 둔다 */
SW_TEST_CASE( CityCatalogTest, SavedRowsFollowTheirIDs )
{
    using Util = CityRowTestUtil;
    sw::CityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( Util::makeXML( kShadeRows ), "CityCatalogTest" ) );
    sw::Wallet wallet;
    wallet.add( catalog.getRules()._currency, 100 );
    sw::optional<sw::CitySimulation> cityMade = sw::CitySimulation::make( catalog, Util::kSize, Util::kSize, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    sw::CitySimulation& city = *cityMade;
    city.setTerrain( 5, 5, *catalog.findTerrainIndex( sw::hashed_string( "Mud" ) ) );
    Util::populate( city );
    sw::Archive written;
    city.writeState( written );

    sw::CityCatalog moved;
    SW_REQUIRE_TRUE( moved.loadFromDetachedText( Util::makeXML( R"(
  <Terrain id="Mud" name="Mud" color="0.3,0.2,0.1,1" blocked="true"/>
  <Terrain id="Sand" name="Sand" color="0.8,0.7,0.5,1"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Service id="Water" name="Water" color="0.25,0.5,0.95,1"/>
  <Service id="Shade" name="Shade" color="0.1,0.4,0.1,1" culture="true"/>)" ),
                                                 "CityCatalogTest" ) );
    sw::optional<sw::CitySimulation> restoredMade = sw::CitySimulation::make( moved, Util::kSize, Util::kSize, wallet );
    SW_REQUIRE_TRUE( restoredMade.has_value() );
    sw::CitySimulation& restored = *restoredMade;
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( restored.findTile( 5, 5 )->_terrain ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( restored.findTile( 4, 4 )->_terrain ) );
    const sw::CitySimulation::Building* pHouse = restored.findBuildingAt( 0, 1 );
    SW_REQUIRE_TRUE( pHouse != nullptr );
    SW_EXPECT_TRUE( CitySimulationTestAccess::isHouseServed( restored, *pHouse, *sw::VectorUtil::findIndexBy<&sw::CityServiceDef::_id, int32>( moved.getServiceRows(), sw::hashed_string( "Shade" ) ) ) );
    SW_EXPECT_FALSE( CitySimulationTestAccess::isHouseServed( restored, *pHouse, *sw::VectorUtil::findIndexBy<&sw::CityServiceDef::_id, int32>( moved.getServiceRows(), sw::hashed_string( "Water" ) ) ) );

    sw::CityCatalog withoutDirt;
    SW_REQUIRE_TRUE( withoutDirt.loadFromDetachedText( Util::makeXML( R"(
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Service id="Shade" name="Shade" color="0.1,0.4,0.1,1" culture="true"/>)" ),
                                                       "CityCatalogTest" ) );
    sw::optional<sw::CitySimulation> refusedMade = sw::CitySimulation::make( withoutDirt, Util::kSize, Util::kSize, wallet );
    SW_REQUIRE_TRUE( refusedMade.has_value() );
    sw::CitySimulation& refused = *refusedMade;
    sw::Archive         refusedReading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( refused.readState( refusedReading ) );
    SW_EXPECT_EQUAL( size_t( 0 ), refused.getBuildings().size() );
}

/** @brief [CityCatalogTest] 땅이 하나도 없거나(색은 필수다) 없는 서비스를 적은 카탈로그는 로드가 실패한다 — 기본 땅 · 빈 서비스로 열지 않는다 */
SW_TEST_CASE( CityCatalogTest, IncompleteRowsAreRefused )
{
    using Util = CityRowTestUtil;
    {
        SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
        SW_EXPECT_LOG( "CityCatalog.TerrainCount" );
        sw::CityCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( Util::makeXML( R"(
  <Terrain id="Grass" name="Grass"/>
  <Service id="Shade" name="Shade" color="0.1,0.4,0.1,1"/>)" ),
                                                       "CityCatalogTest" ) );
    }
    {
        SW_EXPECT_LOG( "XMLCatalog.UnknownReference" ); // 없는 서비스의 까닭은 참조 표가 남긴다(카탈로그 코드는 다시 적지 않는다)
        sw::CityCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( Util::makeXML( R"(
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>)" ),
                                                       "CityCatalogTest" ) );
    }
}

/**
 * @brief [CitySimulationTest] 칠한 땅은 수요가 있으면 달 결산에서 도로 옆 첫 칸부터 선다. 공급망이 모자라면 그것을 바라는 집 단계에 오르지 못하고, 재난은 서비스를 받지 않는 집을 허문다
 */
SW_TEST_CASE( CitySimulationTest, ZonesDevelopUtilitiesGateAndDisastersStrike )
{
    constexpr const utf8* kXML = R"(<CityCatalog roadCost="1">
  <Rules walkerSpeed="2.5" workerRatio="0.4" serviceDuration="30" immigrationInterval="0.5" immigrationJobMargin="50" immigrationMaxIdleRatio="1" floodFertilityStart="0.8" floodFertilityMin="0.4" floodFertilityMax="1" evolveDelay="1" wagePerWorkerPerMonth="0" fixedStep="0.25" serviceReach="2" goodsPerFourPeople="1" randomSeed="3100" currency="Deben"/>
  <Terrain id="Grass" name="Grass" color="0.45,0.62,0.3,1"/>
  <Utility id="Refuse" name="Refuse" perPerson="1"/>
  <Disaster id="fire" name="Fire" radius="4" destroys="true" casualties="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="hut" name="Hut" type="House" size="1" cost="1"/>
  <Building modelTint="1,1,1,1" blockColor="0.5,0.4,0.3,1" id="dump" name="Dump" type="Decoration" utility="Refuse" supply="3" size="1" cost="1"/>
  <Zone id="homes" name="Homes" building="hut" demand="Residential" color="0.3,0.8,0.3,1" cost="2" base="5"/>
  <HouseLevel name="Hut" population="5"/>
  <HouseLevel name="Clean Hut" population="6" utilities="Refuse"/>
</CityCatalog>)";
    sw::CityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kXML, "CitySimulationTest" ) );
    sw::Wallet wallet;
    wallet.add( catalog.getRules()._currency, 100 );
    sw::optional<sw::CitySimulation> cityMade = sw::CitySimulation::make( catalog, 6, 4, wallet );
    SW_REQUIRE_TRUE( cityMade.has_value() );
    sw::CitySimulation& city = *cityMade;
    SW_REQUIRE_EQUAL( 6, city.placeRoadLine( sw::int2{ 0, 0 }, sw::int2{ 5, 0 } ) );
    SW_EXPECT_TRUE( city.placeZone( "homes", 0, 0 ) == sw::CityPlaceResult::Occupied ); // 도로 칸
    SW_REQUIRE_TRUE( city.placeZone( "homes", 2, 1 ) == sw::CityPlaceResult::Ok );
    SW_EXPECT_EQUAL( int64{ 100 - 6 - 2 }, wallet.getBalance( city.getCurrency() ) );
    SW_EXPECT_EQUAL( 5, city.computeZoneDemand( 0 ) );

    city.settleMonth( false );
    SW_REQUIRE_TRUE( city.findBuildingAt( 2, 1 ) != nullptr );
    SW_EXPECT_EQUAL( int64{ 100 - 6 - 2 }, wallet.getBalance( city.getCurrency() ) ); // 짓는 값은 시가 내지 않는다

    const auto run = [&city]()
    {
        for ( int32 step = 0; step < 40; ++step )
        {
            (void)city.update( sw::GameSeconds{ 0.25f }, 1.0f );
        }
    };
    run();
    SW_EXPECT_EQUAL( 0, city.findBuildingAt( 2, 1 )->_level ); // 쓰레기망이 없다
    SW_EXPECT_EQUAL( 1, city.getUtilityShortageCount() );
    SW_REQUIRE_TRUE( city.placeBuilding( "dump", 4, 1 ) == sw::CityPlaceResult::Ok );
    run();
    SW_EXPECT_EQUAL( 0, city.findBuildingAt( 2, 1 )->_level ); // 다섯 사람에게 셋만 낸다
    SW_REQUIRE_TRUE( city.demolish( 4, 1 ) );
    SW_REQUIRE_TRUE( city.placeBuilding( "dump", 4, 1 ) == sw::CityPlaceResult::Ok );
    SW_REQUIRE_TRUE( city.placeBuilding( "dump", 5, 1 ) == sw::CityPlaceResult::Ok );
    run();
    SW_EXPECT_EQUAL( 1, city.findBuildingAt( 2, 1 )->_level );

    SW_EXPECT_FALSE( city.strikeDisaster( 1 ) );
    SW_REQUIRE_TRUE( city.strikeDisaster( 0 ) );
    SW_EXPECT_EQUAL( 1, city.getDisasterCount() );
    SW_EXPECT_TRUE( city.findBuildingAt( 2, 1 ) == nullptr );
    SW_EXPECT_EQUAL( 0, city.getPopulation() );
    SW_EXPECT_TRUE( city.getCasualtyCount() > 0 );
    SW_EXPECT_EQUAL( 1, city.getZonedTileCount() ); // 구역은 남아 다시 선다

    sw::Archive written;
    city.writeState( written );
    sw::optional<sw::CitySimulation> restoredMade = sw::CitySimulation::make( catalog, 6, 4, wallet );
    SW_REQUIRE_TRUE( restoredMade.has_value() );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restoredMade->readState( reading ) );
    SW_EXPECT_EQUAL( 1, restoredMade->getZonedTileCount() );
    SW_EXPECT_EQUAL( 1, restoredMade->getDisasterCount() );
}

SW_TEST_FILE_END()
