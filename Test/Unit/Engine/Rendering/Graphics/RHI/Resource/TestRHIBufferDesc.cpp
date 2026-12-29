/**
 * @file TestRHIBufferDesc.cpp
 * @brief 범용 버퍼 서술(`RHIBufferDesc`)이 비거나 틀리면 값을 지어내지 않고 거절되는가 · 장치 기동 서술(`RHIDeviceDesc`)의 깃발이 꺼진 채로 서는가입니다(nogpu).
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/AsyncBufferReadback.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/IRHIDeviceTestAccess.h"

SW_TEST_FILE_BEGIN( TestRHIBufferDesc )

using namespace sw;

/**
 * @brief [RHIBufferDescTest] 빈 서술 · 곱이 맞지 않는 크기 · 다른 종류(정점 · 인덱스 · 상수)는 거절한다
 * @details 변이: 옛 기본 구현(원소 0 → 4 바이트 · 1 개)으로 되돌리면 빈 서술이 맞는 서술이 되어 첫 단언이 진다.
 */
SW_TEST_CASE( RHIBufferDescTest, InvalidDescIsRejectedWithoutInventingValues )
{
    SW_EXPECT_LOG( "RHI.BufferDescSize" );
    SW_EXPECT_LOG( "RHI.BufferDescOtherType" );
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isValidBufferDesc( RHIBufferDesc{}, "createBuffer" ) );

    RHIBufferDesc mismatched{};
    mismatched._elementSize  = 16;
    mismatched._elementCount = 4;
    mismatched._sizeBytes    = 60;
    mismatched._usage        = RHIBufferUsage::Structured;
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isValidBufferDesc( mismatched, "createBuffer" ) );

    RHIBufferDesc constant{};
    constant._elementSize  = 16;
    constant._elementCount = 4;
    constant._sizeBytes    = 64;
    constant._usage        = RHIBufferUsage::Constant;
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isValidBufferDesc( constant, "createBuffer" ) );
}

/**
 * @brief [RHIBufferDescTest] 간접 인자 버퍼는 원시 버퍼만 받고, 원시 버퍼는 구조 꼴이 아니며 크기가 32 비트 단어의 배수다
 * @details D3D11 은 ALLOW_RAW_VIEWS 버퍼에 BUFFER_STRUCTURED 를 줄 수 없다. 구조 꼴을 받으면 셰이더 선언이 백엔드마다 갈린다.
 *          변이: 두 검사 중 하나를 지우면 둘째 · 셋째 · 넷째 단언 중 하나가 진다.
 */
SW_TEST_CASE( RHIBufferDescTest, IndirectArgsMustBeRaw )
{
    SW_EXPECT_LOG( "RHI.BufferDescIndirectNotRaw" );
    SW_EXPECT_LOG( "RHI.BufferDescRawShape" );
    RHIBufferDesc desc{};
    desc._elementSize  = 20;
    desc._elementCount = 4;
    desc._sizeBytes    = 80;
    desc._usage        = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw;
    SW_EXPECT_TRUE( IRHIDeviceTestAccess::isValidBufferDesc( desc, "createBuffer" ) );

    desc._usage = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs;
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isValidBufferDesc( desc, "createBuffer" ) );
    desc._usage = RHIBufferUsage::Structured | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw;
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isValidBufferDesc( desc, "createBuffer" ) );

    RHIBufferDesc oddRaw{};
    oddRaw._elementSize  = 2;
    oddRaw._elementCount = 3;
    oddRaw._sizeBytes    = 6;
    oddRaw._usage        = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::Raw;
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isValidBufferDesc( oddRaw, "createBuffer" ) );
}

/**
 * @brief [RHIBufferDescTest] 맞는 서술은 그 원소 크기 · 수 그대로 구조 버퍼를 만든다
 */
SW_TEST_CASE( RHIBufferDescTest, ValidDescCreatesTheExactStructuredBuffer )
{
    test::FakeRHIDevice factory;
    RHIBufferDesc       desc{};
    desc._elementSize  = 16;
    desc._elementCount = 4;
    desc._sizeBytes    = 64;
    desc._usage        = RHIBufferUsage::Structured | RHIBufferUsage::UnorderedAccess;
    SW_EXPECT_NOT_EQUAL( RHIBufferHandle{ 0 }, RHIDeviceTestAccess::createBufferNative( factory, desc ) );
    SW_EXPECT_EQUAL( 1u, factory._structuredCreateCount );
    SW_EXPECT_EQUAL( 4u, factory._lastStructuredElementCount );
}

/**
 * @brief [RHIBufferDescTest] 되읽기 버퍼는 입구가 원소 곱을 검사해 `_sizeBytes` 로 채워 백엔드에 넘기고, 32비트를 넘는 곱은 백엔드에 닿기 전에 거절한다
 * @details 백엔드(DX12 · GL)는 원소 곱을 다시 하지 않고 `_sizeBytes` 만 읽는다. 변이: 입구가 `_sizeBytes` 를 채우지 않으면 첫 단언이 0 으로, 넘침 검사를 빼면 둘째 단언이 진다.
 */
SW_TEST_CASE( RHIBufferDescTest, ReadbackSizeIsCheckedOnceAtTheFront )
{
    test::FakeRHIDevice device;
    AsyncBufferReadback readback;
    SW_REQUIRE_TRUE( readback.initialize( &device, 12, 5 ) );
    SW_EXPECT_EQUAL( 60u, device._lastReadbackBytes );
    readback.shutdown();

    SW_EXPECT_LOG( "RHI.BufferSizeOverflow" );
    SW_EXPECT_LOG( "AsyncBufferReadback.FailedCreateReadbackBuffer" );
    device._lastReadbackBytes = 0;
    SW_EXPECT_FALSE( readback.initialize( &device, 0x10000u, 0x10001u ) );
    SW_EXPECT_EQUAL( 0u, device._lastReadbackBytes );
}

/**
 * @brief [RHIBufferDescTest] 장치 기동 서술은 진단 깃발이 모두 꺼진 채로 서고, 주 스왑체인 서술을 따로 든다
 */
SW_TEST_CASE( RHIBufferDescTest, DeviceDescStartsWithFlagsOff )
{
    const RHIDeviceDesc desc{};
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( desc._bSoftwareAdapter ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( desc._bValidationLayer ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( desc._bDRED ) );
    SW_EXPECT_TRUE( desc._swapChain._pWindowHandle == nullptr );
}

SW_TEST_FILE_END()
