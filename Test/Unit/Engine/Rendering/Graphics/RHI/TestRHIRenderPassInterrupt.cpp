#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRHIRenderPassInterrupt )

// 패스 밖의 일(전이 · 복사 · 디스패치)이 열린 렌더 패스를 닫으면 그 패스의 남은 드로우가 빠진다(G버퍼가 패스를 연 뒤 입력을 걸어 장면이 사라졌다).
// 기반 커맨드 컨텍스트가 그 자리에서 알리고, 패스를 먼저 닫은 정상 순서는 알리지 않는다.

using namespace sw;

namespace
{
    /** @struct IRHICommandContextTestAccess @brief `IRHICommandContext` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct IRHICommandContextTestAccess
    {
        static constexpr const utf8* kCanResumeRenderPass = "canResumeRenderPass";

        static bool canResumeRenderPass( const RHIRenderPassInfo& open, const RHIRenderPassInfo& next ) { return test::ReflectedMethod<bool( const RHIRenderPassInfo&, const RHIRenderPassInfo& )>::callStatic<IRHICommandContext>( kCanResumeRenderPass, open, next ); }
    };

    /** @brief 백버퍼 컬러 타깃 하나의 패스입니다(컬러 타깃 0 은 무효라 기본값으로는 패스가 열리지 않는다). */
    RHIRenderPassBeginInfo backBufferPass()
    {
        return RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear );
    }
} // namespace

/** @brief [RHIRenderPassInterruptTest] 열린 패스 안의 전이는 `RHI.RenderPassInterrupted` 로 알리고 패스를 닫는다 — 그 뒤 드로우는 나가지 않는다. 변이: 알림을 빼면 기대한 로그가 없어 진다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, TransitionInsideOpenPassIsReported )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.RenderPassInterrupted" );
    SW_EXPECT_LOG( "RHI.DrawSkippedNoRenderPass" );

    context.beginRenderPass( backBufferPass() );
    SW_REQUIRE_TRUE( context.isRenderPassOpen() );
    context.transitionTextureToShaderRead( RHITextureHandle{ 1 } );
    SW_EXPECT_FALSE( context.isRenderPassOpen() ); // 닫기는 그대로 한다
    SW_EXPECT_EQUAL( 1u, context._endNativeCount );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
}

/** @brief [RHIRenderPassInterruptTest] 패스를 닫은 뒤의 전이 · 디스패치, 닫힌 상태의 새 패스는 알리지 않는다(케이스 밖의 오류 로그는 테스트를 진다). */
SW_TEST_CASE( RHIRenderPassInterruptTest, TransitionAfterEndRenderPassIsSilent )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.transitionTextureToShaderRead( RHITextureHandle{ 1 } ); // 입력은 패스 전에 건다
    context.beginRenderPass( backBufferPass() );
    context.draw( 3, 0 );
    context.endRenderPass();
    context.dispatchCompute( 1, 1, 1 );
    context.beginRenderPass( backBufferPass() );
    context.endRenderPass();
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
    SW_EXPECT_EQUAL( 2u, context._endNativeCount );
}

/** @brief [RHIRenderPassInterruptTest] 컬러 타깃 핸들 0 인 패스는 열지 않고 `RHI.NullTextureHandle` 로 알린다 — 백엔드까지 가지 않고, 그 뒤 드로우도 버린다. 변이: 검사를 빼면 패스가 열려 진다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, NullColorTargetIsRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.NullTextureHandle" );
    SW_EXPECT_LOG( "RHI.DrawSkippedNoRenderPass" );

    context.beginRenderPass( RHIRenderPassBeginInfo::color( RHITextureHandle{ 0 }, RHIRenderPassLoadOp::Clear ) ); // 컬러 핸들 0
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 0u, context._beginNativeCount );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
}

/** @brief [RHIRenderPassInterruptTest] 깊이만 거는 패스(컬러 걸기 끔)는 컬러 핸들을 보지 않는다 — 깊이 0 은 "깊이 없음" 이라 오류가 아니다. 변이: 컬러 걸기를 무시하고 검사하면 진다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, DepthOnlyPassIgnoresColorHandles )
{
    test::FakeRHIDevice device;
    device._listDepthTexture = { RHITextureHandle{ 7 } };
    test::FakeRHICommandContext context{ device };

    context.beginRenderPass( RHIRenderPassBeginInfo::depthOnly( RHITextureHandle{ 7 }, RHIRenderPassLoadOp::Clear ) );
    SW_EXPECT_TRUE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 1u, context._beginNativeCount );
}

/** @brief [RHIRenderPassInterruptTest] 열어 둔 패스(`suspendRenderPass`)는 같은 타깃 · Load 로 다시 열면 네이티브 끝 · 시작 없이 잇는다. 이은 패스도 그린다. 변이: 잇기를 빼면 네이티브 시작이 둘이다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, SuspendedPassResumesWithoutNativeEndAndBegin )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.beginRenderPass( backBufferPass() );
    context.draw( 3, 0 );
    context.suspendRenderPass();
    SW_EXPECT_FALSE( context.isRenderPassOpen() ); // 논리 패스는 닫혔다
    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Load ) );
    SW_EXPECT_TRUE( context.isRenderPassOpen() );
    context.draw( 3, 0 );
    context.endRenderPass();
    SW_EXPECT_EQUAL( 1u, context._beginNativeCount );
    SW_EXPECT_EQUAL( 1u, context._endNativeCount );
    SW_EXPECT_EQUAL( 2u, context._drawNativeCount );
}

/**
 * @brief [RHIRenderPassInterruptTest] 열어 둔 패스는 이을 수 없는 일(패스 밖의 일 · 지우는 패스 · 리스트 닫기 · 다음 패스의 끝) 앞에서 알리지 않고 닫는다.
 *        케이스 밖의 오류 로그는 테스트를 진다 — 끊김 알림(`RHI.RenderPassInterrupted`)이 나면 진다. 변이: 닫기를 빼면 네이티브 끝 수가 모자란다.
 */
SW_TEST_CASE( RHIRenderPassInterruptTest, SuspendedPassClosesSilentlyBeforeOtherCommands )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.beginRenderPass( backBufferPass() );
    context.suspendRenderPass();
    context.transitionTextureToShaderRead( RHITextureHandle{ 1 } ); // 패스 밖의 일
    SW_EXPECT_EQUAL( 1u, context._endNativeCount );
    context.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Load ) );
    SW_EXPECT_EQUAL( 2u, context._beginNativeCount ); // 닫힌 뒤라 새로 연다

    context.suspendRenderPass();
    context.beginRenderPass( backBufferPass() ); // Clear 는 이을 수 없다
    SW_EXPECT_EQUAL( 2u, context._endNativeCount );
    SW_EXPECT_EQUAL( 3u, context._beginNativeCount );

    context.suspendRenderPass();
    context.endRenderPass(); // 이 패스가 잇지 않았다(그리지 않고 끝난 패스)
    SW_EXPECT_EQUAL( 3u, context._endNativeCount );

    context.beginRenderPass( backBufferPass() );
    context.suspendRenderPass();
    (void)context.closeCommandList();
    SW_EXPECT_EQUAL( 4u, context._endNativeCount );
    context.endRenderPass(); // 이미 닫았다 — 두 번 닫지 않는다
    SW_EXPECT_EQUAL( 4u, context._endNativeCount );
}

/**
 * @brief [RHIRenderPassInterruptTest] 패스를 연 채 리스트를 닫으면 기반이 그 패스를 닫는다. 다음 기록의 드로우가 패스를 열지 않고 통과하지 않는다.
 * @details 변이: `endCommandList` 가 열린 패스를 닫지 않으면(옛 DX11 · GL) 패스가 열린 채 남아 첫 단언이 진다.
 */
SW_TEST_CASE( RHIRenderPassInterruptTest, CloseCommandListEndsOpenPass )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.DrawSkippedNoRenderPass" );

    context.beginRenderPass( backBufferPass() );
    (void)context.closeCommandList();
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 1u, context._endNativeCount );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
}

/**
 * @brief [RHIRenderPassInterruptTest] 백엔드가 패스 안에 기록할 수 있다고 답한 일(DX11 · GL 의 전이)은 열어 둔 패스를 끊지 않고, 답하지 않은 일(디스패치)만 끊는다. 열린 논리 패스는 어느 일이든 알리고 닫는다.
 * @details 변이: 판정을 보지 않고 늘 닫으면 전이 뒤 네이티브 끝이 생겨 첫 단언이, 판정을 디스패치에도 적용하면 둘째 단언이, 논리 패스까지 판정으로 넘기면 끊김 알림이 없어 진다.
 */
SW_TEST_CASE( RHIRenderPassInterruptTest, SuspendedPassStaysOpenForCommandsTheBackendRecordsInside )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    context._insideSuspendedPassMask    = 1u << static_cast<uint32>( RHIOutOfPassCommand::Transition );
    const RHIRenderPassBeginInfo resume = RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Load );
    // 장치가 만든 구조 버퍼여야 배리어가 종류 검사를 지나 패스 판정까지 간다.
    const RHIBufferHandle structured = device.makeBuffer( RHIBufferType::Structured );

    context.beginRenderPass( backBufferPass() );
    context.suspendRenderPass();
    context.transitionTextureToShaderRead( RHITextureHandle{ 1 } );
    context.uavBarrier( structured );
    SW_EXPECT_EQUAL( 1u, context._uavBarrierNativeCount );
    SW_EXPECT_EQUAL( 0u, context._endNativeCount );
    context.beginRenderPass( resume );
    SW_EXPECT_EQUAL( 1u, context._beginNativeCount ); // 이었다

    context.suspendRenderPass();
    context.dispatchCompute( 1, 1, 1 );
    SW_EXPECT_EQUAL( 1u, context._endNativeCount );
    context.beginRenderPass( resume );
    SW_EXPECT_EQUAL( 2u, context._beginNativeCount ); // 끊긴 뒤라 새로 연다

    SW_EXPECT_LOG( "RHI.RenderPassInterrupted" );
    context.transitionTextureToShaderRead( RHITextureHandle{ 1 } ); // 열린 논리 패스 안의 전이
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 2u, context._endNativeCount );
}

/** @brief [RHIRenderPassInterruptTest] 이을 수 있는 패스는 같은 타깃(밉 · 면) · 크기 · 저장 동작에 Load · DontCare 로드뿐이다. 변이: 비교 하나를 빼면 진다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, ResumeNeedsTheSameTargetsAndCompatibleStoreOps )
{
    const RHIRenderPassInfo open = RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Clear ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Clear ).getInfo();
    SW_EXPECT_TRUE( IRHICommandContextTestAccess::canResumeRenderPass(
        open, RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Load ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Load ).getInfo() ) );
    SW_EXPECT_TRUE( IRHICommandContextTestAccess::canResumeRenderPass(
        open, RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::DontCare ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Load ).getInfo() ) );
    SW_EXPECT_FALSE( IRHICommandContextTestAccess::canResumeRenderPass( open, RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Load ).getInfo() ) ); // 깊이가 없다
    SW_EXPECT_FALSE( IRHICommandContextTestAccess::canResumeRenderPass(
        open, RHIRenderPassBeginInfo::color( RHITextureHandle{ 7 }, RHIRenderPassLoadOp::Load ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Load ).getInfo() ) ); // 다른 컬러
    SW_EXPECT_FALSE( IRHICommandContextTestAccess::canResumeRenderPass(
        open, RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Load ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Clear ).getInfo() ) ); // 깊이를 지운다
    const RHIRenderPassInfo discardDepth = RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Load )
                                               .setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Load, RHIRenderPassStoreOp::DontCare )
                                               .getInfo();
    const RHIRenderPassInfo keepDepth    = RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Load ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Load ).getInfo();
    SW_EXPECT_TRUE( IRHICommandContextTestAccess::canResumeRenderPass( open, discardDepth ) );       // 뒤가 버리는 깊이(마지막 오프너의 자동 DontCare)는 앞이 저장해도 된다
    SW_EXPECT_FALSE( IRHICommandContextTestAccess::canResumeRenderPass( discardDepth, keepDepth ) ); // 앞이 버리기로 연 깊이를 뒤가 저장할 수는 없다
    SW_EXPECT_FALSE( IRHICommandContextTestAccess::canResumeRenderPass(
        open, RHIRenderPassBeginInfo::color( RHITextureHandle{ 5 }, RHIRenderPassLoadOp::Load ).setDepth( RHITextureHandle{ 6 }, RHIRenderPassLoadOp::Load ).setExtent( RHIPhysicalExtent{ 16, 16 } ).getInfo() ) ); // 다른 크기
}

/** @brief [RHIRenderPassInterruptTest] 전이 · 블릿의 핸들 0 은 알리고 그 일만 버린다 — 묶음의 다른 원소는 원래 차례대로 백엔드에 닿는다. 변이: 0 원소를 넘기거나 묶음째 버리면 진다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, NullTextureTransitionAndBlitAreDropped )
{
    test::FakeRHIDevice device; // 산 텍스처는 64x64 RGBA8 렌더 타깃이다 — 백버퍼와 같은 모양이라 블릿이 백엔드에 닿는다
    device.resize( RHILogicalExtent{ 64, 64 } );
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.NullTextureHandle" );

    const RHITextureTransition arrTransition[] = {
        RHITextureTransition{RHITextureHandle{ 3 }, RHITextureState::ShaderResource},
        RHITextureTransition{                    0,   RHITextureState::RenderTarget},
        RHITextureTransition{RHITextureHandle{ 5 },   RHITextureState::RenderTarget},
        RHITextureTransition{kRHIBackBufferTexture,   RHITextureState::RenderTarget},
    };
    context.transitionTextures( arrTransition, 4 );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( context._listTransitionTexture.size() ) );
    SW_EXPECT_EQUAL( RHITextureHandle{ 3 }, context._listTransitionTexture[0] );
    SW_EXPECT_EQUAL( RHITextureHandle{ 5 }, context._listTransitionTexture[1] );
    SW_EXPECT_EQUAL( kRHIBackBufferTexture, context._listTransitionTexture[2] );

    context.transitionTextureToShaderRead( nullptr );
    context.blitTexture( nullptr, kRHIBackBufferTexture );
    context.blitTexture( RHITextureHandle{ 4 }, kRHIBackBufferTexture );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( context._listTransitionTexture.size() ) );
    SW_EXPECT_EQUAL( 1u, context._blitNativeCount );
}

/** @brief [RHIRenderPassInterruptTest] 만들기 함수가 컬러 수와 컬러 걸기를 함께 정한다 — 깊이만은 컬러를 걸지 않고, 넘치는 MRT 는 알리고 자른다. 변이: 컬러 걸기를 따로 두면 진다. */
SW_TEST_CASE( RHIRenderPassInterruptTest, BeginInfoFactoriesKeepColorCountAndBindTogether )
{
    const RHIRenderPassBeginInfo depthOnly = RHIRenderPassBeginInfo::depthOnly( RHITextureHandle{ 7 }, RHIRenderPassLoadOp::Clear );
    SW_EXPECT_EQUAL( 0u, depthOnly.getInfo()._colorTargetCount );
    SW_EXPECT_TRUE( depthOnly.getInfo()._bBindColor == SW_FALSE );

    const RHIRenderPassBeginInfo one = RHIRenderPassBeginInfo::color( RHITextureHandle{ 3 }, RHIRenderPassLoadOp::Load ).setExtent( RHIPhysicalExtent{ 8, 4 } );
    SW_EXPECT_EQUAL( 1u, one.getInfo()._colorTargetCount );
    SW_EXPECT_TRUE( one.getInfo()._bBindColor == SW_TRUE );
}

/**
 * @brief [RHIRenderPassInterruptTest] 컬러 타깃이 상한을 넘는 패스는 앞 칸만 걸어 열지 않는다. 통째로 열리지 않는다
 * @details 변이: 넘는 몫을 잘라 상한만큼 걸면 패스가 열려 네이티브 시작이 하나가 되어 진다.
 */
SW_TEST_CASE( RHIRenderPassInterruptTest, ColorOverflowNeverOpensThePass )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.RenderPassColorOverflow" );
    SW_EXPECT_LOG( "RHI.NullTextureHandle" );

    RHIRenderPassBeginInfo::ColorTarget arrColor[kMaxColorAttachments + 1]{};
    for ( uint32 colorIndex = 0; colorIndex <= kMaxColorAttachments; ++colorIndex )
    {
        arrColor[colorIndex]._texture = RHITextureHandle{ 10u + colorIndex };
    }
    context.beginRenderPass( RHIRenderPassBeginInfo::colors( arrColor, kMaxColorAttachments + 1 ) );
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 0u, context._beginNativeCount );
}

SW_TEST_FILE_END()
