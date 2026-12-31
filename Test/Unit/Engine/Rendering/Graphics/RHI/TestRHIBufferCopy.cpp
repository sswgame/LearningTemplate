#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHIBufferCopy )

// 버퍼 구간 복사(정점 풀이 GPU 원본에서 채운다): 명령 리스트 계약의 인자가 그대로 기록된다(가짜 리스트가 받은 순서대로 적는다).

using namespace sw;

/** @brief [RHIBufferCopyTest] copyBufferRegion 은 도착 · 원본 · 오프셋 · 크기를 그대로 기록한다. 변이: 인자 순서를 바꾸면(원본 ↔ 도착) 단언이 진다. */
SW_TEST_CASE( RHIBufferCopyTest, CopyRegionRecordsArguments )
{
    test::FakeRHICommandList list{ 0 };
    list.copyBufferRegion( RHIBufferHandle{ 7 }, 1200, RHIBufferHandle{ 3 }, 48, 960 );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), list._listBufferCopy.size() );
    const test::FakeRHICommandList::BufferCopy& copy = list._listBufferCopy[0];
    SW_EXPECT_EQUAL( static_cast<RHIBufferHandle>( 7 ), copy._destination );
    SW_EXPECT_EQUAL( uint64{ 1200 }, copy._destinationOffset );
    SW_EXPECT_EQUAL( static_cast<RHIBufferHandle>( 3 ), copy._source );
    SW_EXPECT_EQUAL( uint64{ 48 }, copy._sourceOffset );
    SW_EXPECT_EQUAL( uint64{ 960 }, copy._sizeBytes );
}

/**
 * @brief [RHIBufferCopyTest] 버퍼 끝을 넘는 구간 복사는 어느 백엔드에도 닿지 않고 알린다 — 끝에 딱 맞는 복사는 나간다
 * @details 변이: 검사가 크기만 보고 오프셋을 빼면 둘째 · 셋째 복사가 백엔드에 닿아 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, CopyOutsideABufferIsRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    device.recordBufferType( RHIBufferHandle{ 1 }, RHIBufferType::Vertex );
    device.recordBufferType( RHIBufferHandle{ 2 }, RHIBufferType::GPUVertex );
    SW_EXPECT_LOG( "RHI.CopyBufferRegionOutside" );
    context.copyBufferRegion( RHIBufferHandle{ 2 }, 192, RHIBufferHandle{ 1 }, 0, 64 );
    SW_EXPECT_EQUAL( 1u, context._copyRegionCount );
    context.copyBufferRegion( RHIBufferHandle{ 2 }, 196, RHIBufferHandle{ 1 }, 0, 64 ); // 도착이 4 바이트 넘친다
    context.copyBufferRegion( RHIBufferHandle{ 2 }, 0, RHIBufferHandle{ 1 }, 256, 4 );  // 원본 끝에서 읽는다
    SW_EXPECT_EQUAL( 1u, context._copyRegionCount );
}

/**
 * @brief [RHIBufferCopyTest] 버퍼 간 복사 검사는 4 바이트 배수의 오프셋 · 크기만 받고, 같은 버퍼 · 놓은 핸들은 알리지 않고 비운다. 입구도 정렬 밖 복사를 백엔드에 넘기지 않는다
 * @details WebGPU 만 보던 정렬을 다섯 백엔드가 같이 거절한다. 변이: 검사가 원본 · 도착 오프셋이나 크기 중 하나라도 보지 않으면 그 줄이 통과해 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, CopyRegionMustAlign )
{
    const RHIBufferHandle source{ 1 };
    const RHIBufferHandle destination{ 2 };
    SW_EXPECT_FALSE( RHICheckedBufferCopy::check( destination, 64, 60, source, 64, 0, 4, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedBufferCopy::check( destination, 64, 0, destination, 64, 16, 16, "test" ).isEmpty() ); // 같은 버퍼
    SW_EXPECT_TRUE( RHICheckedBufferCopy::check( destination, 0, 0, source, 64, 0, 16, "test" ).isEmpty() );        // 놓은 도착
    SW_EXPECT_LOG( "RHI.CopyBufferRegionUnaligned" );
    SW_EXPECT_TRUE( RHICheckedBufferCopy::check( destination, 64, 0, source, 64, 2, 16, "test" ).isEmpty() ); // 원본 오프셋 2
    SW_EXPECT_TRUE( RHICheckedBufferCopy::check( destination, 64, 2, source, 64, 0, 16, "test" ).isEmpty() ); // 도착 오프셋 2
    SW_EXPECT_TRUE( RHICheckedBufferCopy::check( destination, 64, 0, source, 64, 0, 6, "test" ).isEmpty() );  // 크기 6

    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHIBufferHandle       from = device.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle       to   = device.makeBuffer( RHIBufferType::Structured );
    context.copyBufferRegion( to, 0, from, 0, 6 );
    SW_EXPECT_EQUAL( 0u, context._copyRegionCount );
    context.copyBufferRegion( to, 4, from, 8, 12 );
    SW_EXPECT_EQUAL( 1u, context._copyRegionCount );
}

/**
 * @brief [RHIBufferCopyTest] 종류 표는 핸들의 세대까지 맞아야 안다 — 칸을 다시 쓴 새 핸들의 종류가 옛 핸들에 보이지 않는다
 * @details 변이: 칸 번호만 보면 옛 핸들이 새 버퍼의 종류로 통과해 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, BufferTypeFollowsHandleGeneration )
{
    test::FakeRHIDevice    factory;
    const RHIBufferHandle  stale{ ( uint64{ 1 } << 32 ) | 5 };
    const RHIBufferHandle  reused{ ( uint64{ 2 } << 32 ) | 5 };
    const RHIBufferTypeSet allowed{ RHIBufferType::Structured };
    factory.recordBufferType( stale, RHIBufferType::Structured );
    factory.recordBufferType( reused, RHIBufferType::Structured );
    SW_EXPECT_LOG( "RHI.BufferTypeRejected" );
    SW_EXPECT_FALSE( RHICheckedUAVBarrier::check( &factory, reused, allowed, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedUAVBarrier::check( &factory, stale, allowed, "test" ).isEmpty() );
}

/**
 * @brief [RHIBufferCopyTest] UAV 배리어 검사는 팩터리가 받은 종류의 버퍼만 담고, 팩터리가 없으면 비운다
 * @details 변이: 검사가 팩터리 판정을 보지 않으면 상수 버퍼 · 팩터리 없는 줄이 차서 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, UAVBarrierCheckFollowsFactoryType )
{
    test::FakeRHIDevice    factory;
    const RHIBufferHandle  structured = factory.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle  constant   = factory.makeBuffer( RHIBufferType::Constant );
    const RHIBufferTypeSet allowed{ RHIBufferType::Structured };
    SW_EXPECT_LOG( "RHI.BufferTypeRejected" );
    const RHICheckedUAVBarrier barrier = RHICheckedUAVBarrier::check( &factory, structured, allowed, "test" );
    SW_EXPECT_FALSE( barrier.isEmpty() );
    SW_EXPECT_EQUAL( structured, barrier.getBuffer() );
    SW_EXPECT_TRUE( RHICheckedUAVBarrier::check( &factory, constant, allowed, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedUAVBarrier::check( nullptr, structured, allowed, "test" ).isEmpty() );
}

/**
 * @brief [RHIBufferCopyTest] 복사 · 간접 인자 · 되읽기 입구는 만든 입구의 종류로 거절한다 — 상수 · 읽기 버퍼는 원본이, 내용을 담은 정점 · 인덱스 버퍼와 상수 버퍼는 도착이, 구조 버퍼가 아닌 것은 간접 인자가 못 된다
 * @details Vulkan 의 상수 버퍼에는 TRANSFER_SRC 가 없고 WebGPU 는 용도 없는 버퍼를 넣으면 프레임 기록 전체를 버린다. 놓은 핸들은 종류가 지워져 거절된다.
 *          변이: 입구가 종류를 보지 않으면 백엔드 수가 올라 진다. 장치가 놓을 때 종류를 지우지 않으면 마지막 복사가 나가 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, BufferTypeDecidesCopyIndirectAndReadback )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHIBufferHandle       structured = device.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle       constant   = device.makeBuffer( RHIBufferType::Constant );
    const RHIBufferHandle       index      = device.makeBuffer( RHIBufferType::Index );
    const RHIBufferHandle       gpuIndex   = device.makeBuffer( RHIBufferType::GPUIndex );
    const RHIBufferHandle       vertex     = device.makeBuffer( RHIBufferType::Vertex );
    const RHIBufferHandle       readback   = device.makeBuffer( RHIBufferType::Readback );
    const RHIBufferHandle       released   = device.makeBuffer( RHIBufferType::Structured );
    SW_EXPECT_LOG( "RHI.BufferTypeRejected" );

    context.copyBufferRegion( structured, 0, constant, 0, 16 ); // 원본이 상수 버퍼
    context.copyBufferRegion( index, 0, structured, 0, 16 );    // 도착이 내용을 담은 인덱스 버퍼
    context.copyBufferRegion( vertex, 0, structured, 0, 16 );   // 도착이 내용을 담은 정점 버퍼
    SW_EXPECT_EQUAL( 0u, context._copyRegionCount );
    context.copyBufferRegion( structured, 0, vertex, 0, 16 );
    SW_EXPECT_EQUAL( 1u, context._copyRegionCount );
    context.copyBufferRegion( gpuIndex, 0, index, 0, 16 ); // 렌더 프록시 → 정점 풀
    context.copyBufferRegion( structured, 0, gpuIndex, 0, 16 ); // 옛 풀이 원본이다
    SW_EXPECT_EQUAL( 3u, context._copyRegionCount );

    context.copyBufferToReadback( constant, readback, 16 ); // 원본이 상수 버퍼
    context.copyBufferToReadback( structured, vertex, 16 ); // 도착이 읽기 버퍼가 아니다
    SW_EXPECT_EQUAL( 0u, context._readbackCopyBytes );
    context.copyBufferToReadback( structured, readback, 16 );
    SW_EXPECT_EQUAL( 16u, context._readbackCopyBytes );

    uint8 arrDestination[16]{};
    SW_EXPECT_FALSE( device.readReadbackBuffer( structured, 16, arrDestination ) );
    SW_EXPECT_EQUAL( 0u, device._readbackReadCount );

    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear ) );
    context.drawIndirect( vertex, 0, 1, nullptr, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
    context.drawIndirect( structured, 0, 1, nullptr, 0 );
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
    context.endRenderPass();

    const uint8 arrConstant[16]{};
    context.updateConstantBuffer( structured, arrConstant, sizeof( arrConstant ) ); // 상수 버퍼가 아니다
    SW_EXPECT_EQUAL( 0u, context._constantWriteCount );
    context.updateConstantBuffer( constant, arrConstant, sizeof( arrConstant ) );
    SW_EXPECT_EQUAL( 1u, context._constantWriteCount );

    device.releaseHandle( released );
    context.copyBufferRegion( structured, 0, released, 0, 16 );
    SW_EXPECT_EQUAL( 3u, context._copyRegionCount );
}

/**
 * @brief [RHIBufferCopyTest] 간접 인자 검사는 끝에 딱 맞는 인자만 받고, 한 바이트라도 넘거나 4 의 배수가 아닌 오프셋은 거절한다(개수 버퍼도 같다)
 * @details 변이: 커맨드 수를 곱하지 않으면 둘째가, 정렬을 보지 않으면 셋째가, 개수 버퍼 끝을 보지 않으면 넷째가 통과해 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, IndirectArgsMustFitAndAlign )
{
    const RHIBufferHandle args{ 1 };
    const RHIBufferHandle count{ 2 };
    constexpr uint32      kStride = sizeof( RHIDrawIndirectCommand );
    SW_EXPECT_FALSE( RHICheckedIndirectArgs::check( args, uint64{ 4 } * kStride, kStride, 3, kStride, count, 8, 4, "test" ).isEmpty() );
    SW_EXPECT_LOG( "RHI.IndirectArgsOutside" );
    SW_EXPECT_LOG( "RHI.IndirectArgsUnaligned" );
    SW_EXPECT_TRUE( RHICheckedIndirectArgs::check( args, uint64{ 4 } * kStride, kStride, 4, kStride, nullptr, 0, 0, "test" ).isEmpty() ); // 끝을 16 바이트 넘는다
    SW_EXPECT_TRUE( RHICheckedIndirectArgs::check( args, uint64{ 4 } * kStride, 2, 1, kStride, nullptr, 0, 0, "test" ).isEmpty() );       // 오프셋 2
    SW_EXPECT_TRUE( RHICheckedIndirectArgs::check( args, uint64{ 4 } * kStride, 0, 1, kStride, count, 8, 6, "test" ).isEmpty() );         // 개수 오프셋 6
    SW_EXPECT_TRUE( RHICheckedIndirectArgs::check( args, uint64{ 4 } * kStride, 0, 1, kStride, count, 8, 8, "test" ).isEmpty() );         // 개수가 버퍼 끝 뒤
    // 개수 버퍼가 없으면 그 오프셋은 보지 않는다. 놓은 핸들(바이트 0)은 알리지 않고 비운다.
    SW_EXPECT_FALSE( RHICheckedIndirectArgs::check( args, kStride, 0, 1, kStride, nullptr, 0, 3, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedIndirectArgs::check( args, 0, 0, 1, kStride, nullptr, 0, 0, "test" ).isEmpty() );
}

/**
 * @brief [RHIBufferCopyTest] 범위 밖 간접 그리기 · 디스패치는 백엔드에 닿지 않고, 거절된 디스패치는 열린 패스를 닫지 않는다
 * @details 가짜 버퍼는 256 바이트다. 변이: 입구가 `validateIndirectArgs` 를 부르지 않으면 드로우 · 디스패치 수가 올라 진다.
 *          디스패치가 검사 전에 패스를 닫으면 끝 수가 올라 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, IndirectArgsOutsideABufferAreRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHIBufferHandle       structured = device.makeBuffer( RHIBufferType::Structured );
    SW_EXPECT_LOG( "RHI.IndirectArgsOutside" );
    SW_EXPECT_LOG( "RHI.IndirectArgsUnaligned" );

    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear ) );
    context.drawIndirect( structured, 0, 16, nullptr, 0 );  // 16 x 16 B = 256 B, 끝에 딱 맞다
    context.drawIndirect( structured, 16, 16, nullptr, 0 ); // 16 바이트 넘친다
    context.drawIndirect( structured, 2, 1, nullptr, 0 );   // 정렬 밖
    context.drawIndirect( structured, 0, 1, structured, 256 );
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
    constexpr uint32 kLastDispatch = 256u - static_cast<uint32>( sizeof( RHIDispatchIndirectCommand ) );
    context.dispatchIndirect( structured, kLastDispatch + 4 );
    SW_EXPECT_EQUAL( 0u, context._dispatchNativeCount );
    SW_EXPECT_EQUAL( 0u, context._endNativeCount );
    context.endRenderPass(); // 받아들일 디스패치가 열린 패스를 닫으면 RHI.RenderPassInterrupted 다(f9c7d257bf) — 정상 순서로 닫고 낸다
    context.dispatchIndirect( structured, kLastDispatch );
    SW_EXPECT_EQUAL( 1u, context._dispatchNativeCount );
}

/**
 * @brief [RHIBufferCopyTest] 간접 그리기 · 디스패치는 받은 인자 버퍼와 개수 버퍼를 이번 프레임의 버퍼 쓰임으로 적고, 거절한 인자 버퍼는 적지 않는다
 * @details 다른 스레드의 버퍼 갱신 판정(`RHIContractValidator::recordBufferUpload`)이 이 기록을 읽는다. 변이: 입구가 `recordIndirectArgsUse` 를 부르지 않으면 뒤의 단언 셋이 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, IndirectArgsAreRecordedAsBufferUse )
{
    if constexpr ( RHIContractValidator::kEnabled == false )
        return; // 배포 구성은 버퍼 쓰임을 적지 않는다
    test::FakeRHIDevice            device;
    test::FakeRHICommandContext    context{ device };
    const RHIBufferHandle          outside = device.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle          args    = device.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle          count   = device.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle          compute = device.makeBuffer( RHIBufferType::Structured );
    RHIUploadLog<RHIBufferHandle>& log     = RHIDeviceTestAccess::getBufferUploadLog( device );
    log.beginFrame();
    SW_EXPECT_LOG( "RHI.IndirectArgsOutside" );

    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear ) );
    context.drawIndirect( outside, 16, 16, nullptr, 0 ); // 16 바이트 넘친다
    SW_EXPECT_FALSE( log.hasRecordedUse( outside ) );
    context.drawIndirect( args, 0, 1, count, 0 );
    context.endRenderPass();
    context.dispatchIndirect( compute, 0 );
    SW_EXPECT_TRUE( log.hasRecordedUse( args ) );
    SW_EXPECT_TRUE( log.hasRecordedUse( count ) );
    SW_EXPECT_TRUE( log.hasRecordedUse( compute ) );
    log.endFrame();
}

/**
 * @brief [RHIBufferCopyTest] 버퍼 UAV 배리어는 핸들 0 · 구조 버퍼가 아닌 것을 알리고 버린다(텍스처 판 `uavBarrierTexture` 와 같다)
 * @details 변이: 입구가 종류를 보지 않으면 배리어 수가 올라 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, UAVBarrierTakesOnlyStructuredBuffers )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHIBufferHandle       structured = device.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle       constant   = device.makeBuffer( RHIBufferType::Constant );
    SW_EXPECT_LOG( "RHI.BufferTypeRejected" );
    context.uavBarrier( RHIBufferHandle{ 0 } );
    context.uavBarrier( constant );
    SW_EXPECT_EQUAL( 0u, context._uavBarrierNativeCount );
    context.uavBarrier( structured );
    SW_EXPECT_EQUAL( 1u, context._uavBarrierNativeCount );
}

/**
 * @brief [RHIBufferCopyTest] 장치가 만들지 않은 PSO 를 걸고 장치가 만들지 않은 버퍼로 간접 인자 · 배리어를 내면 종류를 알 수 없어 알리고 버린다
 * @details 변이: `setComputePipelineState` 가 모르는 PSO 의 셰이더 정보를 확인 없이 읽으면 죽고, `validateBufferType` 가 모르는 핸들을 받으면 백엔드 수가 올라 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, UnknownHandlesAreRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.BufferTypeRejected" );
    context.setComputePipelineState( RHIPipelineStateHandle{ 1 } );
    context.dispatchIndirect( RHIBufferHandle{ 1 }, 0 );
    context.uavBarrier( RHIBufferHandle{ 1 } );
    SW_EXPECT_EQUAL( 0u, context._dispatchNativeCount );
    SW_EXPECT_EQUAL( 0u, context._uavBarrierNativeCount );
}

/**
 * @brief [RHIBufferCopyTest] 버퍼 갱신은 상수 · 되읽기 버퍼를 빼고 받고, SRV 는 구조 · 상수 버퍼만, UAV 는 구조 버퍼만 받는다
 * @details 부르는 곳 전수: 갱신은 RHIStructuredBuffer · GPUDeformPool · GPUScene(모두 구조 버퍼)과 GPUMeshVertexPool(GPU 정점 · 인덱스 버퍼), SRV 는 RHIStructuredBuffer · RHIConstantBuffer, UAV 는 RHIStructuredBuffer 다.
 *          변이: 입구가 종류를 보지 않으면 백엔드 수가 올라 진다.
 */
SW_TEST_CASE( RHIBufferCopyTest, BufferTypeDecidesUpdateAndBindlessViews )
{
    test::FakeRHIDevice   factory;
    const RHIBufferHandle structured = factory.makeBuffer( RHIBufferType::Structured );
    const RHIBufferHandle gpuVertex  = factory.makeBuffer( RHIBufferType::GPUVertex );
    const RHIBufferHandle constant   = factory.makeBuffer( RHIBufferType::Constant );
    const RHIBufferHandle index      = factory.makeBuffer( RHIBufferType::Index );
    const RHIBufferHandle gpuIndex   = factory.makeBuffer( RHIBufferType::GPUIndex );
    const RHIBufferHandle vertex     = factory.makeBuffer( RHIBufferType::Vertex );
    const uint32          value      = 1;
    SW_EXPECT_LOG( "RHI.BufferTypeRejected" );

    const RHIBufferHandle readback = factory.makeBuffer( RHIBufferType::Readback );
    SW_EXPECT_TRUE( factory.updateBuffer( readback, &value, sizeof( value ) ) == RHISubmitResult::Rejected );
    SW_EXPECT_TRUE( factory.updateBuffer( constant, &value, sizeof( value ) ) == RHISubmitResult::Rejected );
    SW_EXPECT_EQUAL( 0u, factory._bufferUpdateCount );
    SW_EXPECT_TRUE( factory.updateBuffer( structured, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( factory.updateBuffer( gpuVertex, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( factory.updateBuffer( vertex, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( factory.updateBuffer( index, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( factory.updateBuffer( gpuIndex, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( 5u, factory._bufferUpdateCount );
    // 백엔드의 `Busy` 는 그대로 부르는 쪽에 간다(다음 프레임에 다시 낸다).
    factory._bufferUpdateResult = RHISubmitResult::Busy;
    SW_EXPECT_TRUE( factory.updateBuffer( structured, &value, sizeof( value ) ) == RHISubmitResult::Busy );

    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( vertex ) == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( structured ) != kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferSRV( constant ) != kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferUAV( constant ) == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferUAV( gpuVertex ) == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( factory.registerBindlessBufferUAV( structured ) != kInvalidDescriptorIndex );
}

SW_TEST_FILE_END()
