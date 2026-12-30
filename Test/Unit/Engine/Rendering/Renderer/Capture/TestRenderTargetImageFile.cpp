#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Rendering/Renderer/Capture/RenderTargetImageFile.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/RGB10A2TestAccess.h"

SW_TEST_FILE_BEGIN( TestRenderTargetImageFile )

using namespace sw;

/**
 * @brief [RenderTargetImageFileTest] HDR10 백버퍼(R10G10B10A2)는 10 비트 채널을 8 비트로 줄여 푼다. 변이: 앞 세 바이트를 그대로 집으면 묶인 비트가 색이 되어 진다.
 */
SW_TEST_CASE( RenderTargetImageFileTest, RGB10A2UnpacksChannelsTo8Bit )
{
    const uint32  packed = RGB10A2TestAccess::fromRaw( 1023, 512, 0, 3 ).getPacked();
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

/**
 * @brief [RenderTargetImageFileTest] 읽어 온 바이트가 행 간격 × 높이보다 짧으면 풀지 않고 false 다(회색 · 색 경로 모두)
 * @details 변이: 크기를 보지 않으면 마지막 행에서 버퍼 밖을 읽는다. 행 간격이 한 행 픽셀보다 좁은 레이아웃도 거절한다.
 */
SW_TEST_CASE( RenderTargetImageFileTest, ShortBytesAreRejected )
{
    RHITextureMipSpan layout{};
    layout._width    = 2;
    layout._height   = 2;
    layout._rowBytes = 8;
    const vector<uint8> shortBytes( 8 + 7 ); // 마지막 행이 한 바이트 모자란다
    vector<uint8>       rgba;
    SW_EXPECT_FALSE( RenderTargetImageFile::unpackRGBA8( shortBytes, layout, RHIFormat::R8G8B8A8_UNORM, rgba ) );
    SW_EXPECT_FALSE( RenderTargetImageFile::unpackRGBA8( shortBytes, layout, RHIFormat::R32_FLOAT, rgba ) );

    const vector<uint8> fullBytes( 8 + 8, uint8{ 7 } );
    SW_EXPECT_TRUE( RenderTargetImageFile::unpackRGBA8( fullBytes, layout, RHIFormat::R8G8B8A8_UNORM, rgba ) );
    SW_EXPECT_EQUAL( size_t{ 16 }, rgba.size() );

    layout._rowBytes = 4; // 한 행 픽셀(8 바이트)보다 좁다
    SW_EXPECT_FALSE( RenderTargetImageFile::unpackRGBA8( fullBytes, layout, RHIFormat::R8G8B8A8_UNORM, rgba ) );
}

/**
 * @brief [RenderTargetImageFileTest] 실수 첨부는 값으로 풀어 [0,1] 로 자르고, 단일 채널은 회색이다. 변이: 앞 세 바이트를 그대로 집으면 실수의 가수 바이트가 색이 된다.
 */
SW_TEST_CASE( RenderTargetImageFileTest, FloatTexelsUnpackByValue )
{
    RHITextureMipSpan layout{};
    layout._width    = 1;
    layout._height   = 1;
    layout._rowBytes = 8;
    const float32 arrValue[2]{ 1.0f, -2.0f };
    vector<uint8> bytes( sizeof( arrValue ) );
    Memory::copy( bytes.data(), arrValue, sizeof( arrValue ) );

    vector<uint8> rgba;
    SW_EXPECT_TRUE( RenderTargetImageFile::unpackRGBA8( bytes, layout, RHIFormat::R32G32_FLOAT, rgba ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( rgba[0] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( rgba[1] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( rgba[2] ) );

    SW_EXPECT_TRUE( RenderTargetImageFile::unpackRGBA8( bytes, layout, RHIFormat::R32_FLOAT, rgba ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( rgba[1] ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( rgba[2] ) );
}

SW_TEST_FILE_END()
