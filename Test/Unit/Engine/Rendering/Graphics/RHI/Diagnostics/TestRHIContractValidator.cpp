/**
 * @file TestRHIContractValidator.cpp
 * @brief 공통 입구 계약 검사(`RHIContractValidator`)의 상수 버퍼 이중 쓰기 판정 테스트입니다(nogpu).
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHIContractValidator )

using namespace sw;

/**
 * @brief [RHIContractValidatorTest] 한 프레임에 같은 구간의 두 번째 쓰기는 거절로 답하고, 다른 버퍼 · 다른 구간과 다음 프레임의 쓰기는 받는다(R-12).
 * @details DX12 · Vulkan · GL 은 두 번째 쓰기가 같은 프레임 슬롯을 덮어 앞 드로우도 마지막 값을 읽는다. 배포 구성은 판정하지 않아 늘 true 라 건너뛴다.
 */
SW_TEST_CASE( RHIContractValidatorTest, SecondConstantBufferWriteInAFrameIsRejected )
{
    if constexpr ( RHIContractValidator::kEnabled == false )
        return;
    SW_EXPECT_LOG( "RHI.ConstantBufferRewrittenInFrame" ); // 거절하는 쓰기마다 오류를 남긴다
    test::FakeRHIDevice       device;
    const RHIDrawDiagnostics& diagnostics = device.getDrawDiagnostics();
    RHIContractValidator      validator;
    constexpr RHIBufferHandle kBufferA{ 0x100000001ull };
    constexpr RHIBufferHandle kBufferB{ 0x100000002ull };
    validator.beginFrame( true );
    SW_EXPECT_TRUE( validator.recordConstantBufferWrite( kBufferA, 0, diagnostics ) );
    SW_EXPECT_TRUE( validator.recordConstantBufferWrite( kBufferB, 0, diagnostics ) );
    SW_EXPECT_FALSE( validator.recordConstantBufferWrite( kBufferA, 0, diagnostics ) );
    SW_EXPECT_TRUE( validator.recordConstantBufferWrite( kBufferA, 256, diagnostics ) ); // 같은 페이지의 다른 구간
    SW_EXPECT_FALSE( validator.recordConstantBufferWrite( kBufferA, 256, diagnostics ) );
    validator.endFrame();

    // 그리지 않는 프레임(bFrameStarted 거짓)도 상수 버퍼 기록은 비운다.
    validator.beginFrame( false );
    SW_EXPECT_TRUE( validator.recordConstantBufferWrite( kBufferA, 0, diagnostics ) );
    SW_EXPECT_FALSE( validator.recordConstantBufferWrite( kBufferA, 0, diagnostics ) );
}

SW_TEST_FILE_END()
