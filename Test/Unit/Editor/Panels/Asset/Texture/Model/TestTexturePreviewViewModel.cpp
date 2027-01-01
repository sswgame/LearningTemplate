// TexturePreviewViewModelTest: 텍스처 미리보기 창의 모델 — 임포트가 쓴 DDS 를 읽어 밉을 풀고 채널을 고르는 왕복, 다시 임포트한 뒤의 밉 고름, 없는 파일 · 깨진 파일(nogpu, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/Texture/DecodedTextureMip.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Panels/Asset/Texture/Model/TexturePreviewViewModel.h"
#include "Editor/Panels/Diagnostics/RenderTarget/Model/RenderTargetViewParams.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestTexturePreviewViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct TexturePreviewTestUtil
    {
        static constexpr int32   kSize      = 8;
        static constexpr float32 kTolerance = 0.03f; ///< BC 부호화 · 밉 필터의 오차

        /** @brief 왼쪽 절반은 (200, 100, 50), 오른쪽 절반은 (20, 40, 240) 인 8x8 이미지를 규칙대로 @p outputPath 에 굽습니다. */
        static bool bake( const AbsolutePath& outputPath, TextureImportFormat format, bool bGenerateMips )
        {
            RawImageData image;
            image._width              = kSize;
            image._height             = kSize;
            image._sourceChannelCount = RawImageData::kChannelCount;
            for ( int32 texel = 0; texel < kSize * kSize; ++texel )
            {
                const bool bLeft = texel % kSize < kSize / 2;
                image._bytes.push_back( bLeft ? uint8{ 200 } : uint8{ 20 } );
                image._bytes.push_back( bLeft ? uint8{ 100 } : uint8{ 40 } );
                image._bytes.push_back( bLeft ? uint8{ 50 } : uint8{ 240 } );
                image._bytes.push_back( uint8{ 255 } );
            }
            TextureImportRule rule;
            rule._format        = format;
            rule._bGenerateMips = bGenerateMips ? SW_TRUE : SW_FALSE;
            rule._bSRGB         = SW_FALSE;
            return TextureImporter::importTextureImage( image, outputPath, outputPath, rule );
        }

        static bool load( const AbsolutePath& path, DDSImageData& outImage )
        {
            vector<uint8> bytes;
            return FileUtil::readFile( path, bytes ).has_value() && DDSLoader::loadFromMemory( bytes.data(), bytes.size(), outImage );
        }

        /** @brief 고른 밉을 다 풀 때까지 @p outState 를 다시 모읍니다. 에디터 테스트에는 작업 시스템이 있어 밉은 워커가 푼다. */
        static bool gatherDecoded( TexturePreviewViewModel& model, TexturePreviewViewModel::State& outState )
        {
            return test::TestRunner::waitUntil( [&model, &outState]()
            {
                model.gather( outState );
                return outState._imageWidth != 0;
            } );
        }

        static float4 read( const DecodedTextureMip& mip, uint32 x, uint32 y )
        {
            float4 value{};
            SW_EXPECT_TRUE( RenderTargetReadback::readPixel( mip._bytes, mip._layout, mip._format, false, x, y, value ) );
            return value;
        }
    };
} // namespace

/** @brief [TexturePreviewViewModelTest] 압축 형식마다 임포트가 쓴 밉을 풀면 원본의 색이 돌아온다 — 둘째 밉은 앞 밉을 건너뛴 자리에서 읽는다 */
SW_TEST_CASE( TexturePreviewViewModelTest, DecodedMipsGiveBackTheSourceColors )
{
    using Util = TexturePreviewTestUtil;
    const test::EditorScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "decode.dds" );
    for ( const TextureImportFormat format : { TextureImportFormat::R8G8B8A8, TextureImportFormat::BC1, TextureImportFormat::BC3, TextureImportFormat::BC7 } )
    {
        SW_REQUIRE_TRUE( Util::bake( path, format, true ) );
        DDSImageData image;
        SW_REQUIRE_TRUE( Util::load( path, image ) );
        for ( uint32 mip = 0; mip < 2; ++mip )
        {
            DecodedTextureMip decoded;
            SW_REQUIRE_TRUE( DecodedTextureMip::decode( image, mip, decoded ) );
            const uint32 side = static_cast<uint32>( Util::kSize ) >> mip;
            SW_EXPECT_EQUAL( side, decoded._layout._width );
            SW_EXPECT_EQUAL( side, decoded._layout._height );
            const float4 left  = Util::read( decoded, 0, 0 );
            const float4 right = Util::read( decoded, side - 1, side - 1 );
            SW_EXPECT_NEAR( 200.0f / 255.0f, left._x, Util::kTolerance );
            SW_EXPECT_NEAR( 50.0f / 255.0f, left._z, Util::kTolerance );
            SW_EXPECT_NEAR( 20.0f / 255.0f, right._x, Util::kTolerance );
            SW_EXPECT_NEAR( 240.0f / 255.0f, right._z, Util::kTolerance );
        }
        DecodedTextureMip missing;
        SW_EXPECT_FALSE( DecodedTextureMip::decode( image, image._mipCount, missing ) );
        SW_EXPECT_TRUE( missing._bytes.empty() );
    }

    // CPU 가 풀 수 없는 형식은 거짓이다 — 창은 읽을 수 없는 형식이라고 적는다.
    DDSImageData astc;
    astc._bytes.resize( 16 );
    astc._width      = 4;
    astc._height     = 4;
    astc._dxgiFormat = DDSFormat::kDXGIFormatASTC4x4Unorm;
    DecodedTextureMip decoded;
    SW_EXPECT_FALSE( DecodedTextureMip::decode( astc, 0, decoded ) );
}

/** @brief [TexturePreviewViewModelTest] 푼 밉을 채널 하나로 고르면 그 채널이 회색으로 나온다 */
SW_TEST_CASE( TexturePreviewViewModelTest, OneChannelShowsAsGray )
{
    using Util = TexturePreviewTestUtil;
    const test::EditorScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "channel.dds" );
    SW_REQUIRE_TRUE( Util::bake( path, TextureImportFormat::R8G8B8A8, false ) );
    DDSImageData      image;
    DecodedTextureMip decoded;
    SW_REQUIRE_TRUE( Util::load( path, image ) );
    SW_REQUIRE_TRUE( DecodedTextureMip::decode( image, 0, decoded ) );

    RenderTargetViewParams   viewParams{};
    RenderTargetViewParams::PreviewImage preview{};
    viewParams._channel = RenderTargetChannel::Green;
    SW_REQUIRE_TRUE( RenderTargetViewParams::tryMakePreviewImage( decoded._bytes, decoded._layout, decoded._format, false, viewParams, preview ) );
    SW_REQUIRE_TRUE( preview._bytes.size() >= 4 );
    SW_EXPECT_EQUAL( uint8{ 100 }, preview._bytes[0] );
    SW_EXPECT_EQUAL( uint8{ 100 }, preview._bytes[1] );
    SW_EXPECT_EQUAL( uint8{ 100 }, preview._bytes[2] );
}

/** @brief [TexturePreviewViewModelTest] 다시 임포트한 텍스처를 읽으면 형식 · 밉 수가 따라오고, 사라진 밉을 고르고 있었으면 남은 밉으로 옮긴다 */
SW_TEST_CASE( TexturePreviewViewModelTest, ReimportClampsTheChosenMip )
{
    using Util = TexturePreviewTestUtil;
    const test::EditorScratchDomain domain;
    const AbsolutePath              path    = domain.makeDiskPath( "reimport.dds" );
    const string                    assetID = test::EditorScratchDomain::makeID( "reimport.dds" );
    SW_REQUIRE_TRUE( Util::bake( path, TextureImportFormat::BC7, true ) );

    TexturePreviewViewModel model;
    TexturePreviewViewModel::State state;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ReadResult::Read );
    model.setMip( 2 );
    model.setChannel( RenderTargetChannel::Red );
    SW_REQUIRE_TRUE( Util::gatherDecoded( model, state ) );
    SW_EXPECT_EQUAL( 4u, state._mipCount ); // 8 · 4 · 2 · 1
    SW_EXPECT_EQUAL( 2u, state._mip );
    SW_EXPECT_EQUAL( 2u, state._mipWidth );
    SW_EXPECT_EQUAL( 2u, state._imageWidth );
    SW_EXPECT_TRUE( state._channel == RenderTargetChannel::Red );
    SW_EXPECT_EQUAL( string( "BC7_UNORM" ), state._formatName );

    model.setMip( 99 );
    model.gather( state );
    SW_EXPECT_EQUAL( 3u, state._mip );

    SW_REQUIRE_TRUE( Util::bake( path, TextureImportFormat::BC1, false ) );
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ReadResult::Read );
    SW_REQUIRE_TRUE( Util::gatherDecoded( model, state ) );
    SW_EXPECT_EQUAL( 1u, state._mipCount );
    SW_EXPECT_EQUAL( 0u, state._mip );
    SW_EXPECT_EQUAL( DDSFormat::kDXGIFormatBC1Unorm, state._format );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::kSize ), state._imageWidth );
    SW_EXPECT_TRUE( state._channel == RenderTargetChannel::Red ); // 채널은 보기 설정이라 남는다

    // 창을 닫으며 놓은 텍스처는 다시 열면(다음 gather) 파일에서 읽는다
    model.releaseTexture();
    SW_REQUIRE_TRUE( Util::gatherDecoded( model, state ) );
    SW_EXPECT_EQUAL( 1u, state._mipCount );
    SW_EXPECT_TRUE( state._channel == RenderTargetChannel::Red );
    model.releaseTexture();
}

/** @brief [TexturePreviewViewModelTest] 아직 없는 DDS 는 빈 문서로 열리고, 깨진 DDS 는 거절되어 앞 텍스처가 남는다 */
SW_TEST_CASE( TexturePreviewViewModelTest, MissingOpensEmptyAndBrokenKeepsTheLastTexture )
{
    SW_EXPECT_LOG( "DDS.Truncated" );
    using Util = TexturePreviewTestUtil;
    const test::EditorScratchDomain domain;
    TexturePreviewViewModel         model;
    TexturePreviewViewModel::State  state;
    SW_EXPECT_TRUE( model.loadDocument( test::EditorScratchDomain::makeID( "absent.dds" ) ) == ReadResult::Missing );
    model.gather( state );
    SW_EXPECT_EQUAL( 0u, state._mipCount );
    SW_EXPECT_FALSE( model.getStatus().empty() );

    SW_REQUIRE_TRUE( Util::bake( domain.makeDiskPath( "good.dds" ), TextureImportFormat::BC1, false ) );
    SW_REQUIRE_TRUE( model.loadDocument( test::EditorScratchDomain::makeID( "good.dds" ) ) == ReadResult::Read );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "broken.dds" ), string_view{ "DDS " } ).has_value() );
    SW_EXPECT_TRUE( model.loadDocument( test::EditorScratchDomain::makeID( "broken.dds" ) ) == ReadResult::Invalid );
    model.gather( state );
    SW_EXPECT_EQUAL( 1u, state._mipCount );
    SW_EXPECT_TRUE( StringUtil::endsWith( state._importedPath, "good.dds" ) );
    model.releaseTexture();
}

/** @brief [TexturePreviewViewModelTest] 워커가 읽어 둔 DDS 로 문서를 열고(게임 스레드는 파일을 읽지 않는다), 그다음 읽기는 디스크를 다시 읽는다. 깨진 DDS 는 읽어 둔 것도 거절된다 */
SW_TEST_CASE( TexturePreviewViewModelTest, PreparedReadIsWhatTheDocumentOpens )
{
    SW_EXPECT_LOG( "DDS.Truncated" );
    using Util = TexturePreviewTestUtil;
    const test::EditorScratchDomain domain;
    const string                    assetID  = test::EditorScratchDomain::makeID( "prepared.dds" );
    const string                    brokenID = test::EditorScratchDomain::makeID( "broken.dds" );
    SW_REQUIRE_TRUE( Util::bake( domain.makeDiskPath( "prepared.dds" ), TextureImportFormat::BC7, true ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "broken.dds" ), string_view{ "DDS " } ).has_value() );

    TexturePreviewViewModel    model;
    EditorDocumentPreparedRead prepared;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&model, &assetID, &prepared]()
    { return model.prepareRead( assetID, prepared ); } ) );
    SW_REQUIRE_TRUE( prepared._baseline.has_value() );
    SW_EXPECT_TRUE( prepared._baseline->getHash() != 0 );
    SW_EXPECT_FALSE( prepared._text.has_value() ); // 글이 없는 문서다

    SW_REQUIRE_TRUE( Util::bake( domain.makeDiskPath( "prepared.dds" ), TextureImportFormat::BC1, false ) );
    TexturePreviewViewModel::State state;
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ReadResult::Read );
    model.gather( state );
    SW_EXPECT_EQUAL( 4u, state._mipCount ); // 다시 굽기 앞에 워커가 읽은 것이다
    SW_REQUIRE_TRUE( model.loadDocument( assetID ) == ReadResult::Read );
    model.gather( state );
    SW_EXPECT_EQUAL( 1u, state._mipCount );

    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&model, &brokenID, &prepared]()
    { return model.prepareRead( brokenID, prepared ); } ) );
    SW_EXPECT_TRUE( model.loadDocument( brokenID ) == ReadResult::Invalid );
    model.gather( state );
    SW_EXPECT_EQUAL( 1u, state._mipCount );
    SW_EXPECT_TRUE( StringUtil::endsWith( state._importedPath, "prepared.dds" ) );
    model.releaseTexture();
}

/** @brief [TexturePreviewViewModelTest] 창은 DDS 와 임포트하는 자리가 있는 원본 이미지만 받는다 */
SW_TEST_CASE( TexturePreviewViewModelTest, OpensImportedTexturesAndTheirSources )
{
    SW_EXPECT_TRUE( TexturePreviewViewModel::isTextureDocument( "common/textures/rock.dds" ) );
    SW_EXPECT_TRUE( TexturePreviewViewModel::isTextureDocument( "raw/common/textures/rock.png" ) );
    SW_EXPECT_FALSE( TexturePreviewViewModel::isTextureDocument( "raw/common/models/rock.png" ) );
    SW_EXPECT_FALSE( TexturePreviewViewModel::isTextureDocument( "common/models/rock.mesh" ) );
}

SW_TEST_FILE_END()
