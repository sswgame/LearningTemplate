#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderTargetReadback )

using namespace sw;

/**
 * @brief [RenderTargetReadbackTest] 첨부 읽기의 픽셀 풀기(`gpu.inspect` · 에디터 렌더 타깃 창이 함께 쓴다) — 8 비트 · 32 비트 실수 · 범위 밖
 */
SW_TEST_CASE( RenderTargetReadbackTest, ReadbackPixelDecodes )
{
    RHITextureMipSpan layout{};
    layout._width    = 2;
    layout._height   = 1;
    layout._rowBytes = 8;
    const vector<uint8> rgba{ 0, 0, 0, 0, 255, 0, 51, 255 };
    float4              value{};
    SW_EXPECT_TRUE( RenderTargetReadback::readPixel( rgba, layout, RHIFormat::R8G8B8A8_UNORM, false, 1, 0, value ) );
    SW_EXPECT_NEAR( 1.0f, value._x, 1e-6f );
    SW_EXPECT_NEAR( 0.2f, value._z, 1e-6f );
    SW_EXPECT_FALSE( RenderTargetReadback::readPixel( rgba, layout, RHIFormat::R8G8B8A8_UNORM, false, 2, 0, value ) );
    SW_EXPECT_EQUAL( 4u, RenderTargetReadback::getChannelCount( RHIFormat::R8G8B8A8_UNORM, false ) );
    SW_EXPECT_FALSE( RenderTargetReadback::isDecodableFormat( RHIFormat::BC1_UNORM, false ) );

    vector<uint8> depth( 8, 0 );
    const float32 depthValue = 0.25f;
    Memory::copy( depth.data() + 4, &depthValue, sizeof( depthValue ) );
    SW_EXPECT_TRUE( RenderTargetReadback::readPixel( depth, layout, RHIFormat::D24_UNORM_S8_UINT, true, 1, 0, value ) );
    SW_EXPECT_NEAR( 0.25f, value._x, 1e-6f );
}

/**
 * @brief [RenderTargetReadbackTest] 첨부가 되는 색 형식은 모두 풀 수 있다
 * @details 변이: 형식 목록(`SW_RHI_FORMAT_LIST`)에 첨부 형식을 더하고 `RenderTargetImageFile::findTexelDecoder` 에 갈래를 빠뜨리면 렌더 타깃 창 · `gpu.inspect` 가 그 첨부를 읽지 못한다.
 */
SW_TEST_CASE( RenderTargetReadbackTest, RenderableColorFormatsDecode )
{
    for ( const RHIFormat format : EnumRange<RHIFormat>{} )
    {
        const bool bColorAttachment = RHIFormatInfo::isRenderable( format ) && RHIFormatInfo::isDepth( format ) == false;
        if ( bColorAttachment )
            SW_EXPECT_TRUE( RenderTargetReadback::isDecodableFormat( format, false ) );
    }
}

SW_TEST_FILE_END()
