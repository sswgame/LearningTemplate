// TexturePipeline — 임포트 후처리(커버리지 보존 밉 · 색 팽창 · 채널 팩), 임포터 형식 번호가 로더 표에 있는지, 선언한 쓰임과 내용(노멀 맵 판별)의 대조를 본다.
#include "pch.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Asset/Texture/HeightfieldImporter.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTexturePipeline )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorTexturePipelineTest] 임포터가 써 내는 DXGI 번호(sRGB 짝 포함)는 모두 로더 표에 있다
 * @details 없으면 임포터가 낸 DDS 를 로더가 거절하고 `TextureImportFormatTable::getName` 이 빈 줄을 읽는다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, ImportFormatsAreInTheLoaderTable )
{
    const EnumInfo* const pFormatInfo = EnumNameCache::findEnumInfo<TextureImportFormat>();
    SW_REQUIRE_NOT_NULL( pFormatInfo );
    for ( const EnumeratorInfo& enumerator : pFormatInfo->_listEnumerator )
    {
        const TextureImportFormat format = static_cast<TextureImportFormat>( enumerator._value );
        for ( const bool bSRGB : { false, true } )
        {
            const uint32                           dxgiFormat = TextureImportFormatTable::getDXGIFormat( format, bSRGB );
            fixed_string<constant::buffer::kMax64> text;
            formatstring( text, "import format %# writes DXGI %# which the loader table lacks", static_cast<uint32>( enumerator._value ), dxgiFormat );
            SW_EXPECT_TRUE_MSG( DDSFormat::findRow( dxgiFormat ) != nullptr, text );
        }
    }
}

/**
 * @brief [EditorTexturePipelineTest] 형식마다 sRGB 번호가 로더 표에서 그 선형 형식의 sRGB 짝으로 읽힌다. 번호가 하나뿐인 형식은 RHIFormat 에도 짝이 없다
 * @details 규칙 검증(`hasSRGBPair`)과 런타임 샘플링이 같은 짝을 보게 한다. 로더 표가 맵이라 컴파일 때 볼 수 없어 여기서 본다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, SRGBNumbersLoadAsTheFormatPair )
{
    const EnumInfo* const pFormatInfo = EnumNameCache::findEnumInfo<TextureImportFormat>();
    SW_REQUIRE_NOT_NULL( pFormatInfo );
    for ( const EnumeratorInfo& enumerator : pFormatInfo->_listEnumerator )
    {
        const TextureImportFormat format     = static_cast<TextureImportFormat>( enumerator._value );
        const uint32              linearDXGI = TextureImportFormatTable::getDXGIFormat( format, false );
        const uint32              srgbDXGI   = TextureImportFormatTable::getDXGIFormat( format, true );
        const DDSFormatRow*       pLinear    = DDSFormat::findRow( linearDXGI );
        const DDSFormatRow*       pSRGB      = DDSFormat::findRow( srgbDXGI );
        SW_REQUIRE_TRUE( pLinear != nullptr && pSRGB != nullptr );
        SW_EXPECT_EQUAL( srgbDXGI != linearDXGI, TextureImportFormatTable::hasSRGBPair( format ) );
        if ( srgbDXGI == linearDXGI )
        {
            SW_EXPECT_TRUE_MSG( RHIFormatInfo::toSRGB( pLinear->_format ).has_value() == false, pLinear->_pName );
            continue;
        }
        SW_EXPECT_TRUE_MSG( RHIFormatInfo::isSRGB( pLinear->_format ) == false && RHIFormatInfo::isSRGB( pSRGB->_format ) && RHIFormatInfo::toLinear( pSRGB->_format ) == pLinear->_format,
                            pSRGB->_pName );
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
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureBlockAlign" );
    const AbsolutePath sourcePath = root.join( "Content/engine/raw/textures/odd.tga" );
    const AbsolutePath outputPath = root.join( "Content/engine/resource/textures/odd.dds" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, bytes.data(), bytes.size() ).has_value() );

    SW_REQUIRE_TRUE( TextureImporter::importTexture( sourcePath, outputPath, TextureImportRule{} ) ); // 기본 규칙은 BC7 · 밉
    vector<uint8> written;
    SW_REQUIRE_TRUE( FileUtil::readFile( outputPath, written ).has_value() );
    const expected<DDSHeaderInfo> header = DDSLoader::parseHeader( written.data(), written.size() );
    SW_REQUIRE_TRUE( header.has_value() );
    SW_EXPECT_EQUAL( 8u, header->_width );
    SW_EXPECT_EQUAL( 8u, header->_height );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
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
        Memory::copy( pixels.data(), bytes.data() + bytes.size() - pixelByteCount, pixelByteCount );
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

    /** @brief RGBA 텍셀 무늬 @p patternBytes(넷씩)를 행 우선으로 되풀이해 채운 이미지입니다. */
    [[nodiscard]] RawImageData makePatternImage( int32 width, int32 height, const vector<uint8>& patternBytes )
    {
        RawImageData image;
        image._width              = width;
        image._height             = height;
        image._sourceChannelCount = 4;
        const size_t texelCount   = static_cast<size_t>( width ) * static_cast<size_t>( height );
        const size_t patternCount = patternBytes.size() / 4;
        image._bytes.resize( texelCount * 4 );
        for ( size_t texel = 0; texel < texelCount; ++texel )
        {
            for ( size_t channel = 0; channel < 4; ++channel )
            {
                image._bytes[texel * 4 + channel] = patternBytes[( texel % patternCount ) * 4 + channel];
            }
        }
        return image;
    }
} // namespace

/**
 * @brief [EditorTexturePipelineTest] 커버리지 보존 밉이 밉마다 알파 문턱 이상 칸의 비율을 맨 위 밉과 같게 둔다
 * @details 30% 가 덮인 잡음(덮인 칸 알파 192..255, 나머지 0..63)은 상자 필터만 거치면 16x16 밉에서 문턱 0.5 를 넘는 칸이 거의 없다(알파 테스트 잎이 멀리서 사라지는 모양). 켜면 비율이 남아야 한다.
 *          알파를 255 · 0 둘로만 두면 32x32 밉의 알파가 0 · 0.25 · 0.5 · 0.75 · 1 다섯 값뿐이라 어떤 배율로도 비율이 0.385(0.5 이상)나 0.08(0.75 이상)이다. 알파에 폭을 둬 같은 값끼리 겹치지 않게 한다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, MipCoveragePreservesTheCoveredFraction )
{
    constexpr uint32 kSize = 64;
    vector<uint8>    pixels( MathUtil::multiplySize( kSize, kSize, 4 ), 255 );
    uint32           seed = 12345;
    for ( size_t index = 0; index < MathUtil::multiplySize( kSize, kSize ); ++index )
    {
        seed                  = seed * 1664525u + 1013904223u;
        const bool bCovered   = ( seed >> 8 ) % 100 < 30;
        seed                  = seed * 1664525u + 1013904223u;
        const uint32 spread   = ( seed >> 8 ) % 64;
        pixels[index * 4 + 3] = static_cast<uint8>( bCovered ? 192u + spread : spread );
    }
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureMipCoverage" );
    const AbsolutePath sourcePath = root.join( "Content/engine/raw/textures/leaves.tga" );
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
    const AbsolutePath plainPath   = root.join( "Content/engine/resource/textures/plain.dds" );
    const AbsolutePath keptPath    = root.join( "Content/engine/resource/textures/kept.dds" );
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
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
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
    constexpr size_t   kPixelCount = MathUtil::multiplySize( kSize, kSize );
    const AbsolutePath root        = test::TestRunner::makeScratchPath( "TextureChannelPack" );
    const AbsolutePath rawFolder   = root.join( "Content/engine/raw/textures" );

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
    const AbsolutePath outputPath = root.join( "Content/engine/resource/textures/packed.dds" );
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

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [EditorTexturePipelineTest] 노멀 분산 거칠기: 갈린 노멀 4 텍셀을 덮는 밉은 거칠기가 커지고, 노멀이 하나뿐인 맨 위 밉과 다른 채널은 그대로다
 * @details 2x2 노멀 맵이 ±X · ±Y 로 45° 기운다. 1x1 밉의 평균 길이는 cos 45° ≈ 0.704 라 σ² ≈ 0.42 이고, 거칠기 0.2 가 ≈ 0.82 가 된다(α² ← (B - α²) / (B - 1)).
 */
SW_TEST_CASE( EditorTexturePipelineTest, NormalVarianceRaisesMipRoughness )
{
    const AbsolutePath  root      = test::TestRunner::makeScratchPath( "TextureNormalRoughness" );
    const AbsolutePath  rawFolder = root.join( "Content/engine/raw/textures" );
    const vector<uint8> normal    = { 218, 128, 255, 255, 37, 128, 255, 255, 128, 218, 255, 255, 128, 37, 255, 255 };
    const vector<uint8> orm       = { 255, 51, 0, 255, 255, 51, 0, 255, 255, 51, 0, 255, 255, 51, 0, 255 };
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "crate_normal.tga" ), 2, 2, normal, 4 ) );
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "crate_orm.tga" ), 2, 2, orm, 4 ) );

    constexpr size_t  kPixelByteCount = size_t{ 4 + 1 } * 4; // 2x2 · 1x1 밉
    TextureImportRule plainRule       = makeRawRule( true );
    TextureImportRule rule            = plainRule;
    rule._normalRoughnessSource       = "crate_normal.tga";
    SW_REQUIRE_TRUE( TextureImporter::importTexture( rawFolder.join( "crate_orm.tga" ), root.join( "Content/engine/resource/textures/plain.dds" ), plainRule ) );
    SW_REQUIRE_TRUE( TextureImporter::importTexture( rawFolder.join( "crate_orm.tga" ), root.join( "Content/engine/resource/textures/crate_orm.dds" ), rule ) );
    const vector<uint8> plainMips = readImportedPixels( root.join( "Content/engine/resource/textures/plain.dds" ), kPixelByteCount );
    const vector<uint8> mips      = readImportedPixels( root.join( "Content/engine/resource/textures/crate_orm.dds" ), kPixelByteCount );
    SW_REQUIRE_EQUAL( kPixelByteCount, plainMips.size() );
    SW_REQUIRE_EQUAL( kPixelByteCount, mips.size() );

    SW_EXPECT_EQUAL( static_cast<uint8>( 51 ), plainMips[16 + 1] ); // 끄면 밉 거칠기가 그대로다(대조군)
    for ( size_t texel = 0; texel < 4; ++texel )
    {
        SW_EXPECT_NEAR( 51.0f, static_cast<float32>( mips[texel * 4 + 1] ), 1.0f ); // 맨 위 밉은 칸마다 노멀이 하나라 분산이 없다
    }
    SW_EXPECT_NEAR( 0.822f * 255.0f, static_cast<float32>( mips[16 + 1] ), 3.0f );
    SW_EXPECT_EQUAL( static_cast<uint8>( 255 ), mips[16 + 0] ); // Green 은 가림 · 금속도를 건드리지 않는다
    SW_EXPECT_EQUAL( static_cast<uint8>( 0 ), mips[16 + 2] );

    // 노멀 맵은 원본 해시에 들고 입력 기록에 오른다. 짝을 찾지 못하면 임포트 오류다
    vector<AbsolutePath> listInput;
    const uint64         hash = TextureImporter::computeSourceHash( rawFolder.join( "crate_orm.tga" ), rule, listInput );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listInput.size() );
    SW_EXPECT_TRUE( listInput[0] == rawFolder.join( "crate_normal.tga" ) );
    SW_EXPECT_NOT_EQUAL( hash, TextureImporter::computeSourceHash( rawFolder.join( "crate_orm.tga" ), plainRule, listInput ) );
    rule._normalRoughnessSource = "crate_missing.tga";
    SW_EXPECT_LOG( "RawImageData.FailedReadImageFile" );
    SW_EXPECT_LOG( "TextureImporter.NormalRoughnessSourceUnusable" );
    SW_EXPECT_FALSE( TextureImporter::importTexture( rawFolder.join( "crate_orm.tga" ), root.join( "Content/engine/resource/textures/crate_orm.dds" ), rule ) );
    // 짝은 선언한 이름 하나다. 폴더를 건너는 이름은 오류다(원본 이름의 조각으로 짝을 짓지 않는다)
    rule._normalRoughnessSource = "../crate_normal.tga";
    SW_EXPECT_LOG( "TextureImporter.NormalRoughnessSourceMalformed" );
    SW_EXPECT_FALSE( TextureImporter::importTexture( rawFolder.join( "crate_orm.tga" ), root.join( "Content/engine/resource/textures/crate_orm.dds" ), rule ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [EditorTexturePipelineTest] 같은 입력은 같은 DDS 바이트다(임포트 산출물을 커밋한다) — 노멀 분산 거칠기 · 밉 · 블록 압축 경로, 작업 시스템이 있든 없든
 * @details 원본 높이 160 이면 맨 위 밉이 띠(64 행) 셋으로 나뉜다. 노멀이 평평하면 분산이 0 이라 거칠기 계산을 지나지 않으므로 잡음을 쓴다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, SameInputImportsToTheSameBytes )
{
    constexpr uint32   kSize     = 160;
    const AbsolutePath root      = test::TestRunner::makeScratchPath( "TextureDeterminism" );
    const AbsolutePath rawFolder = root.join( "Content/engine/raw/textures" );
    vector<uint8>      normal( MathUtil::multiplySize( kSize, kSize, 4 ), 255 );
    vector<uint8>      orm( normal.size(), 255 );
    uint32             seed = 12345;
    for ( size_t index = 0; index < normal.size(); ++index )
    {
        if ( index % 4 == 3 )
            continue;
        seed          = seed * 1664525u + 1013904223u;
        normal[index] = static_cast<uint8>( 64u + ( seed >> 8 ) % 128u );
        orm[index]    = static_cast<uint8>( seed >> 16 );
    }
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "noise_normal.tga" ), kSize, kSize, normal, 4 ) );
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "noise_orm.tga" ), kSize, kSize, orm, 4 ) );

    TextureImportRule rule;
    rule._format                = TextureImportFormat::BC1;
    rule._bSRGB                 = SW_FALSE;
    rule._normalRoughnessSource = "noise_normal.tga";

    TaskSubsystem taskSubsystem;
    SW_REQUIRE_TRUE( taskSubsystem.initialize( 4 ) );
    const AbsolutePath serialPath   = root.join( "Content/engine/resource/textures/serial.dds" );
    const AbsolutePath parallelPath = root.join( "Content/engine/resource/textures/parallel.dds" );
    SW_EXPECT_TRUE( TextureImporter::importTexture( rawFolder.join( "noise_orm.tga" ), serialPath, rule ) );
    SW_EXPECT_TRUE( TextureImporter::importTexture( rawFolder.join( "noise_orm.tga" ), parallelPath, rule, &taskSubsystem ) );
    taskSubsystem.shutdown();

    vector<uint8> serialBytes;
    vector<uint8> parallelBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( serialPath, serialBytes ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readFile( parallelPath, parallelBytes ).has_value() );
    SW_EXPECT_TRUE( serialBytes == parallelBytes );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [EditorTexturePipelineTest] 높이장의 곁 파일(구멍 마스크 · 레이어 4..7 스플랫)은 없어도 입력 기록에 자리가 오른다 — 나중에 만들어도 감시 임포트가 그 원본을 다시 대조한다
 */
SW_TEST_CASE( EditorTexturePipelineTest, HeightfieldCompanionsAreRecordedInputs )
{
    const AbsolutePath   root      = test::TestRunner::makeScratchPath( "HeightfieldInputs" );
    const AbsolutePath   rawFolder = root.join( "Content/engine/raw/terrain/heightfields" );
    const vector<uint8>  gray( 4, 7 );
    vector<AbsolutePath> listInput;
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "hill.png" ), 2, 2, gray, 1 ) ); // 해시는 바이트만 본다 — 확장자만 맞으면 된다
    (void)HeightfieldImporter::computeSourceHash( rawFolder.join( "hill.png" ), listInput );
    SW_EXPECT_TRUE( ( listInput == vector<AbsolutePath>{ rawFolder.join( "hill_holes.png" ) } ) );

    listInput.clear();
    SW_REQUIRE_TRUE( writeUncompressedImage( rawFolder.join( "hill_splat.png" ), 2, 2, gray, 1 ) );
    (void)HeightfieldImporter::computeSourceHash( rawFolder.join( "hill_splat.png" ), listInput );
    SW_EXPECT_TRUE( ( listInput == vector<AbsolutePath>{ rawFolder.join( "hill_splat1.png" ) } ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [TexturePipelineTest] 머리가 적은 크기가 한 변 상한을 넘는 이미지는 디코드하기 전에 거절하는지 검증
 * @details 머리 크기는 원본이 정한다. 확인 없이 디코드하면 수백 바이트 파일 하나가 수 GB 를 할당한다(여기는 데이터가 없어 고치기 전에도 디코드가 지지만 그때는 다른 로그 id 다).
 */
SW_TEST_CASE( TexturePipelineTest, OversizedImageHeaderIsRefusedBeforeDecoding )
{
    // PNG 서명 + IHDR(너비 20000 · 높이 1 · 8 비트 RGBA, CRC 는 stb 가 보지 않는다) + 빈 IDAT 머리(머리 훑기가 거기서 멈춘다). 한 변이 `kMaxDimension2D`(16384)를 넘는다.
    const uint8 arrPNG[] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0x4E, 0x20, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 'I', 'D', 'A', 'T' };
    int32       width  = 0;
    int32       height = 0;
    SW_EXPECT_LOG( "RawImageData.ImageTooLarge" );
    SW_EXPECT_FALSE( RawImageData::tryReadImageSize( arrPNG, sizeof( arrPNG ), width, height ) );
    RawImageData image;
    SW_EXPECT_FALSE( RawImageData::loadImageFromMemory( arrPNG, sizeof( arrPNG ), image ) );
    vector<uint16> listSample;
    SW_EXPECT_FALSE( RawImageData::loadGray16FromMemory( arrPNG, sizeof( arrPNG ), listSample, width, height ) );
}

/**
 * @brief [EditorTexturePipelineTest] 크기 바꾸기는 텍셀 중심을 맞춘 이중 선형이고(가장자리는 끝 텍셀), 채널 복사는 고른 원본 채널을 옮긴다
 */
SW_TEST_CASE( EditorTexturePipelineTest, ResizeAndChannelCopyKeepTheChosenChannel )
{
    RawImageData narrow;
    narrow._width              = 2;
    narrow._height             = 1;
    narrow._sourceChannelCount = 4;
    narrow._bytes              = { 7, 0, 9, 255, 7, 200, 9, 255 };
    const RawImageData wide    = narrow.makeResized( 4, 2 );
    SW_REQUIRE_EQUAL( size_t{ 4 * 2 * 4 }, wide._bytes.size() );
    const uint8 arrExpected[4]{ 0, 50, 150, 200 };
    for ( size_t texel = 0; texel < 8; ++texel )
    {
        SW_EXPECT_EQUAL( arrExpected[texel % 4], wide._bytes[texel * 4 + 1] );
        SW_EXPECT_EQUAL( uint8{ 7 }, wide._bytes[texel * 4] );
    }

    RawImageData target = wide;
    SW_REQUIRE_TRUE( target.copyChannelFrom( wide, 1, 2 ) );
    SW_EXPECT_EQUAL( uint8{ 150 }, target._bytes[2 * 4 + 2] );
    SW_EXPECT_EQUAL( uint8{ 7 }, target._bytes[2 * 4] );
    SW_EXPECT_FALSE( target.copyChannelFrom( narrow, 1, 2 ) ); // 크기가 다르다
    SW_EXPECT_FALSE( target.copyChannelFrom( wide, 4, 2 ) );
}

/**
 * @brief [EditorTexturePipelineTest] 노멀 맵 판별: 텍셀 벡터가 +Z 쪽 단위 길이에 모인 이미지만 노멀 맵이다. 여백(투명 · 검정)은 빼고 세고, 남은 표본이 4 분의 1 에 못 미치면 판정하지 않는다
 * @details 단위 노멀의 바이트는 n × 127.5 + 127.5 다 — 평평(128, 128, 255)과 ±X · ±Y 로 37° 기운 넷(0.6, 0, 0.8 → 204, 128, 230 …). 회색은 길이 0, 흰색은 길이 1.73, ORM(B = 0)은 -Z 다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, NormalMapContentIsClassified )
{
    const vector<uint8> normalBytes = { 128, 128, 255, 255, 204, 128, 230, 255, 51, 128, 230, 255, 128, 204, 230, 255, 128, 51, 230, 255 };
    SW_EXPECT_TRUE( makePatternImage( 8, 8, normalBytes ).classifyContent() == ImageContentType::NormalMap );
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 128, 128, 128, 255 } ).classifyContent() == ImageContentType::Other );
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 255, 255, 255, 255 } ).classifyContent() == ImageContentType::Other );
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 255, 51, 0, 255 } ).classifyContent() == ImageContentType::Other );
    SW_EXPECT_TRUE( RawImageData{}.classifyContent() == ImageContentType::Unknown );

    // 여백: 절반이 검정이거나 투명이어도 남은 절반으로 판정한다. 4 분의 1 이면 판정하고, 8 분의 1 이면 판정하지 않는다
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 128, 128, 255, 255, 0, 0, 0, 255 } ).classifyContent() == ImageContentType::NormalMap );
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 128, 128, 255, 255, 9, 9, 9, 0 } ).classifyContent() == ImageContentType::NormalMap );
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 128, 128, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255 } ).classifyContent() == ImageContentType::NormalMap );
    vector<uint8> sparseBytes( size_t{ 8 } * 4, 0 ); // 8 칸 무늬: 노멀 1 칸 + 투명 7 칸
    sparseBytes[0] = 128;
    sparseBytes[1] = 128;
    sparseBytes[2] = 255;
    sparseBytes[3] = 255;
    SW_EXPECT_TRUE( makePatternImage( 8, 8, sparseBytes ).classifyContent() == ImageContentType::Unknown );
    SW_EXPECT_TRUE( makePatternImage( 8, 8, { 0, 0, 0, 255 } ).classifyContent() == ImageContentType::Unknown );

    // -Z 를 보는 텍셀이 받은 표본의 3 분의 1 을 넘으면 노멀 맵이 아니다 — 8 칸 무늬에서 1 칸(1 / 7)은 노멀 맵, 3 칸(3 / 5)은 아니다
    vector<uint8> mixedBytes = makePatternImage( 8, 1, { 128, 128, 255, 255 } )._bytes;
    mixedBytes[2]            = 0;
    SW_EXPECT_TRUE( makePatternImage( 8, 8, mixedBytes ).classifyContent() == ImageContentType::NormalMap );
    mixedBytes[4 + 2] = 0;
    mixedBytes[8 + 2] = 0;
    SW_EXPECT_TRUE( makePatternImage( 8, 8, mixedBytes ).classifyContent() == ImageContentType::Other );

    // 큰 이미지는 표본이 전체에 퍼진다 — 왼쪽 절반만 노멀 맵이고 오른쪽이 회색이면 노멀 맵이 아니다(왼쪽 위만 보면 노멀 맵으로 읽는다)
    constexpr size_t kWideWidth = 256;
    RawImageData     half       = makePatternImage( static_cast<int32>( kWideWidth ), 96, { 128, 128, 255, 255 } );
    SW_EXPECT_TRUE( half.classifyContent() == ImageContentType::NormalMap );
    for ( size_t texel = 0; texel < half._bytes.size() / 4; ++texel )
    {
        if ( texel % kWideWidth >= kWideWidth / 2 )
            half._bytes[texel * 4 + 2] = 128;
    }
    SW_EXPECT_TRUE( half.classifyContent() == ImageContentType::Other );
}

/**
 * @brief [EditorTexturePipelineTest] 쓰임과 내용의 어긋남: Normal 은 노멀 맵이 아닌 내용과, 색 · 마스크(Color · ORM · Roughness)는 노멀 맵인 내용과 어긋난다
 * @details 그림 · 표 · 데이터 쓰임(연보라가 정상일 수 있다)과 판정하지 못한 내용은 어긋나지 않는다.
 */
SW_TEST_CASE( EditorTexturePipelineTest, TypeIsMismatchedOnlyByTheOppositeContent )
{
    TextureImportRule rule;
    rule._type = TextureType::Normal;
    SW_EXPECT_TRUE( rule.isMismatchedContent( ImageContentType::Other ) );
    SW_EXPECT_FALSE( rule.isMismatchedContent( ImageContentType::NormalMap ) );
    SW_EXPECT_FALSE( rule.isMismatchedContent( ImageContentType::Unknown ) );
    for ( const TextureType type : { TextureType::Color, TextureType::ORM, TextureType::Roughness } )
    {
        rule._type = type;
        SW_EXPECT_TRUE( rule.isMismatchedContent( ImageContentType::NormalMap ) );
        SW_EXPECT_FALSE( rule.isMismatchedContent( ImageContentType::Other ) );
        SW_EXPECT_FALSE( rule.isMismatchedContent( ImageContentType::Unknown ) );
    }
    for ( const TextureType type : { TextureType::HDR, TextureType::UI, TextureType::LUT, TextureType::PixelArt, TextureType::Data } )
    {
        rule._type = type;
        for ( const ImageContentType content : { ImageContentType::Unknown, ImageContentType::NormalMap, ImageContentType::Other } )
        {
            SW_EXPECT_FALSE( rule.isMismatchedContent( content ) );
        }
    }
}

/**
 * @brief [EditorTexturePipelineTest] 노멀 맵을 Color 로 선언한 원본은 임포트가 경고하고 선언대로 굽는다. 같은 원본을 Normal 로 선언하면 조용하다(선언하지 않은 경고는 케이스 실패다)
 */
SW_TEST_CASE( EditorTexturePipelineTest, ImportWarnsWhenAColorTypeHoldsANormalMap )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureTypeColorHoldsNormal" );
    const AbsolutePath sourcePath = root.join( "Content/engine/raw/textures/flat_normal.tga" );
    SW_REQUIRE_TRUE( writeUncompressedImage( sourcePath, 8, 8, makePatternImage( 8, 8, { 128, 128, 255, 255 } )._bytes, 4 ) );

    TextureImportRule normalRule = makeRawRule( false );
    normalRule._type             = TextureType::Normal;
    SW_EXPECT_TRUE( TextureImporter::importTexture( sourcePath, root.join( "Content/engine/resource/textures/declared_normal.dds" ), normalRule ) );

    SW_EXPECT_LOG( "TextureImporter.TypeContentMismatch" );
    SW_EXPECT_TRUE( TextureImporter::importTexture( sourcePath, root.join( "Content/engine/resource/textures/declared_color.dds" ), makeRawRule( false ) ) ); // 기본 쓰임은 Color
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [EditorTexturePipelineTest] 회색 그림을 Normal 로 선언한 원본은 임포트가 경고하고 선언대로 굽는다. 같은 원본을 Color 로 선언하면 조용하다
 */
SW_TEST_CASE( EditorTexturePipelineTest, ImportWarnsWhenANormalTypeHoldsNoNormalMap )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureTypeNormalHoldsGray" );
    const AbsolutePath sourcePath = root.join( "Content/engine/raw/textures/gray.tga" );
    SW_REQUIRE_TRUE( writeUncompressedImage( sourcePath, 8, 8, makePatternImage( 8, 8, { 128, 128, 128, 255 } )._bytes, 4 ) );

    SW_EXPECT_TRUE( TextureImporter::importTexture( sourcePath, root.join( "Content/engine/resource/textures/declared_color.dds" ), makeRawRule( false ) ) ); // 기본 쓰임은 Color

    TextureImportRule normalRule = makeRawRule( false );
    normalRule._type             = TextureType::Normal;
    SW_EXPECT_LOG( "TextureImporter.TypeContentMismatch" );
    SW_EXPECT_TRUE( TextureImporter::importTexture( sourcePath, root.join( "Content/engine/resource/textures/declared_normal.dds" ), normalRule ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

SW_TEST_FILE_END()
