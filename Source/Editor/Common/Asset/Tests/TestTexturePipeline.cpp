// TexturePipeline — 임포터의 형식 표가 DDS 형식 이름 파일(`Config/Editor/DdsFormats.json`)과 로더의 크기 표에 맞는지, 임포트 후처리(커버리지 보존 밉 · 색 팽창 · 채널 팩)가 맞는지 본다.
// 로더의 옛 머리 표 · 크기 표와 파일은 엔진 케이스(`DDSFormatFileTest.MatchesTheLoaderTables`)가 본다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Editor/Common/Asset/Texture/HeightfieldImporter.h"
#include "Editor/Common/Asset/Texture/RawImageData.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Asset/Image/DDSLoader.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorTexturePipelineTest] 임포터가 써 내는 형식마다(UNORM · sRGB) 번호의 이름이 파일에 있고 UNORM 이름은 `getName` 과 같으며, 로더가 그 번호의 크기를 안다
 * @details 임포터가 낸 DDS 를 로더가 읽지 못하거나(크기 표에 없음) 에셋 검증이 `DXGI_<번호>` 로 적는(이름 없음) 일을 여기서 막는다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, DDSFormatFileMatchesTheImportTable )
{
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Config/Editor/DdsFormats.json" ), text ).has_value() );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( text, "DdsFormats.json" ) );
    const JSONValue formats = document.getRoot().get( "dxgi_formats" );
    SW_REQUIRE_TRUE( formats.isArray() );

    const auto findName = [&formats]( uint32 dxgiFormat ) -> string
    {
        for ( size_t index = 0; index < formats.size(); ++index )
        {
            if ( formats.at( index ).get( "dxgi" ).read<uint32>() == dxgiFormat )
                return formats.at( index ).get( "name" ).asString();
        }
        return {};
    };
    const vector<DDSFormatSize> listSize = DDSLoader::getFormatSizeTable();
    const auto                  hasSize  = [&listSize]( uint32 dxgiFormat )
    {
        for ( const DDSFormatSize& row : listSize )
        {
            if ( row._dxgiFormat == dxgiFormat )
                return true;
        }
        return false;
    };

    constexpr TextureImportFormat kArrFormat[] = { TextureImportFormat::BC1, TextureImportFormat::BC3, TextureImportFormat::BC4,
                                                   TextureImportFormat::BC5, TextureImportFormat::BC6H, TextureImportFormat::BC7,
                                                   TextureImportFormat::B8G8R8A8, TextureImportFormat::R8G8B8A8, TextureImportFormat::R16G16B16A16Float,
                                                   TextureImportFormat::R8 };
    for ( const TextureImportFormat format : kArrFormat )
    {
        const string                            name{ TextureImportFormatTable::getName( format ) };
        fixed_string<constant::buffer::kMax256> nameMessage;
        formatstring( nameMessage.data(), nameMessage.capacity(), "import table name differs from DdsFormats.json: %#", name );
        SW_EXPECT_TRUE_MSG( findName( TextureImportFormatTable::getDXGIFormat( format, false ) ) == name, nameMessage );
        for ( const bool bSRGB : { false, true } )
        {
            const uint32                            dxgiFormat = TextureImportFormatTable::getDXGIFormat( format, bSRGB );
            fixed_string<constant::buffer::kMax128> formatMessage;
            formatstring( formatMessage.data(), formatMessage.capacity(), "import writes DXGI %# which DdsFormats.json does not name", dxgiFormat );
            SW_EXPECT_TRUE_MSG( findName( dxgiFormat ).empty() == false, formatMessage );
            formatstring( formatMessage.data(), formatMessage.capacity(), "import writes DXGI %# which DDSLoader cannot size", dxgiFormat );
            SW_EXPECT_TRUE_MSG( hasSize( dxgiFormat ), formatMessage );
        }
    }
}

/**
 * @brief [EditorTexturePipelineTest] 맨 위 크기가 4 의 배수가 아닌 원본을 BC 로 임포트하면 4 의 배수로 다시 표본해 쓰는지 검증
 * @details D3D11 은 맨 위 크기가 4 의 배수가 아닌 BC 텍스처를 만들지 못한다(1008x981 꽃 아틀라스가 DX11 에서만 체크무늬였다).
 */
SW_TEST_CASE( EditorTexturePipelineTest, BlockCompressedImportAlignsTheTopLevelToFour )
{
    // 6x5 비압축 32 비트 TGA(머리 18 바이트 — 형식 2, 아래에서 위로).
    constexpr uint32 kWidth  = 6;
    constexpr uint32 kHeight = 5;
    vector<uint8>    bytes( 18 + kWidth * kHeight * 4, 0x80 );
    for ( uint32 index = 0; index < 18; ++index )
    {
        bytes[index] = 0;
    }
    bytes[2]                      = 2;
    bytes[12]                     = static_cast<uint8>( kWidth );
    bytes[14]                     = static_cast<uint8>( kHeight );
    bytes[16]                     = 32;
    bytes[17]                     = 8; // 알파 8 비트
    const AbsolutePath root       = test::makeScratchPath( "TextureBlockAlign" );
    const AbsolutePath sourcePath = root.join( "textures_raw/odd.tga" );
    const AbsolutePath outputPath = root.join( "textures/odd.dds" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, bytes.data(), bytes.size() ).has_value() );

    TextureImportResult result{};
    SW_REQUIRE_TRUE( TextureImporter::importTexture( sourcePath, outputPath, TextureImportRule{}, &result ) ); // 기본 규칙은 BC7 · 밉
    SW_EXPECT_EQUAL( 8u, result._width );
    SW_EXPECT_EQUAL( 8u, result._height );

    SW_EXPECT_TRUE( FileUtil::removeDirectory( root ).has_value() );
}

namespace
{
    /** @brief 위에서 아래로 놓인 비압축 TGA 를 씁니다. @p channelCount 가 4 면 RGBA 바이트를 BGRA 로, 1 이면 회색 한 채널로 씁니다. */
    [[nodiscard]] bool writeUncompressedImage( const AbsolutePath& path, uint32 width, uint32 height, const vector<uint8>& pixels, uint32 channelCount )
    {
        vector<uint8> bytes( 18, 0 );
        bytes[2]  = channelCount == 1 ? 3 : 2;
        bytes[12] = static_cast<uint8>( width );
        bytes[14] = static_cast<uint8>( height );
        bytes[16] = static_cast<uint8>( channelCount * 8 );
        bytes[17] = channelCount == 4 ? 0x28 : 0x20; // 위에서 아래로(+ 알파 8 비트)
        for ( size_t index = 0; index < pixels.size(); index += channelCount )
        {
            if ( channelCount == 1 )
            {
                bytes.push_back( pixels[index] );
                continue;
            }
            bytes.push_back( pixels[index + 2] );
            bytes.push_back( pixels[index + 1] );
            bytes.push_back( pixels[index + 0] );
            bytes.push_back( pixels[index + 3] );
        }
        return FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value();
    }

    /** @brief R8G8B8A8 로 임포트한 DDS 의 픽셀 바이트(모든 밉, 맨 위부터)입니다. 머리 길이는 파일 크기에서 픽셀 크기를 빼서 구한다. */
    [[nodiscard]] vector<uint8> readImportedPixels( const AbsolutePath& path, size_t pixelByteCount )
    {
        vector<uint8> bytes;
        if ( FileUtil::readFile( path, bytes ).has_value() == false || bytes.size() < pixelByteCount )
            return {};
        vector<uint8> pixels( pixelByteCount );
        std::memcpy( pixels.data(), bytes.data() + bytes.size() - pixelByteCount, pixelByteCount );
        return pixels;
    }

    /** @brief 비압축 · 선형 · 기본 순서 규칙입니다(결과 바이트를 그대로 읽는 테스트용). */
    [[nodiscard]] TextureImportRule makeRawRule( bool bGenerateMips )
    {
        TextureImportRule rule;
        rule._format        = TextureImportFormat::R8G8B8A8;
        rule._bSRGB         = SW_FALSE;
        rule._bGenerateMips = bGenerateMips ? SW_TRUE : SW_FALSE;
        return rule;
    }
} // namespace

/**
 * @brief [EditorTexturePipelineTest] 커버리지 보존 밉이 밉마다 알파 문턱 이상 칸의 비율을 맨 위 밉과 같게 둔다
 * @details 30% 가 덮인 흰 잡음은 상자 필터만 거치면 16x16 밉에서 문턱 0.5 를 넘는 칸이 거의 없다(알파 테스트 잎이 멀리서 사라지는 모양). 켜면 비율이 남아야 한다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, MipCoveragePreservesTheCoveredFraction )
{
    constexpr uint32 kSize = 64;
    vector<uint8>    pixels( kSize * kSize * 4, 255 );
    uint32           seed = 12345;
    for ( size_t index = 0; index < kSize * kSize; ++index )
    {
        seed                  = seed * 1664525u + 1013904223u;
        pixels[index * 4 + 3] = ( seed >> 8 ) % 100 < 30 ? 255 : 0;
    }
    const AbsolutePath root       = test::makeScratchPath( "TextureMipCoverage" );
    const AbsolutePath sourcePath = root.join( "textures_raw/leaves.tga" );
    SW_REQUIRE_TRUE( writeUncompressedImage( sourcePath, kSize, kSize, pixels, 4 ) );

    // 64 · 32 · 16 · 8 · 4 · 2 · 1 밉의 바이트 수
    size_t pixelByteCount = 0;
    for ( uint32 size = kSize; size >= 1; size /= 2 )
    {
        pixelByteCount += static_cast<size_t>( size ) * size * 4;
    }
    const auto measureCoverage = [&]( const vector<uint8>& mips, uint32 level )
    {
        size_t offset = 0;
        uint32 size   = kSize;
        for ( uint32 skip = 0; skip < level; ++skip, size /= 2 )
        {
            offset += static_cast<size_t>( size ) * size * 4;
        }
        size_t covered = 0;
        for ( size_t index = 0; index < static_cast<size_t>( size ) * size; ++index )
        {
            covered += mips[offset + index * 4 + 3] >= 128 ? 1 : 0;
        }
        return static_cast<float32>( covered ) / static_cast<float32>( size * size );
    };

    TextureImportRule plainRule    = makeRawRule( true );
    TextureImportRule keptRule     = plainRule;
    keptRule._bPreserveMipCoverage = SW_TRUE;
    const AbsolutePath plainPath   = root.join( "textures/plain.dds" );
    const AbsolutePath keptPath    = root.join( "textures/kept.dds" );
    SW_REQUIRE_TRUE( TextureImporter::importTexture( sourcePath, plainPath, plainRule ) );
    SW_REQUIRE_TRUE( TextureImporter::importTexture( sourcePath, keptPath, keptRule ) );
    const vector<uint8> plainMips = readImportedPixels( plainPath, pixelByteCount );
    const vector<uint8> keptMips  = readImportedPixels( keptPath, pixelByteCount );
    SW_REQUIRE_EQUAL( pixelByteCount, plainMips.size() );
    SW_REQUIRE_EQUAL( pixelByteCount, keptMips.size() );

    const float32 topCoverage = measureCoverage( keptMips, 0 );
    SW_EXPECT_NEAR( measureCoverage( plainMips, 0 ), topCoverage, 0.0001f ); // 맨 위 밉은 그대로다
    SW_EXPECT_TRUE( measureCoverage( plainMips, 2 ) < topCoverage * 0.5f );  // 끄면 사라진다(테스트 모양의 대조군)
    for ( uint32 level = 1; level <= 3; ++level )                            // 8x8 까지(그 아래는 칸이 적어 비율이 거칠다)
    {
        SW_EXPECT_NEAR( topCoverage, measureCoverage( keptMips, level ), 0.05f );
    }
    SW_EXPECT_TRUE( FileUtil::removeDirectory( root ).has_value() );
}

/**
 * @brief [EditorTexturePipelineTest] 색 팽창은 알파 0 칸의 RGB 만 가장 가까운 알파 있는 칸들의 평균으로 채운다
 * @details 한 줄 [A, 0, 0, 0, B, C(알파 1)]: 양 끝 옆 칸은 한 겹째에 A · B, 가운데는 두 겹째에 둘의 평균이다. 알파와 알파 있는 칸(C 포함)은 바이트가 그대로다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, ColorDilationChangesOnlyTransparentTexels )
{
    RawImageData image;
    image._width              = 6;
    image._height             = 1;
    image._sourceChannelCount = 4;
    image._bytes              = { 200, 0, 0, 255, 9, 9, 9, 0, 9, 9, 9, 0, 9, 9, 9, 0, 0, 0, 100, 255, 5, 6, 7, 1 };
    image.dilateTransparentColor();
    const vector<uint8> expected = { 200, 0, 0, 255, 200, 0, 0, 0, 100, 0, 50, 0, 0, 0, 100, 0, 0, 0, 100, 255, 5, 6, 7, 1 };
    SW_EXPECT_TRUE( image._bytes == expected );

    // 알파 있는 칸이 없으면 바꿀 것이 없다
    RawImageData empty = image;
    for ( size_t index = 0; index < 6; ++index )
    {
        empty._bytes[index * 4 + 3] = 0;
    }
    const vector<uint8> before = empty._bytes;
    empty.dilateTransparentColor();
    SW_EXPECT_TRUE( empty._bytes == before );
}

/**
 * @brief [EditorTexturePipelineTest] 채널 팩: 회색 맵들이 결과의 제 채널에 그대로 들고, 빈 칸은 원본 채널을 둔다. 크기가 다른 입력은 임포트 오류다
 */
SW_TEST_CASE( EditorTexturePipelineTest, ChannelPackRoundTripsGrayMaps )
{
    constexpr uint32   kSize       = 4;
    constexpr size_t   kPixelCount = kSize * kSize;
    const AbsolutePath root        = test::makeScratchPath( "TextureChannelPack" );
    const AbsolutePath rawFolder   = root.join( "textures_raw" );

    vector<uint8> base( kPixelCount * 4 );
    for ( size_t index = 0; index < kPixelCount; ++index )
    {
        base[index * 4 + 0] = 1;
        base[index * 4 + 1] = 2;
        base[index * 4 + 2] = static_cast<uint8>( 100 + index );
        base[index * 4 + 3] = 4;
    }
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "packed.tga" ), kSize, kSize, base, 4 ) );
    vector<uint8> arrGray[3] = { vector<uint8>( kPixelCount ), vector<uint8>( kPixelCount ), vector<uint8>( kPixelCount ) };
    const utf8*   arrName[3] = { "rough.tga", "metal.tga", "ao.tga" };
    for ( size_t map = 0; map < 3; ++map )
    {
        for ( size_t index = 0; index < kPixelCount; ++index )
        {
            arrGray[map][index] = static_cast<uint8>( 10 * map + index * 7 + 3 );
        }
        SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( arrName[map] ), kSize, kSize, arrGray[map], 1 ) );
    }

    TextureImportRule rule        = makeRawRule( false );
    rule._listChannelSource       = { "rough.tga", "metal.tga", "", "ao.tga" };
    const AbsolutePath outputPath = root.join( "textures/packed.dds" );
    SW_REQUIRE_TRUE( TextureImporter::importTexture( rawFolder.join( "packed.tga" ), outputPath, rule ) );
    const vector<uint8> pixels = readImportedPixels( outputPath, kPixelCount * 4 );
    SW_REQUIRE_EQUAL( kPixelCount * 4, pixels.size() );
    for ( size_t index = 0; index < kPixelCount; ++index )
    {
        SW_EXPECT_EQUAL( arrGray[0][index], pixels[index * 4 + 0] );
        SW_EXPECT_EQUAL( arrGray[1][index], pixels[index * 4 + 1] );
        SW_EXPECT_EQUAL( base[index * 4 + 2], pixels[index * 4 + 2] );
        SW_EXPECT_EQUAL( arrGray[2][index], pixels[index * 4 + 3] );
    }
    // 팩 입력은 원본 해시에 들고 입력 기록에 오른다 — 입력만 바뀌어도 다시 임포트한다
    vector<AbsolutePath> listInput;
    const uint64         packedHash = TextureImporter::computeSourceHash( rawFolder.join( "packed.tga" ), rule, listInput );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listInput.size() );
    SW_EXPECT_TRUE( listInput[0] == rawFolder.join( "rough.tga" ) );
    SW_EXPECT_TRUE( listInput[1] == rawFolder.join( "metal.tga" ) );
    SW_EXPECT_TRUE( listInput[2] == rawFolder.join( "ao.tga" ) );
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "ao.tga" ), kSize, kSize, arrGray[0], 1 ) );
    SW_EXPECT_NOT_EQUAL( packedHash, TextureImporter::computeSourceHash( rawFolder.join( "packed.tga" ), rule, listInput ) );

    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "small.tga" ), 2, 2, vector<uint8>( 4, 0 ), 1 ) );
    rule._listChannelSource = { "small.tga" };
    SW_EXPECT_LOG( "TextureImporter.ChannelSourceUnusable" );
    SW_EXPECT_FALSE( TextureImporter::importTexture( rawFolder.join( "packed.tga" ), outputPath, rule ) );

    SW_EXPECT_TRUE( FileUtil::removeDirectory( root ).has_value() );
}

/**
 * @brief [EditorTexturePipelineTest] 높이장의 곁 파일(구멍 마스크 · 레이어 4..7 스플랫)은 없어도 입력 기록에 자리가 오른다 — 나중에 만들어도 감시 임포트가 그 원본을 다시 대조한다
 */
SW_TEST_CASE( EditorTexturePipelineTest, HeightfieldCompanionsAreRecordedInputs )
{
    const AbsolutePath   root      = test::makeScratchPath( "HeightfieldInputs" );
    const AbsolutePath   rawFolder = root.join( "terrain/heightfields_raw" );
    const vector<uint8>  gray( 4, 7 );
    vector<AbsolutePath> listInput;
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "hill.png" ), 2, 2, gray, 1 ) ); // 해시는 바이트만 본다 — 확장자만 맞으면 된다
    (void)HeightfieldImporter::computeSourceHash( rawFolder.join( "hill.png" ), listInput );
    SW_EXPECT_TRUE( ( listInput == vector<AbsolutePath>{ rawFolder.join( "hill_holes.png" ) } ) );

    listInput.clear();
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "hill_splat.png" ), 2, 2, gray, 1 ) );
    (void)HeightfieldImporter::computeSourceHash( rawFolder.join( "hill_splat.png" ), listInput );
    SW_EXPECT_TRUE( ( listInput == vector<AbsolutePath>{ rawFolder.join( "hill_splat1.png" ) } ) );
    SW_EXPECT_TRUE( FileUtil::removeDirectory( root ).has_value() );
}
