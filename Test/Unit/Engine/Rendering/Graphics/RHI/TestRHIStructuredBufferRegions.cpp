#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHIStructuredBuffer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIStructuredBufferRegions )

using namespace sw;

/** @brief [RHIStructuredBufferRegionsTest] 같은 배열은 조각이 없고, 바뀐 원소 하나는 그 원소만의 조각입니다(원본 · 목적 오프셋이 같다). */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, SingleChangedElement )
{
    const uint32                arrPrevious[6]{ 1, 2, 3, 4, 5, 6 };
    uint32                      arrCurrent[6]{ 1, 2, 3, 4, 5, 6 };
    vector<RHIBufferCopyRegion> listRegion;
    RHIStructuredBuffer::collectChangedRegions( arrPrevious, 6, arrCurrent, 6, sizeof( uint32 ), 0, listRegion );
    SW_EXPECT_TRUE( listRegion.empty() );

    arrCurrent[3] = 40;
    RHIStructuredBuffer::collectChangedRegions( arrPrevious, 6, arrCurrent, 6, sizeof( uint32 ), 0, listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sourceOffset, 12u );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 12u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 4u );
}

/** @brief [RHIStructuredBufferRegionsTest] 사이가 붙일 거리 이하인 두 구간은 한 조각이고, 넘으면 두 조각입니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, MergesRunsWithinTheGap )
{
    const uint32                arrPrevious[8]{ 0, 0, 0, 0, 0, 0, 0, 0 };
    const uint32                arrCurrent[8]{ 1, 0, 0, 1, 0, 0, 0, 0 };
    vector<RHIBufferCopyRegion> listRegion;
    RHIStructuredBuffer::collectChangedRegions( arrPrevious, 8, arrCurrent, 8, sizeof( uint32 ), 2, listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 0u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 16u ); // 원소 0..3

    RHIStructuredBuffer::collectChangedRegions( arrPrevious, 8, arrCurrent, 8, sizeof( uint32 ), 1, listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listRegion[1]._destinationOffset, 12u );
    SW_EXPECT_EQUAL( listRegion[1]._sizeBytes, 4u );
}

/** @brief [RHIStructuredBufferRegionsTest] 이번 배열이 더 길면 늘어난 꼬리는 모두 바뀐 것이고, 지난 배열이 없으면 통째로 한 조각입니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, GrownTailAndNoPrevious )
{
    const uint32                arrPrevious[2]{ 7, 8 };
    const uint32                arrCurrent[4]{ 7, 8, 9, 10 };
    vector<RHIBufferCopyRegion> listRegion;
    RHIStructuredBuffer::collectChangedRegions( arrPrevious, 2, arrCurrent, 4, sizeof( uint32 ), 0, listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 8u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 8u );

    RHIStructuredBuffer::collectChangedRegions( nullptr, 0, arrCurrent, 4, sizeof( uint32 ), 0, listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 0u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 16u );
}

/** @brief [RHIStructuredBufferRegionsTest] 조각 붙이기: 원본 · 목적이 둘 다 마지막 조각 끝에 이어지면 늘리고, 한쪽만 이어지면 새 조각입니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, AppendRegionMergesOnlyWhenBothSidesContinue )
{
    vector<RHIBufferCopyRegion> listRegion;
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 0, 64, 16 } );
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 16, 80, 32 } );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sourceOffset, 0u );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 64u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 48u );

    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 48, 256, 16 } ); // 원본만 이어진다
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 128, 272, 16 } ); // 목적만 이어진다
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 3 ) );
    SW_EXPECT_EQUAL( listRegion[1]._destinationOffset, 256u );
    SW_EXPECT_EQUAL( listRegion[2]._sourceOffset, 128u );
    SW_EXPECT_EQUAL( listRegion[2]._sizeBytes, 16u );
}

/**
 * @brief [RHIStructuredBufferRegionsTest] 조각 붙이기의 간격: 원본 · 목적 간격이 같고 한도 이하면 사이 바이트까지 한 조각이고, 간격이 서로 다르거나 한도를 넘거나 앞서지 않으면 새 조각입니다.
 */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, AppendRegionMergesAcrossAnEqualGapWithinTheLimit )
{
    vector<RHIBufferCopyRegion> listRegion;
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 0, 64, 16 }, 8 );
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 24, 88, 8 }, 8 ); // 두 쪽 모두 8 바이트 떨어져 있다
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 32u );

    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 48, 112, 8 }, 8 ); // 16 바이트 — 한도 밖
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 60, 130, 4 }, 8 ); // 간격이 서로 다르다
    RHIBufferCopyRegion::append( listRegion, RHIBufferCopyRegion{ 0, 140, 4 }, 8 );  // 원본이 앞서지 않는다
    SW_EXPECT_EQUAL( listRegion.size(), static_cast<size_t>( 4 ) );
    SW_EXPECT_EQUAL( RHIBufferCopyRegion::sumBytes( listRegion ), 32u + 8u + 4u + 4u );
}

SW_TEST_FILE_END()
