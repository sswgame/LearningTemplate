#include "pch.h"

#include "Core/TestFramework/TestFramework.h"

#include "Engine/Graphics/RHI/RHICheckedTextureBlit.h"
#include "Engine/Graphics/RHI/Tests/RHIFakeDevice.h"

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
    const RHICheckedTextureBlit blit = RHICheckedTextureBlit::check( kSource, &source, kTarget, &target, "test" );
    SW_REQUIRE_FALSE( blit.isEmpty() );
    SW_EXPECT_EQUAL( 320u, blit.getWidth() );
    SW_EXPECT_EQUAL( 180u, blit.getHeight() );

    const RHITextureInfo back = RHICheckedTextureBlit::makeBackBufferInfo( RHIFormat::R8G8B8A8_UNORM, 64, 32 );
    const RHITextureInfo pass = makeTarget( RHIFormat::R8G8B8A8_UNORM, 64, 32 );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kSource, &pass, kRHIBackBufferTexture, &back, "test" ).isEmpty() );
    SW_EXPECT_FALSE( RHICheckedTextureBlit::check( kRHIBackBufferTexture, &back, kTarget, &pass, "test" ).isEmpty() );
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
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &hdr, kTarget, &sdr, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &hdr, kTarget, &half, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedTextureBlitTest] 모르는 핸들 · 같은 텍스처 · 깊이 · 렌더 타깃 아님 · 배열은 거절한다
 * @details 변이: 원본 렌더 타깃 검사를 지우면 GL 만 원본 FBO 가 없어 말없이 건너뛰던 길이 돌아온다 — 넷째 단언이 진다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, UnsupportedShapeIsRejected )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    const RHITextureInfo color = makeTarget( RHIFormat::R8G8B8A8_UNORM, 16, 16 );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, nullptr, kTarget, &color, "test" ).isEmpty() );
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kTarget, &color, kTarget, &color, "test" ).isEmpty() );

    RHITextureInfo depth = color;
    depth._bDepthStencil = SW_TRUE;
    depth._bRenderTarget = SW_FALSE;
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &color, kTarget, &depth, "test" ).isEmpty() );

    RHITextureInfo sampled = color;
    sampled._bRenderTarget = SW_FALSE;
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &sampled, kTarget, &color, "test" ).isEmpty() );

    RHITextureInfo cube = color;
    cube._dimension     = RHITextureDimension::TextureCube;
    cube._arraySize     = kCubeFaceCount;
    SW_EXPECT_TRUE( RHICheckedTextureBlit::check( kSource, &cube, kTarget, &color, "test" ).isEmpty() );
}

/**
 * @brief [RHICheckedTextureBlitTest] 공용 입구(`IRHICommandContext::blitTexture`)는 백버퍼와 모양이 다른 텍스처의 블릿을 백엔드에 넘기지 않는다
 * @details 가짜 팩토리의 텍스처는 64x64 RGBA8 이다. 변이: 입구가 검사를 건너뛰면 백엔드 블릿 수가 2 가 된다.
 */
SW_TEST_CASE( RHICheckedTextureBlitTest, CommandContextChecksBeforeTheBackend )
{
    SW_EXPECT_LOG( "RHI.BlitNotAllowed" );
    test::FakeRHIBufferFactory factory;
    test::FakeRHIDevice        device;
    device._pResourceFactory = &factory;
    device.resize( 64, 64 );
    test::FakeRHICommandContext context{ device };
    context.blitTexture( kSource, kRHIBackBufferTexture );
    device.resize( 128, 64 );
    context.blitTexture( kSource, kRHIBackBufferTexture );
    SW_EXPECT_EQUAL( 1u, context._blitNativeCount );
}
