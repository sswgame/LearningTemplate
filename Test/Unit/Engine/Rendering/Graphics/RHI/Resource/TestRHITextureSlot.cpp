/**
 * @file TestRHITextureSlot.cpp
 * @brief 텍스처 칸(`RHITextureSlot`)이 같은 모양이면 다시 만들지 않고, 뷰 하나라도 못 만들면 아무것도 남기지 않고, 뷰를 먼저 놓는가입니다(가짜 디바이스).
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHITextureSlot )

using namespace sw;

namespace
{
    /** @brief SRV · UAV 를 가진 렌더 타깃 서술입니다. */
    RHITextureDesc makeDesc( uint32 width )
    {
        RHITextureDesc desc      = RHITextureDesc::makeColorTarget( width, 16, RHIFormat::R16G16B16A16_FLOAT );
        desc._bIsUnorderedAccess = SW_TRUE;
        return desc;
    }
} // namespace

/**
 * @brief [RHITextureSlotTest] 같은 모양이면 그대로 두고(Kept) 크기 · 뷰가 다르면 다시 만든다(Created). 뷰를 먼저 놓고 텍스처를 놓는다
 * @details 변이: 크기 비교를 빼면 다시 만든 핸들 단언이, 텍스처를 먼저 놓으면 차례 단언이, Kept 와 Created 를 섞으면 결과 단언이 진다.
 */
SW_TEST_CASE( RHITextureSlotTest, RecreatesOnlyWhenTheShapeChanges )
{
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    RHITextureSlot slot;
    SW_REQUIRE_TRUE( slot.ensure( device, makeDesc( 32 ), "Slot" ) == RHITextureEnsureResult::Created );
    const RHITextureHandle first = slot._texture;
    SW_EXPECT_TRUE( slot._srv != kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( slot._uav != kInvalidDescriptorIndex );
    SW_REQUIRE_TRUE( slot.ensure( device, makeDesc( 32 ), "Slot" ) == RHITextureEnsureResult::Kept ); // 같은 모양은 내용을 남긴다
    SW_EXPECT_TRUE( slot._texture == first );
    SW_EXPECT_TRUE( device._listReleaseStep.empty() );

    SW_REQUIRE_TRUE( slot.ensure( device, makeDesc( 64 ), "Slot" ) == RHITextureEnsureResult::Created );
    SW_EXPECT_FALSE( slot._texture == first );
    SW_EXPECT_EQUAL( 64u, slot._desc._width );
    RHITextureDesc withoutUAV      = makeDesc( 64 );
    withoutUAV._bIsUnorderedAccess = SW_FALSE;
    SW_REQUIRE_TRUE( slot.ensure( device, withoutUAV, "Slot" ) == RHITextureEnsureResult::Created );
    SW_EXPECT_TRUE( slot._uav == kInvalidDescriptorIndex );

    device._listReleaseStep.clear();
    slot.release( &device );
    SW_EXPECT_FALSE( slot.isValid() );
    SW_REQUIRE_FALSE( device._listReleaseStep.empty() );
    SW_EXPECT_EQUAL( string( "srv" ), string( device._listReleaseStep[0] ) ); // 뷰가 텍스처보다 먼저
}

/**
 * @brief [RHITextureSlotTest] 형식 · 크기 · 뷰가 같아도 밉 수 · 렌더 타깃 용도가 다르면 다시 만든다
 * @details 변이: 비교를 형식 · 너비 · 높이 · 뷰로 줄이면 두 단언이 Kept 를 받아 진다.
 */
SW_TEST_CASE( RHITextureSlotTest, RecreatesWhenMipsOrUsageChange )
{
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    RHITextureSlot slot;
    SW_REQUIRE_TRUE( slot.ensure( device, makeDesc( 32 ), "Slot" ) == RHITextureEnsureResult::Created );
    RHITextureDesc withMips = makeDesc( 32 );
    withMips._mipLevels     = 2;
    SW_EXPECT_TRUE( slot.ensure( device, withMips, "Slot" ) == RHITextureEnsureResult::Created );
    RHITextureDesc notTarget   = withMips;
    notTarget._bIsRenderTarget = SW_FALSE;
    SW_EXPECT_TRUE( slot.ensure( device, notTarget, "Slot" ) == RHITextureEnsureResult::Created );
    SW_EXPECT_TRUE( slot.ensure( device, notTarget, "Slot" ) == RHITextureEnsureResult::Kept );
    slot.release( &device );
}

/**
 * @brief [RHITextureSlotTest] 요청한 뷰 하나라도 등록하지 못하면 텍스처까지 놓고 Failed 다 — 반쪽 칸이 남지 않는다
 * @details 변이: 실패 때 놓지 않으면 `isValid` 단언이 진다.
 */
SW_TEST_CASE( RHITextureSlotTest, PartialViewFailureLeavesNothing )
{
    SW_EXPECT_LOG( "RHI.BindlessRegisterFailed" );
    test::FakeRHIDevice device;
    device._nextTexture     = 1;
    device._bFailTextureUAV = true;
    RHITextureSlot slot;
    SW_EXPECT_TRUE( slot.ensure( device, makeDesc( 32 ), "Slot" ) == RHITextureEnsureResult::Failed );
    SW_EXPECT_FALSE( slot.isValid() );
    SW_EXPECT_TRUE( slot._srv == kInvalidDescriptorIndex );

    device._nextTexture = 0; // 텍스처를 만들지 못한다
    SW_EXPECT_TRUE( slot.ensure( device, makeDesc( 32 ), "Slot" ) == RHITextureEnsureResult::Failed );
    SW_EXPECT_FALSE( slot.isValid() );
}

/**
 * @brief [RHITextureSlotTest] 구조 버퍼도 요청한 UAV 를 못 만들면 버퍼까지 놓고 false 다 — 텍스처 칸과 같은 규칙
 * @details 변이: 등록 결과를 보지 않으면 `ensureCapacity` 가 true 를 돌려 진다.
 */
SW_TEST_CASE( RHITextureSlotTest, StructuredBufferViewFailureLeavesNothing )
{
    SW_EXPECT_LOG( "RHI.BindlessRegisterFailed" );
    test::FakeRHIDevice device;
    device._bFailBufferUAV = SW_TRUE;
    RHIStructuredBuffer buffer;
    const RHIBufferUsage usage = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource | RHIBufferUsage::UnorderedAccess;
    SW_EXPECT_FALSE( buffer.ensureCapacity( &device, sizeof( uint32 ), 4, usage, true, true, nullptr ) );
    SW_EXPECT_FALSE( buffer.isValid() );
    SW_EXPECT_TRUE( buffer._srv == kInvalidDescriptorIndex );
}

/**
 * @brief [RHITextureSlotTest] 첫 내용을 올리지 못한 구조 버퍼는 만들기 실패다 — 내용이 정해지지 않은 핸들이 성공으로 나가지 않는다
 * @details 변이: 실패를 로그로만 남기고 핸들을 돌려주면 null 단언이 진다.
 */
SW_TEST_CASE( RHITextureSlotTest, StructuredBufferInitialContentFailureFailsCreation )
{
    SW_EXPECT_LOG( "RHI.BufferInitialContentFailed" );
    test::FakeRHIDevice device;
    device._bufferUpdateResult = RHISubmitResult::Rejected;
    const uint32  arrValue[4]{ 1, 2, 3, 4 };
    RHIBufferDesc desc{};
    desc._elementSize  = sizeof( uint32 );
    desc._elementCount = 4;
    desc._sizeBytes    = sizeof( arrValue );
    desc._usage        = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource;
    desc._pInitialData = arrValue;
    SW_EXPECT_TRUE( RHIDeviceTestAccess::createBufferNative( device, desc ) == nullptr ); // 백엔드 생성이 공용 `uploadInitialContent` 를 거친다
}

/** @brief [RHITextureSlotTest] 소유 형식은 옮기기만 되고, 옮긴 원본은 비어 두 번 놓지 않는다. 변이: 옮기기가 원본을 비우지 않으면 놓기가 두 번 불려 진다. */
SW_TEST_CASE( RHITextureSlotTest, MoveLeavesTheSourceEmpty )
{
    static_assert( std::is_copy_constructible_v<RHITextureSlot> == false && std::is_copy_constructible_v<RHIStructuredBuffer> == false );
    static_assert( std::is_copy_constructible_v<RHIConstantBuffer> == false && std::is_copy_constructible_v<RHIGeometryBuffer> == false );
    static_assert( std::is_copy_constructible_v<RHIPipelineState> == false );
    static_assert( std::is_default_constructible_v<RHIResourceCreateKey> == false && std::is_aggregate_v<RHIResourceCreateKey> == false );

    RHITextureSlot slot;
    slot._texture = RHITextureHandle{ 5 };
    slot._srv     = RHITextureSRVIndex{ 3 };
    RHITextureSlot moved{ std::move( slot ) };
    SW_EXPECT_FALSE( slot.isValid() );
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, slot._srv );
    SW_EXPECT_TRUE( moved._texture == RHITextureHandle{ 5 } );
    moved.release( nullptr ); // 디바이스가 없으면 값만 잊는다
}

SW_TEST_FILE_END()
