#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaMapState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMetroidvaniaMapState )
using namespace sw;

namespace
{
    /** @struct MetroidvaniaMapStateTestAccess @brief `MetroidvaniaMapState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MetroidvaniaMapStateTestAccess
    {
        static constexpr const utf8* kIsSiteActive = "isSiteActive";

        static bool isSiteActive( const MetroidvaniaMapState& self, const hashed_string& siteID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kIsSiteActive, siteID ); }
    };
} // namespace

// MetroidvaniaMapStateTest — 지도: 지도 사기와 통화, 쉴 때만 적히는 지도, 지도 없으면 안 그려짐, 아이템 표시 세 조건, 줍기, 지점 열기와 빠른 이동, 탐색 · 수집 · 완료율, 세이브 순서와 왕복.
// 코드를 읽고 경계를 맞춰 봤으나 결함은 찾지 못했다. 키트 Game_Metroidvania(nogpu).

namespace
{
    constexpr const utf8* kMapXML = R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Defense><Parry><Window grade="Perfect"/></Parry></Defense>
  <Map region="crossroads" price="30"/>
  <Map region="deep" price="100"/>
  <Map region="free"/>
  <Site id="bench" area="hall" fastTravel="true"/>
  <Site id="stag" area="cave" fastTravel="true"/>
  <Site id="sign" area="hall"/>
  <Pickup id="mask" area="cave"/>
  <Pickup id="vessel" area="hall"/>
</Metroidvania>)";

    const sw::hashed_string kCurrency{ "geo" };
    const sw::hashed_string kCrossroads{ "crossroads" };
    const sw::hashed_string kDeep{ "deep" };
    const sw::hashed_string kFree{ "free" };
    const sw::hashed_string kHallArea{ "hall" };
    const sw::hashed_string kCaveArea{ "cave" };
    const sw::hashed_string kPitArea{ "pit" };
    const sw::hashed_string kBenchSite{ "bench" };
    const sw::hashed_string kStagSite{ "stag" };
    const sw::hashed_string kSignSite{ "sign" };
    const sw::hashed_string kMask{ "mask" };
    const sw::hashed_string kVessel{ "vessel" };

    constexpr float32 kMapTolerance = sw::MathUtil::kCoarseEpsilon;

    /** @brief 방 넷: 교차로 지역에 hall · cave, 깊은 지역에 pit, 무료 지역에 glade 입니다. 연결은 없어서 들어가도 이웃이 드러나지 않습니다. */
    struct MapFixture
    {
        sw::MetroidvaniaCatalog  _catalog;
        sw::AreaGraph            _graph;
        sw::MetroidvaniaMapState _map{ _catalog, _graph }; ///< 카탈로그는 `setUp` 이 읽는다(상태는 주소만 빌린다)
        sw::Wallet               _wallet;

        [[nodiscard]] bool addArea( const sw::hashed_string& id, const sw::hashed_string& region )
        {
            sw::AreaDef area;
            area._id     = id;
            area._region = region;
            return _graph.addArea( area );
        }

        [[nodiscard]] bool setUp()
        {
            if ( _catalog.loadFromDetachedText( kMapXML, "MetroidvaniaMapStateTest" ) == false )
                return false;
            return addArea( kHallArea, kCrossroads ) && addArea( kCaveArea, kCrossroads ) && addArea( kPitArea, kDeep ) && addArea( sw::hashed_string( "glade" ), kFree );
        }
    };

    // 카탈로그 없는 지도 상태는 만들 수 없다(그래서 "열기 전" 케이스가 없다).
    static_assert( std::is_default_constructible_v<sw::MetroidvaniaMapState> == false, "MetroidvaniaMapState 는 카탈로그와 함께만 만든다" );

    struct MetroidvaniaMapTestUtil
    {
        /** @brief `MetroidvaniaMapState::writeState` 와 같은 모양의 바이트입니다. 리플렉션 머리는 정상 `writeState` 바이트에서 가져온다 — 손으로 짜면 다른 이유로 거절되어 거짓 통과한다. */
        static void writeListBytes( sw::Archive& outArchive, const sw::MetroidvaniaMapState& state, const sw::vector<sw::hashed_string>& listRegion, const sw::vector<sw::hashed_string>& listSite,
                                    const sw::vector<sw::hashed_string>& listPickup, const sw::vector<sw::hashed_string>& listMapArea )
        {
            sw::StateBytesTestUtil::appendHeader( outArchive, state );
            for ( const sw::vector<sw::hashed_string>* pList : { &listRegion, &listSite, &listPickup, &listMapArea } )
            {
                outArchive << static_cast<uint32>( pList->size() );
                for ( const sw::hashed_string& name : *pList )
                {
                    sw::StateIO::writeName( outArchive, name );
                }
            }
        }
    };
} // namespace

/**
 * @brief [MetroidvaniaMapStateTest] 지도를 사면 값만큼 줄고 지역이 드러난다. 모르는 지역 · 이미 산 지도 · 돈 모자람은 통화를 건드리지 않는다. 값 0 은 빈손으로도 산다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, BuyingAMapSpendsAndReveals )
{
    MapFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._wallet.add( kCurrency, 40 );

    SW_EXPECT_TRUE( fixture._map.buyRegionMap( sw::hashed_string( "ghost" ), fixture._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::UnknownRegion );
    SW_EXPECT_TRUE( fixture._map.buyRegionMap( kDeep, fixture._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::NotEnoughCurrency );
    SW_EXPECT_EQUAL( int64( 40 ), fixture._wallet.getBalance( kCurrency ) );
    SW_EXPECT_FALSE( fixture._map.hasRegionMap( kDeep ) );
    SW_EXPECT_FALSE( fixture._graph.isDiscovered( kPitArea ) );

    SW_EXPECT_TRUE( fixture._map.buyRegionMap( kCrossroads, fixture._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::Bought );
    SW_EXPECT_EQUAL( int64( 10 ), fixture._wallet.getBalance( kCurrency ) );
    SW_EXPECT_TRUE( fixture._graph.isDiscovered( kHallArea ) );
    SW_EXPECT_TRUE( fixture._graph.isDiscovered( kCaveArea ) );

    SW_EXPECT_TRUE( fixture._map.buyRegionMap( kCrossroads, fixture._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::AlreadyOwned );
    SW_EXPECT_EQUAL( int64( 10 ), fixture._wallet.getBalance( kCurrency ) );

    SW_EXPECT_TRUE( fixture._map.buyRegionMap( kFree, fixture._wallet, sw::hashed_string( "nothing" ) ) == sw::MetroidvaniaMapPurchase::Bought );
}

/**
 * @brief [MetroidvaniaMapStateTest] 지도가 없으면 들어가 본 방도 그려지지 않고, 지도가 있으면 그 지역 방만 그려진다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, RoomsNeedTheRegionMapToBeDrawn )
{
    MapFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._wallet.add( kCurrency, 40 );

    SW_EXPECT_TRUE( fixture._map.enterArea( kHallArea ) );
    SW_EXPECT_FALSE( fixture._map.enterArea( kHallArea ) );
    SW_EXPECT_FALSE( fixture._map.isShownOnMap( kHallArea ) );

    SW_REQUIRE_TRUE( fixture._map.buyRegionMap( kCrossroads, fixture._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::Bought );
    SW_EXPECT_TRUE( fixture._map.isShownOnMap( kHallArea ) );
    SW_EXPECT_TRUE( fixture._map.isShownOnMap( kCaveArea ) );

    SW_EXPECT_TRUE( fixture._map.enterArea( kPitArea ) );
    SW_EXPECT_FALSE( fixture._map.isShownOnMap( kPitArea ) );
    SW_EXPECT_FALSE( fixture._map.isShownOnMap( sw::hashed_string( "ghost" ) ) );
}

/**
 * @brief [MetroidvaniaMapStateTest] 아이템 표시는 그려진 방 · 방문 전 · 줍기 전을 모두 만족할 때만 카탈로그 순서로 나온다. 줍기는 처음만 정의를 돌려준다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, ItemMarkersNeedAllThreeConditions )
{
    MapFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._wallet.add( kCurrency, 40 );

    sw::vector<const sw::MetroidvaniaPickupDef*> listMarker;
    listMarker.push_back( nullptr );
    fixture._map.collectItemMarkers( listMarker );
    SW_EXPECT_TRUE( listMarker.empty() ); // 지도 없음

    SW_REQUIRE_TRUE( fixture._map.buyRegionMap( kCrossroads, fixture._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::Bought );
    fixture._map.collectItemMarkers( listMarker );
    SW_REQUIRE_EQUAL( size_t( 2 ), listMarker.size() );
    SW_EXPECT_EQUAL( kMask, listMarker[0]->_id );
    SW_EXPECT_EQUAL( kVessel, listMarker[1]->_id );

    SW_REQUIRE_TRUE( fixture._map.enterArea( kCaveArea ) ); // 가 본 방은 표시하지 않는다
    fixture._map.collectItemMarkers( listMarker );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMarker.size() );
    SW_EXPECT_EQUAL( kVessel, listMarker[0]->_id );

    const sw::MetroidvaniaPickupDef* pPickup = fixture._map.collectPickup( kVessel );
    SW_REQUIRE_NOT_NULL( pPickup );
    SW_EXPECT_EQUAL( kHallArea, pPickup->_area );
    SW_EXPECT_TRUE( fixture._map.collectPickup( kVessel ) == nullptr );
    SW_EXPECT_TRUE( fixture._map.collectPickup( sw::hashed_string( "ghost" ) ) == nullptr );
    SW_EXPECT_TRUE( fixture._map.isCollected( kVessel ) );
    fixture._map.collectItemMarkers( listMarker );
    SW_EXPECT_TRUE( listMarker.empty() );
}

/**
 * @brief [MetroidvaniaMapStateTest] 지점은 그 방을 방문해야 한 번 열린다. 빠른 이동은 서로 다른 두 곳이 모두 정거장이고 열려 있어야 한다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, SitesAndFastTravel )
{
    MapFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_EXPECT_FALSE( fixture._map.activateSite( kBenchSite ) ); // 아직 방문 전
    SW_EXPECT_FALSE( fixture._map.activateSite( sw::hashed_string( "ghost" ) ) );

    SW_REQUIRE_TRUE( fixture._map.enterArea( kHallArea ) );
    SW_EXPECT_TRUE( fixture._map.activateSite( kBenchSite ) );
    SW_EXPECT_FALSE( fixture._map.activateSite( kBenchSite ) );
    SW_EXPECT_TRUE( MetroidvaniaMapStateTestAccess::isSiteActive( fixture._map, kBenchSite ) );
    SW_EXPECT_FALSE( fixture._map.canFastTravel( kBenchSite, kStagSite ) ); // 정거장 하나는 닫혔다

    SW_REQUIRE_TRUE( fixture._map.enterArea( kCaveArea ) );
    SW_REQUIRE_TRUE( fixture._map.activateSite( kStagSite ) );
    SW_EXPECT_TRUE( fixture._map.canFastTravel( kBenchSite, kStagSite ) );
    SW_EXPECT_TRUE( fixture._map.canFastTravel( kStagSite, kBenchSite ) );
    SW_EXPECT_FALSE( fixture._map.canFastTravel( kBenchSite, kBenchSite ) );

    SW_REQUIRE_TRUE( fixture._map.activateSite( kSignSite ) );
    SW_EXPECT_FALSE( fixture._map.canFastTravel( kSignSite, kStagSite ) ); // 정거장이 아니다
    SW_EXPECT_FALSE( fixture._map.canFastTravel( sw::hashed_string( "ghost" ), kStagSite ) );
}

/**
 * @brief [MetroidvaniaMapStateTest] 탐색률 · 수집률 · 완료율은 방과 줍는 것을 같은 무게로 센다. 줍는 것이 없으면 수집 만점이다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, RatiosCountRoomsAndPickups )
{
    MapFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_EXPECT_NEAR( 0.0f, fixture._map.computeExplorationRatio(), kMapTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._map.computeCollectionRatio(), kMapTolerance );
    SW_EXPECT_NEAR( 0.0f, fixture._map.computeCompletionPercent(), kMapTolerance );

    SW_REQUIRE_TRUE( fixture._map.enterArea( kHallArea ) );
    SW_REQUIRE_NOT_NULL( fixture._map.collectPickup( kMask ) );
    SW_EXPECT_NEAR( 0.25f, fixture._map.computeExplorationRatio(), kMapTolerance );
    SW_EXPECT_NEAR( 0.5f, fixture._map.computeCollectionRatio(), kMapTolerance );
    SW_EXPECT_NEAR( 100.0f / 3.0f, fixture._map.computeCompletionPercent(), kMapTolerance ); // (1 + 1) / (4 + 2)

    SW_EXPECT_LOG( "XMLCatalog.NoEntries" );
    sw::MetroidvaniaCatalog empty;
    SW_EXPECT_FALSE( empty.loadFromDetachedText( R"(<Metroidvania><BaseMotor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/><Defense><Parry><Window grade="Perfect"/></Parry></Defense></Metroidvania>)", "empty" ) ); // 원소가 없어 읽기 실패지만 규칙은 들어온다
    sw::AreaGraph            noAreas;
    sw::MetroidvaniaMapState blank{ empty, noAreas };
    SW_EXPECT_NEAR( 1.0f, blank.computeCollectionRatio(), kMapTolerance );
    SW_EXPECT_NEAR( 100.0f, blank.computeCompletionPercent(), kMapTolerance );
}

/**
 * @brief [MetroidvaniaMapStateTest] 쓰고 읽으면 이어지고 산 지역을 다시 드러낸다. 모르는 id · 겹침 · 잘린 바이트는 거절하며 상태도 그래프도 그대로다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, StateRoundTripAndRejection )
{
    MapFixture original;
    SW_REQUIRE_TRUE( original.setUp() );
    original._wallet.add( kCurrency, 100 );
    SW_REQUIRE_TRUE( original._map.buyRegionMap( kDeep, original._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::Bought );
    SW_REQUIRE_TRUE( original._map.enterArea( kHallArea ) );
    SW_REQUIRE_TRUE( original._map.activateSite( kBenchSite ) );
    SW_REQUIRE_NOT_NULL( original._map.collectPickup( kMask ) );
    sw::Archive written;
    original._map.writeState( written );

    MapFixture restored;
    SW_REQUIRE_TRUE( restored.setUp() );
    SW_REQUIRE_NOT_NULL( restored._map.collectPickup( kVessel ) );
    const auto expectRejected = [&restored]( const sw::vector<sw::hashed_string>& listRegion, const sw::vector<sw::hashed_string>& listSite, const sw::vector<sw::hashed_string>& listPickup,
                                             const sw::vector<sw::hashed_string>& listMapArea )
    {
        sw::Archive bytes;
        MetroidvaniaMapTestUtil::writeListBytes( bytes, restored._map, listRegion, listSite, listPickup, listMapArea );
        sw::Archive reading( bytes.getData(), bytes.getSize() );
        SW_EXPECT_FALSE( restored._map.readState( reading ) );
        SW_EXPECT_TRUE( restored._map.isCollected( kVessel ) );
        SW_EXPECT_FALSE( restored._map.hasRegionMap( kDeep ) );
        SW_EXPECT_FALSE( restored._graph.isDiscovered( kPitArea ) ); // 앞 목록이 맞아도 드러내지 않는다
    };
    const sw::hashed_string ghost{ "ghost" };
    expectRejected( { ghost }, {}, {}, {} );
    expectRejected( { kDeep, kDeep }, {}, {}, {} );
    expectRejected( { kDeep }, { ghost }, {}, {} );
    expectRejected( { kDeep }, { kBenchSite, kBenchSite }, {}, {} );
    expectRejected( { kDeep }, {}, { ghost }, {} );
    expectRejected( { kDeep }, {}, { kMask, kMask }, {} );
    expectRejected( { kDeep }, {}, {}, { ghost } );
    expectRejected( { kDeep }, {}, {}, { kHallArea, kHallArea } );
    // 대조: 같은 도우미로 짠 맞는 목록은 읽힌다(위 거절이 바이트 모양 탓이 아님을 본다).
    MapFixture control;
    SW_REQUIRE_TRUE( control.setUp() );
    sw::Archive controlBytes;
    MetroidvaniaMapTestUtil::writeListBytes( controlBytes, control._map, { kDeep }, { kBenchSite }, { kMask }, { kHallArea } );
    sw::Archive controlReading( controlBytes.getData(), controlBytes.getSize() );
    SW_EXPECT_TRUE( control._map.readState( controlReading ) );
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( restored._map.readState( truncated ) );
    SW_EXPECT_FALSE( restored._graph.isDiscovered( kPitArea ) );

    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored._map.readState( reading ) );
    SW_EXPECT_TRUE( restored._map.hasRegionMap( kDeep ) );
    SW_EXPECT_TRUE( restored._graph.isDiscovered( kPitArea ) );
    SW_EXPECT_TRUE( MetroidvaniaMapStateTestAccess::isSiteActive( restored._map, kBenchSite ) );
    SW_EXPECT_TRUE( restored._map.isCollected( kMask ) );
    SW_EXPECT_FALSE( restored._map.isCollected( kVessel ) );
}

/**
 * @brief [MetroidvaniaMapStateTest] `mapVisitedOnRest` 판은 지도를 사도 드러나지 않고, 적을 때까지 방문한 방만 그려지며, 적은 방은 상태를 왕복해도 남는다
 */
SW_TEST_CASE( MetroidvaniaMapStateTest, VisitedRoomsAreDrawnOnlyAfterRecording )
{
    sw::string xml( kMapXML );
    xml.insert( xml.find( "</Metroidvania>" ), "<Rules mapVisitedOnRest=\"true\"/>" );
    const auto setUp = [&xml]( MapFixture& fixture )
    { return fixture.setUp() && fixture._catalog.loadFromDetachedText( xml, "MetroidvaniaMapStateTest" ); };
    MapFixture original;
    SW_REQUIRE_TRUE( setUp( original ) );
    original._wallet.add( kCurrency, 40 );
    SW_REQUIRE_TRUE( original._map.buyRegionMap( kCrossroads, original._wallet, kCurrency ) == sw::MetroidvaniaMapPurchase::Bought );
    SW_EXPECT_FALSE( original._graph.isDiscovered( kCaveArea ) );
    SW_REQUIRE_TRUE( original._map.enterArea( kHallArea ) );
    SW_EXPECT_FALSE( original._map.isShownOnMap( kHallArea ) ); // 다녀왔어도 아직 적지 않았다
    SW_EXPECT_EQUAL( 0, original._map.computeShownAreaCount() );

    original._map.recordVisitedAreas();
    SW_EXPECT_TRUE( original._map.isShownOnMap( kHallArea ) );
    SW_REQUIRE_TRUE( original._map.enterArea( kCaveArea ) );
    SW_REQUIRE_TRUE( original._map.enterArea( kPitArea ) );
    SW_EXPECT_EQUAL( 1, original._map.computeShownAreaCount() );
    original._map.recordVisitedAreas();
    SW_EXPECT_EQUAL( 2, original._map.computeShownAreaCount() ); // 깊은 지역(pit)은 지도가 없다

    sw::Archive written;
    original._map.writeState( written );
    MapFixture restored;
    SW_REQUIRE_TRUE( setUp( restored ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored._map.readState( reading ) );
    SW_EXPECT_EQUAL( 2, restored._map.computeShownAreaCount() );
    SW_EXPECT_TRUE( restored._map.isShownOnMap( kCaveArea ) );
    SW_EXPECT_FALSE( restored._graph.isDiscovered( kCaveArea ) ); // 산 지역을 드러내지 않는다
}

SW_TEST_FILE_END()
