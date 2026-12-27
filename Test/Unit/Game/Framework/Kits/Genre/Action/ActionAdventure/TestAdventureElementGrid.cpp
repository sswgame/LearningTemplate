#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureElementGrid.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAdventureElementGrid )

// AdventureElementGridTest — 화학 엔진: 불이 번지는 방향(바람 · 옆바람 · 지연), 타는 시간과 기류, 얼음 녹기 · 얼리기 · 끄기, 전기 흐름과 얼음 막기, 표 검사, 복사, 고정 스텝, 상태 왕복.
// 결함은 찾지 못했다. 키트 Game_ActionAdventure(nogpu).

namespace
{
    constexpr const utf8* kGridField = "_grid"; ///< `AdventureElementGrid::_grid` 의 `PROPERTY( Transient )` 칸

    const sw::ElementGrid& getBaseGrid( const sw::AdventureElementGrid& grid ) { return sw::test::ReflectedFieldRead::readReference<sw::ElementGrid>( grid, kGridField ); }
    const sw::int2&        getWind( const sw::AdventureElementGrid& grid ) { return getBaseGrid( grid ).getWind(); }
    uint32                 getStepCount( const sw::AdventureElementGrid& grid ) { return getBaseGrid( grid ).getStepCount(); }

    struct AdventureElementGridTestUtil
    {
        static void fill( sw::AdventureElementGrid& grid, sw::AdventureMaterial material )
        {
            for ( int32 y = 0; y < grid.getHeight(); ++y )
            {
                for ( int32 x = 0; x < grid.getWidth(); ++x )
                {
                    grid.setMaterial( sw::int2{ x, y }, material );
                }
            }
        }
    };

    /** @brief 출하한 기본표입니다. 빌리는 격자가 함께 쥔다. */
    sw::shared_ptr<const sw::ElementRuleCatalog> acquireShippedTable()
    {
        return sw::SharedAssetCache<sw::ElementRuleCatalog>::acquire( "common/definitions/elements/default.elements.xml" ).snapshot();
    }

    /** @brief 재질 선언 @p pMaterials 와 번짐 칸 @p pSpread 만 바꾼 표입니다. 글이 읽히지 않으면 비어 있습니다. */
    sw::shared_ptr<const sw::ElementRuleCatalog> makeTable( const utf8* pMaterials, const utf8* pSpread )
    {
        sw::string text = R"(<ElementRules stepTime="0.25">
  <Flag id="Flammable"/><Flag id="Updraft"/>
  <Status id="Burning" type="Age"/><Status id="Charged" type="Countdown" steps="2"/>)";
        text += pMaterials;
        text += R"(<Stimulus id="Fire"><On flag="Flammable" without="Burning" addStatus="Burning" event="Ignited"/></Stimulus>
  <Stimulus id="Ice"/><Stimulus id="Electric"/>
  <Step><Spread status="Burning" to="Flammable" pattern="Wind" event="Ignited" )";
        text += pSpread;
        text += "/></Step></ElementRules>";
        const sw::shared_ptr<sw::ElementRuleCatalog> pTable = sw::make_shared<sw::ElementRuleCatalog>();
        return pTable->loadFromDetachedText( text ) ? pTable : nullptr;
    }

    constexpr const utf8* kMaterials = R"(<Material id="Empty"/><Material id="Grass" flags="Flammable,Updraft" burnSteps="4"/><Material id="Wood" flags="Flammable" burnSteps="12"/>
  <Material id="Metal"/><Material id="Water"/><Material id="Ice"/>)";

    /** @brief 격자를 만듭니다. 만들지 못하면 멈춥니다. */
    sw::AdventureElementGrid requireGrid( int32 width, int32 height, sw::shared_ptr<const sw::ElementRuleCatalog> pTable = acquireShippedTable() )
    {
        return sw::AdventureElementGrid::make( width, height, std::move( pTable ) ).value( SW_FUNCTION_SIGNATURE ); // 임시의 값은 복사 없이 옮겨진다(`value() &&`)
    }
} // namespace

/**
 * @brief [AdventureElementGridTest] 크기가 1 보다 작거나 표가 없으면 격자를 만들지 않는다(빈 격자로 부르는 길이 없다)
 */
SW_TEST_CASE( AdventureElementGridTest, MakeRefusesBadInput )
{
    SW_EXPECT_LOG( "AdventureElementGrid.AdventureElementGridRefusedSizeX" );
    SW_EXPECT_LOG( "AdventureElementGrid.NoTable" );

    const sw::shared_ptr<const sw::ElementRuleCatalog> pTable = acquireShippedTable();
    SW_REQUIRE_TRUE( pTable != nullptr );
    SW_REQUIRE_TRUE( sw::AdventureElementGrid::make( 3, 2, pTable ).has_value() );
    SW_EXPECT_FALSE( sw::AdventureElementGrid::make( 0, 2, pTable ).has_value() );
    SW_EXPECT_FALSE( sw::AdventureElementGrid::make( 2, -1, pTable ).has_value() );
    SW_EXPECT_FALSE( sw::AdventureElementGrid::make( 2, 2, nullptr ).has_value() );
}

/**
 * @brief [AdventureElementGridTest] 키트가 부르는 이름이 빠진 표, Empty 가 첫 재질이 아닌 표, 규칙이 키트가 모르는 재질로 바꾸는 표는 거절한다
 */
SW_TEST_CASE( AdventureElementGridTest, MakeRefusesTablesItCannotName )
{
    SW_EXPECT_LOG( "AdventureElementGrid.TableMissesName" );
    SW_EXPECT_LOG( "AdventureElementGrid.EmptyIsNotFirst" );
    SW_EXPECT_LOG( "AdventureElementGrid.UnknownMaterial" );

    const sw::shared_ptr<const sw::ElementRuleCatalog> pNoIce = makeTable( R"(<Material id="Empty"/><Material id="Grass"/><Material id="Wood"/><Material id="Metal"/><Material id="Water"/>)", "" );
    SW_REQUIRE_TRUE( pNoIce != nullptr );
    SW_EXPECT_FALSE( sw::AdventureElementGrid::make( 2, 2, pNoIce ).has_value() );

    const sw::shared_ptr<const sw::ElementRuleCatalog> pLateEmpty =
        makeTable( R"(<Material id="Grass"/><Material id="Empty"/><Material id="Wood"/><Material id="Metal"/><Material id="Water"/><Material id="Ice"/>)", "" );
    SW_REQUIRE_TRUE( pLateEmpty != nullptr );
    SW_EXPECT_FALSE( sw::AdventureElementGrid::make( 2, 2, pLateEmpty ).has_value() );

    const sw::shared_ptr<const sw::ElementRuleCatalog> pAsh =
        makeTable( R"(<Material id="Empty"/><Material id="Grass"/><Material id="Wood"/><Material id="Metal"/><Material id="Water"/><Material id="Ice"/><Material id="Ash"/>)", R"(setMaterial="Ash")" );
    SW_REQUIRE_TRUE( pAsh != nullptr );
    SW_EXPECT_FALSE( sw::AdventureElementGrid::make( 2, 2, pAsh ).has_value() );
}

/**
 * @brief [AdventureElementGridTest] 재질은 표의 이름으로 찾는다(표의 선언 순서가 열거자 순서와 달라도 같은 재질이다)
 */
SW_TEST_CASE( AdventureElementGridTest, MaterialsAreFoundByName )
{
    sw::AdventureElementGrid grid = requireGrid(
        2, 1,
        makeTable( R"(<Material id="Empty"/><Material id="Ice"/><Material id="Water"/><Material id="Torch"/><Material id="Metal"/><Material id="Wood" flags="Flammable"/><Material id="Grass" flags="Flammable,Updraft"/>)", "" ) );
    for ( const sw::AdventureMaterial material : sw::EnumRange<sw::AdventureMaterial>{} )
    {
        grid.setMaterial( sw::int2{ 0, 0 }, material );
        SW_EXPECT_TRUE( grid.getMaterial( sw::int2{ 0, 0 } ) == material );
    }
    grid.setMaterial( sw::int2{ 1, 0 }, sw::AdventureMaterial::Grass );
    SW_EXPECT_TRUE( grid.applyFire( sw::int2{ 1, 0 } ) );
    SW_EXPECT_TRUE( grid.hasUpdraft( sw::int2{ 1, 0 } ) );
}

/**
 * @brief [AdventureElementGridTest] 바람이 없으면 불은 네 이웃에만 번지고 대각선에는 붙지 않는다. 이미 타는 칸에는 다시 붙지 않는다
 */
SW_TEST_CASE( AdventureElementGridTest, FireSpreadsToFourNeighborsWithoutWind )
{
    sw::AdventureElementGrid grid = requireGrid( 5, 5 );
    AdventureElementGridTestUtil::fill( grid, sw::AdventureMaterial::Grass );

    const sw::int2 center{ 2, 2 };
    SW_EXPECT_TRUE( grid.applyFire( center ) );
    SW_EXPECT_FALSE( grid.applyFire( center ) );
    SW_EXPECT_FALSE( grid.isBurning( sw::int2{ 3, 2 } ) ); // 붙인 그 자리에서는 아직 번지지 않는다

    grid.step();
    SW_EXPECT_EQUAL( 5, grid.countBurning() );
    SW_EXPECT_TRUE( grid.isBurning( sw::int2{ 3, 2 } ) );
    SW_EXPECT_TRUE( grid.isBurning( sw::int2{ 1, 2 } ) );
    SW_EXPECT_TRUE( grid.isBurning( sw::int2{ 2, 3 } ) );
    SW_EXPECT_TRUE( grid.isBurning( sw::int2{ 2, 1 } ) );
    SW_EXPECT_FALSE( grid.isBurning( sw::int2{ 3, 3 } ) );

    sw::vector<sw::AdventureElementEvent> listEvent;
    grid.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 5, sw::VectorUtil::countBy<&sw::AdventureElementEvent::_type>( listEvent, sw::AdventureElementEventType::Ignited ) );
}

/**
 * @brief [AdventureElementGridTest] 바람이 있으면 바람 쪽으로만 번지고(대각선 바람 포함) 거슬러 가지 않는다. 표의 옆바람 칸은 옆 두 칸을 더한다. 바람 성분은 −1..1 로 자른다
 */
SW_TEST_CASE( AdventureElementGridTest, WindDecidesTheSpreadDirection )
{
    sw::AdventureElementGrid row = requireGrid( 5, 1 );
    AdventureElementGridTestUtil::fill( row, sw::AdventureMaterial::Grass );
    row.setWind( sw::int2{ 5, -9 } );
    SW_EXPECT_EQUAL( 1, getWind( row )._x );
    SW_EXPECT_EQUAL( -1, getWind( row )._y );
    row.setWind( sw::int2{ 1, 0 } );
    SW_REQUIRE_TRUE( row.applyFire( sw::int2{ 2, 0 } ) );
    row.step();
    SW_EXPECT_TRUE( row.isBurning( sw::int2{ 3, 0 } ) );
    row.step();
    SW_EXPECT_TRUE( row.isBurning( sw::int2{ 4, 0 } ) );
    row.step();
    SW_EXPECT_FALSE( row.isBurning( sw::int2{ 1, 0 } ) );

    sw::AdventureElementGrid diagonal = requireGrid( 3, 3 );
    AdventureElementGridTestUtil::fill( diagonal, sw::AdventureMaterial::Grass );
    diagonal.setWind( sw::int2{ 1, 1 } );
    SW_REQUIRE_TRUE( diagonal.applyFire( sw::int2{ 0, 0 } ) );
    diagonal.step();
    SW_EXPECT_TRUE( diagonal.isBurning( sw::int2{ 1, 1 } ) );
    SW_EXPECT_FALSE( diagonal.isBurning( sw::int2{ 1, 0 } ) );
    SW_EXPECT_FALSE( diagonal.isBurning( sw::int2{ 0, 1 } ) );

    sw::AdventureElementGrid crosswind = requireGrid( 3, 3, makeTable( kMaterials, R"(crosswind="true")" ) );
    AdventureElementGridTestUtil::fill( crosswind, sw::AdventureMaterial::Grass );
    crosswind.setWind( sw::int2{ 1, 0 } );
    SW_REQUIRE_TRUE( crosswind.applyFire( sw::int2{ 1, 1 } ) );
    crosswind.step();
    SW_EXPECT_TRUE( crosswind.isBurning( sw::int2{ 2, 1 } ) );
    SW_EXPECT_TRUE( crosswind.isBurning( sw::int2{ 1, 2 } ) );
    SW_EXPECT_TRUE( crosswind.isBurning( sw::int2{ 1, 0 } ) );
    SW_EXPECT_FALSE( crosswind.isBurning( sw::int2{ 0, 1 } ) );
}

/**
 * @brief [AdventureElementGridTest] 번지는 지연 스텝 전에는 옆으로 옮겨 붙지 않는다
 */
SW_TEST_CASE( AdventureElementGridTest, SpreadWaitsForTheDelay )
{
    sw::AdventureElementGrid grid = requireGrid( 2, 1, makeTable( kMaterials, R"(after="3")" ) );
    AdventureElementGridTestUtil::fill( grid, sw::AdventureMaterial::Grass );
    SW_REQUIRE_TRUE( grid.applyFire( sw::int2{ 0, 0 } ) );
    grid.step();
    grid.step();
    SW_EXPECT_FALSE( grid.isBurning( sw::int2{ 1, 0 } ) );
    grid.step();
    SW_EXPECT_TRUE( grid.isBurning( sw::int2{ 1, 0 } ) );
}

/**
 * @brief [AdventureElementGridTest] 풀과 나무는 정해진 스텝을 타고 빈 칸이 된다(다시 붙지 않는다). 기류는 타는 풀에만 있고 행 우선으로 모은다
 */
SW_TEST_CASE( AdventureElementGridTest, BurnTimesAndUpdrafts )
{
    sw::AdventureElementGrid grass = requireGrid( 1, 1 );
    grass.setMaterial( sw::int2{ 0, 0 }, sw::AdventureMaterial::Grass );
    SW_EXPECT_FALSE( grass.hasUpdraft( sw::int2{ 0, 0 } ) );
    SW_REQUIRE_TRUE( grass.applyFire( sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( grass.hasUpdraft( sw::int2{ 0, 0 } ) );
    for ( int32 step = 0; step < 3; ++step )
    {
        grass.step();
        SW_EXPECT_TRUE( grass.isBurning( sw::int2{ 0, 0 } ) );
    }
    grass.step();
    SW_EXPECT_FALSE( grass.isBurning( sw::int2{ 0, 0 } ) );
    SW_EXPECT_FALSE( grass.hasUpdraft( sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( grass.getMaterial( sw::int2{ 0, 0 } ) == sw::AdventureMaterial::Empty );
    SW_EXPECT_FALSE( grass.applyFire( sw::int2{ 0, 0 } ) );
    sw::vector<sw::AdventureElementEvent> listEvent;
    grass.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureElementEvent::_type>( listEvent, sw::AdventureElementEventType::BurnedOut ) );

    sw::AdventureElementGrid wood = requireGrid( 1, 1 );
    wood.setMaterial( sw::int2{ 0, 0 }, sw::AdventureMaterial::Wood );
    SW_REQUIRE_TRUE( wood.applyFire( sw::int2{ 0, 0 } ) );
    SW_EXPECT_FALSE( wood.hasUpdraft( sw::int2{ 0, 0 } ) );
    for ( int32 step = 0; step < 11; ++step )
    {
        wood.step();
    }
    SW_EXPECT_TRUE( wood.isBurning( sw::int2{ 0, 0 } ) );
    wood.step();
    SW_EXPECT_TRUE( wood.getMaterial( sw::int2{ 0, 0 } ) == sw::AdventureMaterial::Empty );

    sw::AdventureElementGrid mixed = requireGrid( 3, 2 );
    mixed.setMaterial( sw::int2{ 2, 1 }, sw::AdventureMaterial::Grass );
    mixed.setMaterial( sw::int2{ 0, 1 }, sw::AdventureMaterial::Grass );
    mixed.setMaterial( sw::int2{ 1, 0 }, sw::AdventureMaterial::Wood );
    SW_REQUIRE_TRUE( mixed.applyFire( sw::int2{ 2, 1 } ) );
    SW_REQUIRE_TRUE( mixed.applyFire( sw::int2{ 0, 1 } ) );
    SW_REQUIRE_TRUE( mixed.applyFire( sw::int2{ 1, 0 } ) );
    sw::vector<sw::int2> listUpdraft;
    listUpdraft.push_back( sw::int2{ 9, 9 } );
    mixed.collectUpdraft( listUpdraft );
    SW_REQUIRE_EQUAL( size_t( 2 ), listUpdraft.size() );
    SW_EXPECT_EQUAL( 0, listUpdraft[0]._x );
    SW_EXPECT_EQUAL( 2, listUpdraft[1]._x );
}

/**
 * @brief [AdventureElementGridTest] 금속 · 물 · 빈 칸은 타지 않고, 격자 밖 자극은 무시한다. 얼음은 불을 맞거나 타는 칸 옆이면(대각선 제외) 물이 된다
 */
SW_TEST_CASE( AdventureElementGridTest, FireOnNonFlammablesAndMelting )
{
    sw::AdventureElementGrid grid = requireGrid( 4, 1 );
    grid.setMaterial( sw::int2{ 0, 0 }, sw::AdventureMaterial::Metal );
    grid.setMaterial( sw::int2{ 1, 0 }, sw::AdventureMaterial::Water );
    grid.setMaterial( sw::int2{ 3, 0 }, sw::AdventureMaterial::Ice );
    SW_EXPECT_FALSE( grid.applyFire( sw::int2{ 0, 0 } ) );
    SW_EXPECT_FALSE( grid.applyFire( sw::int2{ 1, 0 } ) );
    SW_EXPECT_FALSE( grid.applyFire( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( grid.applyFire( sw::int2{ 4, 0 } ) );
    SW_EXPECT_FALSE( grid.applyFire( sw::int2{ -1, 0 } ) );
    SW_EXPECT_TRUE( grid.getMaterial( sw::int2{ -1, 0 } ) == sw::AdventureMaterial::Empty );
    SW_EXPECT_TRUE( grid.applyFire( sw::int2{ 3, 0 } ) );
    SW_EXPECT_TRUE( grid.getMaterial( sw::int2{ 3, 0 } ) == sw::AdventureMaterial::Water );
    SW_EXPECT_FALSE( grid.isBurning( sw::int2{ 3, 0 } ) );

    sw::AdventureElementGrid neighbor = requireGrid( 2, 2 );
    neighbor.setMaterial( sw::int2{ 0, 0 }, sw::AdventureMaterial::Grass );
    neighbor.setMaterial( sw::int2{ 1, 0 }, sw::AdventureMaterial::Ice );
    neighbor.setMaterial( sw::int2{ 1, 1 }, sw::AdventureMaterial::Ice );
    SW_REQUIRE_TRUE( neighbor.applyFire( sw::int2{ 0, 0 } ) );
    neighbor.step();
    SW_EXPECT_TRUE( neighbor.getMaterial( sw::int2{ 1, 0 } ) == sw::AdventureMaterial::Water );
    SW_EXPECT_TRUE( neighbor.getMaterial( sw::int2{ 1, 1 } ) == sw::AdventureMaterial::Ice );
    sw::vector<sw::AdventureElementEvent> listEvent;
    neighbor.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureElementEvent::_type>( listEvent, sw::AdventureElementEventType::Melted ) );
}

/**
 * @brief [AdventureElementGridTest] 냉기는 타는 칸을 끄고(재질은 그대로라 다시 붙는다), 물을 얼리며 대전을 지운다. 그 밖에는 아무 일도 없다
 */
SW_TEST_CASE( AdventureElementGridTest, IceExtinguishesAndFreezes )
{
    sw::AdventureElementGrid grid = requireGrid( 3, 1 );
    grid.setMaterial( sw::int2{ 0, 0 }, sw::AdventureMaterial::Grass );
    grid.setMaterial( sw::int2{ 1, 0 }, sw::AdventureMaterial::Metal );
    grid.setMaterial( sw::int2{ 2, 0 }, sw::AdventureMaterial::Water );

    SW_EXPECT_FALSE( grid.applyIce( sw::int2{ 0, 0 } ) ); // 타지 않는 풀
    SW_REQUIRE_TRUE( grid.applyFire( sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( grid.applyIce( sw::int2{ 0, 0 } ) );
    SW_EXPECT_FALSE( grid.isBurning( sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( grid.getMaterial( sw::int2{ 0, 0 } ) == sw::AdventureMaterial::Grass );
    SW_EXPECT_TRUE( grid.applyFire( sw::int2{ 0, 0 } ) );

    SW_EXPECT_FALSE( grid.applyIce( sw::int2{ 1, 0 } ) );
    SW_EXPECT_FALSE( grid.applyIce( sw::int2{ 9, 0 } ) );

    SW_EXPECT_EQUAL( 2, grid.applyElectric( sw::int2{ 2, 0 } ) );
    SW_EXPECT_TRUE( grid.isCharged( sw::int2{ 2, 0 } ) );
    SW_EXPECT_TRUE( grid.applyIce( sw::int2{ 2, 0 } ) );
    SW_EXPECT_TRUE( grid.getMaterial( sw::int2{ 2, 0 } ) == sw::AdventureMaterial::Ice );
    SW_EXPECT_FALSE( grid.isCharged( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( grid.applyIce( sw::int2{ 2, 0 } ) );

    sw::vector<sw::AdventureElementEvent> listEvent;
    grid.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureElementEvent::_type>( listEvent, sw::AdventureElementEventType::Extinguished ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureElementEvent::_type>( listEvent, sw::AdventureElementEventType::Frozen ) );
}

/**
 * @brief [AdventureElementGridTest] 전기는 이어진 금속과 물을 따라 퍼져 그 수를 돌려주고, 얼음을 넘지 못하며, 정해진 스텝 뒤 사라진다. 부도체에 떨어지면 그 칸에만 남는다
 */
SW_TEST_CASE( AdventureElementGridTest, ElectricityFloodsConductorsAndIceBlocks )
{
    sw::AdventureElementGrid grid = requireGrid( 6, 1 );
    grid.setMaterial( sw::int2{ 0, 0 }, sw::AdventureMaterial::Metal );
    grid.setMaterial( sw::int2{ 1, 0 }, sw::AdventureMaterial::Metal );
    grid.setMaterial( sw::int2{ 2, 0 }, sw::AdventureMaterial::Water );
    grid.setMaterial( sw::int2{ 3, 0 }, sw::AdventureMaterial::Ice );
    grid.setMaterial( sw::int2{ 4, 0 }, sw::AdventureMaterial::Metal );

    SW_EXPECT_EQUAL( 3, grid.applyElectric( sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( grid.isCharged( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( grid.isCharged( sw::int2{ 3, 0 } ) );
    SW_EXPECT_FALSE( grid.isCharged( sw::int2{ 4, 0 } ) );
    sw::vector<sw::AdventureElementEvent> listEvent;
    grid.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 3, sw::VectorUtil::countBy<&sw::AdventureElementEvent::_type>( listEvent, sw::AdventureElementEventType::Electrified ) );

    grid.step();
    SW_EXPECT_TRUE( grid.isCharged( sw::int2{ 0, 0 } ) );
    grid.step();
    SW_EXPECT_FALSE( grid.isCharged( sw::int2{ 0, 0 } ) );

    SW_EXPECT_EQUAL( 1, grid.applyElectric( sw::int2{ 5, 0 } ) ); // 빈 칸
    SW_EXPECT_TRUE( grid.isCharged( sw::int2{ 5, 0 } ) );
    SW_EXPECT_FALSE( grid.isCharged( sw::int2{ 4, 0 } ) ); // 부도체에 떨어진 번개는 옆 금속으로 가지 않는다
    SW_EXPECT_EQUAL( 0, grid.applyElectric( sw::int2{ 6, 0 } ) );
}

/**
 * @brief [AdventureElementGridTest] 복사본은 규칙 테이블을 함께 쥐어 원본이 사라져도 돌고, 서로 영향을 주지 않는다
 */
SW_TEST_CASE( AdventureElementGridTest, CopiesOutliveTheOriginal )
{
    sw::AdventureElementGrid assigned = requireGrid( 1, 1 ); // 아래 대입이 바꾼다
    {
        sw::AdventureElementGrid source = requireGrid( 3, 1 );
        AdventureElementGridTestUtil::fill( source, sw::AdventureMaterial::Grass );
        SW_REQUIRE_TRUE( source.applyFire( sw::int2{ 0, 0 } ) );
        assigned = source;
    }
    assigned.step();
    SW_EXPECT_TRUE( assigned.isBurning( sw::int2{ 1, 0 } ) );

    sw::AdventureElementGrid constructed( assigned );
    constructed.step();
    SW_EXPECT_TRUE( constructed.isBurning( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( assigned.isBurning( sw::int2{ 2, 0 } ) );
    SW_EXPECT_TRUE( constructed.applyIce( sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( assigned.isBurning( sw::int2{ 0, 0 } ) );
}

/**
 * @brief [AdventureElementGridTest] 시간은 고정 스텝으로 쌓아 쓰고, 긴 프레임은 상한(1 초)까지만 낸다. 0 · 음수 시간은 쌓지 않는다
 */
SW_TEST_CASE( AdventureElementGridTest, UpdateConsumesFixedSteps )
{
    sw::AdventureElementGrid grid = requireGrid( 1, 1 ); // 스텝 0.25 초
    SW_EXPECT_EQUAL( 1, grid.update( sw::GameSeconds{ 0.25f } ) );
    SW_EXPECT_EQUAL( 0, grid.update( sw::GameSeconds{ 0.125f } ) );
    SW_EXPECT_EQUAL( 1, grid.update( sw::GameSeconds{ 0.125f } ) );
    SW_EXPECT_EQUAL( 0, grid.update( sw::GameSeconds{ 0.0f } ) );
    SW_EXPECT_EQUAL( 0, grid.update( sw::GameSeconds{ -5.0f } ) );
    SW_EXPECT_EQUAL( 4, grid.update( sw::GameSeconds{ 100.0f } ) );
    SW_EXPECT_EQUAL( 6u, getStepCount( grid ) );
}

/**
 * @brief [AdventureElementGridTest] 같은 조작은 같은 해시를 내고, 쓰고 읽은 격자는 원본과 같이 굴러간다. 크기가 다르거나 잘린 바이트는 거절하고, 읽으면 쌓인 알림을 비운다
 */
SW_TEST_CASE( AdventureElementGridTest, StateRoundTripIsDeterministic )
{
    const auto run = []( sw::AdventureElementGrid& grid )
    {
        AdventureElementGridTestUtil::fill( grid, sw::AdventureMaterial::Grass );
        grid.setMaterial( sw::int2{ 3, 2 }, sw::AdventureMaterial::Ice );
        grid.setWind( sw::int2{ 1, 0 } );
        SW_EXPECT_TRUE( grid.applyFire( sw::int2{ 0, 1 } ) );
        grid.step();
    };
    sw::AdventureElementGrid original = requireGrid( 4, 3 );
    run( original );
    sw::AdventureElementGrid twin = requireGrid( 4, 3 );
    run( twin );
    SW_EXPECT_EQUAL( original.computeStateHash(), twin.computeStateHash() );
    twin.step();
    SW_EXPECT_NOT_EQUAL( original.computeStateHash(), twin.computeStateHash() );

    sw::Archive written;
    original.writeState( written );

    sw::AdventureElementGrid restored = requireGrid( 4, 3 );
    SW_REQUIRE_TRUE( restored.applyElectric( sw::int2{ 0, 0 } ) == 1 ); // 읽으면 사라질 알림
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( original.computeStateHash(), restored.computeStateHash() );
    SW_EXPECT_EQUAL( getStepCount( original ), getStepCount( restored ) );
    SW_EXPECT_EQUAL( 1, getWind( restored )._x );
    sw::vector<sw::AdventureElementEvent> listEvent;
    restored.pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );

    for ( int32 step = 0; step < 5; ++step )
    {
        original.step();
        restored.step();
        SW_EXPECT_EQUAL( original.computeStateHash(), restored.computeStateHash() );
    }

    sw::AdventureElementGrid wider = requireGrid( 5, 3 );
    sw::Archive forWider( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( wider.readState( forWider ) );

    sw::AdventureElementGrid truncatedTarget = requireGrid( 4, 3 );
    const uint64 hashBefore = truncatedTarget.computeStateHash();
    sw::Archive  truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( truncatedTarget.readState( truncated ) );
    SW_EXPECT_EQUAL( hashBefore, truncatedTarget.computeStateHash() );
}

/**
 * @brief [AdventureElementGridTest] 결정성: 섞인 재질 격자에 바람 · 불 · 얼음 · 전기를 걸음 번호로 넣으면 두 판의 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 * @details 키트의 판 상태 중 던전 상태는 열린 문 · 장치 플래그를 빌린 `GameFlags` 에 두어 바이트 밖 상태에 기대므로, 스스로 다 갖는 화학 격자로 건다.
 */
SW_TEST_CASE( AdventureElementGridTest, ElementGridDeterminism )
{
    const auto make = []() -> sw::optional<sw::AdventureElementGrid>
    {
        sw::optional<sw::AdventureElementGrid> grid = sw::AdventureElementGrid::make( 8, 8, acquireShippedTable() );
        if ( grid.has_value() == false )
            return sw::nullopt;
        constexpr sw::AdventureMaterial kArrMaterial[] = { sw::AdventureMaterial::Grass, sw::AdventureMaterial::Grass, sw::AdventureMaterial::Wood, sw::AdventureMaterial::Metal,
                                                           sw::AdventureMaterial::Water, sw::AdventureMaterial::Ice, sw::AdventureMaterial::Empty };
        for ( int32 y = 0; y < grid->getHeight(); ++y )
        {
            for ( int32 x = 0; x < grid->getWidth(); ++x )
            {
                grid->setMaterial( sw::int2{ x, y }, kArrMaterial[( x * 3 + y ) % static_cast<int32>( SW_COUNT_OF( kArrMaterial ) )] );
            }
        }
        return grid;
    };
    const auto step = []( sw::AdventureElementGrid& grid, int32 stepIndex )
    {
        const sw::int2 cell{ stepIndex % 8, ( stepIndex / 8 ) % 8 };
        if ( stepIndex % 16 == 0 )
            grid.setWind( sw::int2{ stepIndex % 3 - 1, ( stepIndex / 16 ) % 3 - 1 } );
        if ( stepIndex % 5 == 0 )
            (void)grid.applyFire( cell );
        if ( stepIndex % 11 == 3 )
            (void)grid.applyIce( cell );
        if ( stepIndex % 13 == 7 )
            (void)grid.applyElectric( cell );
        (void)grid.update( sw::GameSeconds{ 1.0f / 30.0f } );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministicMade<sw::AdventureElementGrid>( make, step, 240 ) );
}

SW_TEST_FILE_END()
