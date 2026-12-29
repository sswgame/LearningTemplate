// 표면 변형 층 — 도장 모양(SurfaceStampDef), 높이 격자(SurfaceDeformGrid: 찍기 · 겹침 · 메우기 · 창 옮기기 · 텍스처 인코딩 · 젖은 자국 · 수면 물결), 씬 서브시스템(SurfaceDeformSubsystem: 붙잡기 · 놓기 · 띠),
// 발걸음 반응(SurfaceFootprintSubsystem: 발자국 · 젖은 발 · 물결)(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceFootprintSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSurfaceDeform )

using namespace sw;

namespace
{
    /** @brief 격자의 칸 목록을 `PROPERTY( NoSave )` 개발 구성 칸으로 읽습니다. */
    struct SurfaceDeformGridTestAccess
    {
        static constexpr const utf8* kTexelListField      = "_listTexel";
        static constexpr const utf8* kActiveTileListField = "_listActiveTile";

        /** @brief 자국이 남았다고 적힌 타일 수입니다(메우기가 읽는 타일). */
        static uint32 countActiveTiles( const SurfaceDeformGrid& grid )
        {
            uint32 tileCount = 0;
            for ( const uint8 bActive : test::ReflectedFieldRead::readReference<vector<uint8>>( grid, kActiveTileListField ) )
            {
                tileCount += bActive == SW_TRUE ? 1u : 0u;
            }
            return tileCount;
        }

        /** @brief 높이가 0 이 아닌 칸 수입니다. */
        static uint32 countActiveTexels( const SurfaceDeformGrid& grid )
        {
            uint32 activeCount = 0;
            for ( const SurfaceDeformGrid::Texel& texel : test::ReflectedFieldRead::readReference<vector<SurfaceDeformGrid::Texel>>( grid, kTexelListField ) )
            {
                activeCount += texel._height != 0.0f ? 1u : 0u;
            }
            return activeCount;
        }
        /** @brief 가장 깊은 꺼짐(m, 0 이상)입니다. */
        static float32 computeMaxDepth( const SurfaceDeformGrid& grid )
        {
            float32 deepest = 0.0f;
            for ( const SurfaceDeformGrid::Texel& texel : test::ReflectedFieldRead::readReference<vector<SurfaceDeformGrid::Texel>>( grid, kTexelListField ) )
            {
                deepest = MathUtil::max( deepest, -texel._height );
            }
            return deepest;
        }
    };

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

        /** @brief @p type 의 사본에서 소리를 뺀 종류입니다 — 이벤트 라이브러리는 게임 것이라 이 테스트가 싣지 않는다. 표본이 가리키므로 테스트가 표본보다 오래 쥔다. */
        static SurfaceTypeDef makeSilent( const SurfaceTypeDef& type )
        {
            SurfaceTypeDef silent = type;
            for ( SurfaceReactionDef& reaction : silent._listReaction )
            {
                reaction._sound = hashed_string{};
            }
            return silent;
        }

        /** @brief 종류 @p type(표본보다 오래 산다)를 젖음 @p wetness 로 @p point 에서 밟은 표면 질의 결과입니다(`SurfaceSample::_pType`). */
        static SurfaceSample makeSample( const SurfaceTypeDef& type, const float3& point, float32 wetness )
        {
            SurfaceSample sample;
            sample._pType    = &type;
            sample._material = type._name;
            sample._point    = point;
            sample._normal   = float3{ 0.0f, 1.0f, 0.0f };
            sample._wetness  = wetness;
            return sample;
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
    SW_EXPECT_TRUE( SurfaceDeformGridTestAccess::computeMaxDepth( grid ) > 0.04f );
    SW_EXPECT_TRUE( SurfaceDeformGridTestAccess::countActiveTexels( grid ) > 0 );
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
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTexels( grid ) );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformGridTestAccess::computeMaxDepth( grid ), 1.0e-6f );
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
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTiles( grid ) );

    // 타일 가운데에 찍는다(닿는 반경 0.25 m 가 타일 하나 안이다).
    const SurfaceStampDef def = SurfaceDeformTestUtil::makePrint();
    grid.applyStamp( def, -1.5f, -1.5f, 0.0f, 0.0f, 0.0f );
    grid.applyStamp( def, 1.5f, 1.5f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_EQUAL( 2u, SurfaceDeformGridTestAccess::countActiveTiles( grid ) );

    grid.fill( 1.0f ); // 깊이 0.05 m · 0.01 m/s — 아직 남는다
    SW_EXPECT_TRUE( grid.getHeightAt( -1.5f, -1.5f ) < 0.0f );
    SW_EXPECT_EQUAL( 2u, SurfaceDeformGridTestAccess::countActiveTiles( grid ) );

    grid.fill( 5.0f );
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTexels( grid ) );
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTiles( grid ) );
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
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTexels( grid ) );
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTiles( grid ) );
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
    // 둘레 찾기는 그 사각형 안 자국만 본다.
    SW_EXPECT_NEAR( -kept, grid.computeMaxDepthNear( 1.0f, 1.0f, 0.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, grid.computeMaxDepthNear( 4.0f, -3.0f, 0.5f ), 1.0e-6f );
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
    SW_EXPECT_EQUAL( 0u, SurfaceDeformGridTestAccess::countActiveTexels( deform.getGrid() ) ); // 0.3 m · 0.5 m/s → 0.6 초

    const SurfaceStampHandle again = deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f );
    deform.onSceneCleared();
    SW_EXPECT_FALSE( deform.movePersistentStamp( again, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ) );
    SW_EXPECT_EQUAL( 0u, deform.getStampCount() );
}

/**
 * @brief [SurfaceDeformSystemTest] 띠는 두 점 사이 땅 전체를 꺼뜨리고, 발걸음은 발자국을 남기는 종류에서만 찍힌다(돌은 세기만 한다)
 */
SW_TEST_CASE( SurfaceDeformSystemTest, SegmentAndFootstepsStampTheLayer )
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

    const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pSnow  = pTable->findType( "Snow" );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pSnow );
    SW_REQUIRE_NOT_NULL( pStone );
    const SurfaceTypeDef       silentSnow  = SurfaceDeformTestUtil::makeSilent( *pSnow );
    const SurfaceTypeDef       silentStone = SurfaceDeformTestUtil::makeSilent( *pStone );
    SurfaceFootprintSubsystem& footprints  = manager.getSubsystem<SurfaceFootprintSubsystem>();
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 2.0f }, 0.0f ), *pTable, 0.0f, 0 );
    SW_EXPECT_EQUAL( 0u, footprints.getPlacedCount() );
    SW_EXPECT_NEAR( 0.0f, deform.getHeightAt( 0.0f, 2.0f ), 1.0e-6f );
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentSnow, float3{ 0.0f, 0.0f, 2.0f }, 0.0f ), *pTable, 0.0f, 0 );
    SW_EXPECT_EQUAL( 1u, footprints.getPlacedCount() );
    const SurfaceReactionDef* const pSnowStep = pSnow->findReaction( SurfaceEvent::Footstep, false, TagContainer{}, SurfaceContact{} );
    SW_REQUIRE_NOT_NULL( pSnowStep );
    SW_EXPECT_TRUE( deform.getHeightAt( 0.0f, 2.0f ) < -0.5f * pSnowStep->_footprint._depth );
    SW_EXPECT_EQUAL( 1u, footprints.getSceneRecord().getCount( hashed_string( "Snow" ) ) );
}

/**
 * @brief [SurfaceDeformSystemTest] 물을 밟은 발은 그 뒤 마른 땅에 표의 걸음 수만큼 젖은 자국을 남기고(걸음마다 옅게), 자국은 시간이 지나면 마른다 — 젖은 땅(비)에서는 남기지 않는다
 */
SW_TEST_CASE( SurfaceDeformSystemTest, WetFeetLeaveFadingWetPrintsThatDry )
{
    GameObjectManager                      manager;
    SurfaceDeformSubsystem&                deform     = manager.getSubsystem<SurfaceDeformSubsystem>();
    SurfaceFootprintSubsystem&             footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    const SharedAssetRef<SurfaceTypeCatalog> pTable     = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pStone );
    const SurfaceTypeDef silentStone = SurfaceDeformTestUtil::makeSilent( *pStone );
    const SurfaceTypeDef silentWater = SurfaceDeformTestUtil::makeSilent( pTable->getWaterType() );
    const uint64         ownerObjectID = 7;
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentWater, float3{ 0.0f, 0.0f, 0.0f }, 1.0f ), *pTable, 0.0f, ownerObjectID );
    if constexpr ( build::kWithClientCode == false )
    {
        // 젖은 자국도 보이는 것뿐이다 — 전용 서버는 층을 두지 않는다.
        footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 1.0f }, 0.0f ), *pTable, 0.0f, ownerObjectID );
        SW_EXPECT_EQUAL( 0u, footprints.getWetPrintCount() );
        return;
    }
    // 젖은 땅(문턱 이상)의 걸음은 자국을 남기지 않지만 젖은 발의 걸음 하나를 쓴다.
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 0.5f }, 1.0f ), *pTable, 0.0f, ownerObjectID );
    SW_EXPECT_EQUAL( 0u, footprints.getWetPrintCount() );
    const uint32 steps = pTable->_wetFeetSteps + 2;
    for ( uint32 step = 0; step < steps; ++step )
    {
        footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 1.0f + static_cast<float32>( step ) }, 0.0f ), *pTable, 0.0f, ownerObjectID );
    }
    SW_EXPECT_EQUAL( pTable->_wetFeetSteps - 1, footprints.getWetPrintCount() );
    const float32 first = deform.getGrid().getWetnessAt( 0.0f, 1.0f );
    const float32 later = deform.getGrid().getWetnessAt( 0.0f, 2.0f );
    SW_EXPECT_TRUE( first > 0.0f );
    SW_EXPECT_TRUE( 0.0f < later && later < first );
    SW_EXPECT_NEAR( 0.0f, deform.getGrid().getWetnessAt( 0.0f, 1.0f + static_cast<float32>( steps - 1 ) ), 1.0e-6f );
    // 모르는 오브젝트(id 0)는 젖은 발이 없다.
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentStone, float3{ 3.0f, 0.0f, 0.0f }, 0.0f ), *pTable, 0.0f, 0 );
    SW_EXPECT_NEAR( 0.0f, deform.getGrid().getWetnessAt( 3.0f, 0.0f ), 1.0e-6f );
    // 마름: 가장 젖은 자국(≤ 1)도 1 / _wetPrintDrySpeed 초 뒤면 마른다.
    const uint32 frames = static_cast<uint32>( 60.0f / pTable->_wetPrintDrySpeed ) + 2;
    for ( uint32 frame = 0; frame < frames; ++frame )
    {
        deform.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_EQUAL( 0u, deform.getGrid().countWetTexels() );
}

/**
 * @brief [SurfaceDeformSystemTest] 놓은 오브젝트의 발걸음 기록은 소멸 처리(`onObjectsDestroyed`)에서 지운다. 살아 있는 오브젝트의 기록은 남는다
 * @details 변이: 소멸 알림을 받지 않으면 군중 · 투사체가 걸을 때마다 기록이 씬을 비울 때까지 늘어 놓은 id 의 단언이 진다.
 */
SW_TEST_CASE( SurfaceDeformSystemTest, VanishedObjectRecordsAreRemoved )
{
    GameObjectManager                      manager;
    SurfaceFootprintSubsystem&             footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    const SharedAssetRef<SurfaceTypeCatalog> pTable     = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pStone );
    GameObject* const pAlive = manager.createGameObject( hashed_string( GameObject::kDefaultName ) );
    SW_REQUIRE_NOT_NULL( pAlive );
    const SurfaceTypeDef silentStone = SurfaceDeformTestUtil::makeSilent( *pStone );
    const SurfaceSample  stoneStep   = SurfaceDeformTestUtil::makeSample( silentStone, float3{ 0.0f, 0.0f, 0.0f }, 0.0f );

    footprints.addFootstep( stoneStep, *pTable, 0.0f, pAlive->getObjectID() );
    GameObject* const pGone = manager.createGameObject( hashed_string( GameObject::kDefaultName ) );
    SW_REQUIRE_NOT_NULL( pGone );
    const uint64 goneID = pGone->getObjectID();
    footprints.addFootstep( stoneStep, *pTable, 0.0f, goneID );
    manager.destroyGameObject( pGone );
    SW_REQUIRE_NOT_NULL( footprints.findObjectRecord( goneID ) ); // 소멸 대기 중에는 아직 찾을 수 있는 오브젝트다
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE( footprints.findObjectRecord( goneID ) == nullptr );
    SW_EXPECT_NOT_NULL( footprints.findObjectRecord( pAlive->getObjectID() ) );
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
    SW_EXPECT_EQUAL( 0u, grid.countWetTexels() );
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
    SW_EXPECT_EQUAL( 0u, grid.countWetTexels() );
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
    SW_EXPECT_EQUAL( 0u, grid.countRippleTexels() );
    SW_REQUIRE_TRUE( grid.applyRipple( ripple, 0.0f, 0.0f ) );
    SW_EXPECT_TRUE( grid.hasDirtyRect() );
    SW_EXPECT_TRUE( grid.getRippleHeightAt( 0.0f, 0.0f ) < -0.03f );       // 가운데는 꺼진다
    SW_EXPECT_TRUE( grid.getRippleHeightAt( 0.4f, 0.0f ) > 0.0f );         // 바깥 절반은 솟는다(부피 0)
    SW_EXPECT_NEAR( 0.0f, grid.getRippleHeightAt( 1.0f, 0.0f ), 1.0e-6f ); // 반지름 밖은 그대로다
    SW_EXPECT_TRUE( grid.countRippleTexels() > 0 );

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
    SW_EXPECT_EQUAL( 0u, grid.countRippleTexels() );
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
    while ( grid.countRippleTexels() > 0 && frameCount < 1200 )
    {
        grid.advanceRipple( constant::time::kDefaultFixedStepSeconds );
        uploadDirty();
        ++frameCount;
    }
    SW_EXPECT_EQUAL( 0u, grid.countRippleTexels() );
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
    SW_EXPECT_EQUAL( 0u, grid.countRippleTexels() );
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
    SW_EXPECT_EQUAL( 0u, grid.countRippleTexels() );
}

/**
 * @brief [SurfaceDeformSystemTest] 물을 디딘 발은 수면에 물결을 내고(표의 물 종류 발걸음 줄의 `_ripple`) 돌을 디딘 발은 내지 않는다 — 물결은 프레임이 지나면 잦아든다
 */
SW_TEST_CASE( SurfaceDeformSystemTest, WaterFootstepRaisesARippleThatDiesDown )
{
    GameObjectManager                        manager;
    SurfaceDeformSubsystem&                  deform     = manager.getSubsystem<SurfaceDeformSubsystem>();
    SurfaceFootprintSubsystem&               footprints = manager.getSubsystem<SurfaceFootprintSubsystem>();
    const SharedAssetRef<SurfaceTypeCatalog> pTable     = SurfaceTypeCatalog::findDefault();
    SW_REQUIRE_NOT_NULL( pTable );
    const SurfaceTypeDef* pStone = pTable->findType( "Stone" );
    SW_REQUIRE_NOT_NULL( pStone );
    const SurfaceTypeDef silentStone = SurfaceDeformTestUtil::makeSilent( *pStone );
    const SurfaceTypeDef silentWater = SurfaceDeformTestUtil::makeSilent( pTable->getWaterType() );
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentStone, float3{ 3.0f, 0.0f, 0.0f }, 0.0f ), *pTable, 0.0f, 0 );
    SW_EXPECT_EQUAL( 0u, deform.getRippleCount() );
    footprints.addFootstep( SurfaceDeformTestUtil::makeSample( silentWater, float3{ 0.0f, 0.0f, 0.0f }, 1.0f ), *pTable, 0.0f, 0 );
    if constexpr ( build::kWithClientCode == false )
    {
        // 물결도 보이는 것뿐이다 — 전용 서버는 층을 두지 않는다.
        SW_EXPECT_EQUAL( 0u, deform.getRippleCount() );
        return;
    }
    SW_EXPECT_EQUAL( 1u, deform.getRippleCount() );
    SW_EXPECT_TRUE( deform.getGrid().getRippleHeightAt( 0.0f, 0.0f ) < 0.0f );
    SW_EXPECT_TRUE( deform.getGrid().countRippleTexels() > 0 );
    for ( uint32 frame = 0; frame < 600; ++frame )
    {
        deform.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_EQUAL( 0u, deform.getGrid().countRippleTexels() );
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
