#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRHIStructuredBufferRegions )

using namespace sw;

namespace
{
    /** @struct RHIStructuredBufferTestAccess @brief `RHIStructuredBuffer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHIStructuredBufferTestAccess
    {
        static constexpr const utf8* kCoalesceDirtyRegions = "coalesceDirtyRegions";
        static constexpr const utf8* kCollectChangedRegions = "collectChangedRegions";

        static void coalesceDirtyRegions( vector<RHIBufferCopyRegion>& inoutListRegion, uint32 byteSize ) { test::ReflectedMethod<void( vector<RHIBufferCopyRegion>&, uint32 )>::callStatic<RHIStructuredBuffer>( kCoalesceDirtyRegions, inoutListRegion, byteSize ); }
        static void collectChangedRegions( const void* pPrevious, uint32 previousCount, const void* pCurrent, uint32 currentCount, uint32 stride, vector<RHIBufferCopyRegion>& outListRegion ) { test::ReflectedMethod<void( const void*, uint32, const void*, uint32, uint32, vector<RHIBufferCopyRegion>& )>::callStatic<RHIStructuredBuffer>( kCollectChangedRegions, pPrevious, previousCount, pCurrent, currentCount, stride, outListRegion ); }
    };
} // namespace

/** @brief [RHIStructuredBufferRegionsTest] 같은 배열은 조각이 없고, 바뀐 원소 하나는 그 원소만의 조각입니다(원본 · 목적 오프셋이 같다). */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, SingleChangedElement )
{
    const uint32                arrPrevious[6]{ 1, 2, 3, 4, 5, 6 };
    uint32                      arrCurrent[6]{ 1, 2, 3, 4, 5, 6 };
    vector<RHIBufferCopyRegion> listRegion;
    RHIStructuredBufferTestAccess::collectChangedRegions( arrPrevious, 6, arrCurrent, 6, sizeof( uint32 ), listRegion );
    SW_EXPECT_TRUE( listRegion.empty() );

    arrCurrent[3] = 40;
    RHIStructuredBufferTestAccess::collectChangedRegions( arrPrevious, 6, arrCurrent, 6, sizeof( uint32 ), listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sourceOffset, 12u );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 12u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 4u );
}

/** @brief [RHIStructuredBufferRegionsTest] 이번 배열이 더 길면 늘어난 꼬리는 모두 바뀐 것이고, 지난 배열이 없으면 통째로 한 조각입니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, GrownTailAndNoPrevious )
{
    const uint32                arrPrevious[2]{ 7, 8 };
    const uint32                arrCurrent[4]{ 7, 8, 9, 10 };
    vector<RHIBufferCopyRegion> listRegion;
    RHIStructuredBufferTestAccess::collectChangedRegions( arrPrevious, 2, arrCurrent, 4, sizeof( uint32 ), listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 8u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 8u );

    RHIStructuredBufferTestAccess::collectChangedRegions( nullptr, 0, arrCurrent, 4, sizeof( uint32 ), listRegion );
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

/** @brief [RHIStructuredBufferRegionsTest] 한 칸 걸러 바뀐 192 바이트 원소 300 칸은 8000 칸 전부가 아니라 그 범위 한 조각입니다. 차례가 뒤섞여 들어와도 같습니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, EveryOtherSlotCoalescesIntoOneRegion )
{
    constexpr uint32            kStride    = 192;
    constexpr uint32            kByteSize  = 8000u * kStride;
    vector<RHIBufferCopyRegion> listRegion = {};
    for ( uint32 index = 0; index < 300u; ++index )
    {
        const uint32 offset = ( 299u - index ) * 2u * kStride;
        listRegion.push_back( RHIBufferCopyRegion{ offset, offset, kStride } );
    }
    RHIStructuredBufferTestAccess::coalesceDirtyRegions( listRegion, kByteSize );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._destinationOffset, 0u );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 599u * kStride );
}

/** @brief [RHIStructuredBufferRegionsTest] 사이가 붙일 거리 이하면 한 조각이고, 넘게 흩어진 칸은 따로 남습니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, ScatteredSlotsStaySeparate )
{
    constexpr uint32            kGap = RHIStructuredBuffer::kDirtyMergeGapBytes;
    vector<RHIBufferCopyRegion> listRegion{
        RHIBufferCopyRegion{ 4 * kGap,  4 * kGap, 16},
        RHIBufferCopyRegion{        0,         0, 16},
        RHIBufferCopyRegion{16 + kGap, 16 + kGap, 16}
    };
    RHIStructuredBufferTestAccess::coalesceDirtyRegions( listRegion, 1000u * kGap );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 32u + kGap );
    SW_EXPECT_EQUAL( listRegion[1]._destinationOffset, 4u * kGap );
}

/** @brief [RHIStructuredBufferRegionsTest] 건너뛰는 바이트가 전체의 1/`kFullUploadFraction` 이하면 전체 한 조각이고, 아래면 그대로입니다. */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, MostlyDirtyBecomesFullUpload )
{
    vector<RHIBufferCopyRegion> listRegion{
        RHIBufferCopyRegion{0, 0, 80000}
    };
    RHIStructuredBufferTestAccess::coalesceDirtyRegions( listRegion, 100000u );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 100000u );

    listRegion = {
        RHIBufferCopyRegion{ 0, 0, 40000 }
    };
    RHIStructuredBufferTestAccess::coalesceDirtyRegions( listRegion, 100000u );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 40000u );
}

/** @brief [RHIStructuredBufferRegionsTest] 원본 · 목적 오프셋이 다른 조각은 가깝거나 전체 비율을 넘어도 손대지 않습니다(사이 바이트가 원본의 그 자리에 없다). */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, DifferentOffsetsAreNeverCoalesced )
{
    vector<RHIBufferCopyRegion> listRegion{
        RHIBufferCopyRegion{ 0, 64, 64},
        RHIBufferCopyRegion{80, 96 + 32, 64}
    };
    RHIStructuredBufferTestAccess::coalesceDirtyRegions( listRegion, 192u );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 64u );
    SW_EXPECT_EQUAL( listRegion[1]._sourceOffset, 80u );
}

/**
 * @brief [RHIStructuredBufferRegionsTest] 조각이 상한(`kMaxUploadRegionCount`)을 넘으면 간격을 넓혀 가까운 것부터 붙이고, 전체 올림은 여전히 바이트로 정한다
 * @details 2032 B 떨어진 두 칸의 짝 200 개를 8 KB 마다 둔다. 1024 B 로는 400 조각이고 두 배(2048 B)에서 짝만 붙는다. 변이: 상한 반복을 빼면 400 이다.
 */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, RegionCountAboveCapWidensTheGap )
{
    constexpr uint32 kPairCount  = 200;
    constexpr uint32 kPairStride = 8192;

    vector<RHIBufferCopyRegion> listRegion;
    for ( uint32 pairIndex = 0; pairIndex < kPairCount; ++pairIndex )
    {
        const uint32 first = pairIndex * kPairStride;
        listRegion.push_back( RHIBufferCopyRegion{ first, first, 16 } );
        listRegion.push_back( RHIBufferCopyRegion{ first + 2048, first + 2048, 16 } );
    }
    RHIStructuredBufferTestAccess::coalesceDirtyRegions( listRegion, kPairCount * kPairStride );

    SW_EXPECT_TRUE( listRegion.size() <= RHIStructuredBuffer::kMaxUploadRegionCount );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( kPairCount ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 2064u );
}

/**
 * @brief [RHIStructuredBufferRegionsTest] 모을 때 붙이기는 붙일 거리 이하만 늘리고, 전체 문턱 판정은 건너뛰는 몫이 1/`kFullUploadFraction` 이하일 때 참입니다
 * @details 변이: 모을 때 붙이지 않으면 한 칸 걸러 바뀐 원소 500 개가 500 조각이다.
 */
SW_TEST_CASE( RHIStructuredBufferRegionsTest, CollectionMergesNearRunsAndThresholdIsByBytes )
{
    uint32 arrPrevious[1000]{};
    uint32 arrCurrent[1000]{};
    for ( uint32 index = 0; index < 1000u; index += 2u )
    {
        arrCurrent[index] = 1;
    }
    vector<RHIBufferCopyRegion> listRegion;
    RHIStructuredBufferTestAccess::collectChangedRegions( arrPrevious, 1000, arrCurrent, 1000, sizeof( uint32 ), listRegion );
    SW_REQUIRE_EQUAL( listRegion.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listRegion[0]._sizeBytes, 999u * 4u );

    SW_EXPECT_TRUE( RHIStructuredBuffer::shouldUploadWhole( 75000u, 100000u ) );
    SW_EXPECT_FALSE( RHIStructuredBuffer::shouldUploadWhole( 74999u, 100000u ) );
    SW_EXPECT_FALSE( RHIStructuredBuffer::shouldUploadWhole( 0u, 100000u ) );
}

SW_TEST_FILE_END()
