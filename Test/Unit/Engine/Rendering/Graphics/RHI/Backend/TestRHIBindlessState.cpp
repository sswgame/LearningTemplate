#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessState.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIBindlessState )

// 번호 표의 변경 값(`findChangeSerial`)은 번호가 가리키는 것이 바뀌었을 수 있으면 달라진다. WebGPU 컨텍스트가 이 값이 같으면 바인드 그룹 항목을 다시 풀지 않는다.

using namespace sw;

/**
 * @brief [RHIBindlessStateTest] 빌린 칸만 가리키는 자원을 놓아도 변경 값이 오른다
 * @details 변이: `releaseOwnedBy` 가 놓기 횟수를 올리지 않으면, 빌린 칸은 남아 표 시리얼이 그대로라 진다.
 */
SW_TEST_CASE( RHIBindlessStateTest, ReleasingAResourceWithOnlyBorrowedSlotsChangesTheSerial )
{
    RHIBindlessState<RHIBindlessResourceEntry, RHIBindlessResourceEntry, RHIBindlessResourceEntry> state;

    const RHIDescriptorIndex index = state.reserveTextureIndex();
    SW_EXPECT_TRUE( state.activateReservedTexture( index, RHIBindlessResourceEntry{ RHIBufferHandle{ 0 }, RHITextureHandle{ 7 } } ) );
    const uint64 serial = state.findChangeSerial();

    state.releaseOwnedBy( RHITextureHandle{ 7 } );
    SW_EXPECT_TRUE( state.isLive( RHIBindlessIndexSpace::Texture, index ) ); // 빌린 칸은 남는다
    SW_EXPECT_TRUE( serial < state.findChangeSerial() );

    const uint64 afterTexture = state.findChangeSerial();
    state.releaseOwnedBy( RHIBufferHandle{ 9 } );
    SW_EXPECT_TRUE( afterTexture < state.findChangeSerial() );
}

SW_TEST_FILE_END()
