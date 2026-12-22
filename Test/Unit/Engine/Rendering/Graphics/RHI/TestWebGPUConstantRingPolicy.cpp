/**
 * @file TestWebGPUConstantRingPolicy.cpp
 * @brief WebGPU 상수 링 규칙(`WebGPUConstantRingPolicy`) — 끝난 링을 다시 쓰는지, 칸이 쓰는 바이트를 덮는지.
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/WebGPU/WebGPUConstantRingPolicy.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWebGPUConstantRingPolicy )

using namespace sw;

namespace
{
    struct FakeRing
    {
        uint64 _capacity{ 0 };
        uint64 _retireSerial{ 0 };
    };
} // namespace

/**
 * @brief [WebGPUConstantRingPolicyTest] 링이 차면 GPU 가 끝낸 링 가운데 칸이 들어가는 링을 고르고, 이번 프레임 링 · 작은 링은 건너뛴다
 * @details 링이 차면 끝난 링을 찾지 않고 늘 새 링을 만들어 프레임마다 링이 하나씩 늘었다. 변이: 완료 비교를 빼면 둘째 단언이, 용량 비교를 빼면 셋째 단언이 진다.
 */
SW_TEST_CASE( WebGPUConstantRingPolicyTest, FindReusableRingSkipsBusyAndSmallRings )
{
    constexpr uint64       kRing = WebGPUConstantRingPolicy::kRingBytes;
    const vector<FakeRing> listRing{ FakeRing{ kRing, 9 }, FakeRing{ kRing, 3 }, FakeRing{ kRing * 2, 2 } };
    SW_EXPECT_EQUAL( 0u, WebGPUConstantRingPolicy::findReusableRing( listRing, 9, 0 ) );
    SW_EXPECT_EQUAL( 1u, WebGPUConstantRingPolicy::findReusableRing( listRing, 5, 256 ) );     // 프레임 9 는 아직 GPU 에 있다
    SW_EXPECT_EQUAL( 2u, WebGPUConstantRingPolicy::findReusableRing( listRing, 5, kRing + 1 ) ); // 큰 칸은 큰 링에만
    SW_EXPECT_EQUAL( 3u, WebGPUConstantRingPolicy::findReusableRing( listRing, 1, 0 ) );       // 끝난 링이 없으면 링 수
}

/**
 * @brief [WebGPUConstantRingPolicyTest] 칸 크기는 묶는 크기를 정렬한 값이고, 쓰는 바이트가 더 크면 단언하고 그 바이트를 덮는다
 * @details 칸 크기를 묶는 크기로만 잡아 쓰는 바이트가 크면 다음 칸을 덮었다. 변이: 큰 쪽을 고르지 않으면 셋째 단언이, 단언을 빼면 넷째 단언이 진다.
 */
SW_TEST_CASE( WebGPUConstantRingPolicyTest, SliceStrideCoversWrittenBytes )
{
    SW_EXPECT_EQUAL( uint64{ 256 }, WebGPUConstantRingPolicy::getSliceStride( 16, 16 ) );
    SW_EXPECT_EQUAL( uint64{ 512 }, WebGPUConstantRingPolicy::getSliceStride( 100, 300 ) );
    test::ScopedAssertCapture assertCapture;
    SW_EXPECT_EQUAL( uint64{ 512 }, WebGPUConstantRingPolicy::getSliceStride( 300, 256 ) );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}

SW_TEST_FILE_END()
