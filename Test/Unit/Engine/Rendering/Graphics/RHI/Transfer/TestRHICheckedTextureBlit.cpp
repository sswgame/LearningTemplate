#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedTextureBlit.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

SW_TEST_FILE_BEGIN( TestRHICheckedTextureBlit )

// 블릿의 허용 조합은 공용 입구 한 곳이다(`RHICheckedTextureBlit`). 같은 입력이 백엔드마다 다르게 끝나지 않고 입구에서 같이 거절되는지 본다.

using namespace sw;

namespace
{
    constexpr RHITextureHandle kSource{ 3 };
    constexpr RHITextureHandle kTarget{ 5 };

    RHITextureInfo makeTarget( RHIFormat format, uint32 width, uint32 height )
    {
        RHITextureInfo info   = RHICheckedTextureBlit::makeBackBufferInfo( format, width, height );
        info._bShaderResource = SW_TRUE;
        return info;
    }
} // namespace

/**
 * @brief [RHICheckedTextureBlitTest] 같은 형식 · 같은 크기의 컬러 렌더 타깃 둘(백버퍼 포함)은 받고 그 크기로 옮긴다. 밉 수는 달라도 된다(밉 0 만 옮긴다)
 * @details 변이: 입구가 밉 수까지 같게 요구하면 밉 체인이 있는 원본 단언이 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, SameFormatAndSizeIsCopied )
{
    RHITextureInfo       source      = makeTarget( RHIFormat::R16G16B16A16_FLOAT, 320, 180 );
    const RHITextureInfo target      = makeTarget( RHIFormat::R16G16B16A16_FLOAT, 320, 180 );
    source._mipLevels                = 4;
    const RHICheckedTextureBlit blit = RHICheckedTextureBlit::check( kSource, &source, kTarget, &target, false, "test" );
    SW_REQUIRE_FALSE( blit.isEmpty() );
    SW_EXPECT_EQUAL( 320u, blit.getWidth() );
    SW_EXPECT_EQUAL( 180u, blit.getHeight() );

    const RHITextureInfo back = RHICheckedTextureBlit::makeBackBufferInfo( RHIFormat::R8G8B8A8_UNORM, 64, 32 );
    const RHITextureInfo pass = makeTarget( RHIFormat::R8G8B8A8_UNORM, 64, 32 );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kSource, &pass, kRHIBackBufferTexture, &back, false, "test" ).isEmpty() );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kRHIBackBufferTexture, &back, kTarget, &pass, false, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedTextureBlitTest] 형식 · 크기가 다르면 다섯 백엔드 모두에서 복사하지 않는다(크기 맞추기 · 형식 변환 · 겹치는 부분 복사가 없다)
 * @details 변이: 크기 검사를 지우면 둘째, 형식 검사를 지우면 첫째 단언이 진다. 예전에는 DX12 는 건너뛰고 Vulkan 은 늘이며 형식을 바꾸고 GL 은 줄이고 WebGPU 는 겹치는 부분만 옮겼다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, DifferentFormatOrSizeIsRejected )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    const RHITextureInfo hdr  = makeTarget( RHIFormat::R16G16B16A16_FLOAT, 1280, 720 );
    const RHITextureInfo sdr  = makeTarget( RHIFormat::R8G8B8A8_UNORM, 1280, 720 );
    const RHITextureInfo half = makeTarget( RHIFormat::R16G16B16A16_FLOAT, 640, 360 );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &hdr, kTarget, &sdr, false, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &hdr, kTarget, &half, false, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedTextureBlitTest] 모르는 핸들 · 같은 텍스처 · 깊이 · 렌더 타깃 아님 · 배열은 거절한다
 * @details 변이: 원본 렌더 타깃 검사를 지우면 GL 만 원본 FBO 가 없어 말없이 건너뛰던 길이 돌아온다 — 넷째 단언이 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, UnsupportedShapeIsRejected )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    const RHITextureInfo color = makeTarget( RHIFormat::R8G8B8A8_UNORM, 16, 16 );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, nullptr, kTarget, &color, false, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kTarget, &color, kTarget, &color, false, "test" ).isEmpty() );

    RHITextureInfo depth = color;
    depth._bDepthStencil = SW_TRUE;
    depth._bRenderTarget = SW_FALSE;
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &color, kTarget, &depth, false, "test" ).isEmpty() );

    RHITextureInfo sampled = color;
    sampled._bRenderTarget = SW_FALSE;
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &sampled, kTarget, &color, false, "test" ).isEmpty() );

    RHITextureInfo cube = color;
    cube._dimension     = RHITextureDimension::TextureCube;
    cube._arraySize     = kCubeFaceCount;
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &cube, kTarget, &color, false, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedTextureBlitTest] 멀티샘플 원본은 형식이 정확히 같은 단일 샘플 대상에만 풀고(리졸브), 멀티샘플 대상은 거절한다
 * @details 변이: 대상 샘플 수 검사를 지우면 멀티샘플 대상이, 리졸브에서 채널 바꾸기를 막지 않으면 마지막 단언이 진다(GL 만 되고 Vulkan 은 vkCmdResolveImage 규칙을 어긴다).
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, MultisampleSourceResolvesIntoASingleSampleTarget )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    const RHITextureInfo target      = makeTarget( RHIFormat::R8G8B8A8_UNORM, 64, 32 );
    RHITextureInfo       multisample = target;
    multisample._sampleCount         = kMultisampleCount;
    multisample._bShaderResource     = SW_FALSE;

    const RHICheckedTextureBlit resolveBlit = RHICheckedTextureBlit::check( kSource, &multisample, kTarget, &target, false, "test" );
    SW_REQUIRE_FALSE( resolveBlit.isEmpty() );
    SW_EXPECT_TRUE( resolveBlit.isResolve() );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kSource, &target, kRHIBackBufferTexture, &target, false, "test" ).isResolve() );

    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &target, kTarget, &multisample, false, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &multisample, kTarget, &multisample, false, "test" ).isEmpty() );
    const RHITextureInfo otherOrder = makeTarget( RHIFormat::B8G8R8A8_UNORM, 64, 32 );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &multisample, kTarget, &otherOrder, true, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedTextureBlitTest] 공용 입구(`IRHICommandContext::blitTexture`)는 백버퍼와 모양이 다른 텍스처의 블릿을 백엔드에 넘기지 않는다
 * @details 가짜 팩토리의 텍스처는 64x64 RGBA8 이다. 변이: 입구가 검사를 건너뛰면 백엔드 블릿 수가 2 가 된다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, CommandContextChecksBeforeTheBackend )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    test::FakeRHIDevice device;
    device.resize( RHILogicalExtent{ 64, 64 } );
    test::FakeRHICommandContext context{ device };
    context.blitTexture( kSource, kRHIBackBufferTexture );
    device.resize( RHILogicalExtent{ 128, 64 } );
    context.blitTexture( kSource, kRHIBackBufferTexture );
    SW_EXPECT_EQUAL( 1u, context._blitNativeCount );
}

/**
 * @brief [RHICheckedTextureBlitTest] 쥔 스왑체인 이미지가 이 프레임을 짠 크기와 다르면(창 크기가 resize 보다 먼저 바뀐 프레임) 백버퍼 복사를 백엔드에 넘기지 않는다
 * @details Vulkan 은 OUT_OF_DATE 뒤 다시 만든 스왑체인이 창 크기(currentExtent)를 따라 엔진의 resize 보다 먼저 줄어든다. 옛 크기 텍스처를 그 이미지로 복사하면 범위 밖 쓰기로
 *          장치를 잃었다(editor.toolbar_icons, 1280x720 → 960x720). 변이: 입구가 이미지 대신 resize 크기로 견주면 백엔드 블릿 수가 1 이 된다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, SwapChainImageAheadOfResizeSkipsBackBufferBlit )
{
    struct ResizedSwapChainDevice final : test::FakeRHIDevice
    {
        RHIPhysicalExtent _image{};

        RHIPhysicalExtent getBackBufferImageExtent() const override { return _image; }
    };
    ResizedSwapChainDevice device;
    device.resize( RHILogicalExtent{ 64, 64 } ); // 가짜 팩토리의 텍스처와 같은 크기로 이 프레임을 짰다
    device._image = RHIPhysicalExtent{ 48, 64 }; // 창이 먼저 줄어 스왑체인 이미지만 작아졌다
    test::FakeRHICommandContext context{ device };
    context.blitTexture( kSource, kRHIBackBufferTexture );
    context.blitTexture( kRHIBackBufferTexture, kSource );
    SW_EXPECT_EQUAL( 0u, context._blitNativeCount );

    device._image = RHIPhysicalExtent{ 64, 64 }; // resize 가 따라오면 다시 옮긴다
    context.blitTexture( kSource, kRHIBackBufferTexture );
    SW_EXPECT_EQUAL( 1u, context._blitNativeCount );
}

/**
 * @brief [RHICheckedTextureBlitTest] RGBA8 ↔ BGRA8 는 장치가 채널 순서를 바꿔 옮길 때만 받고, 그때 블릿은 형식 변환 표시를 단다
 * @details 변이: 쌍을 능력 없이 받으면 둘째 단언이, 같은 형식에 표시를 달면 넷째 단언이 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, ChannelSwizzleNeedsTheDeviceCapability )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    const RHITextureInfo        capture     = makeTarget( RHIFormat::R8G8B8A8_UNORM, 64, 32 );
    const RHITextureInfo        back        = RHICheckedTextureBlit::makeBackBufferInfo( RHIFormat::B8G8R8A8_UNORM, 64, 32 );
    const RHICheckedTextureBlit swizzleBlit = RHICheckedTextureBlit::check( kSource, &capture, kRHIBackBufferTexture, &back, true, "test" );
    SW_REQUIRE_FALSE( swizzleBlit.isEmpty() );
    SW_EXPECT_TRUE( swizzleBlit.isChannelSwizzle() );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &capture, kRHIBackBufferTexture, &back, false, "test" ).isEmpty() );
    const RHITextureInfo hdr = makeTarget( RHIFormat::R16G16B16A16_FLOAT, 64, 32 );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &hdr, kRHIBackBufferTexture, &back, true, "test" ).isEmpty() ); // 채널 순서 쌍만이다
    const RHITextureInfo same = makeTarget( RHIFormat::B8G8R8A8_UNORM, 64, 32 );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kSource, &same, kRHIBackBufferTexture, &back, true, "test" ).isChannelSwizzle() );
}

/**
 * @brief [RHICheckedTextureBlitTest] Present 캡처는 다섯 백엔드의 화면 형식 · 능력 조합 모두에서 화면 대상으로 블릿되고, 출력 RT 에서도 받는다(`IFrameCapture::ensurePresentCapture` 의 형식 고르기)
 * @details 조합: D3D11 · D3D12(RGBA8 화면, 복사만 — EngineConfig BGRA8 이면 BGRA8 화면), GL(늘 바꿔 옮긴다), Vulkan(BGRA8 표면, BLIT 기능 있음 · 없음), WebGPU(BGRA8 선호 표면, 복사만).
 *          화면 대상은 백버퍼만이 아니다. HDR 의 UI RT(`FrameDisplayEncode`)도 UI 대상 형식(SDR 화면 형식)의 텍스처다.
 *          에디터 게임 뷰 RT(`kOffscreenColorFormat`)가 주 출력이면 캡처는 그 RT 에서 블릿되어 들어온다.
 *          변이: 형식 고르기가 늘 계약 형식을 돌려주면 복사만 하는 BGRA8 조합(D3D BGRA8 · Vulkan 기능 없음 · WebGPU)에서 화면 블릿이, 상대를 늘 화면 형식으로 두면 같은 조합의
 *          출력 RT 블릿이 거절되어 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, PresentCaptureIsNeverRejected )
{
    struct BackendProfile
    {
        const utf8* _pName;
        RHIFormat   _screenFormat;
        bool        _bChannelSwizzle;
    };
    const BackendProfile arrProfile[] = {
        {        "D3D11", RHIFormat::R8G8B8A8_UNORM, false},
        {        "D3D12", RHIFormat::R8G8B8A8_UNORM, false},
        {    "D3D-BGRA8", RHIFormat::B8G8R8A8_UNORM, false},
        {       "OpenGL", RHIFormat::R8G8B8A8_UNORM,  true},
        {       "Vulkan", RHIFormat::B8G8R8A8_UNORM,  true},
        {"Vulkan-NoBlit", RHIFormat::B8G8R8A8_UNORM, false},
        {       "WebGPU", RHIFormat::B8G8R8A8_UNORM, false},
    };
    for ( const BackendProfile& profile : arrProfile )
    {
        const RHIFormat      format  = RHICheckedTextureBlit::findCopyableFormat( constant::render::kBackBufferFormat, profile._screenFormat, profile._bChannelSwizzle );
        const RHITextureInfo capture = makeTarget( format, 320, 180 );
        const RHITextureInfo screen  = RHICheckedTextureBlit::makeBackBufferInfo( profile._screenFormat, 320, 180 );
        SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kSource, &capture, kRHIBackBufferTexture, &screen, profile._bChannelSwizzle, profile._pName ).isEmpty() );
        const RHITextureInfo pendingScreen = makeTarget( profile._screenFormat, 320, 180 ); // HDR 의 UI RT
        SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kSource, &capture, kTarget, &pendingScreen, profile._bChannelSwizzle, profile._pName ).isEmpty() );
        if ( profile._bChannelSwizzle )
            SW_EXPECT_TRUE( format == constant::render::kBackBufferFormat ); // 바꿔 옮기는 장치는 계약 형식 그대로 캡처한다

        const RHITextureInfo gameView      = makeTarget( constant::render::kOffscreenColorFormat, 320, 180 );
        const RHIFormat      fromRTFormat  = RHICheckedTextureBlit::findCopyableFormat( constant::render::kBackBufferFormat, gameView._format, profile._bChannelSwizzle );
        const RHITextureInfo captureFromRT = makeTarget( fromRTFormat, 320, 180 );
        SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kTarget, &gameView, kSource, &captureFromRT, profile._bChannelSwizzle, profile._pName ).isEmpty() );
    }
}

/**
 * @brief [RHICheckedTextureBlitTest] 채널 순서 쌍은 RGBA8 ↔ BGRA8 UNORM 둘뿐이다. sRGB 짝이 끼면 채널만 바꾼 복사가 색 공간까지 바꾼다
 * @details 변이: 판정을 `RHIFormatInfo::toLinear` 로 넓히면 sRGB 단언이 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, ChannelSwizzlePairIsUNORMOnly )
{
    SW_EXPECT_TRUE( RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat::R8G8B8A8_UNORM, RHIFormat::B8G8R8A8_UNORM ) );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat::B8G8R8A8_UNORM, RHIFormat::R8G8B8A8_UNORM ) );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat::R8G8B8A8_UNORM_SRGB, RHIFormat::B8G8R8A8_UNORM_SRGB ) );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat::R8G8B8A8_UNORM, RHIFormat::B8G8R8A8_UNORM_SRGB ) );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat::B8G8R8A8_UNORM_SRGB, RHIFormat::R8G8B8A8_UNORM ) );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::isChannelSwizzlePair( RHIFormat::R8G8B8A8_UNORM, RHIFormat::R8G8B8A8_UNORM ) );
}

/**
 * @brief [RHICheckedTextureBlitTest] 캡처 형식은 채널 순서 쌍인 상대만 따르고, 다른 상대(HDR 형식)에는 계약 형식으로 남는다
 * @details 읽는 쪽은 RGBA8 · BGRA8 배치만 안다(`IFrameCapture::readbackPresentCapture`). 변이: 못 옮기는 상대를 모두 따르면 FP16 상대에서 캡처가 FP16 이 되어 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, CopyableFormatFollowsOnlyAChannelSwizzlePartner )
{
    SW_EXPECT_TRUE( RHICheckedTextureBlit::findCopyableFormat( RHIFormat::R8G8B8A8_UNORM, RHIFormat::B8G8R8A8_UNORM, false ) == RHIFormat::B8G8R8A8_UNORM );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::findCopyableFormat( RHIFormat::R8G8B8A8_UNORM, RHIFormat::B8G8R8A8_UNORM, true ) == RHIFormat::R8G8B8A8_UNORM );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::findCopyableFormat( RHIFormat::R8G8B8A8_UNORM, RHIFormat::R16G16B16A16_FLOAT, false ) == RHIFormat::R8G8B8A8_UNORM );
}

SW_TEST_FILE_END()
