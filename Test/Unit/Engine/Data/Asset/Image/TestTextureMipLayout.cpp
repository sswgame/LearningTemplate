#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Image/DDSTestFormat.h"

SW_TEST_FILE_BEGIN( TestTextureMipLayout )

// 밉 배치 — 머리만으로 구한 밉 구간이 파일 전체를 푼 결과(DDSLoader::loadFromMemory)의 같은 자리와 바이트까지 같고, 잘린 파일은 오류다(nogpu).

using namespace sw;

/** @brief [TextureMipLayoutTest] BC1 · BC7 · RGBA8 · ASTC 에서 밉 구간이 이어져 있고, 크기가 블록 셈과 같고, 내용이 전체 풀이의 같은 자리와 같다 */
SW_TEST_CASE( TextureMipLayoutTest, OffsetsMatchWholeFileDecode )
{
    const test::DDSTestFormat arrFormatCase[] = {
        {                          71, 4,  8}, // BC1_UNORM
        {                          98, 4, 16}, // BC7_UNORM
        {                          28, 1,  4}, // R8G8B8A8_UNORM
        {                         134, 4, 16}, // ASTC 4x4
        {                         150, 6, 16}, // ASTC 6x6 — 64 × 32 는 6 으로 나뉘지 않아 블록 올림을 본다
    };
    constexpr uint32 kWidth    = 64;
    constexpr uint32 kHeight   = 32;
    constexpr uint32 kMipCount = 7; // 64 × 32 → 1 × 1
    for ( const test::DDSTestFormat& format : arrFormatCase )
    {
        uint64                           payloadBytes = 0;
        const vector<uint8>              file         = format.makeDDS( kWidth, kHeight, kMipCount, payloadBytes );
        const expected<TextureMipLayout> layout       = TextureMipLayout::parse( file.data(), TextureMipLayout::kMaxHeaderBytes, file.size() );
        SW_REQUIRE_TRUE( layout.has_value() );
        DDSImageData whole;
        SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( file.data(), file.size(), whole ) );
        SW_REQUIRE_EQUAL( size_t( kMipCount ), layout.value()._listMip.size() );
        SW_EXPECT_EQUAL( format._dxgiFormat, layout.value()._dxgiFormat );

        const uint64 dataOffset = file.size() - whole._bytes.size();
        uint64       nextOffset = dataOffset;
        for ( uint32 mip = 0; mip < kMipCount; ++mip )
        {
            const TextureMipLayout::MipRange& entry = layout.value()._listMip[mip];
            SW_EXPECT_EQUAL( nextOffset, entry._offset );
            SW_EXPECT_EQUAL( format.computeMipBytes( kWidth, kHeight, mip ), uint64( entry._size ) );
            SW_EXPECT_EQUAL( MathUtil::max( kWidth >> mip, 1u ), entry._width );
            for ( uint32 byteIndex = 0; byteIndex < entry._size; ++byteIndex )
            {
                if ( file[entry._offset + byteIndex] != whole._bytes[entry._offset - dataOffset + byteIndex] )
                {
                    SW_EXPECT_TRUE_MSG( false, "mip bytes differ from the whole decode" );
                    break;
                }
            }
            nextOffset += entry._size;
        }
        SW_EXPECT_EQUAL( uint64( file.size() ), nextOffset );

        // 위쪽 밉 셋의 구간은 밉 0 처음부터 밉 2 끝까지다.
        uint64 rangeOffset = 0;
        uint64 rangeSize   = 0;
        layout.value().getRange( 0, 3, rangeOffset, rangeSize );
        SW_EXPECT_EQUAL( dataOffset, rangeOffset );
        SW_EXPECT_EQUAL( format.computeMipBytes( kWidth, kHeight, 0 ) + format.computeMipBytes( kWidth, kHeight, 1 ) + format.computeMipBytes( kWidth, kHeight, 2 ), rangeSize );
    }
}

/** @brief [TextureMipLayoutTest] 파일 길이가 머리가 말하는 바이트와 다르면(잘렸다 · 남는다) 오류다 */
SW_TEST_CASE( TextureMipLayoutTest, TruncatedFileIsError )
{
    SW_EXPECT_LOG( "TextureMipLayout.SizeMismatch" );
    SW_EXPECT_LOG( "DDS.Truncated" );
    const test::DDSTestFormat format       = { 71, 4, 8 };
    uint64                    payloadBytes = 0;
    const vector<uint8>       file         = format.makeDDS( 32, 32, 6, payloadBytes );
    SW_EXPECT_FALSE( TextureMipLayout::parse( file.data(), TextureMipLayout::kMaxHeaderBytes, file.size() - 1 ).has_value() );
    SW_EXPECT_FALSE( TextureMipLayout::parse( file.data(), TextureMipLayout::kMaxHeaderBytes, file.size() + 8 ).has_value() );
    SW_EXPECT_FALSE( TextureMipLayout::parse( file.data(), 40, file.size() ).has_value() ); // 머리가 잘렸다
}

SW_TEST_FILE_END()
