/**
 * @file TestBindlessIndexValidator.cpp
 * @brief 런타임 쪽 bindless 검사 칸 테스트입니다 — 검사가 붙지 않은 디바이스는 묻지 않고, 구조 버퍼 원소 크기는 디바이스의 표에 적힌다.
 * @details 검사 겹(`BindlessIndexValidationLayer`)의 판정은 개발 모듈 테스트(Test/Unit/Dev/Tools/Client/Render)가 본다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestBindlessIndexValidator )

using namespace sw;

/**
 * @brief [BindlessIndexValidatorTest] 검사 칸이 걸리지 않은 디바이스는 묻지 않는다 — 죽은 번호도 통과하고 켜져 있지 않다고 답한다
 * @details RHI 밖에서 선 디바이스(테스트 목)의 길이다. 디바이스가 없는 자리도 검사하지 않는다(부르는 쪽이 디바이스를 못 준 경로).
 */
SW_TEST_CASE( BindlessIndexValidatorTest, BaseValidatesNothing )
{
    test::FakeRHIDevice          device;
    const BindlessIndexCheckSite site{ &device, hashed_string( "ForwardTransparent" ) };
    const hashed_string          shadowField{ "g_ShadowMapIndex" };
    SW_EXPECT_FALSE( site.isEnabled() );
    SW_EXPECT_TRUE( device.findBindlessIndexValidator() == nullptr );
    SW_EXPECT_TRUE( site.validate( RHITextureSRVIndex{ 4 }, shadowField ) );
    SW_EXPECT_TRUE( site.validateStride( shadowField, 80, RHIBufferSRVIndex{ 6 } ) );

    const BindlessIndexCheckSite noDevice{};
    SW_EXPECT_FALSE( noDevice.isEnabled() );
    SW_EXPECT_TRUE( noDevice.validate( RHITextureSRVIndex{ 4 }, shadowField ) );
}

/**
 * @brief [BindlessIndexValidatorTest] 구조 버퍼는 만들 때 원소 크기를 디바이스에 적고 놓을 때 잊는다 — 핸들로 등록해도 검사에서 빠지지 않는다
 * @details 변이: `RHIStructuredBuffer` 가 적지 않으면(예전처럼 등록하는 쪽이 크기를 넘기면) 인스턴스 · 배치 · 머티리얼 버퍼의 어긋남이 보고되지 않는다.
 *          검사 겹은 개발 기능이 늦게 붙어도 그 전에 만든 버퍼를 보도록 이 표를 읽는다.
 */
SW_TEST_CASE( BindlessIndexValidatorTest, StructuredBufferRecordsItsStride )
{
    test::FakeRHIDevice device;
    device._bufferSRV = RHIBufferSRVIndex{ 11 };
    RHIStructuredBuffer buffer;
    SW_REQUIRE_TRUE( buffer.ensureCapacity( &device, 48, 4, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource, true, false, nullptr ) );
    const RHIBufferSRVIndex first = buffer._srv;
    SW_REQUIRE_TRUE( first != kInvalidDescriptorIndex );
    SW_EXPECT_EQUAL( 48u, device.getBufferStrideTable().find( first ) );

    // 원소 크기가 바뀌면 다시 만들고 새 크기를 적는다.
    SW_REQUIRE_TRUE( buffer.ensureCapacity( &device, 64, 4, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource, true, false, nullptr ) );
    const RHIBufferSRVIndex second = buffer._srv;
    SW_EXPECT_EQUAL( 64u, device.getBufferStrideTable().find( second ) );

    buffer.release( &device );
    SW_EXPECT_EQUAL( 0u, device.getBufferStrideTable().find( second ) );
}

SW_TEST_FILE_END()
