#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingFurnitureState.h"
#include "Game/Framework/Kits/Feature/World/Housing/HousingLayout.h"
#include "Game/Framework/Kits/Feature/World/Housing/HousingPartCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Engine/Base/WorldOrigin.h"

SW_TEST_FILE_BEGIN( TestHousingLayout )

using namespace sw;

namespace
{
    /** @struct HousingLayoutTestAccess @brief `HousingLayout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HousingLayoutTestAccess
    {
        static constexpr const utf8* kCanUndo = "canUndo";
        static constexpr const utf8* kCanRedo = "canRedo";

        static bool canUndo( const HousingLayout& self ) { return test::ReflectedMethod<bool()>::call( self, kCanUndo ); }
        static bool canRedo( const HousingLayout& self ) { return test::ReflectedMethod<bool()>::call( self, kCanRedo ); }
    };

    /** @brief 테스트 카탈로그 글입니다. 바닥 · 벽(끝 소켓) · 문 · 탁자(2x1, 자유 배치) · 침대(2x2) 와, 옛 카탈로그면 침대 대신 간이침대(cot)입니다. */
    struct HousingCatalogText
    {
        static string make( bool bWithTable, int32 bedVersion, int32 bedMinLoadVersion, bool bOldCot )
        {
            StringBuilder<constant::buffer::kMax2048> text;
            text.append( R"(<HousingPartCatalog currency="Gold" cellSize="1" levelHeight="3" socketSnapRadius="0.6">
                <Part id="floor" name="Floor" prefab="dev/editor/prefabs/housing/floor.prefab.xml" layer="Floor" height="0.1" cost="5" refundRatio="0.5"/>
                <Part id="wall" name="Wall" prefab="dev/editor/prefabs/housing/wall.prefab.xml" layer="Structure" height="2.8" cost="10" snapTo="wallEnd">
                    <Socket type="wallEnd" position="-0.5,0,0"/><Socket type="wallEnd" position="0.5,0,0"/>
                </Part>
                <Part id="door" name="Door" prefab="dev/editor/prefabs/housing/door.prefab.xml" layer="Structure" height="2.2" cost="20" snapTo="wallEnd">
                    <Socket type="wallEnd" position="-0.5,0,0"/><Socket type="wallEnd" position="0.5,0,0"/>
                </Part>)" );
            if ( bWithTable )
                text.append( R"(<Part id="table" name="Table" prefab="dev/editor/prefabs/housing/table.prefab.xml" sizeX="2" sizeZ="1" height="0.8" cost="30" freePlacement="true"/>)" );
            if ( bOldCot )
            {
                text.append( R"(<Part id="cot" name="Cot" prefab="dev/editor/prefabs/housing/bed.prefab.xml" sizeX="2" sizeZ="2" height="0.6" cost="40"/>)" );
            }
            else
            {
                text.appendFormat( R"(<Part id="bed" name="Bed" prefab="dev/editor/prefabs/housing/bed.prefab.xml" sizeX="2" sizeZ="2" height="0.6" cost="60" version="%#" minLoadVersion="%#" replaces="cot" function="Bed"/>)",
                                   bedVersion, bedMinLoadVersion );
            }
            text.append( "</HousingPartCatalog>" );
            return text.toString();
        }
    };

    /** @brief 6 x 6 칸 · 2 층 부지 "home" 과 1000 골드 지갑입니다. */
    struct HousingFixture
    {
        HousingPartCatalog _catalog;
        Wallet             _wallet;
        HousingLayout      _layout;
        HousingPlotDesc    _settings;

        explicit HousingFixture( bool bFreePlacement = false, const string& catalogText = HousingCatalogText::make( true, 2, 1, false ) )
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( catalogText, "test" ) );
            _settings._plotID         = hashed_string( "home" );
            _settings._sizeX          = 6;
            _settings._sizeZ          = 6;
            _settings._levelCount     = 2;
            _settings._bFreePlacement = bFreePlacement;
            _layout.initialize( _settings, _catalog, _wallet );
            _wallet.setBalance( hashed_string( "Gold" ), 1000 );
        }

        static HousingCandidate makeCandidate( const utf8* pPartID, float32 x, float32 z, int32 level, float32 yawDegrees, HousingPlacementMode mode = HousingPlacementMode::Grid )
        {
            HousingCandidate candidate;
            candidate._partID              = hashed_string( pPartID );
            candidate._transform._position = float2{ x, z };
            candidate._transform._level    = level;
            candidate._transform._yaw      = yawDegrees * MathUtil::kDegreeToRadian;
            candidate._mode                = mode;
            return candidate;
        }

        HousingPlaceResult place( const utf8* pPartID, float32 x, float32 z, int32 level = 0, float32 yawDegrees = 0.0f, HousingPlacementMode mode = HousingPlacementMode::Grid )
        {
            uint32 placementID = 0;
            return _layout.place( makeCandidate( pPartID, x, z, level, yawDegrees, mode ), placementID );
        }

        /** @brief 칸 [0, @p count) x [0, @p count) 에 0 층 바닥을 깝니다. */
        void layFloors( int32 count )
        {
            for ( int32 z = 0; z < count; ++z )
            {
                for ( int32 x = 0; x < count; ++x )
                {
                    SW_REQUIRE_TRUE( place( "floor", static_cast<float32>( x ) + 0.5f, static_cast<float32>( z ) + 0.5f ) == HousingPlaceResult::Ok );
                }
            }
        }

        int64 getFunds() const { return _wallet.getBalance( hashed_string( "Gold" ) ); }

        static vector<uint8> save( const HousingLayout& layout )
        {
            return StateBytesTestUtil::computeStateBytes( layout );
        }

        static bool load( HousingLayout& layout, const vector<uint8>& bytes )
        {
            Archive archive( bytes.data(), bytes.size() );
            return layout.readState( archive );
        }
    };
} // namespace

// ---- 카탈로그 ----

SW_TEST_CASE( HousingPartCatalogTest, LoadsPartsSocketsAndReplacement )
{
    HousingFixture fixture;
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( fixture._catalog.getParts().size() ) );
    const HousingPartDef* pWall = fixture._catalog.findPart( hashed_string( "wall" ) );
    SW_REQUIRE_TRUE( pWall != nullptr );
    SW_EXPECT_TRUE( pWall->_layer == HousingPartLayer::Structure );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( pWall->_listSocket.size() ) );
    SW_EXPECT_TRUE( fixture._catalog.findReplacement( hashed_string( "cot" ) ) == fixture._catalog.findPart( hashed_string( "bed" ) ) );
    SW_EXPECT_TRUE( fixture._catalog.findPart( hashed_string( "table" ) )->_bFreePlacement );
}

// 스냅 지점 검증(에디터 저작의 정본): 점유 상자 밖의 소켓, 아무 부품에도 없는 소켓 종류, 판보다 높은 최소 판은 파일 전체를 거절한다.
SW_TEST_CASE( HousingPartCatalogTest, RefusesBadSnapPointsAndVersions )
{
    HousingPartCatalog outsideSocket;
    SW_EXPECT_LOG( "HousingPartCatalog.PartInvalid" );
    SW_EXPECT_FALSE( outsideSocket.loadFromDetachedText(
        R"(<HousingPartCatalog currency="Gold"><Part id="wall" name="Wall" prefab="w.prefab.xml" layer="Structure"><Socket type="end" position="1.5,0,0"/></Part></HousingPartCatalog>)", "test" ) );

    HousingPartCatalog unknownType;
    SW_EXPECT_LOG( "HousingPartCatalog.PartInvalid" );
    SW_EXPECT_FALSE( unknownType.loadFromDetachedText( R"(<HousingPartCatalog currency="Gold"><Part id="door" name="Door" prefab="d.prefab.xml" snapTo="nothing"/></HousingPartCatalog>)", "test" ) );

    HousingPartCatalog badVersion;
    SW_EXPECT_LOG( "HousingPartCatalog.PartInvalid" );
    SW_EXPECT_FALSE( badVersion.loadFromDetachedText( R"(<HousingPartCatalog currency="Gold"><Part id="bed" name="Bed" prefab="b.prefab.xml" version="1" minLoadVersion="2"/></HousingPartCatalog>)", "test" ) );

    HousingPartCatalog stillPresent; // 이어받은 부품이 아직 있다 — 참조 표가 읽기를 막는다
    SW_EXPECT_LOG( "XMLCatalog.RemovedIDStillPresent" );
    SW_EXPECT_FALSE( stillPresent.loadFromDetachedText(
        R"(<HousingPartCatalog currency="Gold"><Part id="bed" name="Bed" prefab="b.prefab.xml" replaces="cot"/><Part id="cot" name="Cot" prefab="c.prefab.xml"/></HousingPartCatalog>)", "test" ) );
}

// ---- 스냅 · 회전 ----

// 격자: 90 도로 맞추고 돌린 점유 칸의 왼쪽 아래 칸을 반올림한다. 2 x 1 탁자를 80 도로 들면 1 x 2 로 선다.
SW_TEST_CASE( HousingLayoutTest, GridSnapRoundsCellsAndQuarterTurns )
{
    HousingFixture          fixture;
    const HousingPlacementValidation flat = fixture._layout.evaluate( HousingFixture::makeCandidate( "table", 2.3f, 1.2f, 0, 10.0f ) );
    SW_EXPECT_NEAR( 2.0f, flat._transform._position._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.5f, flat._transform._position._y, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, flat._transform._yaw, 1.0e-5f );
    SW_EXPECT_TRUE( flat._result == HousingPlaceResult::NoSupport ); // 바닥이 없다

    const HousingPlacementValidation turned = fixture._layout.evaluate( HousingFixture::makeCandidate( "table", 2.3f, 1.2f, 0, 80.0f ) );
    SW_EXPECT_NEAR( 2.5f, turned._transform._position._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, turned._transform._position._y, 1.0e-5f );
    SW_EXPECT_NEAR( MathUtil::kHalfPi, turned._transform._yaw, 1.0e-5f );
    SW_EXPECT_EQUAL( 2, turned._cellMin._x );
    SW_EXPECT_EQUAL( 2, turned._cellMax._x );
    SW_EXPECT_EQUAL( 0, turned._cellMin._y );
    SW_EXPECT_EQUAL( 1, turned._cellMax._y );
}

// 소켓: 문이 벽 끝 소켓에 자기 소켓을 맞춰 붙는다(발하임식 점 대 점). 날 자리가 반지름 밖이면 격자로 간다.
SW_TEST_CASE( HousingLayoutTest, DoorSnapsToWallEndSocket )
{
    HousingFixture fixture;
    fixture.layFloors( 4 );
    uint32 wallID = 0;
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "wall", 0.5f, 0.5f, 0, 0.0f ), wallID ) == HousingPlaceResult::Ok );

    const HousingPlacementValidation snapped = fixture._layout.evaluate( HousingFixture::makeCandidate( "door", 1.3f, 0.6f, 0, 0.0f ) );
    SW_EXPECT_TRUE( snapped._result == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( wallID, snapped._socketPlacementID );
    SW_EXPECT_NEAR( 1.5f, snapped._transform._position._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.5f, snapped._transform._position._y, 1.0e-5f );

    const HousingPlacementValidation far = fixture._layout.evaluate( HousingFixture::makeCandidate( "door", 3.4f, 2.6f, 0, 0.0f ) );
    SW_EXPECT_EQUAL( 0u, far._socketPlacementID );
    SW_EXPECT_NEAR( 3.5f, far._transform._position._x, 1.0e-5f );
}

// 자유 배치: 부지와 부품이 모두 허락해야 한다. 45 도 탁자는 돌린 상자를 덮는 칸을 모두 차지한다.
SW_TEST_CASE( HousingLayoutTest, FreePlacementNeedsPlotAndPart )
{
    HousingFixture locked;
    SW_EXPECT_TRUE( locked._layout.evaluate( HousingFixture::makeCandidate( "table", 2.0f, 2.0f, 0, 45.0f, HousingPlacementMode::Free ) )._result ==
                    HousingPlaceResult::FreePlacementNotAllowed );

    HousingFixture open( true );
    open.layFloors( 4 );
    SW_EXPECT_TRUE( open._layout.evaluate( HousingFixture::makeCandidate( "floor", 4.2f, 4.2f, 0, 0.0f, HousingPlacementMode::Free ) )._result ==
                    HousingPlaceResult::FreePlacementNotAllowed ); // 바닥은 자유 배치를 허락하지 않는다
    const HousingPlacementValidation free = open._layout.evaluate( HousingFixture::makeCandidate( "table", 2.0f, 2.0f, 0, 45.0f, HousingPlacementMode::Free ) );
    SW_EXPECT_TRUE( free._result == HousingPlaceResult::Ok );
    SW_EXPECT_NEAR( MathUtil::kPi * 0.25f, free._transform._yaw, 1.0e-5f );
    SW_EXPECT_EQUAL( 0, free._cellMin._x );
    SW_EXPECT_EQUAL( 3, free._cellMax._x );
}

// 범위 없는 날 변환(개발 명령 · 지면 투영의 먼 자리 · 큰 요): 칸 좌표는 int32 로 바꾸기 전에 잘려 부지 밖이 되고, 요는 [0, 2π) 로 접힌다.
// 옛 접기(몫을 floor 로 곱해 빼기)는 요 1.5213715e7 라디안을 -1 로 접어 자유 배치가 범위 밖 요를 저장했다.
SW_TEST_CASE( HousingLayoutTest, HugeRawTransformIsRefusedOrFolded )
{
    HousingFixture fixture( true );
    fixture.layFloors( 4 );
    SW_EXPECT_TRUE( fixture.place( "floor", 1.0e30f, 0.5f ) == HousingPlaceResult::OutOfPlot );
    SW_EXPECT_TRUE( fixture.place( "floor", -1.0e30f, -1.0e30f ) == HousingPlaceResult::OutOfPlot );
    SW_EXPECT_TRUE( fixture.place( "table", 1.0e30f, 2.0f, 0, 0.0f, HousingPlacementMode::Free ) == HousingPlaceResult::OutOfPlot );

    HousingCandidate freeCandidate = HousingFixture::makeCandidate( "table", 2.0f, 2.0f, 0, 0.0f, HousingPlacementMode::Free );
    freeCandidate._transform._yaw  = 1.5213715e7f;
    const HousingPlacementValidation free   = fixture._layout.evaluate( freeCandidate );
    SW_EXPECT_TRUE( 0.0f <= free._transform._yaw && free._transform._yaw < MathUtil::kTwoPi );

    HousingCandidate gridCandidate = HousingFixture::makeCandidate( "table", 2.0f, 2.0f, 0, 0.0f );
    gridCandidate._transform._yaw  = 1.0e30f;
    const HousingPlacementValidation grid   = fixture._layout.evaluate( gridCandidate );
    SW_EXPECT_TRUE( 0.0f <= grid._transform._yaw && grid._transform._yaw < MathUtil::kTwoPi );
}

// ---- 배치 불가 까닭 ----

SW_TEST_CASE( HousingLayoutTest, RefusalsNameTheReason )
{
    HousingFixture fixture;
    SW_EXPECT_TRUE( fixture.place( "sofa", 0.5f, 0.5f ) == HousingPlaceResult::UnknownPart );
    SW_EXPECT_TRUE( fixture.place( "floor", 6.5f, 0.5f ) == HousingPlaceResult::OutOfPlot );
    SW_EXPECT_TRUE( fixture.place( "floor", 0.5f, 0.5f, 2 ) == HousingPlaceResult::BadLevel );
    SW_EXPECT_TRUE( fixture.place( "table", 1.0f, 0.5f ) == HousingPlaceResult::NoSupport );
    fixture.layFloors( 3 );
    SW_EXPECT_TRUE( fixture.place( "floor", 0.5f, 0.5f ) == HousingPlaceResult::Overlap );
    SW_EXPECT_TRUE( fixture.place( "table", 1.0f, 0.5f ) == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture.place( "wall", 1.5f, 0.5f ) == HousingPlaceResult::Overlap );       // 구조물과 가구는 칸을 나누지 않는다
    SW_EXPECT_TRUE( fixture.place( "floor", 2.5f, 2.5f, 1 ) == HousingPlaceResult::NoSupport ); // 받칠 벽이 없다
    SW_EXPECT_TRUE( fixture.place( "wall", 2.5f, 2.5f ) == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture.place( "floor", 2.5f, 2.5f, 1 ) == HousingPlaceResult::Ok );
}

// ---- 비용 · 회수 · 받침 ----

SW_TEST_CASE( HousingLayoutTest, CostRefundAndSupport )
{
    HousingFixture fixture;
    fixture._wallet.setBalance( hashed_string( "Gold" ), 100 );
    uint32 floorID = 0;
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "floor", 0.5f, 0.5f, 0, 0.0f ), floorID ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 95, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_TRUE( fixture._layout.remove( floorID ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 97, static_cast<int32>( fixture.getFunds() ) ); // 5 의 절반 내림 = 2

    fixture.layFloors( 2 );
    fixture._wallet.setBalance( hashed_string( "Gold" ), 10 );
    SW_EXPECT_TRUE( fixture._layout.evaluate( HousingFixture::makeCandidate( "bed", 1.0f, 1.0f, 0, 0.0f ) )._result == HousingPlaceResult::NotEnoughFunds );
    SW_EXPECT_TRUE( fixture.place( "bed", 1.0f, 1.0f ) == HousingPlaceResult::NotEnoughFunds );
    SW_EXPECT_EQUAL( 10, static_cast<int32>( fixture.getFunds() ) );

    fixture._wallet.setBalance( hashed_string( "Gold" ), 1000 );
    SW_REQUIRE_TRUE( fixture.place( "bed", 1.0f, 1.0f ) == HousingPlaceResult::Ok );
    const uint32 underBed = fixture._layout.getPlacements().front()._placementID;
    SW_EXPECT_TRUE( fixture._layout.remove( underBed ) == HousingPlaceResult::SupportsOthers );
    SW_EXPECT_TRUE( fixture._layout.move( underBed, HousingTransform{
                                                    float2{ 4.5f, 4.5f },
                                                    0, 0.0f
    },
                                      HousingPlacementMode::Grid ) == HousingPlaceResult::SupportsOthers );
}

// 받침은 제 발자국 칸에 걸친 것만 본다: 위층 바닥을 받치는 벽 · 벽을 받치는 바닥은 못 치우고, 얹힌 것이 없는 벽과 맨 위층 벽은 치운다.
SW_TEST_CASE( HousingLayoutTest, SupportIsJudgedOnThePartsOwnCells )
{
    HousingFixture fixture;
    fixture.layFloors( 3 );
    uint32 heldWall   = 0;
    uint32 freeWall   = 0;
    uint32 upperFloor = 0;
    uint32 topWall    = 0;
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "wall", 0.5f, 0.5f, 0, 0.0f ), heldWall ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "wall", 2.5f, 2.5f, 0, 0.0f ), freeWall ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "floor", 0.5f, 0.5f, 1, 0.0f ), upperFloor ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "wall", 0.5f, 0.5f, 1, 0.0f ), topWall ) == HousingPlaceResult::Ok );

    SW_EXPECT_TRUE( fixture._layout.remove( heldWall ) == HousingPlaceResult::SupportsOthers );
    SW_EXPECT_TRUE( fixture._layout.remove( upperFloor ) == HousingPlaceResult::SupportsOthers );
    SW_EXPECT_TRUE( fixture._layout.remove( freeWall ) == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture._layout.remove( topWall ) == HousingPlaceResult::Ok ); // 맨 위층 구조물 위에는 층이 없다
    SW_EXPECT_TRUE( fixture._layout.remove( upperFloor ) == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture._layout.remove( heldWall ) == HousingPlaceResult::Ok );
}

// 꾸밈 점수는 지금 놓인 부품의 합이다 — 치우면 빠지고 되돌리면 돌아온다.
SW_TEST_CASE( HousingLayoutTest, DecorScoreFollowsPlacements )
{
    HousingFixture fixture( false, R"(<HousingPartCatalog currency="Gold"><Part id="rug" name="Rug" prefab="r.prefab.xml" layer="Floor" decor="3"/></HousingPartCatalog>)" );
    SW_EXPECT_EQUAL( 0, fixture._layout.computeDecorScore() );
    SW_REQUIRE_TRUE( fixture.place( "rug", 0.5f, 0.5f ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture.place( "rug", 1.5f, 0.5f ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 6, fixture._layout.computeDecorScore() );
    SW_EXPECT_TRUE( fixture._layout.remove( fixture._layout.getPlacements().front()._placementID ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 3, fixture._layout.computeDecorScore() );
    SW_EXPECT_TRUE( fixture._layout.undo() == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 6, fixture._layout.computeDecorScore() );
}

// ---- 부지 구매 · 확장 ----

// 값을 내야 차지하고, 확장은 다음 단계를 사며 공유 땅의 새 칸이 남의 것이면 값도 크기도 그대로다. 넓힌 크기는 세이브를 따라온다.
SW_TEST_CASE( HousingLayoutTest, BuyingAndExpandingThePlot )
{
    HousingFixture fixture;
    fixture._settings._price         = 100;
    fixture._settings._listExpansion = { HousingPlotExpansion{ 8, 6, 300 }, HousingPlotExpansion{ 8, 7, 900 } };
    SW_REQUIRE_TRUE( fixture._settings.isExpansionOrdered() );
    fixture._layout.initialize( fixture._settings, fixture._catalog, fixture._wallet );
    LandRegistry land;
    land.initialize( 8, 8, 1.0f, AbsolutePosition{} );
    SW_REQUIRE_TRUE( fixture._layout.claimLand( land, int2{ 0, 0 } ) );
    LandBinding neighbor;
    neighbor.link( land, int2{ 0, 0 }, hashed_string( "neighbor" ) );
    SW_REQUIRE_TRUE( neighbor.claimRect( 7, 0, 7, 0, LandTraversal::Walkable ) );

    SW_EXPECT_TRUE( fixture._layout.buyPlot() == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 900, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_TRUE( fixture.place( "floor", 6.5f, 0.5f ) == HousingPlaceResult::OutOfPlot );
    SW_EXPECT_TRUE( fixture._layout.expand() == HousingPlaceResult::LandTaken );
    SW_EXPECT_EQUAL( 900, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_EQUAL( 6, fixture._layout.getSizeX() );

    neighbor.releaseRect( 7, 0, 7, 0 );
    SW_EXPECT_TRUE( fixture._layout.expand() == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 600, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_EQUAL( 8, fixture._layout.getSizeX() );
    SW_EXPECT_TRUE( fixture.place( "floor", 6.5f, 0.5f ) == HousingPlaceResult::Ok );
    SW_EXPECT_FALSE( neighbor.claimRect( 7, 0, 7, 0, LandTraversal::Walkable ) ); // 새 칸은 부지의 것이다
    SW_EXPECT_TRUE( fixture._layout.expand() == HousingPlaceResult::NotEnoughFunds );

    const vector<uint8> bytes = HousingFixture::save( fixture._layout );
    HousingFixture      loaded;
    loaded._layout.initialize( fixture._settings, loaded._catalog, loaded._wallet );
    SW_REQUIRE_TRUE( HousingFixture::load( loaded._layout, bytes ) );
    SW_EXPECT_EQUAL( 8, loaded._layout.getSizeX() );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( loaded._layout.getPlacements().size() ) );

    fixture._wallet.setBalance( hashed_string( "Gold" ), 900 );
    SW_EXPECT_TRUE( fixture._layout.expand() == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture._layout.expand() == HousingPlaceResult::MaxExpansion );
    fixture._layout.releaseLand();
    SW_EXPECT_TRUE( neighbor.claimRect( 7, 6, 7, 6, LandTraversal::Walkable ) ); // 넓힌 칸까지 돌려놓았다
}

// ---- 되돌리기 ----

// 이력은 편집의 역이고 값도 그대로 되돌린다. 되돌린 배치는 같은 안정 id 로 돌아온다. 새 편집은 다시 할 것을 버린다.
SW_TEST_CASE( HousingLayoutTest, UndoRedoRestoresPlacementsAndFunds )
{
    HousingFixture fixture;
    SW_EXPECT_TRUE( fixture._layout.undo() == HousingPlaceResult::NothingToUndo );
    uint32 floorID = 0;
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "floor", 0.5f, 0.5f, 0, 0.0f ), floorID ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.move( floorID, HousingTransform{
                                                    float2{ 1.4f, 0.6f },
                                                    0, 0.0f
    },
                                       HousingPlacementMode::Grid ) == HousingPlaceResult::Ok );
    SW_EXPECT_NEAR( 1.5f, fixture._layout.findPlacement( floorID )->_transform._position._x, 1.0e-5f );
    SW_EXPECT_EQUAL( 995, static_cast<int32>( fixture.getFunds() ) );

    SW_EXPECT_TRUE( fixture._layout.undo() == HousingPlaceResult::Ok ); // 옮기기
    SW_EXPECT_NEAR( 0.5f, fixture._layout.findPlacement( floorID )->_transform._position._x, 1.0e-5f );
    SW_EXPECT_TRUE( fixture._layout.undo() == HousingPlaceResult::Ok ); // 놓기 — 낸 값 전부
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( fixture._layout.getPlacements().size() ) );
    SW_EXPECT_EQUAL( 1000, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_TRUE( fixture._layout.undo() == HousingPlaceResult::NothingToUndo );

    SW_EXPECT_TRUE( fixture._layout.redo() == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture._layout.redo() == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.findPlacement( floorID ) != nullptr );
    SW_EXPECT_NEAR( 1.5f, fixture._layout.findPlacement( floorID )->_transform._position._x, 1.0e-5f );
    SW_EXPECT_EQUAL( 995, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_TRUE( fixture._layout.redo() == HousingPlaceResult::NothingToRedo );

    SW_REQUIRE_TRUE( fixture._layout.remove( floorID ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 997, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_TRUE( fixture._layout.undo() == HousingPlaceResult::Ok ); // 치우기 — 돌려받은 값을 다시 낸다
    SW_EXPECT_EQUAL( 995, static_cast<int32>( fixture.getFunds() ) );
    SW_EXPECT_TRUE( fixture._layout.findPlacement( floorID ) != nullptr );
    SW_EXPECT_TRUE( HousingLayoutTestAccess::canRedo( fixture._layout ) );
    SW_EXPECT_TRUE( fixture.place( "floor", 3.5f, 3.5f ) == HousingPlaceResult::Ok );
    SW_EXPECT_FALSE( HousingLayoutTestAccess::canRedo( fixture._layout ) );
    SW_EXPECT_EQUAL( 2u, fixture._layout.getPlacements().back()._placementID ); // id 는 다시 쓰지 않는다
}

// ---- 저장 · 불러오기 ----

SW_TEST_CASE( HousingLayoutTest, SaveLoadRoundTripsStableIDs )
{
    HousingFixture fixture;
    fixture.layFloors( 3 );
    SW_REQUIRE_TRUE( fixture.place( "wall", 0.5f, 0.5f ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture.place( "floor", 0.5f, 0.5f, 1 ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture.place( "table", 2.3f, 1.2f, 0, 80.0f ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.remove( 5 ) == HousingPlaceResult::Ok ); // 가운데가 빈 id 가 남는다
    const vector<uint8> bytes = HousingFixture::save( fixture._layout );

    HousingFixture loaded;
    SW_REQUIRE_TRUE( HousingFixture::load( loaded._layout, bytes ) );
    SW_EXPECT_EQUAL( fixture._layout.getPlacements().size(), loaded._layout.getPlacements().size() );
    SW_EXPECT_EQUAL( fixture._layout.getNextPlacementID(), loaded._layout.getNextPlacementID() );
    SW_EXPECT_TRUE( loaded._layout.findPlacement( 5 ) == nullptr );
    SW_EXPECT_FALSE( HousingLayoutTestAccess::canUndo( loaded._layout ) ); // 이력은 싣지 않는다
    SW_EXPECT_TRUE( HousingFixture::save( loaded._layout ) == bytes );
    SW_EXPECT_TRUE( loaded.place( "floor", 0.5f, 0.5f ) == HousingPlaceResult::Overlap ); // 다시 채운 칸 점유
}

// 다른 부지 · 없는 부품 · 읽지 못하는 판 · 지금 규칙을 어기는 배치는 거절하고 상태를 그대로 둔다. 지운 부품은 이어받은 부품으로 읽는다.
SW_TEST_CASE( HousingLayoutTest, LoadRefusesMismatchesAndFollowsReplacement )
{
    HousingFixture fixture;
    fixture.layFloors( 2 );
    SW_REQUIRE_TRUE( fixture.place( "table", 1.0f, 0.5f ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture.place( "bed", 4.0f, 4.0f ) == HousingPlaceResult::NoSupport );
    const vector<uint8> bytes = HousingFixture::save( fixture._layout );

    HousingFixture otherPlot;
    otherPlot._settings._plotID = hashed_string( "barn" );
    otherPlot._layout.initialize( otherPlot._settings, otherPlot._catalog, otherPlot._wallet );
    SW_EXPECT_LOG( "HousingLayout.SavedPlotDiffers" );
    SW_EXPECT_FALSE( HousingFixture::load( otherPlot._layout, bytes ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( otherPlot._layout.getPlacements().size() ) );

    HousingFixture noTable( false, HousingCatalogText::make( false, 2, 1, false ) );
    SW_EXPECT_LOG( "HousingLayout.SavedPartUnknown" );
    SW_EXPECT_FALSE( HousingFixture::load( noTable._layout, bytes ) );

    HousingFixture small;
    small._settings._sizeX = 1;
    small._layout.initialize( small._settings, small._catalog, small._wallet );
    SW_EXPECT_LOG( "HousingLayout.SavedPlacementBreaksRules" );
    SW_EXPECT_FALSE( HousingFixture::load( small._layout, bytes ) );

    // 옛 카탈로그의 간이침대 → 새 카탈로그의 침대(replaces="cot"). 판이 최소 판 밖이면 거절한다.
    HousingFixture oldCatalog( false, HousingCatalogText::make( true, 2, 1, true ) );
    oldCatalog.layFloors( 2 );
    SW_REQUIRE_TRUE( oldCatalog.place( "cot", 1.0f, 1.0f ) == HousingPlaceResult::Ok );
    const vector<uint8> cotBytes = HousingFixture::save( oldCatalog._layout );
    HousingFixture      replaced;
    SW_REQUIRE_TRUE( HousingFixture::load( replaced._layout, cotBytes ) );
    SW_EXPECT_TRUE( replaced._layout.getPlacements().back()._partID == hashed_string( "bed" ) );
    SW_EXPECT_EQUAL( 2, replaced._layout.getPlacements().back()._partVersion );

    const vector<uint8> bedV2Bytes = HousingFixture::save( replaced._layout );
    HousingFixture      bedV3{ false, HousingCatalogText::make( true, 3, 3, false ) };
    SW_EXPECT_LOG( "HousingLayout.SavedPartVersionUnsupported" );
    SW_EXPECT_FALSE( HousingFixture::load( bedV3._layout, bedV2Bytes ) );
    HousingFixture bedV3Compatible{ false, HousingCatalogText::make( true, 3, 2, false ) };
    SW_EXPECT_TRUE( HousingFixture::load( bedV3Compatible._layout, bedV2Bytes ) );
}

/**
 * @brief [HousingLayoutTest] 부지는 공유 땅에서 자기 칸 전체를 차지한다 — 남의 칸(다른 부지 · 다른 키트)과 겹치면 하나도 차지하지 않고 거절하고, 닫으면 반납해 다른 부지가 쓴다
 */
SW_TEST_CASE( HousingLayoutTest, PlotClaimsItsCellsOnTheSharedLand )
{
    LandRegistry land;
    land.initialize( 16, 16, 1.0f, AbsolutePosition{} );
    HousingFixture home;
    SW_REQUIRE_TRUE( home._layout.claimLand( land, int2{ 2, 2 } ) );
    SW_EXPECT_TRUE( home._layout.hasClaimedLand() );
    SW_EXPECT_TRUE( land.getOwnerName( 2, 2 ) == hashed_string( "Housing.home" ) );
    SW_EXPECT_TRUE( land.getOwnerName( 7, 7 ) == hashed_string( "Housing.home" ) ); // 6 x 6 칸의 끝
    SW_EXPECT_TRUE( land.getOwnerName( 8, 8 ).empty() );
    SW_EXPECT_FALSE( land.isBlockedFor( LandRegistry::kNoOwner, 3, 3 ) ); // 차지일 뿐 막힘이 아니다(길은 지난다)

    HousingFixture neighbour;
    neighbour._settings._plotID = hashed_string( "next" );
    neighbour._layout.initialize( neighbour._settings, neighbour._catalog, neighbour._wallet );
    SW_EXPECT_LOG( "HousingLayout.LandTaken" );
    SW_EXPECT_FALSE( neighbour._layout.claimLand( land, int2{ 5, 5 } ) ); // home 의 칸과 겹친다
    SW_EXPECT_FALSE( neighbour._layout.hasClaimedLand() );
    SW_EXPECT_TRUE( land.getOwnerName( 10, 10 ).empty() ); // 반쯤 차지하지 않는다

    home._layout.releaseLand();
    SW_EXPECT_TRUE( land.getOwnerName( 2, 2 ).empty() );
    SW_EXPECT_TRUE( neighbour._layout.claimLand( land, int2{ 5, 5 } ) );
    neighbour._layout.releaseLand(); // 땅 없는 부지는 단독이다 — 다시 묶으면 앞의 차지를 반납한다
    SW_EXPECT_FALSE( neighbour._layout.hasClaimedLand() );
    SW_EXPECT_TRUE( land.getOwnerName( 5, 5 ).empty() );
}

/** @brief [HousingLayoutTest] 조준 광선은 그 층의 바닥 평면(층 × 층 높이)과 만나는 XZ 로 내려온다. 평면과 나란하거나 평면이 뒤에 있으면 false 이고 출력을 건드리지 않는다. */
SW_TEST_CASE( HousingLayoutTest, RayProjectsOntoTheLevelFloor )
{
    HousingFixture fixture; // 층 높이 3
    const float3   origin{ 1.0f, 6.0f, 2.0f };
    float2         position{ -1.0f, -1.0f };

    // 아래로 45 도: 1 층 바닥(y 0)까지 6 내려가는 동안 x 로 6 간다(방향은 정규화하지 않아도 된다)
    SW_REQUIRE_TRUE( fixture._layout.projectRay( origin, float3{ 1.0f, -1.0f, 0.0f }, 0, position ) );
    SW_EXPECT_NEAR( 7.0f, position._x, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, position._y, 1.0e-4f );

    // 2 층 바닥(y 3)에서는 그 절반만 간다
    SW_REQUIRE_TRUE( fixture._layout.projectRay( origin, float3{ 1.0f, -1.0f, 0.0f }, 1, position ) );
    SW_EXPECT_NEAR( 4.0f, position._x, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, position._y, 1.0e-4f );

    position = float2{ -1.0f, -1.0f };
    SW_EXPECT_FALSE( fixture._layout.projectRay( origin, float3{ 1.0f, 0.0f, 0.0f }, 0, position ) ); // 바닥과 나란하다
    SW_EXPECT_FALSE( fixture._layout.projectRay( origin, float3{ 0.0f, 1.0f, 0.0f }, 0, position ) ); // 바닥이 뒤에 있다
    SW_EXPECT_NEAR( -1.0f, position._x, 1.0e-4f );
    SW_EXPECT_NEAR( -1.0f, position._y, 1.0e-4f );
}

/** @brief [HousingLayoutTest] 벽으로 닫힌 바닥 덩어리만 방이고, 벽이 하나 빠지면 방이 아니다. 방의 쓰임은 안에 든 가구가 정한다 */
SW_TEST_CASE( HousingLayoutTest, WallsCloseARoomAndFurnitureNamesIt )
{
    HousingFixture fixture;
    fixture.layFloors( 4 );
    uint32 lastWallID = 0;
    for ( int32 z = 0; z < 4; ++z )
    {
        for ( int32 x = 0; x < 4; ++x )
        {
            const bool bEdgeX = x == 0 || x == 3;
            const bool bEdgeZ = z == 0 || z == 3;
            if ( bEdgeX == false && bEdgeZ == false )
                continue;
            const HousingCandidate wall = HousingFixture::makeCandidate( "wall", static_cast<float32>( x ) + 0.5f, static_cast<float32>( z ) + 0.5f, 0, 0.0f );
            SW_REQUIRE_TRUE( fixture._layout.place( wall, lastWallID ) == HousingPlaceResult::Ok );
        }
    }
    SW_REQUIRE_TRUE( fixture.place( "bed", 2.0f, 2.0f ) == HousingPlaceResult::Ok );
    vector<HousingLayout::Room> listRoom;
    fixture._layout.computeRooms( listRoom );
    SW_REQUIRE_TRUE( listRoom.size() == 1 );
    SW_EXPECT_EQUAL( 4, listRoom[0]._cellCount );
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( listRoom[0]._listPlacementID.size() ) ); // 안쪽 바닥 4 + 침대
    SW_EXPECT_TRUE( listRoom[0].hasFunction( HousingFurnitureFunction::Bed ) );
    SW_EXPECT_FALSE( listRoom[0].hasFunction( HousingFurnitureFunction::Storage ) );
    SW_REQUIRE_TRUE( fixture._layout.remove( lastWallID ) == HousingPlaceResult::Ok ); // 모서리 벽 — 대각선은 새지 않는다
    fixture._layout.computeRooms( listRoom );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listRoom.size() ) );
    const HousingPlacement* pSide = fixture._layout.findPlacement( lastWallID - 1 ); // 아래 변의 벽
    SW_REQUIRE_TRUE( pSide != nullptr );
    SW_REQUIRE_TRUE( fixture._layout.remove( pSide->_placementID ) == HousingPlaceResult::Ok );
    fixture._layout.computeRooms( listRoom );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listRoom.size() ) );
}

/** @brief [HousingLayoutTest] 재료가 드는 부품은 가방에서 쓰고, 치우면 회수 비율만큼(내림) 돌려받으며, 되돌리기가 같은 양을 되돌린다 */
SW_TEST_CASE( HousingLayoutTest, MaterialsAreSpentRefundedAndUndone )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="wood" name="Wood" maxStack="20"/></ItemCatalog>)", "test" ) );
    HousingPartCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<HousingPartCatalog currency="Gold"><Part id="floor" name="Floor" prefab="p.prefab.xml" layer="Floor" cost="5" refundRatio="0.5"><Material item="wood" count="3"/></Part></HousingPartCatalog>)", "test" ) );
    Wallet          wallet;
    HousingLayout   layout;
    HousingPlotDesc settings;
    settings._plotID = hashed_string( "shed" );
    layout.initialize( settings, catalog, wallet );
    wallet.setBalance( hashed_string( "Gold" ), 100 );
    const HousingCandidate floor = HousingFixture::makeCandidate( "floor", 0.5f, 0.5f, 0, 0.0f );
    uint32                 id    = 0;
    SW_EXPECT_TRUE( layout.place( floor, id ) == HousingPlaceResult::NotEnoughMaterials ); // 가방이 없다
    Inventory bag{ items, 4 };
    layout.bindMaterialBag( &bag );
    SW_EXPECT_TRUE( layout.place( floor, id ) == HousingPlaceResult::NotEnoughMaterials );
    SW_EXPECT_EQUAL( 100, static_cast<int32>( wallet.getBalance( hashed_string( "Gold" ) ) ) ); // 거절은 돈도 그대로다
    SW_EXPECT_EQUAL( 5, bag.addItem( hashed_string( "wood" ), 5 ) );
    SW_REQUIRE_TRUE( layout.place( floor, id ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 2, bag.getItemCount( hashed_string( "wood" ) ) );
    SW_REQUIRE_TRUE( layout.remove( id ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 3, bag.getItemCount( hashed_string( "wood" ) ) ); // 3 의 절반을 내리면 1
    SW_REQUIRE_TRUE( layout.undo() == HousingPlaceResult::Ok );         // 치우기의 역 — 돌려받은 1 을 다시 낸다
    SW_EXPECT_EQUAL( 2, bag.getItemCount( hashed_string( "wood" ) ) );
    SW_REQUIRE_TRUE( layout.undo() == HousingPlaceResult::Ok ); // 놓기의 역 — 낸 3 을 모두 돌려받는다
    SW_EXPECT_EQUAL( 5, bag.getItemCount( hashed_string( "wood" ) ) );
}

/** @brief [HousingFurnitureStateTest] 조명은 켜고 끄고, 앉은 좌석 · 내용 있는 보관함은 치우지 못하며, 침대는 닫힌 방 안에서만 쉰다 */
SW_TEST_CASE( HousingFurnitureStateTest, FurnitureDoesItsJobAndBlocksRemovalWhileInUse )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="wood" name="Wood" maxStack="20"/></ItemCatalog>)", "test" ) );
    HousingFixture fixture( false, R"(<HousingPartCatalog currency="Gold">
        <Part id="floor" name="Floor" prefab="p.prefab.xml" layer="Floor"/>
        <Part id="lamp" name="Lamp" prefab="p.prefab.xml" prefabOn="q.prefab.xml" function="Light"/>
        <Part id="chair" name="Chair" prefab="p.prefab.xml" function="Seat"/>
        <Part id="chest" name="Chest" prefab="p.prefab.xml" function="Storage" storageSlots="2"/>
        <Part id="bed" name="Bed" prefab="p.prefab.xml" function="Bed"/>
    </HousingPartCatalog>)" );
    fixture.layFloors( 2 );
    uint32 lampID  = 0;
    uint32 seatID = 0;
    uint32 chestID = 0;
    uint32 bedID   = 0;
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "lamp", 0.5f, 0.5f, 0, 0.0f ), lampID ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "chair", 1.5f, 0.5f, 0, 0.0f ), seatID ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "chest", 0.5f, 1.5f, 0, 0.0f ), chestID ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._layout.place( HousingFixture::makeCandidate( "bed", 1.5f, 1.5f, 0, 0.0f ), bedID ) == HousingPlaceResult::Ok );
    HousingFurnitureState furnitureState;
    SW_EXPECT_TRUE( furnitureState.use( fixture._layout, lampID, 1 ) == HousingUseResult::Ok );
    SW_EXPECT_TRUE( fixture._layout.findPlacement( lampID )->_bSwitchedOn );
    SW_EXPECT_TRUE( furnitureState.use( fixture._layout, bedID, 1 ) == HousingUseResult::NotInRoom ); // 벽이 없다

    SW_EXPECT_TRUE( furnitureState.use( fixture._layout, seatID, 1 ) == HousingUseResult::Ok );
    SW_EXPECT_TRUE( fixture._layout.remove( seatID ) == HousingPlaceResult::InUse );
    SW_EXPECT_TRUE( furnitureState.use( fixture._layout, seatID, 1 ) == HousingUseResult::Ok ); // 일어난다
    SW_EXPECT_TRUE( fixture._layout.remove( seatID ) == HousingPlaceResult::Ok );

    Inventory bag{ items, 4 };
    SW_EXPECT_EQUAL( 5, bag.addItem( hashed_string( "wood" ), 5 ) );
    SW_EXPECT_TRUE( furnitureState.deposit( fixture._layout, items, chestID, bag, hashed_string( "wood" ), 4 ) == HousingUseResult::Ok );
    SW_EXPECT_EQUAL( 4, furnitureState.getStoredItemCount() );
    SW_EXPECT_TRUE( fixture._layout.remove( chestID ) == HousingPlaceResult::InUse );
    SW_EXPECT_TRUE( furnitureState.withdraw( fixture._layout, chestID, bag, hashed_string( "wood" ), 4 ) == HousingUseResult::Ok );
    SW_EXPECT_EQUAL( 5, bag.getItemCount( hashed_string( "wood" ) ) );
    SW_EXPECT_TRUE( fixture._layout.remove( chestID ) == HousingPlaceResult::Ok );
}

/** @brief [HousingLayoutTest] 입주 NPC 는 꾸밈 조건을 넘는 침실 하나를 차지하고, 펫 조건이 있으면 파티에 그 펫이 있어야 온다 */
SW_TEST_CASE( HousingLayoutTest, ResidentsMoveIntoFittingBedrooms )
{
    HousingFixture fixture( false, R"(<HousingPartCatalog currency="Gold">
        <Part id="floor" name="Floor" prefab="p.prefab.xml" layer="Floor" decor="1"/>
        <Part id="wall" name="Wall" prefab="p.prefab.xml" layer="Structure"/>
        <Part id="bed" name="Bed" prefab="p.prefab.xml" function="Bed"/>
        <Resident id="picky" name="Picky" minDecor="100"/>
        <Resident id="keeper" name="Keeper" requiresPet="pet.a"/>
        <Resident id="guest" name="Guest" minDecor="1"/>
    </HousingPartCatalog>)" );
    fixture.layFloors( 3 );
    for ( int32 z = 0; z < 3; ++z )
    {
        for ( int32 x = 0; x < 3; ++x )
        {
            const bool bMiddle = x == 1 && z == 1;
            if ( bMiddle == false )
                SW_REQUIRE_TRUE( fixture.place( "wall", static_cast<float32>( x ) + 0.5f, static_cast<float32>( z ) + 0.5f ) == HousingPlaceResult::Ok );
        }
    }
    vector<const HousingResidentDef*> listResident;
    fixture._layout.computeResidents( {}, listResident );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listResident.size() ) ); // 침대가 없다
    SW_REQUIRE_TRUE( fixture.place( "bed", 1.5f, 1.5f ) == HousingPlaceResult::Ok );
    fixture._layout.computeResidents( {}, listResident );
    SW_REQUIRE_TRUE( listResident.size() == 1 );
    SW_EXPECT_TRUE( listResident[0]->_id == hashed_string( "guest" ) );
    fixture._layout.computeResidents( { hashed_string( "pet.a" ) }, listResident );
    SW_REQUIRE_TRUE( listResident.size() == 1 ); // 침실 하나에 한 명 — 카탈로그 앞의 keeper 가 차지한다
    SW_EXPECT_TRUE( listResident[0]->_id == hashed_string( "keeper" ) );
}

SW_TEST_FILE_END()
