#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/RHI/ContentRecordingRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRHICheckedBufferWrite )

// 버퍼 쓰기의 범위 검사는 공용 입구 한 곳이다(`RHICheckedBufferWrite` · `RHICheckedBufferRegions`). 백엔드 없이 입구에서 거절되는지 본다.

using namespace sw;

namespace
{
    /** @brief 장치가 이번 프레임에 센 업로드 바이트입니다(`IRHIDevice::UploadBudget` 의 개발 구성 칸). */
    uint64 readUploadBytes( const IRHIDevice& device )
    {
        const IRHIDevice::UploadBudget& budget = test::ReflectedFieldRead::readReference<IRHIDevice::UploadBudget>( device, "_uploadBudget" );
        return test::ReflectedFieldRead::readReference<atomic<uint64>>( budget, "_bytesThisFrame" ).load();
    }
}

/**
 * @brief [RHICheckedBufferWriteTest] 쓰기 칸 끝에 딱 맞는 쓰기는 만들어지고, 1 바이트라도 넘으면 빈 쓰기다
 * @details 변이: 검사가 오프셋을 빼고 크기만 보면 둘째 쓰기가 만들어져 진다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, WriteMustFitWritableRange )
{
    const uint8 arrData[64]{};
    SW_EXPECT_LOG( "RHI.BufferWriteOutside" );
    const RHICheckedBufferWrite fit = RHICheckedBufferWrite::check( RHIBufferHandle{ 1 }, 256, 192, arrData, 64, "test" );
    SW_REQUIRE_FALSE( fit.isEmpty() );
    SW_EXPECT_EQUAL( 192u, fit.getOffset() );
    SW_EXPECT_EQUAL( uint64{ 64 }, fit.getCapacity() );
    SW_EXPECT_TRUE( RHICheckedBufferWrite::check( RHIBufferHandle{ 1 }, 256, 196, arrData, 64, "test" ).isEmpty() );
}

/** @brief [RHICheckedBufferWriteTest] 핸들 0 · 크기 0 · 놓은 버퍼(쓰기 칸 0)는 알리지 않는 빈 쓰기이고, 원본이 없는 쓰기는 오류다 */
SW_TEST_CASE( RHICheckedBufferWriteTest, EmptyAndMissingSource )
{
    const uint8 arrData[4]{};
    SW_EXPECT_TRUE( RHICheckedBufferWrite::check( RHIBufferHandle{ 0 }, 256, 0, arrData, 4, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedBufferWrite::check( RHIBufferHandle{ 1 }, 256, 0, arrData, 0, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedBufferWrite::check( RHIBufferHandle{ 1 }, 0, 0, arrData, 4, "test" ).isEmpty() );
    SW_EXPECT_LOG( "RHI.BufferWriteSourceMissing" );
    SW_EXPECT_TRUE( RHICheckedBufferWrite::check( RHIBufferHandle{ 1 }, 256, 0, nullptr, 4, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedBufferWriteTest] 한 조각이라도 버퍼를 넘으면 갱신 전체가 빈 값이다(넘는 조각만 빼지 않는다)
 * @details 변이: 넘는 조각만 건너뛰게 바꾸면 갱신이 만들어져 진다. 예전 Vulkan 은 잘라 쓰고 DX12 는 범위 밖 복사를 기록했다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, RegionsOutsideRejectWholeUpdate )
{
    const uint8               arrData[128]{};
    const RHIBufferCopyRegion arrRegion[2]{
        { 0,   0, 64},
        {64, 200, 64}
    }; // 둘째 조각이 버퍼(256 B) 끝을 8 B 넘는다
    SW_EXPECT_LOG( "RHI.BufferWriteOutside" );
    SW_EXPECT_TRUE( RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 256, arrData, sizeof( arrData ), arrRegion, 2, "test" ).isEmpty() );

    const RHICheckedBufferRegions inside = RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 264, arrData, sizeof( arrData ), arrRegion, 2, "test" );
    SW_REQUIRE_FALSE( inside.isEmpty() );
    SW_EXPECT_EQUAL( 2u, inside.getRegionCount() );
    SW_EXPECT_TRUE( inside.getRegionSource( 1 ) == arrData + 64 ); // 원본은 조각의 `_sourceOffset` 을 더한 자리다
}

/**
 * @brief [RHICheckedBufferWriteTest] 조각이 원본 블롭 끝을 넘어 읽으면 버퍼 안이어도 갱신 전체가 빈 값이다
 * @details 변이: 원본 길이 검사를 빼면 갱신이 만들어지고 `BufferUploadQueue::push` 가 원본 밖을 복사한다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, RegionsPastTheSourceRejectWholeUpdate )
{
    const uint8               arrData[64]{};
    const RHIBufferCopyRegion arrRegion[2]{
        { 0, 0, 32},
        {48, 0, 32}
    }; // 둘째 조각이 원본(64 B) 끝을 16 B 넘는다
    SW_EXPECT_LOG( "RHI.BufferWriteSourceOutside" );
    SW_EXPECT_TRUE( RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 256, arrData, sizeof( arrData ), arrRegion, 2, "test" ).isEmpty() );
    SW_EXPECT_FALSE( RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 256, arrData, sizeof( arrData ), arrRegion, 1, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedBufferWriteTest] 오프셋이나 크기가 4 의 배수가 아닌 조각이 하나라도 있으면 갱신 전체가 빈 값이고, 받은 갱신은 조각 크기의 합을 센다
 * @details WebGPU 큐 쓰기 규칙을 입구가 다섯 백엔드에 같이 본다. 변이: 정렬 검사를 빼면 둘째 · 셋째 검사가 만들어져 지고, 합을 빼먹으면 첫 검사의 128 이 틀린다.
 *          팩토리 입구(`updateBufferRegions`)가 검사를 건너뛰면 정렬 밖 갱신이 백엔드에 닿아 마지막 단언이 진다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, RegionsMustBeFourByteAligned )
{
    const uint8               arrData[128]{};
    const RHIBufferCopyRegion arrAligned[2]{
        { 0,  0, 64},
        {64, 64, 64}
    };
    const RHIBufferCopyRegion     unalignedSize{ 0, 0, 6 };
    const RHIBufferCopyRegion     unalignedOffset{ 0, 2, 8 };
    const RHICheckedBufferRegions aligned = RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 256, arrData, sizeof( arrData ), arrAligned, 2, "test" );
    SW_REQUIRE_FALSE( aligned.isEmpty() );
    SW_EXPECT_EQUAL( uint64{ 128 }, aligned.getTotalBytes() );
    SW_EXPECT_LOG( "RHI.BufferRegionUnaligned" );
    SW_EXPECT_TRUE( RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 256, arrData, sizeof( arrData ), &unalignedSize, 1, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedBufferRegions::check( RHIBufferHandle{ 1 }, 256, arrData, sizeof( arrData ), &unalignedOffset, 1, "test" ).isEmpty() );

    test::FakeRHIDevice factory;
    factory._bufferAccessBytes = 256;
    factory.recordBufferType( RHIBufferHandle{ 1 }, RHIBufferType::Structured );
    SW_EXPECT_TRUE( factory.updateBufferRegions( RHIBufferHandle{ 1 }, arrData, sizeof( arrData ), &unalignedOffset, 1 ) == RHISubmitResult::Rejected );
    SW_EXPECT_EQUAL( 0u, factory._bufferUpdateCount );
}

/**
 * @brief [RHICheckedBufferWriteTest] 팩토리 입구는 범위 밖 구조 · 기하 버퍼 갱신과 페이지 밖 구간 쓰기를 백엔드에 넘기지 않는다
 * @details 변이: 입구가 검사를 건너뛰고 `…Native` 를 바로 부르면 백엔드 수가 올라 진다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, FactoryEntryRejectsBeforeBackend )
{
    test::FakeRHIDevice factory;
    factory._bufferAccessBytes = 128;
    factory.recordBufferType( RHIBufferHandle{ 1 }, RHIBufferType::Structured );
    factory.recordBufferType( RHIBufferHandle{ 2 }, RHIBufferType::Vertex );
    const uint8 arrData[256]{};
    SW_EXPECT_LOG( "RHI.BufferWriteOutside" );

    SW_EXPECT_TRUE( factory.updateBufferRange( RHIBufferHandle{ 1 }, arrData, 64, 64 ) == RHISubmitResult::Accepted ); // 끝에 딱 맞는다
    SW_EXPECT_EQUAL( 1u, factory._bufferUpdateCount );
    SW_EXPECT_TRUE( factory.updateBufferRange( RHIBufferHandle{ 1 }, arrData, 64, 68 ) == RHISubmitResult::Rejected );
    SW_EXPECT_EQUAL( 1u, factory._bufferUpdateCount );

    const RHIBufferCopyRegion region{ 0, 120, 16 };
    SW_EXPECT_TRUE( factory.updateBufferRegions( RHIBufferHandle{ 2 }, arrData, sizeof( arrData ), &region, 1 ) == RHISubmitResult::Rejected );
    SW_EXPECT_EQUAL( 1u, factory._bufferUpdateCount );
}

/**
 * @brief [RHICheckedBufferWriteTest] 팩토리 입구는 받은(`Accepted`) 버퍼 갱신의 바이트만 장치의 프레임 업로드 예산에 세고, 거절 · `Busy` 인 갱신은 세지 않는다
 * @details 변이: 입구가 `UploadBudget::recordUpload` 를 빼먹거나 검사 앞에서 세거나 백엔드 결과를 보지 않고 세면 합이 64 가 아니다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, FactoryEntryChargesUploadBudget )
{
    test::FakeRHIDevice   device;
    const RHICapabilities capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    device._bufferAccessBytes = 128;
    device.recordBufferType( RHIBufferHandle{ 1 }, RHIBufferType::Structured );
    const uint8 arrData[128]{};
    SW_EXPECT_LOG( "RHI.BufferWriteOutside" );

    SW_EXPECT_TRUE( device.updateBufferRange( RHIBufferHandle{ 1 }, arrData, 64, 64 ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( device.updateBufferRange( RHIBufferHandle{ 1 }, arrData, 64, 68 ) == RHISubmitResult::Rejected ); // 버퍼를 넘는다
    device._bufferUpdateResult = RHISubmitResult::Busy;
    SW_EXPECT_TRUE( device.updateBufferRange( RHIBufferHandle{ 1 }, arrData, 64, 0 ) == RHISubmitResult::Busy ); // 아무것도 쓰지 않았다
    SW_EXPECT_EQUAL( uint64{ 64 }, readUploadBytes( device ) );
    SW_EXPECT_FALSE( device.isUploadBudgetSpent() ); // `initialize` 를 부르지 않은 가짜 장치는 상한이 없다
}

/** @brief [RHICheckedBufferWriteTest] 되읽기 버퍼보다 큰 읽기는 입구가 거절하고 백엔드에 닿지 않는다(Vulkan 만 알리지 않던 것). 변이: 입구 검사를 빼면 읽기 수가 올라 진다. */
SW_TEST_CASE( RHICheckedBufferWriteTest, ReadbackPastEndIsRejected )
{
    test::FakeRHIDevice factory;
    factory._bufferAccessBytes = 16;
    factory.recordBufferType( RHIBufferHandle{ 1 }, RHIBufferType::Readback );
    uint8 arrDestination[32]{};
    SW_EXPECT_LOG( "RHI.ReadbackPastEnd" );
    SW_EXPECT_FALSE( factory.readReadbackBuffer( RHIBufferHandle{ 1 }, 32, arrDestination ) );
    SW_EXPECT_EQUAL( 0u, factory._readbackReadCount );
    SW_EXPECT_TRUE( factory.readReadbackBuffer( RHIBufferHandle{ 1 }, 16, arrDestination ) );
    SW_EXPECT_EQUAL( 1u, factory._readbackReadCount );
}

/**
 * @brief [RHICheckedBufferWriteTest] 되읽기 복사는 4 의 배수로 올린 크기가 두 버퍼 안일 때만 받는다(WebGPU copyBufferToBuffer 규칙을 다섯 백엔드에)
 * @details 변이: 올리지 않으면 6 B 복사가 6 이 되고, 올린 크기를 버퍼와 대지 않으면 6 B 버퍼의 6 B 복사가 만들어져 진다. 같은 버퍼 · 크기 0 · 놓은 핸들도 본다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, ReadbackCopyIsAlignedAndInside )
{
    SW_EXPECT_LOG( "RHI.CopyBufferToReadbackOutside" );
    const RHIBufferHandle          source{ 1 };
    const RHIBufferHandle          readback{ 2 };
    const RHICheckedBufferReadback copy = RHICheckedBufferReadback::check( source, 64, readback, 64, 6, "test" );
    SW_REQUIRE_FALSE( copy.isEmpty() );
    SW_EXPECT_EQUAL( 8u, copy.getCopyBytes() );
    SW_EXPECT_TRUE( RHICheckedBufferReadback::check( source, 6, readback, 64, 6, "test" ).isEmpty() );   // 올린 8 B 가 원본을 넘는다
    SW_EXPECT_TRUE( RHICheckedBufferReadback::check( source, 64, readback, 32, 40, "test" ).isEmpty() ); // 되읽기 버퍼를 넘는다
    SW_EXPECT_TRUE( RHICheckedBufferReadback::check( source, 64, source, 64, 8, "test" ).isEmpty() );    // 같은 버퍼
    SW_EXPECT_TRUE( RHICheckedBufferReadback::check( source, 64, readback, 64, 0, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedBufferReadback::check( source, 0, readback, 64, 8, "test" ).isEmpty() ); // 놓은 핸들

    // 기본 되읽기 몸통(`IRHICommandContext::copyBufferToReadbackNative`)이 넘기는 구간 복사: 원본 → 되읽기, 두 오프셋 0, 올린 크기.
    // 변이: 원본과 도착을 바꿔 적으면 되읽기 버퍼가 원본을 덮는다.
    const RHICheckedBufferCopy region = RHICheckedBufferCopy::fromReadback( copy );
    SW_EXPECT_TRUE( region.getSource() == source );
    SW_EXPECT_TRUE( region.getDestination() == readback );
    SW_EXPECT_EQUAL( uint64{ 0 }, region.getSourceOffset() );
    SW_EXPECT_EQUAL( uint64{ 0 }, region.getDestinationOffset() );
    SW_EXPECT_EQUAL( uint64{ 8 }, region.getSizeBytes() );
}

/**
 * @brief [RHICheckedBufferWriteTest] 공용 문맥(`IRHICommandContext::copyBufferToReadback`)은 검사를 지난 복사만 백엔드에 넘기고, 올린 크기를 넘긴다
 * @details 가짜 문맥의 버퍼는 모두 `_bufferBytes` 바이트다. 변이: 입구가 검사를 건너뛰면 넘는 복사의 바이트가 합에 더해져 진다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, CommandContextChecksReadbackCopyBeforeBackend )
{
    SW_EXPECT_LOG( "RHI.CopyBufferToReadbackOutside" );
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    device.recordBufferType( RHIBufferHandle{ 1 }, RHIBufferType::Structured );
    device.recordBufferType( RHIBufferHandle{ 2 }, RHIBufferType::Readback );
    context._bufferBytes = 16;
    context.copyBufferToReadback( RHIBufferHandle{ 1 }, RHIBufferHandle{ 2 }, 14 );
    context.copyBufferToReadback( RHIBufferHandle{ 1 }, RHIBufferHandle{ 2 }, 20 );
    SW_EXPECT_EQUAL( 16u, context._readbackCopyBytes );
}

/**
 * @brief [RHICheckedBufferWriteTest] 임시 배열을 거치는 `fillBuffer` 는 같은 바이트를 `updateBufferRange` 로 올린 것과 같은 내용 · 예산을 남긴다
 * @details 변이: 기본 `fillBufferNative` 가 채우기 전의 배열을 올리거나 크기를 블록 수로 넘기면 내용 · 바이트 수가 다르다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, FillUploadsSameBytesAsUpdate )
{
    test::ContentRecordingRHIDevice device;
    const RHICapabilities           capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    device._bufferAccessBytes    = 64;
    const RHIBufferHandle filled = device.makeBuffer();
    const RHIBufferHandle copied = device.makeBuffer();
    const uint32          arrValue[5]{ 1, 2, 3, 4, 5 }; // 20 B: 임시 배열 블록(16 B)의 배수가 아니다

    const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&arrValue]( void* pDestination )
    { Memory::copy( pDestination, arrValue, sizeof( arrValue ) ); } );
    SW_EXPECT_TRUE( device.fillBuffer( filled, sizeof( arrValue ), fill ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( device.updateBufferRange( copied, arrValue, sizeof( arrValue ), 0 ) == RHISubmitResult::Accepted );

    SW_REQUIRE_EQUAL( sizeof( arrValue ), device.getContentBytes( filled ) );
    SW_EXPECT_EQUAL( device.getUploadedBytes( copied ), device.getUploadedBytes( filled ) );
    for ( size_t byteOffset = 0; byteOffset < sizeof( arrValue ); byteOffset += sizeof( uint32 ) )
    {
        SW_EXPECT_EQUAL( device.read<uint32>( copied, byteOffset ), device.read<uint32>( filled, byteOffset ) );
    }
    SW_EXPECT_EQUAL( uint64{ 40 }, readUploadBytes( device ) );
}

/**
 * @brief [RHICheckedBufferWriteTest] 채우는 본문이 더 큰 갱신 · 채움을 내도 셋 모두 제 내용이 올라간다(예약과 확정 사이에 업로드 저장소가 커지는 경우의 임시 배열 판)
 * @details 변이: 기본 `fillBufferNative` 가 멤버 배열을 꺼내지 않고 채우면 안쪽 채움이 배열을 다시 잡아 바깥이 죽은 메모리에 쓴다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, UploadInsideFillKeepsBothContents )
{
    test::ContentRecordingRHIDevice device;
    device._bufferAccessBytes    = 4096;
    const RHIBufferHandle outer  = device.makeBuffer();
    const RHIBufferHandle inner  = device.makeBuffer();
    const RHIBufferHandle direct = device.makeBuffer();
    static const uint32   arrDirect[256]{ 9 };

    const RHIBufferFillDelegate fillInner = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, []( void* pDestination )
    { Memory::copy( pDestination, arrDirect, sizeof( arrDirect ) ); } );
    const RHIBufferFillDelegate fillOuter = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&device, &fillInner, inner, direct]( void* pDestination )
    {
        uint32* const pValue = static_cast<uint32*>( pDestination );
        pValue[0]            = 7;
        SW_EXPECT_TRUE( device.fillBuffer( inner, sizeof( arrDirect ), fillInner ) == RHISubmitResult::Accepted );
        SW_EXPECT_TRUE( device.updateBufferRange( direct, arrDirect, sizeof( arrDirect ), 0 ) == RHISubmitResult::Accepted );
        pValue[1] = 8;
    } );
    SW_EXPECT_TRUE( device.fillBuffer( outer, 2 * sizeof( uint32 ), fillOuter ) == RHISubmitResult::Accepted );

    SW_REQUIRE_EQUAL( 2 * sizeof( uint32 ), device.getContentBytes( outer ) );
    SW_EXPECT_EQUAL( 7u, device.read<uint32>( outer, 0 ) );
    SW_EXPECT_EQUAL( 8u, device.read<uint32>( outer, sizeof( uint32 ) ) );
    SW_REQUIRE_EQUAL( sizeof( arrDirect ), device.getContentBytes( inner ) );
    SW_EXPECT_EQUAL( 9u, device.read<uint32>( inner, 0 ) );
    SW_REQUIRE_EQUAL( sizeof( arrDirect ), device.getContentBytes( direct ) );
}

/**
 * @brief [RHICheckedBufferWriteTest] 렌더 스레드 밖의 채움은 부른 때의 바이트를 큐에 담고, 다음 `beginFrame` 이 올리며 예산을 그때 한 번 센다
 * @details 변이: 큐 갈래가 본문을 부르지 않거나 바로 내면 `beginFrame` 앞의 단언이, 부를 때 예산을 세면 합이 8 이 아니다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, FillFromOtherThreadWaitsForBeginFrame )
{
    test::ContentRecordingRHIDevice device;
    const RHICapabilities           capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    device._bufferAccessBytes    = 64;
    const RHIBufferHandle buffer = device.makeBuffer();
    device.setRenderThreadFlush( []( void* ) {}, nullptr, ThreadUtil::getCurrentThreadID() ); // 이 스레드가 렌더 스레드다

    uint32                      arrValue[2]{ 3, 4 };
    const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&arrValue]( void* pDestination )
    { Memory::copy( pDestination, arrValue, sizeof( arrValue ) ); } );
    RHISubmitResult             result = RHISubmitResult::Busy;
    thread                 worker{ ThreadTestAccess::getKey(), "TestWorker", [&]()
    { result = device.fillBuffer( buffer, sizeof( arrValue ), fill ); } };
    worker.join();
    arrValue[0] = 0; // 큐는 제 사본을 든다
    SW_EXPECT_TRUE( result == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( size_t{ 0 }, device.getContentBytes( buffer ) );

    device.beginFrame();
    SW_REQUIRE_EQUAL( sizeof( arrValue ), device.getContentBytes( buffer ) );
    SW_EXPECT_EQUAL( 3u, device.read<uint32>( buffer, 0 ) );
    SW_EXPECT_EQUAL( 4u, device.read<uint32>( buffer, sizeof( uint32 ) ) );
    SW_EXPECT_EQUAL( uint64{ 8 }, readUploadBytes( device ) );
    device.endFrame( false, false );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
}

/** @brief [RHICheckedBufferWriteTest] 버퍼를 넘거나 정렬이 어긋난 채움은 거절되고 본문을 부르지 않는다. 크기 0 은 할 일이 없다. 변이: 검사를 건너뛰면 본문이 불린다. */
SW_TEST_CASE( RHICheckedBufferWriteTest, RejectedFillNeverCallsBody )
{
    SW_EXPECT_LOG( "RHI.BufferWriteOutside" );
    SW_EXPECT_LOG( "RHI.BufferRegionUnaligned" );
    test::FakeRHIDevice device;
    device._bufferAccessBytes    = 64;
    const RHIBufferHandle buffer = device.makeBuffer();
    uint32                calls  = 0;

    const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&calls]( void* )
    { ++calls; } );
    SW_EXPECT_TRUE( device.fillBuffer( buffer, 68, fill ) == RHISubmitResult::Rejected );
    SW_EXPECT_TRUE( device.fillBuffer( buffer, 6, fill ) == RHISubmitResult::Rejected );
    SW_EXPECT_TRUE( device.fillBuffer( buffer, 0, fill ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( 0u, calls );
    SW_EXPECT_EQUAL( 0u, device._bufferUpdateCount );
}

/**
 * @brief [RHICheckedBufferWriteTest] 떨어진 조각들을 채운 버퍼는 같은 조각을 `updateBufferRegions` 로 올린 버퍼와 같고, 조각 사이의 옛 바이트와 예산도 같다
 * @details 변이: 조각의 목적 자리를 무시하고 앞에서부터 쓰거나, 조각 합 대신 버퍼 크기를 예산에 세면 진다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, FillRegionsMatchUpdateRegions )
{
    test::ContentRecordingRHIDevice device;
    const RHICapabilities           capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    device._bufferAccessBytes    = 32;
    const RHIBufferHandle filled = device.makeBuffer();
    const RHIBufferHandle copied = device.makeBuffer();
    const uint32          arrOld[8]{ 90, 91, 92, 93, 94, 95, 96, 97 };
    const uint32          arrValue[4]{ 1, 2, 3, 4 };
    // 첫 조각은 버퍼 뒤쪽, 크기 0 조각을 지나 둘째 조각은 앞쪽이다.
    const RHIBufferCopyRegion arrRegion[3]{
        { 0, 20, 12},
        {12,  0,  0},
        {12,  4,  4}
    };
    for ( const RHIBufferHandle buffer : { filled, copied } )
    {
        SW_REQUIRE_TRUE( device.updateBufferRange( buffer, arrOld, sizeof( arrOld ), 0 ) == RHISubmitResult::Accepted );
    }

    const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&arrValue]( void* pDestination )
    { Memory::copy( pDestination, arrValue, sizeof( arrValue ) ); } );
    const uint64                bytesBeforeFill = readUploadBytes( device );
    SW_EXPECT_TRUE( device.fillBufferRegions( filled, arrRegion, 3, fill ) == RHISubmitResult::Accepted );
    const uint64 bytesBeforeUpdate = readUploadBytes( device );
    SW_EXPECT_TRUE( device.updateBufferRegions( copied, arrValue, sizeof( arrValue ), arrRegion, 3 ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( uint64{ 16 }, bytesBeforeUpdate - bytesBeforeFill );
    SW_EXPECT_EQUAL( uint64{ 16 }, readUploadBytes( device ) - bytesBeforeUpdate );

    const uint32 arrExpected[8]{ 90, 4, 92, 93, 94, 1, 2, 3 };
    for ( size_t index = 0; index < 8; ++index )
    {
        SW_EXPECT_EQUAL( arrExpected[index], device.read<uint32>( filled, index * sizeof( uint32 ) ) );
        SW_EXPECT_EQUAL( arrExpected[index], device.read<uint32>( copied, index * sizeof( uint32 ) ) );
    }
}

/**
 * @brief [RHICheckedBufferWriteTest] 큰 갱신을 블록으로 나눠 채워도(`fillFromRegions`) 한 번에 복사한 갱신과 같은 바이트가 같은 자리에 올라간다
 * @details 조각 경계가 블록 경계와 어긋나고 원본 자리는 조각 차례와 거꾸로다. 변이: 블록이 조각 안의 시작을 빠뜨리거나, 마지막 블록이 총 바이트에서 멈추지 않거나, 원본 자리를 채우기의 자리로 쓰면 진다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, LargeUpdateFilledInBlocksMatchesOneCopy )
{
    test::ContentRecordingRHIDevice device;
    const RHIBufferHandle           filled = device.makeBuffer();
    const RHIBufferHandle           copied = device.makeBuffer();
    vector<uint32>                  listValue( 200u * 1024u );
    for ( size_t index = 0; index < listValue.size(); ++index )
    {
        listValue[index] = static_cast<uint32>( index + 1u );
    }
    const uint64                      sourceBytes = listValue.size() * sizeof( uint32 );
    const vector<RHIBufferCopyRegion> listRegion{
        {500000,      0, 150004},
        {     0, 200000,     12},
        {     4, 300000, 299996}
    };
    SW_EXPECT_TRUE( device.updateThroughFill( filled, listValue.data(), sourceBytes, listRegion ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( device.updateBufferRegions( copied, listValue.data(), sourceBytes, listRegion.data(), static_cast<uint32>( listRegion.size() ) ) == RHISubmitResult::Accepted );

    SW_REQUIRE_EQUAL( size_t{ 599996 }, device.getContentBytes( copied ) );
    SW_REQUIRE_EQUAL( device.getContentBytes( copied ), device.getContentBytes( filled ) );
    SW_EXPECT_EQUAL( 0, Memory::compare( device._mapContent.find( copied )->second.data(), device._mapContent.find( filled )->second.data(), device.getContentBytes( copied ) ) );
    SW_EXPECT_EQUAL( device.getUploadedBytes( copied ), device.getUploadedBytes( filled ) );
}

/**
 * @brief [RHICheckedBufferWriteTest] 원본 자리가 앞 조각 크기의 합이 아니거나 버퍼를 넘는 조각이 있으면 채움 전체를 거절하고 본문을 부르지 않는다. 조각이 없으면 할 일이 없다
 * @details 변이: 원본 자리를 보지 않으면 DX12 · Vulkan(앞에서부터 이은 자리)과 임시 배열 길(적힌 자리)이 다른 바이트를 올린다.
 */
SW_TEST_CASE( RHICheckedBufferWriteTest, FillRegionsWithSourceGapAreRejected )
{
    SW_EXPECT_LOG( "RHI.BufferFillSourceGap" );
    SW_EXPECT_LOG( "RHI.BufferWriteOutside" );
    test::FakeRHIDevice device;
    device._bufferAccessBytes    = 64;
    const RHIBufferHandle buffer = device.makeBuffer();
    uint32                calls  = 0;

    const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [&calls]( void* )
    { ++calls; } );
    const RHIBufferCopyRegion   arrGap[2]{
        { 0, 0, 8},
        {12, 8, 8}
    };
    const RHIBufferCopyRegion arrOutside[2]{
        {0,  0, 8},
        {8, 60, 8}
    };
    SW_EXPECT_TRUE( device.fillBufferRegions( buffer, arrGap, 2, fill ) == RHISubmitResult::Rejected );
    SW_EXPECT_TRUE( device.fillBufferRegions( buffer, arrOutside, 2, fill ) == RHISubmitResult::Rejected );
    SW_EXPECT_TRUE( device.fillBufferRegions( buffer, nullptr, 0, fill ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( 0u, calls );
    SW_EXPECT_EQUAL( 0u, device._bufferUpdateCount );
}

SW_TEST_FILE_END()
