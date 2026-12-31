// 표면 변형 층 — 도장 모양(SurfaceStampDef), 높이 격자(SurfaceDeformGrid: 찍기 · 겹침 · 메우기 · 창 옮기기 · 텍스처 인코딩 · 젖은 자국 · 수면 물결), 씬 서브시스템(SurfaceDeformSubsystem: 붙잡기 · 놓기 · 띠)(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Environment/Surface/SurfaceDeformGridTestAccess.h"

SW_TEST_FILE_BEGIN( TestSurfaceDeform )

using namespace sw;

namespace
{
    struct SurfaceDeformTestUtil
    {
        /** @brief 발자국 하나(너비 0.2 · 길이 0.4 · 깊이 0.05 · 테두리 0.01 / 0.05 · 0.01 m/s 로 메워짐). */
        static SurfaceStampDef makePrint()
        {
            SurfaceStampDef def;
            def._shape     = SurfaceStampShape::Print;
            def._size      = float2{ 0.2f, 0.4f };
            def._depth     = 0.05f;
            def._rimHeight = 0.01f;
            def._rimWidth  = 0.05f;
            def._fillSpeed = 0.01f;
            return def;
        }

        /** @brief 지름 1 m · 깊이 0.3 m · 홈 셋 · 초당 2 라디안으로 도는 깔때기. */
        static SurfaceStampDef makeFunnel()
        {
            SurfaceStampDef def;
            def._shape     = SurfaceStampShape::Funnel;
            def._size      = float2{ 1.0f, 0.0f };
            def._depth     = 0.3f;
            def._fillSpeed = 0.5f;
            def._spinSpeed = 2.0f;
            def._armCount  = 3;
            return def;
        }
    };
} // namespace

/**
 * @brief [SurfaceStampTest] 발자국은 가운데가 깊이만큼 꺼지고 가장자리 바깥에 테두리가 솟으며, 도장 밖은 0 이다 — 앞뒤(길이)가 좌우(너비)보다 길다
 */
SW_TEST_CASE( SurfaceStampTest, PrintSinksInsideAndRaisesItsRim )
{
    const SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    SW_EXPECT_NEAR( -0.05f, def.computeHeight( 0.0f, 0.0f, 0.0f, 0.0f ), 1.0e-6f );
    SW_EXPECT_TRUE( def.computeHeight( 0.0f, 0.15f, 0.0f, 0.0f ) < 0.0f );           // 길이 안(반 길이 0.2)
    SW_EXPECT_TRUE( def.computeHeight( 0.15f, 0.0f, 0.0f, 0.0f ) >= 0.0f );          // 너비 밖(반 너비 0.1)
    SW_EXPECT_NEAR( 0.01f, def.computeHeight( 0.125f, 0.0f, 0.0f, 0.0f ), 1.0e-4f ); // 테두리 가운데(가장자리 + 폭 절반)
    SW_EXPECT_NEAR( 0.0f, def.computeHeight( 1.0f, 1.0f, 0.0f, 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.2f + 0.05f, def.computeInfluenceRadius( 0.0f ), 1.0e-6f );
}

/**
 * @brief [SurfaceStampTest] 띠는 두 점 사이 길이 전체를 같은 깊이로 꺼뜨리고, 깔때기는 가운데가 가장 깊고 홈이 회전(phase)에 따라 옮겨 간다
 */
SW_TEST_CASE( SurfaceStampTest, TrailCoversItsLengthAndFunnelGroovesTurn )
{
    SurfaceStampDef trail;
    trail._shape     = SurfaceStampShape::Trail;
    trail._size      = float2{ 0.3f, 0.3f };
    trail._depth     = 0.04f;
    trail._fillSpeed = 0.01f;
    SW_EXPECT_NEAR( -0.04f, trail.computeHeight( 0.0f, 0.9f, 2.0f, 0.0f ), 1.0e-6f ); // 길이 2 m 띠의 끝 가까이도 바닥이다
    SW_EXPECT_NEAR( 0.0f, trail.computeHeight( 0.0f, 1.3f, 2.0f, 0.0f ), 1.0e-6f );   // 끝(1.0) + 반 너비(0.15) 밖

    const SurfaceStampDef funnel = SurfaceDeformTestUtil::makeFunnel();
    const float32         center = funnel.computeHeight( 0.0f, 0.0f, 0.0f, 0.0f );
    const float32         middle = funnel.computeHeight( 0.25f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_TRUE( center < middle && middle < 0.0f );
    SW_EXPECT_NEAR( 0.0f, funnel.computeHeight( 0.6f, 0.0f, 0.0f, 0.0f ), 1.0e-6f );
    // 같은 자리라도 홈이 돌면 깊이가 바뀐다(돌지 않으면 같다).
    const float32 turned = funnel.computeHeight( 0.25f, 0.0f, 0.0f, 0.5f );
    SW_EXPECT_TRUE( MathUtil::abs( turned - middle ) > 1.0e-3f );
}

/**
 * @brief [SurfaceDeformGridTest] 찍은 자리가 꺼지고, 테두리는 다른 자국을 메우지 않으며, 메워지는 속도로 0 까지 돌아오면 남은 칸이 없다
 */
SW_TEST_CASE( SurfaceDeformGridTest, StampsSinkOverlapAndFillBack )
{
    SurfaceDeformGrid grid;
    grid.reset( 128, 4.0f, 0.0f, 0.0f ); // 텍셀 3.125 cm
    SW_EXPECT_TRUE( grid.hasDirtyRect() );
    grid.clearDirtyRect();
    const SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    grid.applyStamp( def, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_TRUE( grid.getHeightAt( 0.0f, 0.0f ) < -0.04f );
    SW_EXPECT_TRUE( test::SurfaceDeformGridTestAccess::computeMaxDepth( grid ) > 0.04f );
    SW_EXPECT_TRUE( test::SurfaceDeformGridTestAccess::countActiveTexels( grid ) > 0 );
    SW_EXPECT_TRUE( grid.hasDirtyRect() );

    // 옆에 찍은 발자국의 테두리가 첫 자국 자리에 닿아도 자국은 그대로 꺼져 있다.
    const float32 before = grid.getHeightAt( 0.09f, 0.0f );
    grid.applyStamp( def, 0.22f, 0.0f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_TRUE( grid.getHeightAt( 0.09f, 0.0f ) <= before );

    // 깊이 0.05 m · 0.01 m/s → 5 초면 모두 평평하다(테두리 0.01 은 1 초).
    grid.fill( 2.0f );
    SW_EXPECT_TRUE( grid.getHeightAt( 0.0f, 0.0f ) < 0.0f );
    grid.fill( 3.5f );
    SW_EXPECT_NEAR( 0.0f, grid.getHeightAt( 0.0f, 0.0f ), 1.0e-6f );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTexels( grid ) );
    SW_EXPECT_NEAR( 0.0f, test::SurfaceDeformGridTestAccess::computeMaxDepth( grid ), 1.0e-6f );
}

/**
 * @brief [SurfaceDeformGridTest] 멀리 떨어진 자국 둘은 사각형 둘로 보내고(사이 칸은 보내지 않는다), 모두 바뀌면 사각형 하나다
 */
SW_TEST_CASE( SurfaceDeformGridTest, DirtyRectsStayNearEachMark )
{
    SurfaceDeformGrid grid;
    grid.reset( 128, 4.0f, 0.0f, 0.0f ); // 타일(32 칸) 1 m
    vector<SurfaceDeformGrid::TexelRect> listRect;
    grid.collectDirtyRects( listRect );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listRect.size() );
    grid.clearDirtyRect();

    const SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    grid.applyStamp( def, -1.5f, -1.5f, 0.0f, 0.0f, 0.0f );
    grid.applyStamp( def, 1.5f, 1.5f, 0.0f, 0.0f, 0.0f );
    grid.collectDirtyRects( listRect );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listRect.size() );

    grid.clearDirtyRect();
    grid.fill( 0.1f );
    grid.collectDirtyRects( listRect );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listRect.size() );
}

/**
 * @brief [SurfaceDeformGridTest] 메우기는 자국이 남은 타일만 읽는다 — 멀리 떨어진 자국 둘은 타일 둘만 켜고(사이 타일은 꺼진 채), 다 메워지면 켜진 타일이 없다
 * @details 변이: 자국을 감싸는 사각형 하나로 훑으면 창 대각선의 자국 둘이 타일 16 개를 프레임마다 읽게 한다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, FillVisitsOnlyTilesWithMarks )
{
    SurfaceDeformGrid grid;
    grid.reset( 128, 4.0f, 0.0f, 0.0f ); // 타일(32 칸) 1 m — 4 × 4 타일
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTiles( grid ) );

    // 타일 가운데에 찍는다(닿는 반경 0.25 m 가 타일 하나 안이다).
    const SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    grid.applyStamp( def, -1.5f, -1.5f, 0.0f, 0.0f, 0.0f );
    grid.applyStamp( def, 1.5f, 1.5f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_EQUAL( 2u, test::SurfaceDeformGridTestAccess::countActiveTiles( grid ) );

    grid.fill( 1.0f ); // 깊이 0.05 m · 0.01 m/s — 아직 남는다
    SW_EXPECT_TRUE( grid.getHeightAt( -1.5f, -1.5f ) < 0.0f );
    SW_EXPECT_EQUAL( 2u, test::SurfaceDeformGridTestAccess::countActiveTiles( grid ) );

    grid.fill( 5.0f );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTexels( grid ) );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTiles( grid ) );
}

/**
 * @brief [SurfaceDeformGridTest] 도장 목록을 한 번에 찍은 결과는 하나씩 차례로 찍은 것과 칸마다 같다
 * @details 변이: 타일 행을 나눈 작업이 목록 차례를 바꾸거나 행 경계의 칸을 빠뜨리면 겹친 테두리 · 자국이 달라진다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, BatchedStampsMatchOneByOne )
{
    const SurfaceStampDef                   def = SurfaceDeformTestUtil::makePrint();
    vector<SurfaceDeformGrid::StampCommand> listStamp;
    for ( uint32 index = 0; index < 200; ++index )
    {
        const float32 place = static_cast<float32>( index % 40 ) * 0.17f - 3.4f;
        const float32 row   = static_cast<float32>( index / 40 ) * 0.11f + place * 0.5f;
        listStamp.push_back( SurfaceDeformGrid::StampCommand{ def, float2{ place, row }, static_cast<float32>( index ) * 0.3f, 0.0f, 0.0f } );
    }
    SurfaceDeformGrid batched;
    SurfaceDeformGrid single;
    batched.reset( 256, 8.0f, 0.0f, 0.0f );
    single.reset( 256, 8.0f, 0.0f, 0.0f );
    batched.applyStamps( span<const SurfaceDeformGrid::StampCommand>( listStamp ) );
    for ( const SurfaceDeformGrid::StampCommand& stamp : listStamp )
    {
        single.applyStamp( stamp._def, stamp._center._x, stamp._center._y, stamp._yaw, stamp._length, stamp._phase );
    }
    const SurfaceDeformGrid::TexelRect wholeRect{ 0, 0, 256, 256 };
    vector<uint8>                      listBatched;
    vector<uint8>                      listSingle;
    batched.writeTexels( wholeRect, 0.1f, listBatched );
    single.writeTexels( wholeRect, 0.1f, listSingle );
    SW_EXPECT_TRUE( listBatched == listSingle );
    SW_EXPECT_EQUAL( test::SurfaceDeformGridTestAccess::countActiveTexels( single ), test::SurfaceDeformGridTestAccess::countActiveTexels( batched ) );
}

/**
 * @brief [SurfaceDeformGridTest] 창을 옮겨 밀린 자국과 보관했다가 되살린 자국도 끝까지 메워진다 — 옮겨 놓은 자리의 타일이 자국이 남은 타일로 적힌다
 * @details 변이: 옮기거나 되살린 칸의 타일을 켜지 않으면 메우기가 그 타일을 읽지 않아 자국이 영영 남는다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, MovedAndRestoredMarksKeepFilling )
{
    SurfaceStampDef def = SurfaceDeformTestUtil::makePrint(); // 깊이 0.05 m, 메움 0.01 m/s
    def._size           = float2{ 0.5f, 0.5f };
    def._rimHeight      = 0.0f;
    def._rimWidth       = 0.0f;
    SurfaceDeformGrid grid;
    grid.reset( 64, 8.0f, 0.0f, 0.0f ); // 창 [-4, 4)
    grid.setStoreByteBudget( 1u << 20 );
    grid.applyStamp( def, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f );  // 창을 옮겨도 창 안이다(칸만 밀린다)
    grid.applyStamp( def, -3.5f, 0.0f, 0.0f, 0.0f, 0.0f ); // 창 밖으로 나가 보관된다
    SW_EXPECT_TRUE( grid.recenter( 2.0f, 0.0f ) );         // 창 [-2, 6)
    SW_EXPECT_TRUE( grid.recenter( 0.0f, 0.0f ) );         // 보관한 자국이 돌아온다
    SW_EXPECT_TRUE( grid.getHeightAt( 1.0f, 1.0f ) < 0.0f );
    SW_EXPECT_TRUE( grid.getHeightAt( -3.5f, 0.0f ) < 0.0f );

    grid.fill( 6.0f );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTexels( grid ) );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTiles( grid ) );
}

/**
 * @brief [SurfaceDeformGridTest] 창을 옮겨도 자국은 같은 월드 자리에 남고, 창 밖으로 나간 자국은 사라진다
 */
SW_TEST_CASE( SurfaceDeformGridTest, RecenterKeepsMarksInWorldPlace )
{
    SurfaceDeformGrid grid;
    grid.reset( 64, 8.0f, 0.0f, 0.0f ); // 텍셀 0.125 m, 창 [-4, 4)
    SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    def._size           = float2{ 0.5f, 0.5f };
    def._rimHeight      = 0.0f;
    def._rimWidth       = 0.0f;
    grid.applyStamp( def, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f );
    grid.applyStamp( def, -3.5f, 0.0f, 0.0f, 0.0f, 0.0f );
    const float32 kept = grid.getHeightAt( 1.0f, 1.0f );
    SW_REQUIRE_TRUE( kept < 0.0f );

    SW_EXPECT_TRUE( grid.recenter( 2.0f, 0.0f ) ); // 창 [-2, 6)
    SW_EXPECT_NEAR( kept, grid.getHeightAt( 1.0f, 1.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, grid.getHeightAt( -3.5f, 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( -2.0f, grid.getOrigin()._x, 1.0e-5f );
    SW_EXPECT_FALSE( grid.recenter( 2.01f, 0.0f ) ); // 한 칸이 안 되면 그대로다
}

/**
 * @brief [SurfaceDeformGridTest] 창을 벗어난 자국은 보관했다가 돌아오면 그동안 메워진 만큼을 빼고 되살리고, 예산이 0 이면 버린다
 */
SW_TEST_CASE( SurfaceDeformGridTest, MarksOutsideTheWindowComeBackWithinTheBudget )
{
    SurfaceStampDef def = SurfaceDeformTestUtil::makePrint(); // 깊이 0.05 m, 메움 0.01 m/s
    def._size           = float2{ 0.5f, 0.5f };
    def._rimHeight      = 0.0f;
    def._rimWidth       = 0.0f;
    for ( const uint32 budget : { 1u << 20, 0u } )
    {
        SurfaceDeformGrid grid;
        grid.reset( 64, 8.0f, 0.0f, 0.0f );
        grid.setStoreByteBudget( budget );
        grid.applyStamp( def, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f );
        const float32 stamped = grid.getHeightAt( 1.0f, 1.0f );
        SW_REQUIRE_TRUE( stamped < -0.03f );
        SW_EXPECT_TRUE( grid.recenter( 100.0f, 0.0f ) );
        grid.applyWorldOffset( 16.0f, 0.0f ); // 원점이 옮겨도 보관분은 따라간다
        grid.fill( 2.0f );
        SW_EXPECT_TRUE( grid.recenter( 16.0f, 0.0f ) );
        const float32 expected = budget > 0 ? stamped + 0.02f : 0.0f;
        SW_EXPECT_NEAR( expected, grid.getHeightAt( 17.0f, 1.0f ), 2.0e-3f );
    }
}

/**
 * @brief [SurfaceDeformGridTest] 보관 예산을 넘으면 가장 오래전에 벗어난 타일부터 버린다
 */
SW_TEST_CASE( SurfaceDeformGridTest, StoreBudgetDropsTheOldestTiles )
{
    SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    def._size           = float2{ 0.5f, 0.5f };
    def._rimHeight      = 0.0f;
    def._rimWidth       = 0.0f;
    SurfaceDeformGrid grid;
    grid.reset( 64, 8.0f, 0.0f, 0.0f );
    grid.setStoreByteBudget( 200 ); // 자국 하나(칸 12 개 남짓 × 10 바이트)는 들고 둘은 못 든다
    grid.applyStamp( def, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_TRUE( grid.recenter( 40.0f, 0.0f ) );
    grid.fill( 0.5f );
    grid.applyStamp( def, 40.0f, 1.0f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_TRUE( grid.recenter( 80.0f, 0.0f ) );
    SW_EXPECT_TRUE( grid.recenter( 40.0f, 0.0f ) );
    SW_EXPECT_TRUE( grid.getHeightAt( 40.0f, 1.0f ) < 0.0f );
    SW_EXPECT_TRUE( grid.recenter( 0.0f, 0.0f ) );
    SW_EXPECT_NEAR( 0.0f, grid.getHeightAt( 1.0f, 1.0f ), 1.0e-6f );
}

/**
 * @brief [SurfaceDeformGridTest] 텍스처 인코딩 — 평평은 흰색(R = G = 255), 범위만큼 꺼지면 R = 0, 범위를 넘으면 범위에 붙는다
 */
SW_TEST_CASE( SurfaceDeformGridTest, TexelsEncodeSinkInRedAndFlatAsWhite )
{
    SurfaceDeformGrid grid;
    grid.reset( 16, 1.6f, 0.0f, 0.0f ); // 텍셀 0.1 m
    SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    def._size           = float2{ 0.6f, 0.6f };
    def._depth          = 0.2f; // 범위 0.1 을 넘는다
    def._rimHeight      = 0.0f;
    def._rimWidth       = 0.0f;
    grid.applyStamp( def, 0.05f, 0.05f, 0.0f, 0.0f, 0.0f );
    vector<uint8> listByte;
    // 가운데 칸(8, 8)과 구석 칸(0, 0).
    grid.writeTexels( SurfaceDeformGrid::TexelRect{ 8, 8, 9, 9 }, 0.1f, listByte );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listByte.size() ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listByte[0] ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( listByte[1] ) );
    grid.writeTexels( SurfaceDeformGrid::TexelRect{ 0, 0, 1, 1 }, 0.1f, listByte );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( listByte[0] ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( listByte[1] ) );
    SW_EXPECT_EQUAL( 128u, static_cast<uint32>( listByte[3] ) ); // 물결 채널은 0.5 가 잔잔한 수면이다
}

/**
 * @brief [SurfaceDeformSystemTest] 붙잡은 도장은 메워지지 않고, 놓으면 자기 속도로 메워진다 — 씬을 비운 뒤 옛 핸들로 옮기기는 거짓이다
 */
SW_TEST_CASE( SurfaceDeformSystemTest, HeldStampStaysUntilReleased )
{
    GameObjectManager       manager;
    SurfaceDeformSubsystem& deform = manager.getSubsystem<SurfaceDeformSubsystem>();
    const SurfaceStampDef   funnel = SurfaceDeformTestUtil::makeFunnel();
    if constexpr ( build::kWithClientCode == false )
    {
        // 변형은 보이는 것만이다 — 전용 서버는 격자를 두지 않아 도장을 받지 않는다(SurfaceDeformSubsystem::ensureGrid).
        SW_EXPECT_FALSE( deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ).isValid() );
        SW_EXPECT_EQUAL( 0u, deform.getPersistentStampCount() );
        return;
    }
    const SurfaceStampHandle handle = deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f );
    SW_REQUIRE_TRUE( handle.isValid() );
    SW_EXPECT_EQUAL( 1u, deform.getPersistentStampCount() );
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        deform.update( GameSeconds{ 1.0f / 60.0f } );
    }
    // 2 초 지나도(메움 0.5 m/s 면 0.6 초에 평평) 붙잡은 깔때기는 깊다 — 가운데 칸은 홈 사이 둔덕이어도 0.3 × 0.95 × 0.7 m 보다 깊다.
    SW_EXPECT_TRUE( deform.getHeightAt( 3.0f, -2.0f ) < -0.19f );
    SW_EXPECT_TRUE( deform.movePersistentStamp( handle, float3{ 3.5f, 0.0f, -2.0f }, 0.0f ) );

    deform.removePersistentStamp( handle );
    SW_EXPECT_EQUAL( 0u, deform.getPersistentStampCount() );
    SW_EXPECT_FALSE( deform.movePersistentStamp( handle, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ) );
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        deform.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countActiveTexels( test::SurfaceDeformSubsystemTestAccess::getGrid( deform ) ) ); // 0.3 m · 0.5 m/s → 0.6 초

    const SurfaceStampHandle again = deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f );
    deform.onSceneCleared();
    SW_EXPECT_FALSE( deform.movePersistentStamp( again, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ) );
    SW_EXPECT_EQUAL( 0u, deform.getStampCount() );
}

/**
 * @brief [SurfaceDeformSystemTest] 띠는 두 점 사이 땅 전체를 꺼뜨린다
 */
SW_TEST_CASE( SurfaceDeformSystemTest, SegmentStampsTheGroundBetweenItsEnds )
{
    GameObjectManager       manager;
    SurfaceDeformSubsystem& deform = manager.getSubsystem<SurfaceDeformSubsystem>();
    if constexpr ( build::kWithClientCode == false )
    {
        // 전용 서버는 변형 격자를 두지 않는다 — 찍어도 쌓이지 않는다(SurfaceDeformSubsystem::ensureGrid)
        SW_EXPECT_EQUAL( 0u, deform.getPersistentStampCount() );
        return;
    }
    SurfaceStampDef wheel;
    wheel._shape     = SurfaceStampShape::Trail;
    wheel._size      = float2{ 0.2f, 0.2f };
    wheel._depth     = 0.03f;
    wheel._fillSpeed = 0.01f;
    deform.applySegmentStamp( wheel, float3{ -1.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( deform.getHeightAt( -0.8f, 0.0f ) < -0.02f );
    SW_EXPECT_TRUE( deform.getHeightAt( 0.0f, 0.0f ) < -0.02f );
    SW_EXPECT_TRUE( deform.getHeightAt( 0.8f, 0.0f ) < -0.02f );
    SW_EXPECT_NEAR( 0.0f, deform.getHeightAt( 0.0f, 0.5f ), 1.0e-6f );
}

/**
 * @brief [SurfaceDeformGridTest] 젖은 자국은 텍스처의 B 채널(1 - 젖음)에 실리고 마른 칸은 흰색이다 — 창을 옮겨도 자국이 월드 자리에 남는다
 */
SW_TEST_CASE( SurfaceDeformGridTest, WetPrintsEncodeInBlueAndMoveWithTheWindow )
{
    SurfaceDeformGrid grid;
    grid.reset( 16, 1.6f, 0.0f, 0.0f ); // 텍셀 0.1 m
    grid.applyWetPrint( 0.05f, 0.05f, 0.0f, float2{ 0.6f, 0.6f }, 1.0f, 0.5f );
    SW_EXPECT_NEAR( 1.0f, grid.getWetnessAt( 0.05f, 0.05f ), 1.0e-6f );
    vector<uint8> listByte;
    grid.writeTexels( SurfaceDeformGrid::TexelRect{ 8, 8, 9, 9 }, 0.1f, listByte );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( listByte[0] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listByte[2] ) );
    grid.writeTexels( SurfaceDeformGrid::TexelRect{ 0, 0, 1, 1 }, 0.1f, listByte );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( listByte[2] ) );
    SW_EXPECT_TRUE( grid.recenter( 0.5f, 0.0f ) );
    SW_EXPECT_NEAR( 1.0f, grid.getWetnessAt( 0.05f, 0.05f ), 1.0e-6f );
    grid.fill( 1.0f ); // 0.5 /초 — 1 초면 절반
    SW_EXPECT_NEAR( 0.5f, grid.getWetnessAt( 0.05f, 0.05f ), 1.0e-5f );
    grid.fill( 1.0f );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countWetTexels( grid ) );
}

/**
 * @brief [SurfaceDeformGridTest] 큰 격자의 메우기(타일 행을 작업으로 나눈다)가 칸마다의 셈과 같고, 자국이 남은 타일이 끝까지 메워진다
 * @details 변이: 작업이 자국이 남은 타일의 깃발을 잘못 끄면 다음 메우기가 그 타일을 건너뛰어 자국이 영영 남는다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, ParallelFillMatchesPerCellMath )
{
    constexpr uint32  kResolution = 256;
    constexpr float32 kExtent     = 32.0f; // 텍셀 0.125 m
    constexpr float32 kDrySpeed   = 0.5f;
    constexpr float32 kStepTime   = 0.1f;
    SurfaceDeformGrid grid;
    grid.reset( kResolution, kExtent, 0.0f, 0.0f );
    // 창 전체에 흩은 젖은 자국 — 활성 사각형이 나누는 문턱보다 훨씬 크다.
    vector<float2> listPoint;
    for ( int32 row = -3; row <= 3; ++row )
    {
        for ( int32 column = -3; column <= 3; ++column )
        {
            const float2  point{ static_cast<float32>( column ) * 4.0f, static_cast<float32>( row ) * 4.0f };
            const float32 wetness = 0.4f + 0.05f * static_cast<float32>( row + 3 );
            grid.applyWetPrint( point._x, point._y, 0.0f, float2{ 0.5f, 0.5f }, wetness, kDrySpeed );
            listPoint.push_back( point );
        }
    }
    vector<float32> listWet;
    for ( const float2& point : listPoint )
    {
        listWet.push_back( grid.getWetnessAt( point._x, point._y ) );
    }
    for ( uint32 step = 0; step < 5; ++step )
    {
        grid.fill( kStepTime );
        for ( size_t index = 0; index < listPoint.size(); ++index )
        {
            listWet[index] = MathUtil::max( listWet[index] - kDrySpeed * kStepTime, 0.0f );
            SW_EXPECT_EQUAL( listWet[index], grid.getWetnessAt( listPoint[index]._x, listPoint[index]._y ) );
        }
    }
    for ( uint32 step = 0; step < 20; ++step )
    {
        grid.fill( kStepTime );
    }
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countWetTexels( grid ) );
}

/**
 * @brief [SurfaceDeformGridTest] 수면을 누르면 가운데가 꺼지고 둘레가 솟으며, 그 자국이 물결 속도로 고리가 되어 퍼지고(고리가 닿지 않은 먼 칸은 0 그대로), 잦아들면 남는 칸이 없다
 * @details 변이: 잔값 문턱이 커 고리 앞머리가 오르기 전에 0 으로 붙으면 고리가 누른 자리에 서서 1 m 둘레가 0 으로 남는다.
 *          누르는 모양의 부피가 0 이 아니면 남는 부피가 확산으로 퍼져 10 초 뒤에도 수면이 꺼져 있다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, RipplePressSpreadsAsARingAndDiesDown )
{
    constexpr float32 kFrameTime = constant::time::kDefaultFixedStepSeconds; // 물결이 풀이를 끊는 고정 시간 — 프레임 하나에 한 번 걷는다
    SurfaceDeformGrid grid;
    grid.reset( 128, 16.0f, 0.0f, 0.0f ); // 텍셀 0.125 m, 창 [-8, 8)
    grid.setRippleMedium( 1.0f, 2.0f );   // 1 m/s, 고리 높이가 1 초마다 1/e
    grid.clearDirtyRect();
    SurfaceRippleDef ripple;
    ripple._depth  = 0.05f;
    ripple._radius = 0.5f;
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) );
    SW_REQUIRE_TRUE( grid.applyRipple( ripple, 0.0f, 0.0f ) );
    SW_EXPECT_TRUE( grid.hasDirtyRect() );
    SW_EXPECT_TRUE( grid.getRippleHeightAt( 0.0f, 0.0f ) < -0.03f );       // 가운데는 꺼진다
    SW_EXPECT_TRUE( grid.getRippleHeightAt( 0.4f, 0.0f ) > 0.0f );         // 바깥 절반은 솟는다(부피 0)
    SW_EXPECT_NEAR( 0.0f, grid.getRippleHeightAt( 1.0f, 0.0f ), 1.0e-6f ); // 반지름 밖은 그대로다
    SW_EXPECT_TRUE( test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) > 0 );

    // 1 초 뒤: 고리가 1 m 둘레에 와 있고 가운데는 거의 돌아왔다. 6 m 자리에는 아직 닿지 않았다.
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        grid.advanceRipple( kFrameTime );
    }
    float32 ringHeight = 0.0f;
    for ( const float32 distance : { 0.75f, 1.0f, 1.25f } )
    {
        ringHeight = MathUtil::max( ringHeight, MathUtil::abs( grid.getRippleHeightAt( distance, 0.0f ) ) );
    }
    SW_EXPECT_TRUE( ringHeight > 5.0e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( grid.getRippleHeightAt( 0.0f, 0.0f ) ) < 0.01f );
    SW_EXPECT_NEAR( 0.0f, grid.getRippleHeightAt( 6.0f, 0.0f ), 1.0e-6f );

    // 잦아듦: 10 초면 보이는 물결이 없어 수면이 통째로 잔잔하다.
    for ( uint32 frame = 0; frame < 600; ++frame )
    {
        grid.advanceRipple( kFrameTime );
    }
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) );
    SW_EXPECT_NEAR( 0.0f, grid.getRippleHeightAt( 0.0f, 0.0f ), 1.0e-9f );
}

/**
 * @brief [SurfaceDeformGridTest] 멀리 떨어진 물결 둘은 제 타일만 보낸다(사이의 잔잔한 타일은 보내지 않는다). 보낸 타일만으로도 텍스처는 잔잔해질 때까지 지금의 물결과 같다
 * @details 변이: 걸은 사각형을 그대로 보낼 곳으로 적으면 걸음마다 창 전체가 사각형 하나로 나가 첫 단언이 진다.
 *          지우는 칸의 타일을 빠뜨리면 텍스처에 고리가 남아 마지막 단언이 진다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, DistantRipplesDirtyOnlyTheirOwnTiles )
{
    constexpr float32 kDepthRange = 0.1f;
    SurfaceDeformGrid grid;
    grid.reset( 128, 4.0f, 0.0f, 0.0f ); // 타일(32 칸) 1 m, 창 [-2, 2)
    grid.setRippleMedium( 0.5f, 8.0f );
    const SurfaceDeformGrid::TexelRect wholeRect{ 0, 0, 128, 128 };
    vector<uint8>                      listUploaded; // 텍스처가 든 값 — 보낸 사각형만 갈아 쓴다
    grid.writeTexels( wholeRect, kDepthRange, listUploaded );
    grid.clearDirtyRect();

    SurfaceRippleDef ripple;
    ripple._depth  = 0.05f;
    ripple._radius = 0.3f;
    SW_REQUIRE_TRUE( grid.applyRipple( ripple, -1.5f, -1.5f ) );
    SW_REQUIRE_TRUE( grid.applyRipple( ripple, 1.5f, 1.5f ) );
    vector<SurfaceDeformGrid::TexelRect> listRect;
    vector<uint8>                        listPart;
    const auto                           uploadDirty = [&]()
    {
        grid.collectDirtyRects( listRect );
        for ( const SurfaceDeformGrid::TexelRect& rect : listRect )
        {
            grid.writeTexels( rect, kDepthRange, listPart );
            for ( uint32 z = rect._minZ; z < rect._maxZ; ++z )
            {
                for ( uint32 x = rect._minX * 4; x < rect._maxX * 4; ++x )
                {
                    listUploaded[static_cast<size_t>( z ) * 128 * 4 + x] = listPart[static_cast<size_t>( z - rect._minZ ) * rect.getWidth() * 4 + x - rect._minX * 4];
                }
            }
        }
        grid.clearDirtyRect();
    };
    uploadDirty();
    grid.advanceRipple( constant::time::kDefaultFixedStepSeconds );
    grid.collectDirtyRects( listRect );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listRect.size() ); // 한 걸음에 한 칸 번진다 — 아직 제 타일 안이다
    uploadDirty();

    uint32 frameCount = 0;
    while ( test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) > 0 && frameCount < 1200 )
    {
        grid.advanceRipple( constant::time::kDefaultFixedStepSeconds );
        uploadDirty();
        ++frameCount;
    }
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) );
    grid.writeTexels( wholeRect, kDepthRange, listPart );
    SW_EXPECT_TRUE( listUploaded == listPart );
    grid.advanceRipple( constant::time::kDefaultFixedStepSeconds );
    SW_EXPECT_FALSE( grid.hasDirtyRect() ); // 잔잔한 수면은 보낼 것이 없다
}

/**
 * @brief [SurfaceDeformGridTest] 물결은 프레임을 어떻게 나눠도 같은 고정 시간 걸음으로 풀고, 아주 긴 프레임은 상한까지만 걷는다(밀린 걸음을 다음 프레임이 갚지 않는다)
 * @details 창 전체를 덮는 물결이라 타일 행을 작업으로 나눈 걸음과, 한 번에 여러 걸음을 묶은 걸음이 함께 든다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, RippleStepsDoNotDependOnTheFrameLength )
{
    constexpr float32 kTick        = constant::time::kDefaultFixedStepSeconds;
    constexpr uint32  kMaxTicks    = 8; // SurfaceDeformGridInternal::kRippleMaxTicksPerAdvance
    constexpr float32 kDepthRange  = 0.1f;
    const auto        pressCenter  = []( SurfaceDeformGrid& grid )
    {
        grid.reset( 256, 32.0f, 0.0f, 0.0f ); // 텍셀 0.125 m
        grid.setRippleMedium( 1.0f, 2.0f );
        SurfaceRippleDef ripple;
        ripple._depth  = 0.05f;
        ripple._radius = 1.0f;
        for ( const float32 place : { -10.0f, 0.0f, 10.0f } )
        {
            SW_EXPECT_TRUE( grid.applyRipple( ripple, place, place ) );
        }
    };
    const auto isSame = []( const SurfaceDeformGrid& lhs, const SurfaceDeformGrid& rhs )
    {
        const SurfaceDeformGrid::TexelRect wholeRect{ 0, 0, 256, 256 };
        vector<uint8>                      listLeft;
        vector<uint8>                      listRight;
        lhs.writeTexels( wholeRect, kDepthRange, listLeft );
        rhs.writeTexels( wholeRect, kDepthRange, listRight );
        return listLeft == listRight;
    };
    SurfaceDeformGrid single;
    SurfaceDeformGrid paired;
    SurfaceDeformGrid stalled;
    pressCenter( single );
    pressCenter( paired );
    pressCenter( stalled );
    SW_EXPECT_TRUE( isSame( single, paired ) );
    for ( uint32 tick = 0; tick < kMaxTicks; ++tick )
    {
        single.advanceRipple( kTick );
    }
    SW_EXPECT_FALSE( isSame( single, paired ) );
    for ( uint32 frame = 0; frame < kMaxTicks / 2; ++frame )
    {
        paired.advanceRipple( 2.0f * kTick );
    }
    stalled.advanceRipple( 1.0f );
    SW_EXPECT_TRUE( isSame( single, paired ) );
    SW_EXPECT_TRUE( isSame( single, stalled ) );
}

/**
 * @brief [SurfaceDeformGridTest] 물결은 텍스처의 A 채널에 실리고(0.5 가 잔잔한 수면, 범위만큼 눌리면 0), 창을 옮겨도 같은 월드 자리에 남으며, 창 밖으로 나가면 버려진다
 */
SW_TEST_CASE( SurfaceDeformGridTest, RippleEncodesInAlphaAndMovesWithTheWindow )
{
    SurfaceDeformGrid grid;
    grid.reset( 64, 8.0f, 0.0f, 0.0f ); // 텍셀 0.125 m, 창 [-4, 4)
    grid.setRippleMedium( 1.0f, 2.0f );
    SurfaceRippleDef ripple;
    ripple._depth  = 0.1f;
    ripple._radius = 0.5f;
    SW_REQUIRE_TRUE( grid.applyRipple( ripple, 1.0625f, 1.0625f ) ); // 칸 (40, 40) 의 가운데
    const float32 pressed = grid.getRippleHeightAt( 1.0625f, 1.0625f );
    SW_EXPECT_NEAR( -0.1f, pressed, 1.0e-6f );
    vector<uint8> listByte;
    grid.writeTexels( SurfaceDeformGrid::TexelRect{ 40, 40, 41, 41 }, 0.1f, listByte );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listByte.size() ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listByte[3] ) );   // 범위만큼 눌린 칸
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( listByte[0] ) ); // 물결은 지면 높이 채널을 건드리지 않는다
    grid.writeTexels( SurfaceDeformGrid::TexelRect{ 0, 0, 1, 1 }, 0.1f, listByte );
    SW_EXPECT_EQUAL( 128u, static_cast<uint32>( listByte[3] ) );

    SW_EXPECT_TRUE( grid.recenter( 2.0f, 0.0f ) ); // 창 [-2, 6)
    SW_EXPECT_NEAR( pressed, grid.getRippleHeightAt( 1.0625f, 1.0625f ), 1.0e-6f );
    SW_EXPECT_TRUE( grid.recenter( 100.0f, 0.0f ) );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) );
}

/**
 * @brief [SurfaceDeformGridTest] 칸 크기가 풀 수 없는 물결 속도는 받지 않는다 — 오류를 남기고 물결을 끄며, 줄인 속도로 대신 돌리지 않는다. 속도 0 은 끄는 값이라 받는다
 */
SW_TEST_CASE( SurfaceDeformGridTest, RippleSpeedBeyondTheTexelSizeIsRejected )
{
    SW_EXPECT_TRUE( SurfaceDeformGrid::isRippleMediumStable( 20.0f / 640.0f, 0.8f ) ); // 엔진 표의 값
    SW_EXPECT_TRUE( SurfaceDeformGrid::isRippleMediumStable( 20.0f / 640.0f, 0.0f ) );
    SW_EXPECT_FALSE( SurfaceDeformGrid::isRippleMediumStable( 1.0f / 2048.0f, 0.8f ) );

    SurfaceRippleDef ripple;
    ripple._depth  = 0.001f;
    ripple._radius = 0.005f;
    SurfaceDeformGrid grid;
    grid.reset( 64, 0.032f, 0.0f, 0.0f ); // 텍셀 0.5 mm
    // 속도를 정하기 전에는 물결이 꺼져 있다.
    SW_EXPECT_FALSE( grid.applyRipple( ripple, 0.0f, 0.0f ) );
    SW_EXPECT_LOG( "Surface.RippleMediumUnstable" );
    grid.setRippleMedium( 4.0f, 1.0f );
    SW_EXPECT_FALSE( grid.applyRipple( ripple, 0.0f, 0.0f ) );
    SW_EXPECT_EQUAL( 0u, test::SurfaceDeformGridTestAccess::countRippleTexels( grid ) );
}

/** @brief [SurfaceDeformGridTest] 월드 원점을 옮기면 자국이 같은 절대 자리에 남는다 — 칸의 내용은 그대로 두고 칸의 자리만 옮긴다 */
SW_TEST_CASE( SurfaceDeformGridTest, OriginShiftKeepsTracksInPlace )
{
    SurfaceDeformGrid grid;
    grid.reset( 64, 8.0f, 0.0f, 0.0f );
    grid.applyStamp( SurfaceDeformTestUtil::makePrint(), 1.0f, 1.0f, 0.0f, 0.0f, 0.0f );
    const float32 depth = grid.getHeightAt( 1.0f, 1.0f );
    SW_REQUIRE_TRUE( depth < 0.0f );
    grid.applyWorldOffset( -100.0f, -40.0f );
    SW_EXPECT_NEAR( depth, grid.getHeightAt( -99.0f, -39.0f ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, grid.getHeightAt( 1.0f, 1.0f ), 1e-6f );
}

/**
 * @brief [SurfaceDeformGridTest] 칸의 배수가 아닌 원점 이동이 거듭돼도 자국이 따라간다 — 칸으로 옮기지 못한 나머지를 다음 이동에 얹는다
 * @details 칸은 0.125 m 이고 0.05 m(0.4 칸)씩 열 번 옮기면 0.5 m(4 칸)다. 변이: 나머지를 버리면 이동마다 0 칸으로 반올림돼 자국이 제자리에 남는다.
 */
SW_TEST_CASE( SurfaceDeformGridTest, RepeatedSubTexelOriginShiftsDoNotDrift )
{
    SurfaceDeformGrid grid;
    grid.reset( 64, 8.0f, 0.0f, 0.0f );
    grid.applyStamp( SurfaceDeformTestUtil::makePrint(), 1.0f, 1.0f, 0.0f, 0.0f, 0.0f );
    const float32 depth = grid.getHeightAt( 1.0f, 1.0f );
    SW_REQUIRE_TRUE( depth < 0.0f );
    for ( int32 step = 0; step < 10; ++step )
    {
        grid.applyWorldOffset( 0.05f, 0.0f );
    }
    SW_EXPECT_NEAR( depth, grid.getHeightAt( 1.5f, 1.0f ), 1e-6f );
}

SW_TEST_FILE_END()
