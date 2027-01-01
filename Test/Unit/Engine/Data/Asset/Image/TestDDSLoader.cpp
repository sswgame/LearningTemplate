#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Data/Asset/Image/TextureMipLayout.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Image/DDSFormatTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDDSLoader )

using namespace sw;

namespace
{
    /** @struct DDSLoaderTestAccess @brief `DDSLoader` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DDSLoaderTestAccess
    {
        static constexpr const utf8* kGetLegacyFourCCTable  = "getLegacyFourCCTable";
        static constexpr const utf8* kGetLegacyRGBMaskTable = "getLegacyRGBMaskTable";

        static span<const DDSLegacyFourCC>  getLegacyFourCCTable() { return test::ReflectedMethod<span<const DDSLegacyFourCC>()>::callStatic<DDSLoader>( kGetLegacyFourCCTable ); }
        static span<const DDSLegacyRGBMask> getLegacyRGBMaskTable() { return test::ReflectedMethod<span<const DDSLegacyRGBMask>()>::callStatic<DDSLoader>( kGetLegacyRGBMaskTable ); }
    };
} // namespace

// DDSLoaderTest — DDS 머리 읽기: 쓰는 쪽(ImageFileWriter)과의 DX10 왕복, 옛 머리의 FourCC · D3DFMT 정수 · RGB 마스크가 가리키는 DXGI 형식,
// 0 인 깊이 · 밉 수, 실패(짧음 · 마법 수 · 머리 크기 · 모르는 형식 · DX10 머리 잘림 · 픽셀 없음)는 출력을 비운다. 케이스 폴더에 파일 하나를 쓴다(nogpu).

namespace
{
    constexpr uint32 kWidth  = 4;
    constexpr uint32 kHeight = 2;

    struct LegacyPixelFormat
    {
        uint32 _flags;
        uint32 _fourCC;
        uint32 _bitCount;
        uint32 _rMask;
        uint32 _gMask;
        uint32 _bMask;
        uint32 _aMask;
    };

    /** @brief 옛 머리(DX10 확장 없음) DDS 를 만듭니다. 머리 뒤에 @p payloadSize 바이트를 붙입니다. */
    vector<uint8> makeLegacyDDS( const LegacyPixelFormat& pixelFormat, size_t payloadSize, uint32 depth = 0, uint32 mipCount = 0, uint32 caps2 = 0 )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint32( bytes, DDSFormat::kMagic );
        ByteOrderCodec::appendUint32( bytes, DDSFormat::kHeaderSize );
        ByteOrderCodec::appendUint32( bytes, 0 ); // 플래그
        ByteOrderCodec::appendUint32( bytes, kHeight );
        ByteOrderCodec::appendUint32( bytes, kWidth );
        ByteOrderCodec::appendUint32( bytes, 0 ); // 행 바이트 수
        ByteOrderCodec::appendUint32( bytes, depth );
        ByteOrderCodec::appendUint32( bytes, mipCount );
        for ( uint32 index = 0; index < 11; ++index )
        {
            ByteOrderCodec::appendUint32( bytes, 0 );
        }
        ByteOrderCodec::appendUint32( bytes, DDSFormat::kPixelFormatSize );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._flags );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._fourCC );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._bitCount );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._rMask );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._gMask );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._bMask );
        ByteOrderCodec::appendUint32( bytes, pixelFormat._aMask );
        ByteOrderCodec::appendUint32( bytes, 0 ); // caps
        ByteOrderCodec::appendUint32( bytes, caps2 );
        for ( uint32 index = 0; index < 3; ++index )
        {
            ByteOrderCodec::appendUint32( bytes, 0 ); // caps3 · caps4 · 예약
        }
        bytes.resize( bytes.size() + payloadSize, 0x5A );
        return bytes;
    }

    /** @brief DX10 머리 DDS 를 만듭니다(형식 @p dxgiFormat, 배열 @p arraySize, misc @p miscFlag). 머리 뒤에 @p payloadSize 바이트를 붙입니다. */
    vector<uint8> makeDx10DDS( uint32 dxgiFormat, size_t payloadSize, uint32 arraySize = 1, uint32 miscFlag = 0 )
    {
        vector<uint8> bytes = makeLegacyDDS( LegacyPixelFormat{ DDSFormat::kPixelFormatFourCCFlag, DDSFormat::kDx10FourCC, 0, 0, 0, 0, 0 }, 0 );
        ByteOrderCodec::appendUint32( bytes, dxgiFormat );
        ByteOrderCodec::appendUint32( bytes, 3 ); // D3D10_RESOURCE_DIMENSION_TEXTURE2D
        ByteOrderCodec::appendUint32( bytes, miscFlag );
        ByteOrderCodec::appendUint32( bytes, arraySize );
        ByteOrderCodec::appendUint32( bytes, 0 ); // misc2
        bytes.resize( bytes.size() + payloadSize, 0x5A );
        return bytes;
    }

    LegacyPixelFormat makeFourCC( uint32 fourCC )
    {
        return LegacyPixelFormat{ DDSFormat::kPixelFormatFourCCFlag, fourCC, 0, 0, 0, 0, 0 };
    }

    LegacyPixelFormat makeRGB( uint32 rMask, uint32 gMask, uint32 bMask, uint32 aMask )
    {
        return LegacyPixelFormat{ DDSFormat::kPixelFormatRGBFlag, 0, 32, rMask, gMask, bMask, aMask };
    }

    /** @brief 성공한 읽기로 채워 둔 출력입니다. 실패한 읽기가 이것을 비우는지 봅니다. */
    DDSImageData makeLoadedImage()
    {
        const vector<uint8> bytes = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 8 );
        DDSImageData        image;
        SW_EXPECT_TRUE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
        return image;
    }

    // 머리 안 자리(매직 포함, 바이트). DX10 머리는 매직 + 머리(124) 뒤에 온다.
    constexpr size_t kHeightOffset    = 12;
    constexpr size_t kWidthOffset     = 16;
    constexpr size_t kDepthOffset     = 24;
    constexpr size_t kArraySizeOffset = 140;

    /** @brief 꾸민 머리를 만들려고 @p offset 자리의 32 비트 값을 바꿉니다(작은 끝). */
    void patchUint32( vector<uint8>& bytes, size_t offset, uint32 value )
    {
        for ( size_t index = 0; index < sizeof( uint32 ); ++index )
        {
            bytes[offset + index] = static_cast<uint8>( value >> ( index * 8u ) );
        }
    }
} // namespace

/** @brief [DDSLoaderTest] 알파 마스크가 없는 RGBX 는 RGBA8 로 읽고 알파를 255 로 채운다(X 바이트가 0 이면 투명해진다) */
SW_TEST_CASE( DDSLoaderTest, RGBXReadsAsOpaque )
{
    const size_t        payloadSize = MathUtil::multiplySize( kWidth, kHeight, 4u );
    const vector<uint8> bytes       = makeLegacyDDS( makeRGB( 0x000000FF, 0x0000FF00, 0x00FF0000, 0 ), payloadSize );
    DDSImageData        image;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
    SW_REQUIRE_TRUE( image._bytes.size() == payloadSize );
    SW_EXPECT_EQUAL( image._bytes[2], uint8{ 0x5A } );
    SW_EXPECT_EQUAL( image._bytes[3], uint8{ 0xFF } );
    SW_EXPECT_EQUAL( image._bytes.back(), uint8{ 0xFF } );
}

/**
 * @brief [DDSLoaderTest] 쓰는 쪽이 낸 DX10 머리 RGBA8 파일을 읽으면 크기 · 형식 28 · 픽셀이 그대로이고, 0 으로 쓴 깊이는 1 이다
 */
SW_TEST_CASE( DDSLoaderTest, ReadsWhatImageFileWriterWrites )
{
    vector<uint8> rgbaBytes( MathUtil::multiplySize( kWidth, kHeight, 4u ) );
    for ( size_t index = 0; index < rgbaBytes.size(); ++index )
    {
        rgbaBytes[index] = static_cast<uint8>( index * 9u );
    }
    const AbsolutePath path = test::TestRunner::makeScratchPath( "image.dds" );
    SW_REQUIRE_TRUE( ImageFileWriter::writeDDS( path, rgbaBytes, kWidth, kHeight, 1, DDSFormat::kDXGIFormatR8G8B8A8Unorm ) );
    vector<uint8> fileBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, fileBytes ).has_value() );

    DDSImageData image;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( fileBytes.data(), fileBytes.size(), image ) );
    SW_EXPECT_TRUE( image.isValid() );
    SW_EXPECT_EQUAL( kWidth, image._width );
    SW_EXPECT_EQUAL( kHeight, image._height );
    SW_EXPECT_EQUAL( 1u, image._depth );
    SW_EXPECT_EQUAL( 1u, image._mipCount );
    SW_EXPECT_EQUAL( 28u, image._dxgiFormat );
    SW_EXPECT_TRUE( image._bCompressed == SW_FALSE );
    SW_EXPECT_TRUE( image._bBGRA == SW_FALSE );
    SW_REQUIRE_EQUAL( rgbaBytes.size(), image._bytes.size() );
    SW_EXPECT_TRUE( image._bytes == rgbaBytes );
}

/**
 * @brief [DDSLoaderTest] 밉이 둘 이상이면 쓰는 쪽이 MIPMAPCOUNT · COMPLEX · MIPMAP 표지를 켜고, 하나면 끄며, 블록 압축은 행 대신 밉 0 바이트(LINEARSIZE)를 적는다. 밉 사슬과 길이가 다른 바이트는 쓰지 않는다
 * @details 로더는 표지를 보지 않아 왕복만으로는 잡히지 않는다(DirectXTex 같은 바깥 도구가 밉 0 하나로 읽는다). 변이: 표지를 빼면 첫 묶음이 진다.
 */
SW_TEST_CASE( DDSLoaderTest, WriterMarksMipChainsInTheHeader )
{
    // 파일 앞 매직 뒤의 머리를 읽는다. 읽지 못하면 머리가 0 이라 아래 단언이 진다.
    const auto readHeader = []( const AbsolutePath& path )
    {
        vector<uint8> fileBytes;
        DDSFileHeader header{};
        if ( FileUtil::readFile( path, fileBytes ).has_value() && fileBytes.size() >= sizeof( uint32 ) + sizeof( header ) )
            Memory::copy( &header, fileBytes.data() + sizeof( uint32 ), sizeof( header ) );
        return header;
    };
    constexpr uint32 kRGBA8 = 28;
    constexpr uint32 kBC1   = 71;

    const AbsolutePath  mipPath = test::TestRunner::makeScratchPath( "mips.dds" );
    const vector<uint8> mipPayload( size_t{ 4 * 2 + 2 * 1 + 1 * 1 } * 4u, 0x5A ); // 4x2 · 2x1 · 1x1
    SW_REQUIRE_TRUE( ImageFileWriter::writeDDS( mipPath, mipPayload, kWidth, kHeight, 3, kRGBA8 ) );
    const DDSFileHeader mipHeader = readHeader( mipPath );
    SW_EXPECT_EQUAL( DDSFormat::kHeaderSize, mipHeader._size );
    SW_EXPECT_EQUAL( 3u, mipHeader._mipMapCount );
    SW_EXPECT_TRUE( ( mipHeader._flags & DDSFormat::kHeaderFlagMipMapCount ) != 0 );
    SW_EXPECT_TRUE( ( mipHeader._caps & DDSFormat::kCapsComplex ) != 0 );
    SW_EXPECT_TRUE( ( mipHeader._caps & DDSFormat::kCapsMipMap ) != 0 );
    SW_EXPECT_TRUE( ( mipHeader._flags & DDSFormat::kHeaderFlagPitch ) != 0 );
    SW_EXPECT_EQUAL( kWidth * 4u, mipHeader._pitchOrLinearSize );

    const AbsolutePath  singlePath = test::TestRunner::makeScratchPath( "single.dds" );
    const vector<uint8> singlePayload( size_t{ kWidth * kHeight } * 4u, 0x5A );
    SW_REQUIRE_TRUE( ImageFileWriter::writeDDS( singlePath, singlePayload, kWidth, kHeight, 1, kRGBA8 ) );
    const DDSFileHeader singleHeader = readHeader( singlePath );
    SW_EXPECT_EQUAL( DDSFormat::kHeaderSize, singleHeader._size );
    SW_EXPECT_TRUE( ( singleHeader._flags & DDSFormat::kHeaderFlagMipMapCount ) == 0 );
    SW_EXPECT_TRUE( ( singleHeader._caps & ( DDSFormat::kCapsComplex | DDSFormat::kCapsMipMap ) ) == 0 );

    const AbsolutePath  bcPath = test::TestRunner::makeScratchPath( "bc1.dds" );
    const vector<uint8> bcPayload( 8, 0x5A ); // 4x2 는 BC1 블록 하나(8 바이트)
    SW_REQUIRE_TRUE( ImageFileWriter::writeDDS( bcPath, bcPayload, kWidth, kHeight, 1, kBC1 ) );
    const DDSFileHeader bcHeader = readHeader( bcPath );
    SW_EXPECT_TRUE( ( bcHeader._flags & DDSFormat::kHeaderFlagLinearSize ) != 0 );
    SW_EXPECT_TRUE( ( bcHeader._flags & DDSFormat::kHeaderFlagPitch ) == 0 );
    SW_EXPECT_EQUAL( 8u, bcHeader._pitchOrLinearSize );

    SW_EXPECT_LOG( "ImageFileWriter.DDSPayloadSize" );
    SW_EXPECT_FALSE( ImageFileWriter::writeDDS( test::TestRunner::makeScratchPath( "short.dds" ), singlePayload, kWidth, kHeight, 3, kRGBA8 ) );
}

/**
 * @brief [DDSLoaderTest] 옛 머리의 FourCC · D3DFMT 정수 · RGB 마스크는 표의 DXGI 형식이 되고, BC 형식은 압축 · B8G8R8 형식은 BGRA 로 표시된다
 */
SW_TEST_CASE( DDSLoaderTest, LegacyHeadersMapToDXGIFormats )
{
    struct Case
    {
        LegacyPixelFormat _pixelFormat;
        uint32            _dxgiFormat;
        bool              _bCompressed;
        bool              _bBgra;
        size_t            _payloadSize; ///< 4 × 2 한 장의 바이트(BC 는 4×4 블록 하나)
    };
    const Case arrCase[] = {
        { makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 71, true, false, 8 },
        { makeFourCC( ByteOrderCodec::makeFourCC( "DXT5" ) ), 77, true, false, 16 },
        { makeFourCC( ByteOrderCodec::makeFourCC( "ATI2" ) ), 83, true, false, 16 },
        { makeFourCC( 113 ), 10, false, false, 64 }, // D3DFMT_A16B16G16R16F
        { makeFourCC( 114 ), 41, false, false, 32 }, // D3DFMT_R32F
        { makeRGB( 0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u ), 28, false, false, 32 },
        { makeRGB( 0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0x00000000u ), 28, false, false, 32 },
        { makeRGB( 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u ), 87, false, true, 32 },
        { makeRGB( 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0x00000000u ), 88, false, true, 32 },
    };
    for ( const Case& testCase : arrCase )
    {
        const vector<uint8> bytes = makeLegacyDDS( testCase._pixelFormat, testCase._payloadSize );
        DDSImageData        image;
        SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
        SW_EXPECT_EQUAL( testCase._dxgiFormat, image._dxgiFormat );
        SW_EXPECT_EQUAL( testCase._bCompressed, image._bCompressed == SW_TRUE );
        SW_EXPECT_EQUAL( testCase._bBgra, image._bBGRA == SW_TRUE );
        SW_EXPECT_EQUAL( testCase._payloadSize, image._bytes.size() );
    }

    // 표를 돌려주는 함수는 읽기가 쓰는 표 그대로다
    SW_EXPECT_EQUAL( size_t( 15 ), DDSLoaderTestAccess::getLegacyFourCCTable().size() );
    SW_EXPECT_EQUAL( size_t( 4 ), DDSLoaderTestAccess::getLegacyRGBMaskTable().size() );
}

/**
 * @brief [DDSLoaderTest] 머리에 적은 깊이 · 밉 수는 그대로 읽고, 0 이면 1 로 본다
 * @details DXT1 4×2×3 밉 셋: 밉 0 은 블록 하나 × 깊이 3(24 B), 밉 1 · 2 는 블록 하나(8 B씩) — 40 B.
 */
SW_TEST_CASE( DDSLoaderTest, KeepsDepthAndMipCount )
{
    const vector<uint8> bytes = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 40, 3, 3 );
    DDSImageData        image;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
    SW_EXPECT_EQUAL( 3u, image._depth );
    SW_EXPECT_EQUAL( 3u, image._mipCount );
    SW_EXPECT_EQUAL( 1u, image._layerCount );
}

/**
 * @brief [DDSLoaderTest] 픽셀 바이트 수는 너비 × 높이 × 형식 크기(밉 · 층 포함)와 정확히 같아야 한다 — 짧거나 길면 실패하고 출력을 비운다
 * @details 전에는 머리 뒤 바이트를 크기와 견주지 않아, 잘린 파일은 업로드가 버퍼 밖을 읽었고 밉 수 · 형식을 잘못 적은 파일도 그대로 읽혔다.
 */
SW_TEST_CASE( DDSLoaderTest, PayloadMustMatchTheFormatSize )
{
    SW_EXPECT_LOG( "DDS.PayloadSizeMismatch" );
    const LegacyPixelFormat rgba = makeRGB( 0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u );
    // RGBA8 4×2 = 32 B
    const size_t arrBadSize[] = { 31, 33, 8 };
    for ( const size_t badSize : arrBadSize )
    {
        const vector<uint8> bytes = makeLegacyDDS( rgba, badSize );
        DDSImageData        image = makeLoadedImage();
        SW_EXPECT_FALSE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
        SW_EXPECT_FALSE( image.isValid() );
    }
    // 밉 둘(4×2 + 2×1) = 40 B
    DDSImageData        image;
    const vector<uint8> twoMips = makeLegacyDDS( rgba, 40, 0, 2 );
    SW_EXPECT_TRUE( DDSLoader::loadFromMemory( twoMips.data(), twoMips.size(), image ) );
    const vector<uint8> twoMipsShort = makeLegacyDDS( rgba, 32, 0, 2 );
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( twoMipsShort.data(), twoMipsShort.size(), image ) );
    // DX10 R16_FLOAT 4×2 = 16 B — 형식마다 화소 바이트가 다르다
    const vector<uint8> halfFloat = makeDx10DDS( 54, 16 );
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( halfFloat.data(), halfFloat.size(), image ) );
    SW_EXPECT_EQUAL( size_t( 16 ), image._bytes.size() );
}

/**
 * @brief [DDSLoaderTest] 배열 · 큐브 맵은 층 수를 세어 바이트를 견준다 — DX10 배열 × misc 큐브 면 여섯, 옛 머리 caps2 큐브 맵
 */
SW_TEST_CASE( DDSLoaderTest, ArraysAndCubeMapsCountTheirLayers )
{
    DDSImageData        image;
    const vector<uint8> array = makeDx10DDS( 28, size_t( 32 ) * 3, 3 );
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( array.data(), array.size(), image ) );
    SW_EXPECT_EQUAL( 3u, image._layerCount );
    const vector<uint8> cubeArray = makeDx10DDS( 28, size_t( 32 ) * 12, 2, DDSFormat::kDx10MiscTextureCubeFlag );
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( cubeArray.data(), cubeArray.size(), image ) );
    SW_EXPECT_EQUAL( 12u, image._layerCount );
    const vector<uint8> legacyCube = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), size_t( 8 ) * 6, 0, 0, DDSFormat::kCaps2CubemapFlag );
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( legacyCube.data(), legacyCube.size(), image ) );
    SW_EXPECT_EQUAL( 6u, image._layerCount );
}

/**
 * @brief [DDSLoaderTest] 온전한 사슬보다 많은 밉 수 · 배열 크기 0 은 깨진 머리, 크기 표에 없는 DX10 형식은 모르는 형식이다
 */
SW_TEST_CASE( DDSLoaderTest, InconsistentHeadersFail )
{
    SW_EXPECT_LOG( "DDS.CorruptHeader" );
    SW_EXPECT_LOG( "DDS.UnsupportedFormat" );
    DDSImageData        image;
    const vector<uint8> tooManyMips = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), size_t( 8 ) * 4, 0, 4 ); // 4×2 는 밉 셋까지
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( tooManyMips.data(), tooManyMips.size(), image ) );
    const vector<uint8> emptyArray = makeDx10DDS( 28, 32, 0 );
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( emptyArray.data(), emptyArray.size(), image ) );
    const vector<uint8> unknownDXGI = makeDx10DDS( 11, 64 ); // R16G16B16A16_UNORM — 크기 표에 없다
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( unknownDXGI.data(), unknownDXGI.size(), image ) );
    SW_EXPECT_FALSE( image.isValid() );
}

/**
 * @brief [DDSLoaderTest] 크기 표의 블록은 1×1 · 4×4 · 6×6 이고, 옛 머리 표가 가리키는 형식은 모두 크기 표에 있다(번호는 맵 열쇠라 겹칠 수 없다)
 */
SW_TEST_CASE( DDSLoaderTest, FormatSizeTableCoversTheLegacyTables )
{
    for ( const auto& [dxgiFormat, row] : DDSFormatTestAccess::getFormatTable() )
    {
        fixed_string<constant::buffer::kMax64> text;
        formatstring( text, "DXGI %# has a bad block", dxgiFormat );
        SW_EXPECT_TRUE_MSG( row._blockBytes > 0, text );
        SW_EXPECT_TRUE_MSG( row._blockWidth == row._blockHeight && ( row._blockWidth == 1 || row._blockWidth == 4 || row._blockWidth == 6 ), text );
    }
    for ( const DDSLegacyFourCC& row : DDSLoaderTestAccess::getLegacyFourCCTable() )
    {
        fixed_string<constant::buffer::kMax64> text;
        formatstring( text, "legacy FourCC maps to DXGI %# which has no size", row._dxgiFormat );
        SW_EXPECT_TRUE_MSG( DDSFormat::findRow( row._dxgiFormat ) != nullptr, text );
    }
    for ( const DDSLegacyRGBMask& row : DDSLoaderTestAccess::getLegacyRGBMaskTable() )
    {
        fixed_string<constant::buffer::kMax64> text;
        formatstring( text, "legacy RGB mask maps to DXGI %# which has no size", row._dxgiFormat );
        SW_EXPECT_TRUE_MSG( DDSFormat::findRow( row._dxgiFormat ) != nullptr, text );
    }
}

/**
 * @brief [DDSLoaderTest] _SRGB 번호는 sRGB RHIFormat 으로 읽히고, 그 형식을 쓸 때 같은 번호로 돌아온다(sRGB 가 왕복에서 사라지지 않는다). 짝이 없는 번호는 선형 그대로다
 */
SW_TEST_CASE( DDSLoaderTest, SRGBNumbersRoundTripAsSRGBFormats )
{
    struct NumberPair
    {
        uint32    _dxgiFormat;
        RHIFormat _format;
    };
    const NumberPair arrPair[] = {
        {                                 29,   RHIFormat::R8G8B8A8_UNORM_SRGB},
        {                                 91,   RHIFormat::B8G8R8A8_UNORM_SRGB},
        {                                 72,        RHIFormat::BC1_UNORM_SRGB},
        {                                 75,        RHIFormat::BC2_UNORM_SRGB},
        {                                 78,        RHIFormat::BC3_UNORM_SRGB},
        {                                 99,        RHIFormat::BC7_UNORM_SRGB},
        {                                135,   RHIFormat::ASTC_4x4_UNORM_SRGB},
        {                                151,   RHIFormat::ASTC_6x6_UNORM_SRGB},
        {                               1004, RHIFormat::ETC2_RGBA8_UNORM_SRGB},
        {                                 28,        RHIFormat::R8G8B8A8_UNORM},
        {                                 98,             RHIFormat::BC7_UNORM},
        {                                 83,             RHIFormat::BC5_UNORM},
    };
    for ( const NumberPair& pair : arrPair )
    {
        const DDSFormatRow* pRow = DDSFormat::findRow( pair._dxgiFormat );
        SW_REQUIRE_TRUE( pRow != nullptr );
        SW_EXPECT_TRUE( pRow->_format == pair._format );
        const optional<uint32> written = DDSFormat::findDXGIFormatOf( pair._format );
        SW_REQUIRE_TRUE( written.has_value() );
        SW_EXPECT_EQUAL( pair._dxgiFormat, *written );
    }
    SW_EXPECT_EQUAL( 87u, *DDSFormat::findDXGIFormatOf( RHIFormat::B8G8R8A8_UNORM ) ); // X 채널 줄(88)은 쓰지 않는다
}

/**
 * @brief [DDSLoaderTest] 짧은 버퍼 · 틀린 마법 수 · 틀린 머리 크기 · DX10 머리 잘림 · 픽셀 없음은 실패이고, 앞서 채운 출력도 비운다
 */
SW_TEST_CASE( DDSLoaderTest, MalformedBuffersFailAndClearTheOutput )
{
    SW_EXPECT_LOG( "DDS.Truncated" );
    SW_EXPECT_LOG( "DDS.InvalidMagic" );
    SW_EXPECT_LOG( "DDS.CorruptHeader" );

    DDSImageData image = makeLoadedImage();
    SW_REQUIRE_TRUE( image.isValid() );

    const vector<uint8> tooShort( 16 );
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( tooShort.data(), tooShort.size(), image ) );
    SW_EXPECT_FALSE( image.isValid() );
    SW_EXPECT_EQUAL( 0u, image._width );
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( nullptr, 512, image ) );

    vector<uint8> badMagic = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 8 );
    badMagic[0]            = 'X';
    image                  = makeLoadedImage();
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( badMagic.data(), badMagic.size(), image ) );
    SW_EXPECT_FALSE( image.isValid() );

    vector<uint8> badHeaderSize = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 8 );
    badHeaderSize[4]            = 100; // 머리 크기 124 → 100
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( badHeaderSize.data(), badHeaderSize.size(), image ) );

    vector<uint8> zeroWidth = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 8 );
    zeroWidth[16]           = 0; // 너비(머리 다섯째 칸, 값 4)를 0 으로
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( zeroWidth.data(), zeroWidth.size(), image ) );

    const vector<uint8> truncatedDx10 = makeLegacyDDS( makeFourCC( DDSFormat::kDx10FourCC ), 0 );
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( truncatedDx10.data(), truncatedDx10.size(), image ) );

    const vector<uint8> headerOnly = makeLegacyDDS( makeFourCC( ByteOrderCodec::makeFourCC( "DXT1" ) ), 0 );
    image                          = makeLoadedImage();
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( headerOnly.data(), headerOnly.size(), image ) );
    SW_EXPECT_FALSE( image.isValid() );
}

/**
 * @brief [DDSLoaderTest] 표에 없는 FourCC · RGB 마스크, 형식 플래그가 없는 머리는 알아보지 못한 형식으로 실패한다(형식 0 을 성공으로 내보내지 않는다)
 */
SW_TEST_CASE( DDSLoaderTest, UnknownFormatsFail )
{
    SW_EXPECT_LOG( "DDS.UnsupportedFormat" );

    const LegacyPixelFormat arrPixelFormat[] = {
        makeFourCC( ByteOrderCodec::makeFourCC( "ABCD" ) ),
        makeRGB( 0x0000FFFFu, 0x00FF0000u, 0xFF000000u, 0x00000000u ),
        LegacyPixelFormat{ 0, 0, 0, 0, 0, 0, 0 },
    };
    for ( const LegacyPixelFormat& pixelFormat : arrPixelFormat )
    {
        const vector<uint8> bytes = makeLegacyDDS( pixelFormat, 16 );
        DDSImageData        image = makeLoadedImage();
        SW_EXPECT_FALSE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
        SW_EXPECT_FALSE( image.isValid() );
    }
}

/**
 * @brief [DDSLoaderTest] 하드웨어 한도(2D 변 16384, 3D 변 2048, 층 2048)를 넘는 머리는 깨진 머리다. 바이트 셈이 감겨 작은 픽셀 바이트와 맞아떨어지는 꾸민 머리도 거절한다
 * @details 너비 · 높이를 2^30 으로 적은 BC7 머리는 바이트 셈이 2^64 을 넘겨 0 으로 감긴다. 배열 크기 0x2AAAAAAB 에 큐브 깃발을 켜면 32 비트 층 수가 2 로 감긴다.
 */
SW_TEST_CASE( DDSLoaderTest, OversizedHeadersFail )
{
    SW_EXPECT_LOG( "DDS.CorruptHeader" );
    constexpr uint32 kBC7Unorm = 98;
    DDSImageData     image;

    vector<uint8> wrapped = makeDx10DDS( kBC7Unorm, 0 );
    patchUint32( wrapped, kWidthOffset, 1u << 30 );
    patchUint32( wrapped, kHeightOffset, 1u << 30 );
    wrapped.push_back( 0 ); // 픽셀 바이트가 있어야 크기 견주기까지 간다
    SW_EXPECT_FALSE( DDSLoader::parseHeader( wrapped.data(), wrapped.size() ).has_value() );
    SW_EXPECT_FALSE( DDSLoader::loadFromMemory( wrapped.data(), wrapped.size(), image ) );

    vector<uint8> wideRow = makeDx10DDS( 28, 0 );
    patchUint32( wideRow, kWidthOffset, 16385 );
    SW_EXPECT_FALSE( DDSLoader::parseHeader( wideRow.data(), wideRow.size() ).has_value() );
    patchUint32( wideRow, kWidthOffset, 16384 );
    SW_EXPECT_TRUE( DDSLoader::parseHeader( wideRow.data(), wideRow.size() ).has_value() );

    vector<uint8> deepVolume = makeDx10DDS( 28, 0 );
    patchUint32( deepVolume, kDepthOffset, 2049 );
    SW_EXPECT_FALSE( DDSLoader::parseHeader( deepVolume.data(), deepVolume.size() ).has_value() );
    patchUint32( deepVolume, kDepthOffset, 2 );
    patchUint32( deepVolume, kWidthOffset, 4096 ); // 3D 는 변마다 2048 까지
    SW_EXPECT_FALSE( DDSLoader::parseHeader( deepVolume.data(), deepVolume.size() ).has_value() );

    vector<uint8> wrappedCube = makeDx10DDS( 28, size_t( 32 ) * 2, 1, DDSFormat::kDx10MiscTextureCubeFlag );
    patchUint32( wrappedCube, kArraySizeOffset, 0x2AAAAAABu );
    SW_EXPECT_FALSE( DDSLoader::parseHeader( wrappedCube.data(), wrappedCube.size() ).has_value() );
    const vector<uint8> manyLayers = makeDx10DDS( 28, 0, 2049 );
    SW_EXPECT_FALSE( DDSLoader::parseHeader( manyLayers.data(), manyLayers.size() ).has_value() );
    SW_EXPECT_FALSE( image.isValid() );
}

/**
 * @brief [DDSLoaderTest] 밉 하나가 4 GiB 를 넘으면 밉 범위(32 비트 크기 칸)를 만들지 않는다. 잘라 적으면 범위가 실제 바이트보다 짧다
 */
SW_TEST_CASE( DDSLoaderTest, MipLayoutRejectsMipsLargerThanItsRange )
{
    SW_EXPECT_LOG( "TextureMipLayout.MipTooLarge" );
    constexpr uint32 kR32G32B32A32Float = 2; // 화소 16 B — 16384 × 16384 한 밉이 정확히 4 GiB 다
    vector<uint8>    header             = makeDx10DDS( kR32G32B32A32Float, 0 );
    patchUint32( header, kWidthOffset, 16384 );
    patchUint32( header, kHeightOffset, 16384 );
    const uint64                     fileSize = uint64{ header.size() } + ( uint64{ 1 } << 32 );
    const expected<TextureMipLayout> layout   = TextureMipLayout::parse( header.data(), header.size(), fileSize );
    SW_EXPECT_FALSE( layout.has_value() );
}

SW_TEST_FILE_END()
