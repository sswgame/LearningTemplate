#include "pch.h"

#include "Foundation/Network/Replication/NetInterestGrid.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNetInterestGrid )

using namespace sw;

namespace
{
    /** @struct NetInterestGridTestAccess @brief `NetInterestGrid` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetInterestGridTestAccess
    {
        static constexpr const utf8* kLeaveRadiusField = "_leaveRadius";

        static float32 getLeaveRadius( const NetInterestGrid& self ) { return test::ReflectedFieldRead::read<float32>( self, kLeaveRadiusField ); }
    };
} // namespace

/**
 * @brief [NetInterestGridTest] 들어오는 반경 안만 새로 보일 후보이고, 나가는 반경 밖으로 가야 빠진다(히스테리시스). 높이(Y)는 거리에 들지 않는다
 */
SW_TEST_CASE( NetInterestGridTest, EnterAndLeaveRadiiFormAHysteresisBand )
{
    NetInterestGrid grid;
    SW_REQUIRE_TRUE( grid.initialize( 8.0f, 10.0f, 15.0f ).has_value() );
    grid.setPoint( 1, float3{ 5.0f, 100.0f, 0.0f } ); // 안쪽(높이는 무시)
    grid.setPoint( 2, float3{ 12.0f, 0.0f, 0.0f } );  // 띠 안 — 새로 보이지는 않지만 보이던 것은 남는다
    grid.setPoint( 3, float3{ 0.0f, 0.0f, -20.0f } ); // 바깥

    vector<SlotHandle> listKey;
    const float3       center{ 0.0f, 0.0f, 0.0f };
    grid.queryEntering( center, listKey );
    SW_REQUIRE_EQUAL( size_t( 1 ), listKey.size() );
    SW_EXPECT_EQUAL( uint32( 1 ), NetInterestGrid::getNetObjectID( listKey[0] ) );
    SW_EXPECT_FALSE( grid.isOutsideLeaveRadius( center, float3{ 12.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( grid.isOutsideLeaveRadius( center, float3{ 0.0f, 0.0f, -20.0f } ) );

    grid.removePoint( 1 );
    grid.queryEntering( center, listKey );
    SW_EXPECT_TRUE( listKey.empty() );
}

/**
 * @brief [NetInterestGridTest] 나가는 반경이 들어오는 반경보다 작은 설정은 맞춰 받지 않고 거절하며, 앞의 설정을 그대로 둔다
 */
SW_TEST_CASE( NetInterestGridTest, ALeaveRadiusBelowTheEnterRadiusIsRefused )
{
    NetInterestGrid grid;
    SW_REQUIRE_TRUE( grid.initialize( 8.0f, 10.0f, 15.0f ).has_value() );
    const expected<void> narrower = grid.initialize( 8.0f, 10.0f, 5.0f );
    SW_REQUIRE_FALSE( narrower.has_value() );
    SW_EXPECT_TRUE( narrower.error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_FALSE( grid.initialize( 0.0f, 10.0f, 15.0f ).has_value() );
    SW_EXPECT_EQUAL( 15.0f, NetInterestGridTestAccess::getLeaveRadius( grid ) );
    // NaN 은 모든 비교가 거짓이라 `<= 0` 을 지났다(고치기 전에는 NaN 칸 크기가 받아졌다). 무한 반경도 거절한다.
    SW_EXPECT_FALSE( grid.initialize( std::numeric_limits<float32>::quiet_NaN(), 10.0f, 15.0f ).has_value() );
    SW_EXPECT_FALSE( grid.initialize( 8.0f, 10.0f, std::numeric_limits<float32>::infinity() ).has_value() );
    SW_EXPECT_EQUAL( 15.0f, NetInterestGridTestAccess::getLeaveRadius( grid ) );
}

/** @brief [NetInterestGridTest] 우선도는 거리 0 에서 중요도 그대로이고 거리 10 에서 반이 되며, 멀어질수록 줄기만 한다 */
SW_TEST_CASE( NetInterestGridTest, PriorityFallsWithDistance )
{
    SW_EXPECT_NEAR( 4.0f, NetInterestGrid::computeDistancePriority( 4.0f, 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 2.0f, NetInterestGrid::computeDistancePriority( 4.0f, 10.0f ), 1.0e-6f );
    float32 previous = NetInterestGrid::computeDistancePriority( 4.0f, 0.0f );
    for ( const float32 distance : { 1.0f, 5.0f, 20.0f, 100.0f, 1000.0f } )
    {
        const float32 priority = NetInterestGrid::computeDistancePriority( 4.0f, distance );
        SW_EXPECT_TRUE( 0.0f < priority && priority < previous );
        previous = priority;
    }
}

SW_TEST_FILE_END()
