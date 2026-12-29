#include "pch.h"

#include "Core/Container/SlotHandle.h"
#include "Core/Math/AABB.h"
#include "Core/Math/AABB2D.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Spatial/BVHTree3D.h"
#include "Core/Spatial/SpatialHashGrid2D.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Spatial/BVHTree3DTestAccess.h"
#include "Unit/Core/Spatial/SpatialHashGrid2DTestAccess.h"

SW_TEST_FILE_BEGIN( TestSpatial )
using namespace sw;

namespace
{
    /** @brief 질의 결과에 이 핸들이 있는지. */
    bool containsHandle( const vector<SlotHandle>& listHandle, SlotHandle handle )
    {
        for ( const SlotHandle candidate : listHandle )
        {
            if ( candidate == handle )
                return true;
        }
        return false;
    }
} // namespace

// Engine_Spatial — 해시 그리드 · BVH 의 삽입/갱신/질의.

// ------------------------------------------------------------------------------
// 14) SpatialHashGrid2D 씬 오브젝트 등록, 이동, 삭제 및 카운트 검증
// ------------------------------------------------------------------------------
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DInsertUpdateRemoveAndCount )
{
    const sw::SlotHandle e1 = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle e2 = sw::SlotHandle::make( 2, 1 );
    const sw::SlotHandle e3 = sw::SlotHandle::make( 3, 1 );

    sw::SpatialHashGrid2D grid{ 32.0f };
    SW_EXPECT_NEAR( 32.0f, SpatialHashGrid2DTestAccess::getCellSize( grid ), 0.001f );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    SpatialHashGrid2DTestAccess::insert( grid, e1, 10.0f, 10.0f, 20.0f, 20.0f );
    SpatialHashGrid2DTestAccess::insert( grid, e2, 50.0f, 50.0f, 60.0f, 60.0f );
    SpatialHashGrid2DTestAccess::insert( grid, e3, 100.0f, 100.0f, 110.0f, 110.0f );

    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    grid.update( e2, 15.0f, 15.0f, 25.0f, 25.0f );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    grid.remove( e3 );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    grid.clear();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );
}

// ------------------------------------------------------------------------------
// 15) SpatialHashGrid2D AABB, Circle 및 Ray 쿼리 필터링 검증
// ------------------------------------------------------------------------------
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DAABBCircleAndRayQueries )
{
    const sw::SlotHandle eTarget1 = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle eTarget2 = sw::SlotHandle::make( 2, 1 );
    const sw::SlotHandle eFarAway = sw::SlotHandle::make( 3, 1 );

    sw::SpatialHashGrid2D grid{ 64.0f };
    SpatialHashGrid2DTestAccess::insert( grid, eTarget1, 10.0f, 10.0f, 30.0f, 30.0f );
    SpatialHashGrid2DTestAccess::insert( grid, eTarget2, 40.0f, 40.0f, 60.0f, 60.0f );
    SpatialHashGrid2DTestAccess::insert( grid, eFarAway, 500.0f, 500.0f, 520.0f, 520.0f );

    sw::vector<sw::SlotHandle> listAABB;
    SpatialHashGrid2DTestAccess::queryAABB( grid, 0.0f, 0.0f, 70.0f, 70.0f, listAABB );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listAABB.size() ) );

    sw::vector<sw::SlotHandle> listCircle;
    grid.queryCircle( 20.0f, 20.0f, 20.0f, listCircle );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listCircle.size() ) );
    if ( listCircle.empty() == false )
        SW_EXPECT_EQUAL( eTarget1, listCircle[0] );

    sw::vector<sw::SlotHandle> listRay;
    SpatialHashGrid2DTestAccess::queryRay( grid, 0.0f, 0.0f, 1.0f, 1.0f, 120.0f, listRay );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listRay.size() ) );
}

/**
 * @brief [SpatialTest] 광선 질의가 스치지도 않은 것을 돌려주지 않는다
 * @details 형제 둘처럼 `queryRay` 도 좁힘 판정을 거친다 — `queryAABB` 는 `intersects`, `queryCircle` 은 가장 가까운
 *          점까지의 거리. 좁힘이 없으면 광선이 지나간 셀 안의 핸들을 전부 담아, 걸러 주지 않는 호출부가 틀린 답을 받는다.
 * @note 셀 크기(64)보다 작은 상자 둘을 같은 셀에 넣고 그 중 하나만 지나는 광선을 쏜다.
 *       좁힘이 없으면 같은 셀에 있다는 이유로 둘 다 나온다.
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DRayIgnoresBoxesItNeverTouches )
{
    const sw::SlotHandle eOnRay  = sw::SlotHandle::make( 11, 1 );
    const sw::SlotHandle eOffRay = sw::SlotHandle::make( 12, 1 );

    // 셀 하나가 64 이므로 아래 둘은 같은 셀(0,0)에 들어간다.
    sw::SpatialHashGrid2D grid{ 64.0f };
    SpatialHashGrid2DTestAccess::insert( grid, eOnRay, 10.0f, 0.0f, 20.0f, 4.0f );    // y = 2 를 지나는 광선이 맞는다
    SpatialHashGrid2DTestAccess::insert( grid, eOffRay, 10.0f, 50.0f, 20.0f, 60.0f ); // 같은 셀이지만 한참 위라 안 맞는다

    sw::vector<sw::SlotHandle> listRay;
    SpatialHashGrid2DTestAccess::queryRay( grid, 0.0f, 2.0f, 1.0f, 0.0f, 100.0f, listRay );

    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listRay.size() ) );
    SW_EXPECT_TRUE_MSG( listRay[0] == eOnRay, "광선이 스치지도 않은 상자가 결과에 들어왔습니다" );

    // 사거리가 짧으면 앞에 있어도 안 닿는다 — t 구간을 실제로 보고 있다는 뜻이다.
    sw::vector<sw::SlotHandle> listShort;
    SpatialHashGrid2DTestAccess::queryRay( grid, 0.0f, 2.0f, 1.0f, 0.0f, 5.0f, listShort );
    SW_EXPECT_TRUE_MSG( listShort.empty(), "사거리 밖의 상자가 결과에 들어왔습니다" );

    // 반대 방향으로 쏘면 아무것도 없다 — 음수 t 를 걸러야 한다.
    sw::vector<sw::SlotHandle> listBack;
    SpatialHashGrid2DTestAccess::queryRay( grid, 0.0f, 2.0f, -1.0f, 0.0f, 100.0f, listBack );
    SW_EXPECT_TRUE_MSG( listBack.empty(), "광선 뒤쪽의 상자가 결과에 들어왔습니다" );
}

/** @brief 걸음 상한(`kMaxQueryCellCount`)보다 먼 상자도 광선 결과에 든다. 상한에 닿으면 멈추지 않고 등록된 핸들 전부를 좁힌다. */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DRayBeyondTheStepLimitStillHits )
{
    const sw::SlotHandle eNear = sw::SlotHandle::make( 21, 1 );
    const sw::SlotHandle eFar  = sw::SlotHandle::make( 22, 1 );
    const sw::SlotHandle eOff  = sw::SlotHandle::make( 23, 1 );

    sw::SpatialHashGrid2D grid{ 1.0f };
    const float32         farX = static_cast<float32>( sw::SpatialHashGrid2D::kMaxQueryCellCount ) * 2.0f;
    SpatialHashGrid2DTestAccess::insert( grid, eNear, 5.0f, 0.0f, 6.0f, 1.0f );
    SpatialHashGrid2DTestAccess::insert( grid, eFar, farX, 0.0f, farX + 1.0f, 1.0f );
    SpatialHashGrid2DTestAccess::insert( grid, eOff, farX, 50.0f, farX + 1.0f, 51.0f );

    sw::vector<sw::SlotHandle> listRay;
    SpatialHashGrid2DTestAccess::queryRay( grid, 0.0f, 0.5f, 1.0f, 0.0f, farX + 10.0f, listRay );

    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listRay.size() ) );
    SW_EXPECT_TRUE_MSG( containsHandle( listRay, eFar ), "걸음 상한 밖의 상자가 결과에서 빠졌습니다" );
    SW_EXPECT_TRUE( containsHandle( listRay, eNear ) );
}

// ------------------------------------------------------------------------------
// 16) BVHTree3D 3D 동적 트리 씬 오브젝트 등록, 이동, 삭제 및 트리 균형/높이 검증
// ------------------------------------------------------------------------------
SW_TEST_CASE( SpatialTest, BVHTree3DInsertUpdateRemoveAndCount )
{
    sw::BVHTree3D bvh;

    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( BVHTree3DTestAccess::getHandleCount( bvh ) ) );
    SW_EXPECT_EQUAL( 0, BVHTree3DTestAccess::getTreeHeight( bvh ) );

    const sw::SlotHandle e1 = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle e2 = sw::SlotHandle::make( 2, 1 );
    const sw::SlotHandle e3 = sw::SlotHandle::make( 3, 1 );

    const sw::AABB b1{
        { 0.0f,  0.0f,  0.0f},
        {10.0f, 10.0f, 10.0f}
    };
    const sw::AABB b2{
        {20.0f, 20.0f, 20.0f},
        {30.0f, 30.0f, 30.0f}
    };
    const sw::AABB b3{
        {100.0f, 100.0f, 100.0f},
        {110.0f, 110.0f, 110.0f}
    };

    bvh.insert( e1, b1 );
    bvh.insert( e2, b2 );
    bvh.insert( e3, b3 );

    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( BVHTree3DTestAccess::getHandleCount( bvh ) ) );
    SW_EXPECT_TRUE( BVHTree3DTestAccess::getTreeHeight( bvh ) > 0 );

    const sw::AABB b2Moved{
        { 5.0f,  5.0f,  5.0f},
        {15.0f, 15.0f, 15.0f}
    };
    bvh.insert( e2, b2Moved ); // 있는 핸들의 insert 는 옮기기다
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( BVHTree3DTestAccess::getHandleCount( bvh ) ) );

    BVHTree3DTestAccess::remove( bvh, e3 );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( BVHTree3DTestAccess::getHandleCount( bvh ) ) );

    bvh.clear();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( BVHTree3DTestAccess::getHandleCount( bvh ) ) );
    SW_EXPECT_EQUAL( 0, BVHTree3DTestAccess::getTreeHeight( bvh ) );
}

// ------------------------------------------------------------------------------
// 17) BVHTree3D 3D AABB, Ray, Sphere 쿼리 검증
// ------------------------------------------------------------------------------
SW_TEST_CASE( SpatialTest, BVHTree3DAABBRaySphereQueries )
{
    sw::BVHTree3D bvh;

    const sw::SlotHandle eNear1 = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle eNear2 = sw::SlotHandle::make( 2, 1 );
    const sw::SlotHandle eFar   = sw::SlotHandle::make( 3, 1 );

    const sw::AABB boxNear1{
        {0.0f, 0.0f, 5.0f},
        {2.0f, 2.0f, 7.0f}
    };
    const sw::AABB boxNear2{
        {3.0f, 0.0f, 10.0f},
        {5.0f, 2.0f, 12.0f}
    };
    const sw::AABB boxFar{
        {50.0f, 50.0f, 200.0f},
        {60.0f, 60.0f, 210.0f}
    };

    // 아래의 광선(원점 (1,1,0), +Z)이 사거리 20 밖에서 지나가는 상자다. 사거리의 뜻이
    // 어긋나면 이것이 답에 섞여 든다.
    const sw::SlotHandle eBeyondRange = sw::SlotHandle::make( 4, 1 );
    const sw::AABB       boxBeyondRange{
              {0.0f, 0.0f, 60.0f},
              {2.0f, 2.0f, 70.0f}
    };

    bvh.insert( eNear1, boxNear1 );
    bvh.insert( eNear2, boxNear2 );
    bvh.insert( eFar, boxFar );
    bvh.insert( eBeyondRange, boxBeyondRange );

    sw::vector<sw::SlotHandle> listAABB;
    const sw::AABB             testBox{
                    {-1.0f, -1.0f,  0.0f},
                    { 6.0f,  5.0f, 15.0f}
    };
    BVHTree3DTestAccess::queryAABB( bvh, testBox, listAABB );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listAABB.size() ) );

    sw::vector<sw::SlotHandle> listRay;
    bvh.queryRay( sw::float3{ 1.0f, 1.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f }, 20.0f, listRay );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listRay.size() ) );
    if ( listRay.empty() == false )
        SW_EXPECT_EQUAL( eNear1, listRay[0] );

    // 방향이 단위 길이가 아니어도 사거리의 뜻은 같아야 한다 — 슬랩 판정이 maxDist 를 방향 벡터의 배수로 쓰면
    // 길이 4 짜리 방향이 사거리를 네 배로 늘린다.
    sw::vector<sw::SlotHandle> listLongRay;
    bvh.queryRay( sw::float3{ 1.0f, 1.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 4.0f }, 20.0f, listLongRay );
    SW_EXPECT_EQUAL( listRay.size(), listLongRay.size() );

    sw::vector<sw::SlotHandle> listSphere;
    bvh.querySphere( sw::float3{ 1.0f, 1.0f, 6.0f }, 3.0f, listSphere );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listSphere.size() ) );
    if ( listSphere.empty() == false )
        SW_EXPECT_EQUAL( eNear1, listSphere[0] );
}

/**
 * @brief [SpatialTest] 일괄 구성(`build`)한 트리가 하나씩 `insert` 한 트리와 같은 질의 답을 낸다
 * @details 잎 200 개를 격자로 놓고 상자 · 광선 · 구 질의의 핸들 집합을 견준다. 높이는 균형 트리의 로그 범위다.
 * @note 변이 검사: 분할 뒤 두 쪽의 경계를 합치지 않으면(부모 경계가 비면) 상자 질의가 잎을 놓쳐 집합이 달라진다.
 */
SW_TEST_CASE( SpatialTest, BVHTree3DBuildMatchesIncrementalInsert )
{
    BVHTree3D            built;
    BVHTree3D            inserted;
    vector<BVHTree3D::BuildItem> listItem;
    for ( uint32 index = 0; index < 200; ++index )
    {
        const float32 x = static_cast<float32>( index % 10 ) * 4.0f;
        const float32 y = static_cast<float32>( ( index / 10 ) % 5 ) * 4.0f;
        const float32 z = static_cast<float32>( index / 50 ) * 4.0f;
        const AABB    box{
            {       x,        y,        z},
            {x + 2.0f, y + 2.0f, z + 2.0f}
        };
        const SlotHandle handle = SlotHandle::make( index, 1 );
        listItem.push_back( BVHTree3D::BuildItem{ handle, box } );
        inserted.insert( handle, box );
    }
    built.build( listItem );
    SW_EXPECT_EQUAL( BVHTree3DTestAccess::getHandleCount( inserted ), BVHTree3DTestAccess::getHandleCount( built ) );
    SW_EXPECT_TRUE( BVHTree3DTestAccess::getTreeHeight( built ) <= 10 );

    const auto expectSameSet = []( const vector<SlotHandle>& listBuilt, const vector<SlotHandle>& listInserted )
    {
        SW_EXPECT_TRUE( listBuilt.empty() == false );
        SW_EXPECT_EQUAL( listInserted.size(), listBuilt.size() );
        for ( const SlotHandle handle : listInserted )
        {
            SW_EXPECT_TRUE( containsHandle( listBuilt, handle ) );
        }
    };
    vector<SlotHandle> listBuilt;
    vector<SlotHandle> listInserted;

    const AABB probe{
        { 5.0f, 3.0f, 1.0f},
        {19.0f, 9.0f, 9.0f}
    };
    BVHTree3DTestAccess::queryAABB( built, probe, listBuilt );
    BVHTree3DTestAccess::queryAABB( inserted, probe, listInserted );
    expectSameSet( listBuilt, listInserted );

    built.queryRay( float3{ -1.0f, 1.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f }, 100.0f, listBuilt );
    inserted.queryRay( float3{ -1.0f, 1.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f }, 100.0f, listInserted );
    expectSameSet( listBuilt, listInserted );

    built.querySphere( float3{ 20.0f, 8.0f, 4.0f }, 9.0f, listBuilt );
    inserted.querySphere( float3{ 20.0f, 8.0f, 4.0f }, 9.0f, listInserted );
    expectSameSet( listBuilt, listInserted );

    // 핸들 표는 `build` 가 미루고 첫 고침이 채운다 — 지은 트리에서 빼기 · 옮기기가 맞는 잎을 찾는다.
    const SlotHandle firstHandle = SlotHandle::make( 0, 1 );
    BVHTree3DTestAccess::remove( built, firstHandle );
    SW_EXPECT_EQUAL( BVHTree3DTestAccess::getHandleCount( inserted ) - 1u, BVHTree3DTestAccess::getHandleCount( built ) );
    BVHTree3DTestAccess::queryAABB( built, listItem[0]._bounds, listBuilt );
    SW_EXPECT_FALSE( containsHandle( listBuilt, firstHandle ) );
    const SlotHandle movedHandle = SlotHandle::make( 1, 1 );
    const AABB       movedBox{
        {100.0f, 100.0f, 100.0f},
        {102.0f, 102.0f, 102.0f}
    };
    built.insert( movedHandle, movedBox );
    SW_EXPECT_EQUAL( BVHTree3DTestAccess::getHandleCount( inserted ) - 1u, BVHTree3DTestAccess::getHandleCount( built ) );
    BVHTree3DTestAccess::queryAABB( built, listItem[1]._bounds, listBuilt );
    SW_EXPECT_FALSE( containsHandle( listBuilt, movedHandle ) );
    BVHTree3DTestAccess::queryAABB( built, movedBox, listBuilt );
    SW_EXPECT_TRUE( containsHandle( listBuilt, movedHandle ) );

    // 빈 목록으로 다시 짓기: 지난 잎이 남지 않는다.
    built.build( vector<BVHTree3D::BuildItem>{} );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( BVHTree3DTestAccess::getHandleCount( built ) ) );
    BVHTree3DTestAccess::queryAABB( built, probe, listBuilt );
    SW_EXPECT_TRUE( listBuilt.empty() );
}

/**
 * @brief [SpatialTest] 복수 셀에 걸친 대형 오브젝트 쿼리 시 중복 없는 반환 및 정렬 최적화 검증
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2D_SpanningMultiCellsDuplicateFiltering )
{
    sw::SpatialHashGrid2D grid( 10.0f );
    const sw::SlotHandle  h1 = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle  h2 = sw::SlotHandle::make( 2, 1 );

    // h1은 (0,0)부터 (25,25)까지 9개 셀에 걸쳐 삽입
    SpatialHashGrid2DTestAccess::insert( grid, h1, 0.0f, 0.0f, 25.0f, 25.0f );
    // h2는 (5,5)부터 (8,8)까지 1개 셀
    SpatialHashGrid2DTestAccess::insert( grid, h2, 5.0f, 5.0f, 8.0f, 8.0f );

    sw::vector<sw::SlotHandle> listResult;
    SpatialHashGrid2DTestAccess::queryAABB( grid, -5.0f, -5.0f, 30.0f, 30.0f, listResult );

    // 중복 없이 h1, h2 총 2개만 반환되어야 함
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listResult.size() ) );
    SW_EXPECT_EQUAL( h1, listResult[0] );
    SW_EXPECT_EQUAL( h2, listResult[1] );

    // queryCircle 검증
    listResult.clear();
    grid.queryCircle( 12.5f, 12.5f, 15.0f, listResult );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listResult.size() ) );

    // queryRay 검증
    listResult.clear();
    SpatialHashGrid2DTestAccess::queryRay( grid, -10.0f, 6.0f, 1.0f, 0.0f, 40.0f, listResult );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listResult.size() ) );
}

// ------------------------------------------------------------------------------
// 18) SpatialHashGrid2D 셀 수 상한 — 아주 큰 경계 상자가 그리드를 부수지 않는다
// ------------------------------------------------------------------------------

/**
 * @brief [SpatialTest] 셀 수 상한을 넘는 핸들은 흩뿌리지 않지만 질의에는 여전히 걸린다
 * @details 셀 범위는 호출부가 준 좌표에서 나온다. 상한이 없으면 큰 상자 하나가 수천만 개의
 *          셀을 요구하고, 삽입이 그만큼 돌면서 해시 표를 채운다 — 이 모듈이 스스로 제공하는
 *          `AABB2D::infinite()` 가 바로 그런 값이다. 넘치는 핸들은 목록 하나에 모아 두고 질의가
 *          그 목록을 항상 함께 본다. 물리 바디 그리드도 같은 이유로 상한을 둔다.
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DOversizedBoundsStayQueryable )
{
    const sw::SlotHandle eHuge  = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle eSmall = sw::SlotHandle::make( 2, 1 );

    sw::SpatialHashGrid2D grid{ 2.0f };
    // 101 x 101 = 10,201 셀 — kMaxHandleCellCount(1024) 를 훌쩍 넘는다.
    SpatialHashGrid2DTestAccess::insert( grid, eHuge, 0.0f, 0.0f, 200.0f, 200.0f );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    SpatialHashGrid2DTestAccess::insert( grid, eSmall, 10.0f, 10.0f, 11.0f, 11.0f );

    // 셀에 없어도 세 질의 모두가 큰 핸들을 본다.
    sw::vector<sw::SlotHandle> listHandle;
    SpatialHashGrid2DTestAccess::queryAABB( grid, 10.0f, 10.0f, 11.0f, 11.0f, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eHuge ) );
    SW_EXPECT_TRUE( containsHandle( listHandle, eSmall ) );

    grid.queryCircle( 10.5f, 10.5f, 1.0f, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eHuge ) );

    SpatialHashGrid2DTestAccess::queryRay( grid, 10.0f, 10.0f, 1.0f, 0.0f, 4.0f, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eHuge ) );

    // 제거도 같은 계산을 써야 한다 — 어긋나면 큰 핸들이 목록에 영영 남는다.
    grid.remove( eHuge );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );
    SpatialHashGrid2DTestAccess::queryAABB( grid, 10.0f, 10.0f, 11.0f, 11.0f, listHandle );
    SW_EXPECT_FALSE( containsHandle( listHandle, eHuge ) );
    SW_EXPECT_TRUE( containsHandle( listHandle, eSmall ) );
}

/**
 * @brief [SpatialTest] 무한대 경계 상자를 넣어도 삽입과 질의가 끝난다
 * @details 상한이 없을 때 이 호출은 돌아오지 않는다 — `floor(FLT_MAX / cellSize)` 만큼의 셀을
 *          도려고 하기 때문이다. 게다가 그 몫은 int32 범위 밖이라 int 로 캐스팅하는 것 자체가
 *          정의되지 않은 동작이다. 좌표는 범위 안으로 접고, 접힌 범위는 상한에 걸린다.
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DInfiniteBoundsTerminate )
{
    const sw::SlotHandle eInfinite = sw::SlotHandle::make( 1, 1 );

    sw::SpatialHashGrid2D grid{ 4.0f };
    const sw::AABB2D      infinite = sw::AABB2D::infinite();
    SpatialHashGrid2DTestAccess::insert( grid, eInfinite, infinite._min._x, infinite._min._y, infinite._max._x, infinite._max._y );

    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    sw::vector<sw::SlotHandle> listHandle;
    SpatialHashGrid2DTestAccess::queryAABB( grid, 0.0f, 0.0f, 1.0f, 1.0f, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eInfinite ) );

    // 질의 쪽 범위가 무한대여도 마찬가지다 — 셀을 도는 대신 등록된 핸들 전부를 훑는다.
    SpatialHashGrid2DTestAccess::queryAABB( grid, infinite._min._x, infinite._min._y, infinite._max._x, infinite._max._y, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eInfinite ) );

    // 사거리가 아주 긴 광선도 걸음 수 상한에 걸려 끝난다.
    SpatialHashGrid2DTestAccess::queryRay( grid, 0.0f, 0.0f, 1.0f, 0.0f, sw::MathUtil::kMaxFloat, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eInfinite ) );

    grid.remove( eInfinite );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );
}

// ------------------------------------------------------------------------------
// 19) 질의 결과 벡터의 규약 — 덧붙이지 않고 덮어쓴다
// ------------------------------------------------------------------------------

/**
 * @brief [SpatialTest] 모든 질의가 결과 벡터를 먼저 비운다
 * @details `SpatialHashGrid2D` · `BVHTree3D` 가 같은 약속이다. 어느 하나가 덧붙이기만 하거나
 *          트리가 빌 때 벡터를 아예 건드리지 않고 돌아가면, 벡터 하나를 프레임마다 돌려 쓰는 호출부에 **지난 프레임의 답이 이번
 *          답인 척** 남는다. 질의마다 새 벡터를 넘기는 테스트는 이것을 못 잡는다.
 */
SW_TEST_CASE( SpatialTest, QueriesOverwriteTheOutListInsteadOfAppending )
{
    const sw::AABB box{
        { 0.0f,  0.0f,  0.0f},
        {10.0f, 10.0f, 10.0f}
    };
    const sw::AABB probe{
        {1.0f, 1.0f, 1.0f},
        {2.0f, 2.0f, 2.0f}
    };

    BLOCK( "BVHTree3D" )
    {
        sw::BVHTree3D bvh;
        bvh.insert( sw::SlotHandle::make( 1, 1 ), box );

        sw::vector<sw::SlotHandle> listHit;
        BVHTree3DTestAccess::queryAABB( bvh, probe, listHit );
        SW_EXPECT_EQUAL( size_t( 1 ), listHit.size() );

        // 같은 벡터로 한 번 더 — 답은 여전히 하나다.
        BVHTree3DTestAccess::queryAABB( bvh, probe, listHit );
        SW_EXPECT_EQUAL( size_t( 1 ), listHit.size() );

        bvh.querySphere( sw::float3{ 1.5f, 1.5f, 1.5f }, 1.0f, listHit );
        SW_EXPECT_EQUAL( size_t( 1 ), listHit.size() );

        // 빈 트리에 물으면 빈 답이어야 한다 — 이른 반환으로 벡터를 안 건드리면 안 된다.
        bvh.clear();
        BVHTree3DTestAccess::queryAABB( bvh, probe, listHit );
        SW_EXPECT_TRUE( listHit.empty() );

        bvh.queryRay( sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 1.0f, 0.0f, 0.0f }, 100.0f, listHit );
        SW_EXPECT_TRUE( listHit.empty() );
    }
}

/**
 * @brief [SpatialTest] 셀 번호가 int32 끝에 닿는 항목도 넣고 찾고 뺄 수 있다(순회가 끝난다)
 * @details 셀 격자에 흔한 순회 넘침 함정이다(셀 순회가 int32 로 돌면 `++` 가 넘친다).
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DObjectAtTheCellLimitDoesNotHang )
{
    const sw::SlotHandle  gameObjectNode = sw::SlotHandle::make( 1, 1 );
    sw::SpatialHashGrid2D grid{ 32.0f };
    SpatialHashGrid2DTestAccess::insert( grid, gameObjectNode, 1.0e12f, 1.0e12f, 1.0e12f, 1.0e12f );

    sw::vector<sw::SlotHandle> listHit;
    SpatialHashGrid2DTestAccess::queryAABB( grid, 1.0e12f, 1.0e12f, 1.0e12f, 1.0e12f, listHit );
    SW_EXPECT_EQUAL( size_t( 1 ), listHit.size() );
    grid.remove( gameObjectNode );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );
}

/**
 * @brief [SpatialTest] 같은 셀 안의 update 는 경계만 바꾸고, 셀을 넘는 update 는 옮긴다(점 씬 오브젝트 · 음수 셀)
 * @details `update` 는 덮는 셀 범위가 그대로면 셀 목록을 건드리지 않는다(셀 격자에 흔한 지름길). 그 길에서도 좁힘 판정은
 *          새 경계로 해야 한다 — 경계를 안 바꾸면 셀 안에서 움직인 것이 옛 자리로 판정된다. NetMMO 관심 영역이 이 모양(점 · 반경)으로 쓴다.
 * @note 변이 검사: 지름길에서 경계 대입이나 칸 안 사본 고치기(`refreshCellCopies`)를 빼면 두 번째 (0, 0) 원 질의가 eNear 를 돌려줘 실패한다(질의는 칸의 사본으로 좁힌다). 셀을 넘는 update 가 옛 셀에서 빼지 않으면 옛 자리 (14, 5) 의 원 질의가 eSide 를 돌려준다.
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DUpdateWithinACellMovesTheBound )
{
    const sw::SlotHandle eNear = sw::SlotHandle::make( 1, 1 );
    const sw::SlotHandle eSide = sw::SlotHandle::make( 2, 1 );
    const sw::SlotHandle eFar  = sw::SlotHandle::make( 3, 1 );
    const sw::SlotHandle eNeg  = sw::SlotHandle::make( 4, 1 );

    sw::SpatialHashGrid2D grid{ 10.0f };
    grid.update( eNear, 5.0f, 5.0f, 5.0f, 5.0f ); // 없던 핸들의 update 는 넣기다
    grid.update( eSide, 14.0f, 5.0f, 14.0f, 5.0f );
    grid.update( eFar, 100.0f, 100.0f, 100.0f, 100.0f );
    grid.update( eNeg, -3.0f, -3.0f, -3.0f, -3.0f ); // 음수 셀 (-1, -1)
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( SpatialHashGrid2DTestAccess::getHandleCount( grid ) ) );

    sw::vector<sw::SlotHandle> listFound{ eFar }; // 지난 답이 남지 않는지도 본다
    grid.queryCircle( 5.0f, 5.0f, 12.0f, listFound );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( listFound.size() ) ); // eNear · eSide · eNeg(11.3)
    SW_EXPECT_FALSE( containsHandle( listFound, eFar ) );

    // 같은 셀 (0, 0) 안에서 반경 밖 자리로 — 셀 목록은 그대로, 판정은 새 자리로 한다.
    grid.queryCircle( 0.0f, 0.0f, 8.0f, listFound );
    SW_EXPECT_TRUE( containsHandle( listFound, eNear ) ); // (5, 5) 는 7.07
    grid.update( eNear, 9.0f, 9.0f, 9.0f, 9.0f );
    grid.queryCircle( 0.0f, 0.0f, 8.0f, listFound );
    SW_EXPECT_FALSE( containsHandle( listFound, eNear ) ); // (9, 9) 는 12.7
    SW_EXPECT_TRUE( containsHandle( listFound, eNeg ) );   // (-3, -3) 은 4.24

    // 셀을 넘는 update — 옛 셀 (1, 0) 에서 빠지고 새 셀 (9, 9) 에서 찾힌다.
    grid.update( eSide, 90.0f, 95.0f, 90.0f, 95.0f );
    grid.queryCircle( 14.0f, 5.0f, 1.0f, listFound );
    SW_EXPECT_FALSE( containsHandle( listFound, eSide ) );
    grid.queryCircle( 95.0f, 95.0f, 10.0f, listFound );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listFound.size() ) ); // eSide(5) · eFar(7.07)
    grid.remove( eFar );
    grid.queryCircle( 95.0f, 95.0f, 10.0f, listFound );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listFound.size() ) );
}

/** @brief [SpatialTest] 1 이하 셀 크기(0.5 m 격자)도 그대로 쓴다 — 예전에는 말없이 기본값(64)으로 바꿨다 */
SW_TEST_CASE( SpatialTest, SpatialHashGridKeepsACellSizeAtOrBelowOne )
{
    const sw::SpatialHashGrid2D halfMeterGrid{ 0.5f };
    SW_EXPECT_EQUAL( 0.5f, SpatialHashGrid2DTestAccess::getCellSize( halfMeterGrid ) );
    const sw::SpatialHashGrid2D unitGrid{ 1.0f };
    SW_EXPECT_EQUAL( 1.0f, SpatialHashGrid2DTestAccess::getCellSize( unitGrid ) );
}

/**
 * @brief [SpatialTest] 반지름이 0 이하인 원 질의는 빈 결과다(감사 A — 음수를 제곱해 양수 반지름처럼 걸렸다). `BVHTree3D::querySphere` 와 같은 규칙이다
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DCircleWithNonPositiveRadiusFindsNothing )
{
    const SlotHandle  eHere = SlotHandle::make( 1, 1 );
    SpatialHashGrid2D grid{ 10.0f };
    SpatialHashGrid2DTestAccess::insert( grid, eHere, 0.0f, 0.0f, 4.0f, 4.0f );

    vector<SlotHandle> listHandle;
    grid.queryCircle( 2.0f, 2.0f, 5.0f, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eHere ) );
    grid.queryCircle( 2.0f, 2.0f, -5.0f, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );
    grid.queryCircle( 2.0f, 2.0f, 0.0f, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );

    const AABB box{
        {0.0f, 0.0f, 0.0f},
        {4.0f, 4.0f, 4.0f}
    };
    BVHTree3D bvh;
    bvh.insert( eHere, box );
    bvh.querySphere( float3{ 2.0f, 2.0f, 2.0f }, 5.0f, listHandle );
    SW_EXPECT_TRUE( containsHandle( listHandle, eHere ) );
    bvh.querySphere( float3{ 2.0f, 2.0f, 2.0f }, -5.0f, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );
}

/**
 * @brief [SpatialTest] 넘친 핸들 여럿 가운데 하나를 빼면 끝의 핸들이 그 자리로 옮겨 온다 — 옮겨 온 핸들의 경계 고치기와 빼기가 제 자리를 찾는다(감사 B)
 * @details 넘친 목록은 핸들 → 자리 표로 찾는다(예전에는 옮기기 · 빼기마다 목록을 훑었다). 표가 옮겨 온 핸들의 자리를 고치지 않으면 다음 고치기가 목록 밖을 쓴다.
 */
SW_TEST_CASE( SpatialTest, SpatialHashGrid2DOversizedHandlesKeepTheirPlaceThroughSwapRemoval )
{
    constexpr uint32  kHandleCount = 5;
    SpatialHashGrid2D grid{ 2.0f };
    for ( uint32 index = 0; index < kHandleCount; ++index )
    {
        SpatialHashGrid2DTestAccess::insert( grid, SlotHandle::make( index + 1, 1 ), 0.0f, 0.0f, 200.0f, 200.0f ); // 101 x 101 셀 — 상한을 넘는다
    }
    const SlotHandle eFirst = SlotHandle::make( 1, 1 );
    const SlotHandle eLast  = SlotHandle::make( kHandleCount, 1 );

    grid.remove( eFirst );
    grid.update( eLast, 0.5f, 0.5f, 200.5f, 200.5f ); // 덮는 셀은 그대로라 경계 사본만 고치는 길이다

    vector<SlotHandle> listHandle;
    SpatialHashGrid2DTestAccess::queryAABB( grid, 0.1f, 0.1f, 0.2f, 0.2f, listHandle );
    SW_EXPECT_EQUAL( size_t{ kHandleCount - 2 }, listHandle.size() );
    SW_EXPECT_FALSE( containsHandle( listHandle, eFirst ) );
    SW_EXPECT_FALSE( containsHandle( listHandle, eLast ) ); // 새 경계는 이 상자 밖이다

    SpatialHashGrid2DTestAccess::queryAABB( grid, 200.2f, 200.2f, 200.4f, 200.4f, listHandle );
    SW_EXPECT_EQUAL( size_t{ 1 }, listHandle.size() );
    SW_EXPECT_TRUE( containsHandle( listHandle, eLast ) );

    grid.remove( eLast );
    SpatialHashGrid2DTestAccess::queryAABB( grid, 200.2f, 200.2f, 200.4f, 200.4f, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );

    for ( uint32 index = 1; index + 1 < kHandleCount; ++index )
    {
        grid.remove( SlotHandle::make( index + 1, 1 ) );
    }
    SW_EXPECT_EQUAL( size_t{ 0 }, SpatialHashGrid2DTestAccess::getHandleCount( grid ) );
    SpatialHashGrid2DTestAccess::queryAABB( grid, 1.0f, 1.0f, 2.0f, 2.0f, listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );
}

/**
 * @brief [SpatialTest] 일괄 구성도 `insert` 처럼 무효 핸들을 단언하고 넣지 않으며, 겹친 핸들은 검사 구성에서 단언한다(감사 C)
 */
SW_TEST_CASE( SpatialTest, BVHTree3DBuildDropsInvalidAndReportsDuplicateHandles )
{
    const AABB box{
        {0.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 1.0f}
    };
    const SlotHandle eValid = SlotHandle::make( 1, 1 );
    BVHTree3D        bvh;
    {
        const test::ScopedAssertCapture capture;
        bvh.build( vector<BVHTree3D::BuildItem>{
            BVHTree3D::BuildItem{      eValid, box},
            BVHTree3D::BuildItem{SlotHandle{}, box}
        } );
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, BVHTree3DTestAccess::getHandleCount( bvh ) );
    vector<SlotHandle> listHandle;
    BVHTree3DTestAccess::queryAABB( bvh, box, listHandle );
    SW_EXPECT_EQUAL( size_t{ 1 }, listHandle.size() );
    SW_EXPECT_TRUE( containsHandle( listHandle, eValid ) );

    const test::ScopedAssertCapture capture;
    bvh.build( vector<BVHTree3D::BuildItem>{
        BVHTree3D::BuildItem{eValid, box},
        BVHTree3D::BuildItem{eValid, box}
    } );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    SW_EXPECT_EQUAL( size_t{ 2 }, BVHTree3DTestAccess::getHandleCount( bvh ) ); // 겹친 잎을 고르는 값은 없다 — 부르는 쪽의 계약 위반을 알릴 뿐이다
}

SW_TEST_FILE_END()
