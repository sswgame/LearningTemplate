#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Renderer/Capture/RenderTargetImageFile.h"

using namespace sw;

/**
 * @brief [RenderTargetImageFileTest] HDR10 백버퍼(R10G10B10A2)는 10 비트 채널을 8 비트로 줄여 푼다. 변이: 앞 세 바이트를 그대로 집으면 묶인 비트가 색이 되어 진다.
 */
SW_TEST_CASE( RenderTargetImageFileTest, RGB10A2UnpacksChannelsTo8Bit )
{
    const uint32  packed = RGB10A2::fromRaw( 1023, 512, 0, 3 ).getPacked();
    vector<uint8> bytes( 4 );
    Memory::copy( bytes.data(), &packed, sizeof( packed ) );
    RHITextureMipSpan layout{};
    layout._width    = 1;
    layout._height   = 1;
    layout._rowBytes = 4;

    vector<uint8> rgba;
    SW_EXPECT_TRUE( RenderTargetImageFile::unpackRGBA8( bytes, layout, RHIFormat::R10G10B10A2_UNORM, rgba ) );
    SW_EXPECT_EQUAL( size_t{ 4 }, rgba.size() );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( rgba[0] ) );
    SW_EXPECT_EQUAL( 128u, static_cast<uint32>( rgba[1] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( rgba[2] ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( rgba[3] ) );
}
