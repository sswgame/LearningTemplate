// TextureBlockEncoder — astc-encoder · etcpak 이 쓴 블록을 같은 라이브러리의 디코더로 풀어 원본과 가까운지, 같은 입력에서 같은 바이트인지 본다(DDC 키).
// 실제 장치 대조는 Vulkan lavapipe(ETC2 · ASTC 지원)로 통합 뒤에 한다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Asset/ModelImport/MeshImpostorBaker.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Asset/Texture/TextureBlockEncoder.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"

#include "Framework/TestCaseRegistration.h"

#include <astcenc/astcenc.h>
#include <etcpak/Decode.hpp>

SW_TEST_FILE_BEGIN( TestTextureBlockEncoder )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct TextureBlockEncoderTestUtil
    {
        static constexpr uint32 kSize = 8;

        /** @brief 8x8 RGBA 그라디언트입니다(x · y 로 따로 변하는 매끈한 색 — 블록 압축이 잘 맞는 입력). */
        static vector<uint8> makeGradient()
        {
            vector<uint8> listByte( MathUtil::multiplySize( kSize, kSize, 4 ) );
            for ( uint32 y = 0; y < kSize; ++y )
            {
                for ( uint32 x = 0; x < kSize; ++x )
                {
                    uint8* pPixel = listByte.data() + static_cast<size_t>( y * kSize + x ) * 4;
                    pPixel[0]     = static_cast<uint8>( 40 + x * 20 );
                    pPixel[1]     = static_cast<uint8>( 200 - y * 20 );
                    pPixel[2]     = static_cast<uint8>( 100 + x * 5 + y * 5 );
                    pPixel[3]     = static_cast<uint8>( 255 - x * 15 );
                }
            }
            return listByte;
        }

        /** @brief astcenc 로 한 변 @p blockSize 인 ASTC 블록을 RGBA8 로 풉니다. 실패하면 빈 벡터입니다. */
        static vector<uint8> decodeASTC( const vector<uint8>& listBlock, uint32 width, uint32 height, uint32 blockSize = 4 )
        {
            vector<uint8>    listPixel( static_cast<size_t>( width ) * height * 4 );
            astcenc_config   config{};
            astcenc_context* pContext = nullptr;
            if ( astcenc_config_init( ASTCENC_PRF_LDR, blockSize, blockSize, 1, ASTCENC_PRE_FASTEST, ASTCENC_FLG_DECOMPRESS_ONLY, &config ) != ASTCENC_SUCCESS ||
                 astcenc_context_alloc( &config, 1, &pContext, nullptr ) != ASTCENC_SUCCESS )
                return {};
            void*         pSlice = listPixel.data();
            astcenc_image image{};
            image.dim_x     = width;
            image.dim_y     = height;
            image.dim_z     = 1;
            image.data_type = ASTCENC_TYPE_U8;
            image.data      = &pSlice;
            const astcenc_swizzle swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
            const astcenc_error   status = astcenc_decompress_image( pContext, listBlock.data(), listBlock.size(), &image, &swizzle, 0 );
            astcenc_context_free( pContext );
            if ( status != ASTCENC_SUCCESS )
                listPixel.clear();
            return listPixel;
        }

        /** @brief etcpak 으로 ETC2 RGBA8 · EAC R11 · RG11 블록을 RGBA8 로 풉니다(크기는 4 의 배수). */
        static vector<uint8> decodeETC( RHIFormat format, const vector<uint8>& listBlock, uint32 width, uint32 height )
        {
            vector<uint64> listWord( listBlock.size() / sizeof( uint64 ) );
            Memory::copy( listWord.data(), listBlock.data(), listBlock.size() );
            vector<uint32> listPixel( static_cast<size_t>( width ) * height );
            if ( format == RHIFormat::ETC2_RGBA8_UNORM )
                DecodeRGBA( listWord.data(), listPixel.data(), static_cast<int32_t>( width ), static_cast<int32_t>( height ) );
            else if ( format == RHIFormat::EAC_RG11_UNORM )
                DecodeRG( listWord.data(), listPixel.data(), static_cast<int32_t>( width ), static_cast<int32_t>( height ) );
            else
                DecodeR( listWord.data(), listPixel.data(), static_cast<int32_t>( width ), static_cast<int32_t>( height ) );
            vector<uint8> listByte( listPixel.size() * 4 );
            for ( size_t index = 0; index < listPixel.size(); ++index )
            {
                for ( uint32 channel = 0; channel < 4; ++channel )
                {
                    listByte[index * 4 + channel] = static_cast<uint8>( listPixel[index] >> ( channel * 8 ) ); // 디코더는 R 이 아래 바이트다
                }
            }
            return listByte;
        }

        /** @brief 두 RGBA8 그림의 채널 @p firstChannel ~ @p lastChannel 에서 가장 큰 차이입니다. */
        static int32 measureMaxError( const vector<uint8>& listSource, const vector<uint8>& listDecoded, uint32 firstChannel, uint32 lastChannel )
        {
            int32 maxError = 0;
            for ( size_t pixel = 0; pixel * 4 < listSource.size(); ++pixel )
            {
                for ( uint32 channel = firstChannel; channel <= lastChannel; ++channel )
                {
                    maxError = MathUtil::max( maxError, MathUtil::abs( static_cast<int32>( listSource[pixel * 4 + channel] ) - static_cast<int32>( listDecoded[pixel * 4 + channel] ) ) );
                }
            }
            return maxError;
        }

        /** @brief 채널 @p firstChannel ..@p lastChannel 의 PSNR(dB)입니다. 블록 압축 품질은 화소 하나의 최대 오차가 아니라 평균 제곱 오차로 잰다(astcenc · etcpak 의 품질 보고와 같은 척도). */
        static float64 measurePSNR( const vector<uint8>& listSource, const vector<uint8>& listDecoded, uint32 firstChannel, uint32 lastChannel )
        {
            float64 sumSquared = 0.0;
            size_t  count      = 0;
            for ( size_t pixel = 0; pixel * 4 < listSource.size(); ++pixel )
            {
                for ( uint32 channel = firstChannel; channel <= lastChannel; ++channel )
                {
                    const float64 difference = static_cast<float64>( listSource[pixel * 4 + channel] ) - static_cast<float64>( listDecoded[pixel * 4 + channel] );
                    sumSquared += difference * difference;
                    ++count;
                }
            }
            const float64 meanSquared = sumSquared / static_cast<float64>( count );
            return meanSquared <= 0.0 ? 99.0 : 10.0 * std::log10( 255.0 * 255.0 / meanSquared );
        }
    };
} // namespace

/**
 * @brief [TextureBlockEncoderTest] ASTC 4x4 는 astcenc 로 풀어 원본 근처이고, 같은 입력은 같은 바이트다(쿠킹 결과가 DDC 키다)
 */
SW_TEST_CASE( TextureBlockEncoderTest, ASTCRoundTripsNearTheSourceDeterministically )
{
    using Util                     = TextureBlockEncoderTestUtil;
    const vector<uint8> listSource = Util::makeGradient();
    vector<uint8>       listBlock;
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::ASTC_4x4_UNORM, listSource.data(), Util::kSize, Util::kSize, listBlock ) );
    SW_REQUIRE_EQUAL( size_t( 4 * 16 ), listBlock.size() );
    const vector<uint8> listDecoded = Util::decodeASTC( listBlock, Util::kSize, Util::kSize );
    SW_REQUIRE_EQUAL( listSource.size(), listDecoded.size() );
    SW_EXPECT_TRUE_MSG( Util::measurePSNR( listSource, listDecoded, 0, 3 ) >= 36.0, "ASTC is far from the source" ); // -medium 은 이 그라디언트에서 약 38 dB

    vector<uint8> listAgain;
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::ASTC_4x4_UNORM, listSource.data(), Util::kSize, Util::kSize, listAgain ) );
    SW_EXPECT_TRUE( listAgain == listBlock );
}

/**
 * @brief [TextureBlockEncoderTest] ASTC 6x6 은 6x6 블록 수만큼 쓰고(8x8 → 2x2 블록) astcenc 의 6x6 디코더로 풀어 원본 근처다
 */
SW_TEST_CASE( TextureBlockEncoderTest, ASTC6x6WritesSixBySixBlocks )
{
    using Util                     = TextureBlockEncoderTestUtil;
    const vector<uint8> listSource = Util::makeGradient();
    vector<uint8>       listBlock;
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::ASTC_6x6_UNORM, listSource.data(), Util::kSize, Util::kSize, listBlock ) );
    SW_REQUIRE_EQUAL( size_t( 4 * 16 ), listBlock.size() );
    const vector<uint8> listDecoded = Util::decodeASTC( listBlock, Util::kSize, Util::kSize, 6 );
    SW_REQUIRE_EQUAL( listSource.size(), listDecoded.size() );
    SW_EXPECT_TRUE_MSG( Util::measurePSNR( listSource, listDecoded, 0, 3 ) >= 28.0, "ASTC 6x6 is far from the source" ); // 블록 배치가 틀리면 10 dB 대다
}

/**
 * @brief [TextureBlockEncoderTest] ETC2 RGBA8(EAC 알파 + 색) · EAC RG11 · R11 은 etcpak 으로 풀어 원본 근처이고, 같은 입력은 같은 바이트다
 */
SW_TEST_CASE( TextureBlockEncoderTest, ETC2AndEACRoundTripNearTheSourceDeterministically )
{
    using Util                     = TextureBlockEncoderTestUtil;
    const vector<uint8> listSource = Util::makeGradient();
    vector<uint8>       listBlock;
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::ETC2_RGBA8_UNORM, listSource.data(), Util::kSize, Util::kSize, listBlock ) );
    SW_REQUIRE_EQUAL( size_t( 4 * 16 ), listBlock.size() );
    vector<uint8> listDecoded = Util::decodeETC( RHIFormat::ETC2_RGBA8_UNORM, listBlock, Util::kSize, Util::kSize );
    SW_EXPECT_TRUE_MSG( Util::measurePSNR( listSource, listDecoded, 0, 2 ) >= 40.0, "ETC2 color is far from the source" ); // 모든 모드(planar 포함) 약 47 dB, 빠른 휴리스틱은 26 dB 라 여기서 진다
    SW_EXPECT_TRUE_MSG( Util::measureMaxError( listSource, listDecoded, 3, 3 ) <= 8, "ETC2 alpha is far from the source" );
    vector<uint8> listAgain;
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::ETC2_RGBA8_UNORM, listSource.data(), Util::kSize, Util::kSize, listAgain ) );
    SW_EXPECT_TRUE( listAgain == listBlock );

    listBlock.clear();
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::EAC_RG11_UNORM, listSource.data(), Util::kSize, Util::kSize, listBlock ) );
    SW_REQUIRE_EQUAL( size_t( 4 * 16 ), listBlock.size() );
    listDecoded = Util::decodeETC( RHIFormat::EAC_RG11_UNORM, listBlock, Util::kSize, Util::kSize );
    SW_EXPECT_TRUE_MSG( Util::measureMaxError( listSource, listDecoded, 0, 1 ) <= 8, "EAC RG11 is far from the source" );

    listBlock.clear();
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::EAC_R11_UNORM, listSource.data(), Util::kSize, Util::kSize, listBlock ) );
    SW_REQUIRE_EQUAL( size_t( 4 * 8 ), listBlock.size() );
    listDecoded = Util::decodeETC( RHIFormat::EAC_R11_UNORM, listBlock, Util::kSize, Util::kSize );
    SW_EXPECT_TRUE_MSG( Util::measureMaxError( listSource, listDecoded, 0, 0 ) <= 8, "EAC R11 is far from the source" );
}

/**
 * @brief [TextureBlockEncoderTest] 띠로 나눠 인코딩한 밉(작업 시스템이 있든 없든)은 블록 행을 하나씩 따로 인코딩해 이은 바이트와 같다 — 띠 크기 · 스레드 수가 결과에 남지 않는다(쿠킹 결과가 DDC 키다)
 */
SW_TEST_CASE( TextureBlockEncoderTest, BandsDoNotChangeTheBytes )
{
    constexpr uint32 kWidth  = 8;
    constexpr uint32 kHeight = 137; // 띠 셋 — 마지막 띠와 마지막 블록 행이 짧다(4x4 · 6x6 모두)
    vector<uint8>    listSource( static_cast<size_t>( kWidth ) * kHeight * 4 );
    for ( size_t index = 0; index < listSource.size(); ++index )
    {
        listSource[index] = static_cast<uint8>( index * 37 + index / 91 );
    }
    for ( const RHIFormat format : { RHIFormat::ASTC_4x4_UNORM, RHIFormat::ASTC_6x6_UNORM, RHIFormat::ETC2_RGBA8_UNORM, RHIFormat::EAC_RG11_UNORM, RHIFormat::EAC_R11_UNORM } )
    {
        const uint32  blockRows = RHIFormatInfo::getBlockInfo( format )._blockHeight;
        vector<uint8> listRow;
        for ( uint32 firstRow = 0; firstRow < kHeight; firstRow += blockRows )
        {
            SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( format, listSource.data() + static_cast<size_t>( firstRow ) * kWidth * 4, kWidth, MathUtil::min( blockRows, kHeight - firstRow ), listRow ) );
        }
        vector<uint8> listSerial;
        vector<uint8> listParallel;
        SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( format, listSource.data(), kWidth, kHeight, listSerial ) );
        SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( format, listSource.data(), kWidth, kHeight, listParallel, editor::EditorSubsystem::findSubsystem<TaskSubsystem>() ) );
        SW_EXPECT_TRUE( listSerial == listRow );
        SW_EXPECT_TRUE( listParallel == listRow );
    }
}

/**
 * @brief [TextureBlockEncoderTest] 4 로 나누어떨어지지 않는 밉도 `RHITextureMipSpan::tryComputeLayout` 의 블록 수만큼 쓴다. 인코더가 모르는 형식은 오류다
 */
SW_TEST_CASE( TextureBlockEncoderTest, MipSizesMatchTheRHILayout )
{
    SW_EXPECT_LOG( "TextureBlockEncoder.UnknownFormat" );
    const vector<uint8> listSource( static_cast<size_t>( 6 ) * 5 * 4, 0x80 );
    vector<uint8>       listBlock;
    SW_REQUIRE_TRUE( TextureBlockEncoder::encodeMip( RHIFormat::ETC2_RGBA8_UNORM, listSource.data(), 6, 5, listBlock ) );
    RHITextureMipSpan span{};
    SW_REQUIRE_TRUE( RHITextureMipSpan::tryComputeLayout( RHIFormat::ETC2_RGBA8_UNORM, 6, 5, 0, span ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( span._sizeBytes ), listBlock.size() );
    SW_EXPECT_FALSE( TextureBlockEncoder::encodeMip( RHIFormat::BC7_UNORM, listSource.data(), 6, 5, listBlock ) );
}

/**
 * @brief [TextureBlockEncoderTest] 원본 + 규칙에서 형식 변형을 굽는다 — 로더가 읽고 형식이 묶음의 것이며, 4 배수로 다시 표본한 밉 사슬이다. 비압축 규칙은 규칙의 형식 그대로다
 */
SW_TEST_CASE( TextureBlockEncoderTest, CookedVariantLoadsWithTheFamilyFormat )
{
    // 6x5 비압축 32 비트 TGA(머리 18 바이트 — 형식 2, 아래에서 위로).
    constexpr uint32 kWidth  = 6;
    constexpr uint32 kHeight = 5;
    vector<uint8>    bytes( 18 + kWidth * kHeight * 4, 0x80 );
    for ( uint32 index = 0; index < 18; ++index )
    {
        bytes[index] = 0;
    }
    bytes[2]  = 2;
    bytes[12] = static_cast<uint8>( kWidth );
    bytes[14] = static_cast<uint8>( kHeight );
    bytes[16] = 32;
    bytes[17] = 8;

    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureVariantCook" );
    const AbsolutePath sourcePath = root.join( "Content/engine/raw/textures/odd.tga" );
    const AbsolutePath outputPath = root.join( "Content/engine/resource/textures/odd.astc.dds" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, bytes ).has_value() );

    TextureFormatFamily family;
    family._name   = "ASTC";
    family._suffix = ".astc";
    family._color  = RHIFormat::ASTC_4x4_UNORM;
    family._normal = RHIFormat::ASTC_4x4_UNORM;
    family._mask   = RHIFormat::ASTC_4x4_UNORM;
    family._hdr    = RHIFormat::R16G16B16A16_FLOAT;

    SW_REQUIRE_TRUE( TextureImporter::cookTextureVariant( sourcePath, outputPath, TextureImportRule{}, family ) ); // 기본 규칙은 BC7 · 밉 · sRGB — 용도는 색
    vector<uint8> output;
    SW_REQUIRE_TRUE( FileUtil::readFile( outputPath, output ).has_value() );
    DDSImageData image;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( output.data(), output.size(), image ) );
    SW_EXPECT_EQUAL( 135u, image._dxgiFormat ); // DXGI ASTC_4X4_UNORM_SRGB
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( image._dxgiFormat ) == RHIFormat::ASTC_4x4_UNORM_SRGB );
    SW_EXPECT_EQUAL( 8u, image._width );
    SW_EXPECT_EQUAL( 8u, image._height );
    SW_EXPECT_EQUAL( 4u, image._mipCount );

    TextureImportRule linearRule;
    linearRule._bSRGB = SW_FALSE;
    SW_REQUIRE_TRUE( TextureImporter::cookTextureVariant( sourcePath, outputPath, linearRule, family ) );
    output.clear();
    SW_REQUIRE_TRUE( FileUtil::readFile( outputPath, output ).has_value() );
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( output.data(), output.size(), image ) );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( image._dxgiFormat ) == RHIFormat::ASTC_4x4_UNORM );

    TextureImportRule rawRule;
    rawRule._format = TextureImportFormat::R8G8B8A8;
    SW_REQUIRE_TRUE( TextureImporter::cookTextureVariant( sourcePath, outputPath, rawRule, family ) );
    output.clear();
    SW_REQUIRE_TRUE( FileUtil::readFile( outputPath, output ).has_value() );
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( output.data(), output.size(), image ) );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( image._dxgiFormat ) == RHIFormat::R8G8B8A8_UNORM_SRGB );

    // 색 형식에 sRGB 짝이 없는 묶음은 sRGB 규칙을 선형으로 대신 굽지 않는다.
    SW_EXPECT_LOG( "TextureImporter.VariantNoSRGBPair" );
    TextureFormatFamily noPairFamily = family;
    noPairFamily._color              = RHIFormat::EAC_RG11_UNORM;
    SW_EXPECT_FALSE( TextureImporter::cookTextureVariant( sourcePath, outputPath, TextureImportRule{}, noPairFamily ) );

    SW_EXPECT_TRUE( TextureImportFormatTable::getUsage( TextureImportFormat::BC5 ) == TextureFormatUsage::Normal );
    SW_EXPECT_TRUE( TextureImportFormatTable::getUsage( TextureImportFormat::BC6H ) == TextureFormatUsage::HDR );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [TextureBlockEncoderTest] 메모리 이미지(옷차림 아틀라스)의 변형은 파일 원본과 같은 형식 · 크기로 나오고, 받은 이미지는 바꾸지 않는다(부른 쪽이 같은 이미지로 BC 본을 굽는다)
 */
SW_TEST_CASE( TextureBlockEncoderTest, ImageVariantLeavesTheImageForTheBCImport )
{
    RawImageData image;
    image._width              = 6;
    image._height             = 5;
    image._sourceChannelCount = RawImageData::kChannelCount;
    image._bytes.assign( MathUtil::multiplySize( 6, 5, RawImageData::kChannelCount ), 0x40 );
    image._bytes[0]                = 0x10; // 첫 화소 R — BGRA 스위즐이 받은 이미지에 얹히면 B 자리로 간다
    const vector<uint8> listBefore = image._bytes;

    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureImageVariantCook" );
    const AbsolutePath outputPath = root.join( "outfit_atlases/a/basecolor.astc.dds" );
    SW_REQUIRE_TRUE( FileUtil::ensureParentFolderExists( outputPath ).has_value() );

    TextureFormatFamily family;
    family._name   = "ASTC";
    family._suffix = ".astc";
    family._color  = RHIFormat::ASTC_4x4_UNORM;
    family._normal = RHIFormat::ASTC_4x4_UNORM;
    family._mask   = RHIFormat::ASTC_4x4_UNORM;
    family._hdr    = RHIFormat::R16G16B16A16_FLOAT;
    TextureImportRule rule;
    rule._swizzle = TextureSwizzle::BGRA;

    SW_REQUIRE_TRUE( TextureImporter::cookTextureVariantImage( image, root.join( "outfit_atlases/a.mesh" ), outputPath, rule, family ) );
    SW_EXPECT_TRUE( image._bytes == listBefore );
    vector<uint8> output;
    SW_REQUIRE_TRUE( FileUtil::readFile( outputPath, output ).has_value() );
    DDSImageData loaded;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( output.data(), output.size(), loaded ) );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( loaded._dxgiFormat ) == RHIFormat::ASTC_4x4_UNORM_SRGB ); // 기본 규칙은 sRGB 다
    SW_EXPECT_EQUAL( 8u, loaded._width );
    SW_EXPECT_EQUAL( 8u, loaded._height );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [TextureBlockEncoderTest] 임포스터 아틀라스의 변형은 BC 본과 같은 밉 수(프레임 한 변 4 에서 멈춤)로 나오고, 인코더가 없는 용도(HDR)는 거절한다
 */
SW_TEST_CASE( TextureBlockEncoderTest, ImpostorAtlasVariantKeepsTheFrameMipChain )
{
    MeshImpostor impostor{};
    impostor._framesPerAxis   = 4;
    impostor._frameResolution = 16;
    impostor._radius          = 1.0f;
    MeshImpostorBaker baker{};
    baker._size = impostor.getAtlasSize();
    baker._listAlbedo.assign( static_cast<size_t>( baker._size ) * baker._size * 4, 0x80 );
    baker._listNormalDepth = baker._listAlbedo;

    const vector<vector<uint8>> listMipBytes = baker.makeAtlasMipChain( impostor, true );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listMipBytes.size() ); // 프레임 한 변 16 → 8 → 4
    SW_EXPECT_EQUAL( static_cast<size_t>( 16 * 16 * 4 ), listMipBytes.back().size() ); // 64 → 32 → 16, 프레임 한 변 4
    vector<const uint8*> listMip;
    for ( const vector<uint8>& level : listMipBytes )
    {
        listMip.push_back( level.data() );
    }

    const AbsolutePath root       = test::TestRunner::makeScratchPath( "TextureImpostorVariantCook" );
    const AbsolutePath outputPath = root.join( "Content/engine/resource/models/tree/tree.impostor_albedo.etc2.dds" );
    SW_REQUIRE_TRUE( FileUtil::ensureParentFolderExists( outputPath ).has_value() );
    TextureFormatFamily family;
    family._name   = "ETC2";
    family._suffix = ".etc2";
    family._color  = RHIFormat::ETC2_RGBA8_UNORM;
    family._normal = RHIFormat::EAC_RG11_UNORM;
    family._mask   = RHIFormat::EAC_R11_UNORM;
    family._hdr    = RHIFormat::R16G16B16A16_FLOAT;

    const AbsolutePath sourcePath = root.join( "Content/engine/raw/models/tree.glb" );
    SW_REQUIRE_TRUE( TextureImporter::writeVariantMipChain( listMip, baker._size, baker._size, family, TextureFormatUsage::Color, true, sourcePath, outputPath ) );
    vector<uint8> output;
    SW_REQUIRE_TRUE( FileUtil::readFile( outputPath, output ).has_value() );
    DDSImageData loaded;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( output.data(), output.size(), loaded ) );
    SW_EXPECT_EQUAL( 1004u, loaded._dxgiFormat ); // 엔진 번호 ETC2 RGBA8 sRGB. 알베도는 BC 본(R8G8B8A8_UNORM_SRGB)처럼 sRGB 다
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( loaded._dxgiFormat ) == RHIFormat::ETC2_RGBA8_UNORM_SRGB );
    SW_EXPECT_EQUAL( 64u, loaded._width );
    SW_EXPECT_EQUAL( static_cast<uint32>( listMipBytes.size() ), loaded._mipCount );
    SW_EXPECT_LOG( "TextureImporter.VariantNoEncoder" );
    SW_EXPECT_FALSE( TextureImporter::writeVariantMipChain( listMip, baker._size, baker._size, family, TextureFormatUsage::HDR, false, sourcePath, outputPath ) ); // HDR 은 선형이다
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [TextureBlockEncoderTest] sRGB 규칙의 색 변형은 ASTC · ETC2 의 sRGB 번호로, 선형 규칙은 UNORM 번호로 써진다. sRGB 짝이 없는 EAC 에 sRGB 규칙을 주면 선형으로 대신 굽지 않고 거절한다
 */
SW_TEST_CASE( TextureBlockEncoderTest, SRGBRuleVariantsCarryTheSRGBFormat )
{
    RawImageData image;
    image._width              = 8;
    image._height             = 8;
    image._sourceChannelCount = RawImageData::kChannelCount;
    image._bytes              = TextureBlockEncoderTestUtil::makeGradient();

    TextureFormatFamily astc;
    astc._name   = "ASTC";
    astc._suffix = ".astc";
    astc._color  = RHIFormat::ASTC_4x4_UNORM;
    astc._normal = RHIFormat::ASTC_4x4_UNORM;
    astc._mask   = RHIFormat::ASTC_4x4_UNORM;
    astc._hdr    = RHIFormat::R16G16B16A16_FLOAT;
    TextureFormatFamily etc2;
    etc2._name   = "ETC2";
    etc2._suffix = ".etc2";
    etc2._color  = RHIFormat::ETC2_RGBA8_UNORM;
    etc2._normal = RHIFormat::EAC_RG11_UNORM;
    etc2._mask   = RHIFormat::EAC_R11_UNORM;
    etc2._hdr    = RHIFormat::R16G16B16A16_FLOAT;

    const AbsolutePath root = test::TestRunner::makeScratchPath( "TextureSRGBVariantCook" );
    const auto         cook = [&]( const TextureFormatFamily& family, TextureImportFormat format, bool bSRGB ) -> uint32
    {
        TextureImportRule rule;
        rule._format                  = format;
        rule._bSRGB                   = bSRGB ? SW_TRUE : SW_FALSE;
        const AbsolutePath outputPath = root.join( TextureFormatFamily::makeVariantPath( "Content/engine/resource/textures/a.dds", family._suffix ) );
        if ( FileUtil::ensureParentFolderExists( outputPath ).has_value() == false ||
             TextureImporter::cookTextureVariantImage( image, root.join( "Content/engine/raw/textures/a.png" ), outputPath, rule, family ) == false )
            return 0;
        vector<uint8> output;
        DDSImageData  loaded;
        if ( FileUtil::readFile( outputPath, output ).has_value() == false || DDSLoader::loadFromMemory( output.data(), output.size(), loaded ) == false )
            return 0;
        return loaded._dxgiFormat;
    };
    // DDS 번호는 쿠킹한 파일에 남는 값이라 글자로 고정한다(DXGI ASTC 4x4 134 · 135, 6x6 150 · 151, 엔진 ETC2 · EAC 1001~1004)
    SW_EXPECT_EQUAL( 135u, cook( astc, TextureImportFormat::BC7, true ) );
    SW_EXPECT_EQUAL( 134u, cook( astc, TextureImportFormat::BC7, false ) );
    TextureFormatFamily astc6 = astc;
    astc6._color              = RHIFormat::ASTC_6x6_UNORM;
    SW_EXPECT_EQUAL( 151u, cook( astc6, TextureImportFormat::BC7, true ) );
    SW_EXPECT_EQUAL( 150u, cook( astc6, TextureImportFormat::BC7, false ) );
    SW_EXPECT_EQUAL( 1004u, cook( etc2, TextureImportFormat::BC1, true ) );
    SW_EXPECT_EQUAL( 1001u, cook( etc2, TextureImportFormat::BC1, false ) );
    SW_EXPECT_EQUAL( 1002u, cook( etc2, TextureImportFormat::BC4, false ) );
    SW_EXPECT_LOG( "TextureImporter.VariantNoSRGBPair" ); // 규칙 읽기도 BC4 의 sRGB 를 막는다(`TextureImportConfig.SRGBWithoutPair`)
    SW_EXPECT_EQUAL( 0u, cook( etc2, TextureImportFormat::BC4, true ) );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( 135 ) == RHIFormat::ASTC_4x4_UNORM_SRGB ); // _SRGB 번호는 sRGB 짝으로 읽는다(DDS 표)
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

SW_TEST_FILE_END()
