#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessRegistry.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIBindlessRegistryRange )

// 한 번호 공간을 구간으로 나눈 두 표(Vulkan UAV: RW 텍스처 배열 칸 수 미만은 텍스처, 그 위는 버퍼)가 서로의 구간을 쓰지 않는다.

using namespace sw;

/**
 * @brief [RHIBindlessRegistryRangeTest] 첫 번호를 준 표는 그 번호부터 내고, 비운 뒤에도 그 번호로 되감는다
 * @details 변이: `clear` 가 0 으로 되감으면 버퍼 UAV 가 RW 텍스처 구간의 번호를 받아 진다.
 */
SW_TEST_CASE( RHIBindlessRegistryRangeTest, FirstIndexSurvivesClear )
{
    RHIBindlessRegistry<RHIBufferHandle, RHIBindlessBufferOwnerOf> upper{ 8, 4 };
    SW_EXPECT_EQUAL( RHIDescriptorIndex{ 4 }, upper.allocate( RHIBufferHandle{ 1 } ) );
    upper.clear();
    SW_EXPECT_EQUAL( RHIDescriptorIndex{ 4 }, upper.allocate( RHIBufferHandle{ 2 } ) );
}

/**
 * @brief [RHIBindlessRegistryRangeTest] 아래 구간이 버퍼로 가득 차도 위 구간 표와 상관없이 아래 구간 번호를 낸다
 * @details 예전 Vulkan 은 한 발급기를 나눠 버퍼 UAV 가 1024 개를 넘게 살면 텍스처 UAV 번호가 배열 밖으로 나가 등록이 줄줄이 실패했다.
 */
SW_TEST_CASE( RHIBindlessRegistryRangeTest, LowerRangeIsNotTakenByUpper )
{
    RHIBindlessRegistry<RHIBufferHandle, RHIBindlessBufferOwnerOf> lower{ 2 };
    RHIBindlessRegistry<RHIBufferHandle, RHIBindlessBufferOwnerOf> upper{ 64, 2 };
    for ( uint64 handle = 1; handle <= 10; ++handle )
    {
        SW_EXPECT_TRUE( upper.allocate( RHIBufferHandle{ handle } ) >= RHIDescriptorIndex{ 2 } );
    }
    SW_EXPECT_EQUAL( RHIDescriptorIndex{ 0 }, lower.allocate( RHIBufferHandle{ 100 } ) );
    SW_EXPECT_EQUAL( RHIDescriptorIndex{ 1 }, lower.allocate( RHIBufferHandle{ 101 } ) );
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, lower.allocate( RHIBufferHandle{ 102 } ) ); // 아래 구간 상한
}

SW_TEST_FILE_END()
