/**
 * @file TestRHIUploadLog.cpp
 * @brief 버퍼 갱신 · 텍스처 전송 판정(`RHIUploadLog`)과 그것을 먹이는 공통 입구 테스트입니다(nogpu).
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIUploadLog.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

SW_TEST_FILE_BEGIN( TestRHIUploadLog )

using namespace sw;

namespace
{
    /** @brief @p log 의 프레임을 다른 스레드에서 열어, 이 스레드를 "프레임을 기록하지 않는 스레드" 로 만듭니다. */
    template <typename THandle>
    void beginFrameOnOtherThread( RHIUploadLog<THandle>& log )
    {
        thread frameThread{ ThreadTestAccess::getKey(), "TestWorker", [&log]()
        { log.beginFrame(); } };
        frameThread.join();
    }
} // namespace

/**
 * @brief [RHIUsedHandleSetTest] 넣은 핸들만 답하고, 뺀 핸들 뒤의 충돌 사슬도 찾고, 넘치면 모르는 핸들에도 true 로 답하며, 비우면 모두 잊는다
 * @details 변이: 뺄 때 칸을 0 으로 되돌리면 사슬 뒤의 핸들이 사라진다. 넘침 표지를 빼면 마지막에서 둘째 단언이 진다.
 */
SW_TEST_CASE( RHIUsedHandleSetTest, ContainsInsertedErasedAndOverflow )
{
    unique_ptr<RHIUsedHandleSet> set = make_unique<RHIUsedHandleSet>();
    constexpr uint64 kFirst = 0x100000001ull;
    constexpr uint64 kCount = 1000;
    SW_EXPECT_FALSE( set->contains( kFirst ) );
    for ( uint64 packed = kFirst; packed < kFirst + kCount; ++packed )
    {
        SW_EXPECT_TRUE( set->insert( packed ) );
        SW_EXPECT_TRUE( set->insert( packed ) ); // 같은 핸들을 다시 넣어도 자리를 더 쓰지 않는다
    }
    for ( uint64 packed = kFirst; packed < kFirst + kCount; ++packed )
    {
        SW_EXPECT_TRUE( set->contains( packed ) );
    }
    set->erase( kFirst );
    for ( uint64 packed = kFirst + 1; packed < kFirst + kCount; ++packed )
    {
        SW_EXPECT_TRUE( set->contains( packed ) ); // 묘비가 뒤의 탐색을 끊지 않는다
    }
    set->clear();
    SW_EXPECT_FALSE( set->contains( kFirst + 1 ) );

    // 표 크기(16384)보다 많이 넣으면 어느 시점에 자리가 없어 false 가 되고, 그 뒤로는 모르는 핸들도 true 다(되읽기를 거절하는 쪽).
    constexpr uint64 kUnknown   = 0x7000000000ull;
    bool             bOverflowed = false;
    for ( uint64 packed = 1; packed <= 100000 && bOverflowed == false; ++packed )
    {
        bOverflowed = set->insert( packed ) == false;
    }
    SW_EXPECT_TRUE( bOverflowed );
    SW_EXPECT_TRUE( set->contains( kUnknown ) );
    set->clear();
    SW_EXPECT_FALSE( set->contains( kUnknown ) );
}

/**
 * @brief [RHIUploadLogTest] 앞 프레임까지 내용이 올라간 버퍼는 기록 중인 프레임이 쓴다고 답하고, 이번 프레임에 만든 버퍼의 첫 내용(나눠 올리는 것도)은 지나간다
 * @details 변이: 프레임 번호 비교를 `<=` 로 바꾸면 새 버퍼의 둘째 조각이, 비교를 빼면 첫 단언이 진다.
 */
SW_TEST_CASE( RHIUploadLogTest, OldContentIsUsedAndNewContentIsNot )
{
    RHIUploadLog<RHIBufferHandle> log;
    constexpr RHIBufferHandle     kOld{ 0x100000001ull };
    constexpr RHIBufferHandle     kNew{ 0x100000002ull };
    log.recordContent( kOld );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kOld ) ); // 프레임 밖이다

    beginFrameOnOtherThread( log );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( kOld ) );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kNew ) );
    log.recordContent( kNew );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kNew ) ); // 첫 내용의 둘째 조각

    log.endFrame();
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kOld ) );
    beginFrameOnOtherThread( log );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( kNew ) ); // 다음 프레임부터는 읽을 수 있는 버퍼다
    log.remove( kNew );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kNew ) );
}

/**
 * @brief [RHIUploadLogTest] 이번 프레임이 전이 · 복사한 버퍼는 CPU 내용이 없어도(GPU 가 쓴 버퍼) 쓴다고 답한다. 프레임을 기록하는 스레드 자신의 갱신은 잘못이 아니다
 */
SW_TEST_CASE( RHIUploadLogTest, RecordedUseCountsOnlyForOtherThreads )
{
    RHIUploadLog<RHIBufferHandle> log;
    constexpr RHIBufferHandle     kBuffer{ 0x100000003ull };
    beginFrameOnOtherThread( log );
    log.recordUse( kBuffer );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( kBuffer ) );

    log.beginFrame(); // 이제 이 스레드가 기록한다
    log.recordUse( kBuffer );
    log.recordContent( kBuffer );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kBuffer ) );
}

/**
 * @brief [RHIUploadLogTest] 공통 입구가 사실을 적는다 — 팩토리의 첫 내용 · 갱신, 컨텍스트의 전이 · 복사, 장치의 해제
 * @details 변이: 입구 하나라도 적지 않으면 그 버퍼의 단언이 진다(백엔드는 이 사실을 따로 적지 않는다).
 */
SW_TEST_CASE( RHIUploadLogTest, CommonEntryPointsFeedTheLog )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHICapabilities       capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    RHIUploadLog<RHIBufferHandle>& log = RHIDeviceTestAccess::getBufferUploadLog( device );

    const RHIBufferHandle     updated   = device.makeBuffer();
    const RHIBufferHandle     geometry   = device.makeBuffer( RHIBufferType::Vertex );
    const RHIBufferHandle     empty      = device.makeBuffer();
    const RHIBufferHandle     transition = device.makeBuffer();
    const RHIBufferHandle     copied     = device.makeBuffer();
    const uint32              value      = 1;
    const RHIBufferCopyRegion region{ 0, 0, sizeof( value ) };
    SW_EXPECT_TRUE( device.updateBuffer( updated, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( device.updateBufferRegions( geometry, &value, sizeof( value ), &region, 1 ) == RHISubmitResult::Accepted );

    beginFrameOnOtherThread( log );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( updated ) );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( geometry ) );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( empty ) );
    context.transitionBuffer( transition, RHIBufferState::ShaderResource );
    context.copyBufferRegion( copied, 0, empty, 0, sizeof( value ) );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( transition ) );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( copied ) );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( empty ) );

    device.releaseHandle( updated );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( updated ) );
}

/**
 * @brief [RHIBufferUploadQueueTest] 렌더 스레드 밖의 버퍼 갱신은 큐에만 들어가고 다음 `beginFrame` 이 한 번 낸다. 놓은 버퍼의 갱신은 버리고, `Busy` 면 다음 프레임에 다시 낸다
 * @details 변이: 입구가 다른 스레드의 갱신을 바로 내면 첫 단언이, `beginFrame` 이 비우지 않으면 둘째가, 파괴가 큐를 지우지 않으면 놓은 버퍼까지 나가 둘째가, `Busy` 를 버리면 마지막이 진다.
 */
SW_TEST_CASE( RHIBufferUploadQueueTest, OtherThreadUpdatesWaitForBeginFrame )
{
    test::FakeRHIDevice   device;
    const RHICapabilities capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    const RHIBufferHandle buffer   = device.makeBuffer();
    const RHIBufferHandle released = device.makeBuffer();
    device.setRenderThreadFlush( []( void* ) {}, nullptr, ThreadUtil::getCurrentThreadID() ); // 이 스레드가 렌더 스레드다

    const uint32    value = 1;
    RHISubmitResult arrResult[2]{ RHISubmitResult::Busy, RHISubmitResult::Busy };
    thread     worker{ ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        arrResult[0] = device.updateBuffer( buffer, &value, sizeof( value ) );
        arrResult[1] = device.updateBuffer( released, &value, sizeof( value ) );
    } };
    worker.join();
    SW_EXPECT_TRUE( arrResult[0] == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( arrResult[1] == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( 0u, device._bufferUpdateCount );

    device.releaseHandle( released ); // 렌더 스레드의 해제는 바로 내린다 — 큐의 갱신도 함께 버린다
    device.beginFrame();
    SW_EXPECT_EQUAL( 1u, device._bufferUpdateCount );
    device.endFrame( false, false );
    device.beginFrame();
    SW_EXPECT_EQUAL( 1u, device._bufferUpdateCount ); // 한 번만 낸다
    device.endFrame( false, false );

    device._bufferUpdateResult = RHISubmitResult::Busy;
    thread busyWorker{ ThreadTestAccess::getKey(), "TestWorker", [&]()
    { arrResult[0] = device.updateBuffer( buffer, &value, sizeof( value ) ); } };
    busyWorker.join();
    device.beginFrame();
    SW_EXPECT_EQUAL( 2u, device._bufferUpdateCount );
    device.endFrame( false, false );
    device._bufferUpdateResult = RHISubmitResult::Accepted;
    device.beginFrame();
    SW_EXPECT_EQUAL( 3u, device._bufferUpdateCount );
    device.endFrame( false, false );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
}

/**
 * @brief [RHIBufferUploadRouteTest] 렌더 스레드의 버퍼 갱신은 이어 그리려고 열어 둔 패스를 닫지 않는다(닫기는 복사를 프레임 스트림에 넣는 백엔드의 `endRenderPassForCopy` 몫이다). 열린 패스 안의 갱신은 알리고 닫는다
 * @details DX11 · GL 의 즉시 갱신은 네이티브 패스와 상관없어 묶음이 이어져야 한다. 변이: 입구가 열어 둔 패스를 닫으면 네이티브 끝이 생겨 첫 단언이, `endRenderPassForCopy` 가 열어 둔 패스를 닫지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( RHIBufferUploadRouteTest, UploadBetweenResumablePassesKeepsTheNativePass )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    device._pFrameStreamContext = &context;
    const RHICapabilities capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    const RHIBufferHandle buffer = device.makeBuffer();
    const uint32          value  = 1;
    device.setRenderThreadFlush( []( void* ) {}, nullptr, ThreadUtil::getCurrentThreadID() ); // 이 스레드가 렌더 스레드다

    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear ) );
    context.suspendRenderPass();
    SW_EXPECT_TRUE( device.updateBuffer( buffer, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( 0u, context._endNativeCount );
    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Load ) );
    SW_EXPECT_EQUAL( 1u, context._beginNativeCount ); // 이어 그렸다

    SW_EXPECT_LOG( "RHI.BufferUpdateInsideRenderPass" );
    SW_EXPECT_TRUE( device.updateBuffer( buffer, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 1u, context._endNativeCount );

    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Load ) );
    context.suspendRenderPass();
    context.endRenderPassForCopy();
    SW_EXPECT_EQUAL( 2u, context._endNativeCount );
    context.endRenderPassForCopy(); // 닫을 패스가 없다
    SW_EXPECT_EQUAL( 2u, context._endNativeCount );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
}

/**
 * @brief [RHIBufferUploadQueueTest] 렌더 그래프를 기록하는 스레드의 버퍼 갱신은 배포 구성에서도 거절된다. 구간이 끝나면 다시 받는다
 * @details 패스 리스트 앞에 실행될 복사가 그래프가 기록한 전이와 어긋나는 모양을 입구에서 막는다(개발 구성의 멈춤이던 검사). 변이: 판정이 구간을 보지 않으면 첫 갱신이 백엔드에 닿아 진다.
 */
SW_TEST_CASE( RHIBufferUploadQueueTest, UpdateDuringPassRecordingIsRejected )
{
    test::FakeRHIDevice   device;
    const RHICapabilities capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    const RHIBufferHandle buffer = device.makeBuffer();
    const uint32          value  = 1;
    SW_EXPECT_LOG( "RHI.UploadDuringPassRecording" );
    {
        const IRHIDevice::ScopedPassRecording recordingScope{ device };
        SW_EXPECT_TRUE( device.updateBuffer( buffer, &value, sizeof( value ) ) == RHISubmitResult::Rejected );
    }
    SW_EXPECT_EQUAL( 0u, device._bufferUpdateCount );
    SW_EXPECT_TRUE( device.updateBuffer( buffer, &value, sizeof( value ) ) == RHISubmitResult::Accepted );
    SW_EXPECT_EQUAL( 1u, device._bufferUpdateCount );
}

/**
 * @brief [RHIUploadLogTest] 텍스처도 공통 입구가 사실을 적는다 — 전송의 첫 내용, 컨텍스트의 전이 · 렌더 타깃, 장치의 해제. 기록한 쓰임은 기록하는 스레드 자신의 전송에도 잘못이다
 * @details 예전에는 미리보기 렌더러가 주 화면을 기록한 뒤 텍스처 구간을 올려, 주 화면이 전이를 기록한 텍스처의 전송이 기록 전 상태에서 실행됐다. 변이: 입구 하나라도 적지 않으면 그 텍스처의 단언이 진다.
 */
SW_TEST_CASE( RHIUploadLogTest, TextureEntryPointsFeedTheLog )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHICapabilities       capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    RHIUploadLog<RHITextureHandle>& log = RHIDeviceTestAccess::getTextureUploadLog( device );

    constexpr RHITextureHandle kUploaded{ 0x100000001ull };
    constexpr RHITextureHandle kRead{ 0x100000002ull };
    constexpr RHITextureHandle kTarget{ 0x100000003ull };
    constexpr RHITextureHandle kDepth{ 0x100000004ull };
    constexpr RHITextureHandle kUntouched{ 0x100000005ull };
    device._listDepthTexture = { kDepth }; // 깊이 용도가 없으면 패스가 열리지 않는다
    SW_EXPECT_LOG( "RHI.TextureUploadRejected" ); // 빈 업로드다 — 순서 기록은 바이트 검사보다 먼저다
    (void)device.submitTextureUpload( kUploaded, RHITextureUploadDesc{} );

    log.beginFrame(); // 이 스레드가 기록한다
    SW_EXPECT_TRUE( log.hasEarlierContent( kUploaded ) );
    SW_EXPECT_FALSE( log.hasRecordedUse( kUploaded ) );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kUploaded ) );
    context.transitionTextureToShaderRead( kRead );
    context.beginRenderPass( RHIRenderPassBeginInfo::color( kTarget, RHIRenderPassLoadOp::Clear, float4{} ).setDepth( kDepth, RHIRenderPassLoadOp::Clear ) );
    context.endRenderPass();
    SW_EXPECT_TRUE( log.hasRecordedUse( kRead ) );
    SW_EXPECT_TRUE( log.hasRecordedUse( kTarget ) );
    SW_EXPECT_TRUE( log.hasRecordedUse( kDepth ) );
    SW_EXPECT_FALSE( log.hasRecordedUse( kUntouched ) );
    log.endFrame();
    SW_EXPECT_FALSE( log.hasRecordedUse( kRead ) ); // 프레임 밖이다 — 되읽기 · 전송을 낼 수 있다

    beginFrameOnOtherThread( log );
    SW_EXPECT_TRUE( log.isUsedByFrameOnOtherThread( kUploaded ) );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kUntouched ) );
    device.releaseHandle( kUploaded );
    SW_EXPECT_FALSE( log.isUsedByFrameOnOtherThread( kUploaded ) );
}

/**
 * @brief [RHITextureReadbackRouteTest] 열린 프레임이 전이 · 렌더 타깃을 기록한 텍스처의 되읽기는 배포 구성에서도 거절되고, 프레임이 닫히면 받는다. 건드리지 않은 텍스처는 프레임 안에서도 받는다
 * @details 되읽기도 전송이라 그 프레임의 기록보다 먼저 실행되어 지난 내용을 읽는다(개발 구성의 멈춤이던 검사). 변이: 장치가 쓰임을 보지 않으면 첫 되읽기가 백엔드에 닿아,
 *          쓰임 기록을 개발 구성에만 두면 배포 구성 테스트에서, 판정이 프레임 닫힘을 보지 않으면 마지막 되읽기가 진다.
 */
SW_TEST_CASE( RHITextureReadbackRouteTest, ReadbackOfTextureRecordedThisFrameIsRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHICapabilities       capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    constexpr RHITextureHandle kRecorded{ 0x100000021ull };
    constexpr RHITextureHandle kUntouched{ 0x100000022ull };
    RHITextureMipSpan          layout{};

    device.beginFrame();
    context.transitionTextureToShaderRead( kRecorded );
    SW_EXPECT_LOG( "RHI.TextureReadbackAfterFrameUse" );
    SW_EXPECT_TRUE( device.submitTextureReadback( kRecorded, 0, 0, layout )._result == RHISubmitResult::Rejected );
    SW_EXPECT_EQUAL( 0u, device._textureReadbackCount );
    (void)device.submitTextureReadback( kUntouched, 0, 0, layout ); // 가짜 백엔드는 늘 Rejected 다 — 닿았는지만 센다
    SW_EXPECT_EQUAL( 1u, device._textureReadbackCount );
    device.endFrame( false, false );

    (void)device.submitTextureReadback( kRecorded, 0, 0, layout ); // 프레임 끝 뒤다
    SW_EXPECT_EQUAL( 2u, device._textureReadbackCount );
}

namespace
{
    /** @brief 가짜 팩토리 텍스처(64x64 RGBA8, 밉 하나) 전체를 채우는 업로드입니다. @p bytes 가 바이트를 쥔다. */
    RHITextureUploadDesc makeWholeUpload( const vector<uint8>& bytes )
    {
        RHITextureUploadDesc upload{};
        upload._pData     = bytes.data();
        upload._sizeBytes = static_cast<uint32>( bytes.size() );
        upload._mipLevels = 1;
        return upload;
    }
    /** @brief 가짜 팩토리 텍스처의 왼쪽 위 2x2 구간 업로드입니다. */
    RHITextureRegionUploadDesc makeRegionUpload( const vector<uint8>& bytes )
    {
        RHITextureRegionUploadDesc region{};
        region._pData     = bytes.data();
        region._sizeBytes = static_cast<uint32>( bytes.size() );
        region._width     = 2;
        region._height    = 2;
        return region;
    }
} // namespace

/**
 * @brief [RHITextureUploadRouteTest] 렌더 그래프를 기록하는 스레드는 내용이 있는 텍스처를 다시 쓰지 못한다(배포 구성도). 첫 내용은 받는다
 * @details 전송이 이미 기록한 패스 리스트 앞에 실행되는 모양을 입구에서 막는다(개발 구성의 멈춤이던 검사). 변이: 판정이 구간을 보지 않으면 다시 쓰기가 백엔드에 닿아,
 *          첫 내용까지 거절하면 첫 단언이 진다.
 */
SW_TEST_CASE( RHITextureUploadRouteTest, RewriteDuringPassRecordingIsRejected )
{
    test::FakeRHIDevice   device;
    const RHICapabilities capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    device._textureUploadResult = RHISubmitResult::Accepted;
    constexpr RHITextureHandle kTexture{ 0x100000011ull };
    const vector<uint8>        whole( MathUtil::multiplySize( 64, 64, 4 ), 1 );
    const vector<uint8>        part( 2 * 2 * 4, 2 );
    SW_EXPECT_LOG( "RHI.UploadDuringPassRecording" );
    {
        const IRHIDevice::ScopedPassRecording recordingScope{ device };
        SW_EXPECT_TRUE( device.submitTextureUpload( kTexture, makeWholeUpload( whole ) ).isAccepted() );
        SW_EXPECT_TRUE( device.submitTextureRegionUpload( kTexture, makeRegionUpload( part ) )._result == RHISubmitResult::Rejected );
    }
    SW_EXPECT_EQUAL( 1u, device._textureUploadCount );
    SW_EXPECT_TRUE( device.submitTextureRegionUpload( kTexture, makeRegionUpload( part ) ).isAccepted() ); // 구간이 끝났다
    SW_EXPECT_EQUAL( 2u, device._textureUploadCount );
}

/**
 * @brief [RHITextureUploadRouteTest] 렌더 스레드가 떠 있으면 다른 스레드는 첫 내용만 올린다. `Busy` 는 내용으로 세지 않고, 놓은 핸들의 다음 업로드는 다시 첫 내용이다
 * @details 다른 스레드의 다시 쓰기는 기록 중인 프레임과 순서가 없어 배포 구성에서도 거절한다(`RHI.TextureRewriteOffRenderThread`). 동기 로드의 첫 업로드 · 재시도는 그대로 된다.
 *          변이: 다시 쓰기 판정을 빼면 둘째 단언이, `Busy` 를 내용으로 세면 첫 재시도가, 해제가 기록을 지우지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( RHITextureUploadRouteTest, OffRenderThreadOnlyUploadsFirstContent )
{
    test::FakeRHIDevice   device;
    const RHICapabilities capabilities{};
    device.bindResourceFront( RHIBackend{}, capabilities );
    constexpr RHITextureHandle kTexture{ 0x100000012ull };
    const vector<uint8>        whole( MathUtil::multiplySize( 64, 64, 4 ), 1 );
    const vector<uint8>        part( 2 * 2 * 4, 2 );
    device.setRenderThreadFlush( []( void* ) {}, nullptr, ThreadUtil::getCurrentThreadID() ); // 이 스레드가 렌더 스레드다

    RHISubmitResult arrResult[3]{ RHISubmitResult::Accepted, RHISubmitResult::Accepted, RHISubmitResult::Accepted };
    device._textureUploadResult = RHISubmitResult::Busy;
    SW_EXPECT_LOG( "RHI.TextureRewriteOffRenderThread" );
    thread loader{ ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        arrResult[0]                = device.submitTextureUpload( kTexture, makeWholeUpload( whole ) )._result;
        device._textureUploadResult = RHISubmitResult::Accepted;
        arrResult[1]                = device.submitTextureUpload( kTexture, makeWholeUpload( whole ) )._result; // 동기 로드의 재시도
        arrResult[2]                = device.submitTextureRegionUpload( kTexture, makeRegionUpload( part ) )._result;
    } };
    loader.join();
    SW_EXPECT_TRUE( arrResult[0] == RHISubmitResult::Busy );
    SW_EXPECT_TRUE( arrResult[1] == RHISubmitResult::Accepted );
    SW_EXPECT_TRUE( arrResult[2] == RHISubmitResult::Rejected );
    SW_EXPECT_EQUAL( 2u, device._textureUploadCount );

    SW_EXPECT_TRUE( device.submitTextureRegionUpload( kTexture, makeRegionUpload( part ) ).isAccepted() ); // 렌더 스레드의 다시 쓰기
    SW_EXPECT_EQUAL( 3u, device._textureUploadCount );

    device.releaseHandle( kTexture ); // 렌더 스레드의 해제는 바로 내린다
    thread nextLoader{ ThreadTestAccess::getKey(), "TestWorker", [&]()
    { arrResult[0] = device.submitTextureUpload( kTexture, makeWholeUpload( whole ) )._result; } };
    nextLoader.join();
    SW_EXPECT_TRUE( arrResult[0] == RHISubmitResult::Accepted );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
}

SW_TEST_FILE_END()
