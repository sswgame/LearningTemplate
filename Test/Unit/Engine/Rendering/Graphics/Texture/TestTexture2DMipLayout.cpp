/**
 * @file TestTexture2DMipLayout.cpp
 * @brief 읽은 이미지로 센 밉 구간(`Texture2D::makeMipLayout`)이 파일 머리로 센 구간(`TextureMipLayout::parse`)과 같은가입니다(MR-2 — 올리기 줄이 다시 읽는 구간).
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Image/DDSFormatTestAccess.h"
#include "Unit/Engine/Data/Asset/Image/DDSTestFormat.h"

SW_TEST_FILE_BEGIN( TestTexture2DMipLayout )

using namespace sw;

/**
 * @brief [Texture2DMipLayoutTest] 읽은 이미지로 센 밉 구간(`Texture2D::makeMipLayout`)이 머리로 센 구간과 같다 — 올리기 줄이 다시 읽는 구간이 파일의 그 밉이다(MR-2)
 * @details 변이: `DDSImageData::_dataOffset` 를 적지 않으면 첫 구간이 머리만큼 앞으로 어긋나 진다.
 */
SW_TEST_CASE( Texture2DMipLayoutTest, ImageLayoutMatchesHeaderLayout )
{
    const test::DDSTestFormat arrFormatCase[] = {
        {71, 4,  8}, // BC1_UNORM
        {98, 4, 16}, // BC7_UNORM
        {28, 1,  4}, // R8G8B8A8_UNORM
    };
    constexpr uint32 kWidth    = 128;
    constexpr uint32 kHeight   = 64;
    constexpr uint32 kMipCount = 8; // 128 × 64 → 1 × 1
    for ( const test::DDSTestFormat& format : arrFormatCase )
    {
        uint64                           payloadBytes = 0;
        const vector<uint8>              file         = format.makeDDS( kWidth, kHeight, kMipCount, payloadBytes );
        const expected<TextureMipLayout> header       = TextureMipLayout::parse( file.data(), TextureMipLayout::kMaxHeaderBytes, file.size() );
        SW_REQUIRE_TRUE( header.has_value() );
        DDSImageData image;
        SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( file.data(), file.size(), image ) );
        const TextureMipLayout fromImage = Texture2D::makeMipLayout( image );
        SW_REQUIRE_EQUAL( header.value()._listMip.size(), fromImage._listMip.size() );
        SW_EXPECT_EQUAL( header.value()._dxgiFormat, fromImage._dxgiFormat );
        for ( size_t mip = 0; mip < fromImage._listMip.size(); ++mip )
        {
            SW_EXPECT_EQUAL( header.value()._listMip[mip]._offset, fromImage._listMip[mip]._offset );
            SW_EXPECT_EQUAL( header.value()._listMip[mip]._size, fromImage._listMip[mip]._size );
            SW_EXPECT_EQUAL( header.value()._listMip[mip]._width, fromImage._listMip[mip]._width );
            SW_EXPECT_EQUAL( header.value()._listMip[mip]._height, fromImage._listMip[mip]._height );
        }
    }
}

/**
 * @brief [Texture2DMipLayoutTest] DDS 번호 표의 줄마다 블록이 그 RHIFormat 의 블록과 같다
 * @details sRGB 줄이 짝과 다른 크기로 읽히지 않게 한다. 표(`DDSFormat`)가 RHIFormatInfo 보다 아래 층이고 맵이라 컴파일 때 볼 수 없어 여기서 본다.
 */
SW_TEST_CASE( Texture2DMipLayoutTest, DDSRowBlocksMatchTheirFormat )
{
    for ( const auto& row : DDSFormatTestAccess::getFormatTable() )
    {
        const DDSFormatRow& value = row.second;
        if ( value._format == RHIFormat::Unknown )
            continue;
        const RHIFormatBlockInfo block = RHIFormatInfo::getBlockInfo( value._format );
        SW_EXPECT_TRUE_MSG( block._blockWidth == value._blockWidth && block._blockHeight == value._blockHeight && block._blockBytes == value._blockBytes, value._pName );
    }
}

SW_TEST_FILE_END()
