/**
 * @file TestTextureFormatFamily.cpp
 * @brief 대상별 텍스처 형식 표를 풀고 장치가 지원하는 첫 묶음을 고르는 규칙과, 묶음의 접미사가 곁 파일 규칙에 있는지 봅니다(`TextureFormatFamily`).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Texture/Texture2DTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTextureFormatFamily )

using namespace sw;

namespace
{
    /** @struct TextureFormatFamilyTestAccess @brief `TextureFormatFamily` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextureFormatFamilyTestAccess
    {
        static constexpr const utf8* kTryResolveTarget = "tryResolveTarget";
        static constexpr const utf8* kFindPlatformTarget = "findPlatformTarget";
        static constexpr const utf8* kTryResolveCookFamilies = "tryResolveCookFamilies";
        static constexpr const utf8* kSelectFamily = "selectFamily";

        static bool                       tryResolveTarget( const TextureFormatSettings& settings, string_view targetName, vector<TextureFormatFamily>& outListFamily ) { return test::ReflectedMethod<bool( const TextureFormatSettings&, string_view, vector<TextureFormatFamily>& )>::callStatic<TextureFormatFamily>( kTryResolveTarget, settings, targetName, outListFamily ); }
        static string                     findPlatformTarget( const TextureFormatSettings& settings, string_view platformName ) { return test::ReflectedMethod<string( const TextureFormatSettings&, string_view )>::callStatic<TextureFormatFamily>( kFindPlatformTarget, settings, platformName ); }
        static bool                       tryResolveCookFamilies( const TextureFormatSettings& settings, vector<TextureFormatFamily>& outListFamily ) { return test::ReflectedMethod<bool( const TextureFormatSettings&, vector<TextureFormatFamily>& )>::callStatic<TextureFormatFamily>( kTryResolveCookFamilies, settings, outListFamily ); }
        static const TextureFormatFamily* selectFamily( const vector<TextureFormatFamily>& listFamily, const IRHIDevice& device ) { return test::ReflectedMethod<const TextureFormatFamily*( const vector<TextureFormatFamily>&, const IRHIDevice& )>::callStatic<TextureFormatFamily>( kSelectFamily, listFamily, device ); }
    };

    struct TextureFormatSelectionTestUtil
    {
        /** @brief 묶음 둘(BC 는 접미사 없음, ASTC)과 대상 하나의 표입니다. */
        static TextureFormatSettings makeSettings()
        {
            TextureFormatSettings        settings;
            TextureFormatFamilySettings& bc     = settings._mapFamily["BC"];
            bc._color                           = "BC7_UNORM";
            bc._normal                          = "BC5_UNORM";
            bc._mask                            = "BC4_UNORM";
            bc._hdr                             = "BC6H_UF16";
            TextureFormatFamilySettings& astc   = settings._mapFamily["ASTC"];
            astc._color                      = "ASTC_4x4_UNORM";
            astc._normal                        = "ASTC_4x4_UNORM";
            astc._mask                          = "ASTC_4x4_UNORM";
            astc._hdr                           = "R16G16B16A16_FLOAT";
            TextureFormatTargetSettings& target = settings._mapTarget["Web"];
            target._listPlatform                = { "Web" };
            target._listFamily                  = { "BC", "ASTC" };
            return settings;
        }
    };
} // namespace

/**
 * @brief [TextureFormatSelectionTest] 장치가 지원하는 첫 묶음을 고른다 — BC 를 받는 장치는 BC(접미사 없음), 못 받는 장치는 ASTC, 둘 다 못 받으면 없다
 */
SW_TEST_CASE( TextureFormatSelectionTest, SelectsTheFirstSupportedFamily )
{
    const TextureFormatSettings settings = TextureFormatSelectionTestUtil::makeSettings();
    vector<TextureFormatFamily> listFamily;
    SW_REQUIRE_TRUE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Web", listFamily ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listFamily.size() );
    SW_EXPECT_TRUE( listFamily[1].getFormat( TextureFormatUsage::HDR ) == RHIFormat::R16G16B16A16_FLOAT );
    SW_EXPECT_TRUE( listFamily[0].getFormat( TextureFormatUsage::Raw ) == RHIFormat::Unknown );

    test::FakeRHIDevice        device;
    const TextureFormatFamily* pFamily = TextureFormatFamilyTestAccess::selectFamily( listFamily, device );
    SW_REQUIRE_TRUE( pFamily != nullptr );
    SW_EXPECT_TRUE( pFamily->_suffix.empty() );

    // 한 용도라도 못 받으면 그 묶음을 쓰지 않는다(모바일 브라우저 — BC 없음).
    device._listUnsupportedFormat = { RHIFormat::BC5_UNORM };
    pFamily                       = TextureFormatFamilyTestAccess::selectFamily( listFamily, device );
    SW_REQUIRE_TRUE( pFamily != nullptr );
    SW_EXPECT_EQUAL( string( ".astc" ), pFamily->_suffix );

    device._listUnsupportedFormat.push_back( RHIFormat::ASTC_4x4_UNORM );
    SW_EXPECT_TRUE( TextureFormatFamilyTestAccess::selectFamily( listFamily, device ) == nullptr );
}

/**
 * @brief [TextureFormatSelectionTest] 색 형식의 sRGB 짝을 못 읽는 장치는 그 묶음을 고르지 않는다(sRGB 규칙의 색 텍스처가 짝으로 굽혀 있다). 묶음 표에 sRGB 형식 이름은 오류다
 */
SW_TEST_CASE( TextureFormatSelectionTest, ColorSRGBPairMustBeSupported )
{
    SW_EXPECT_LOG( "TextureFormats.SRGBFormat" );
    TextureFormatSettings       settings = TextureFormatSelectionTestUtil::makeSettings();
    vector<TextureFormatFamily> listFamily;
    SW_REQUIRE_TRUE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Web", listFamily ) );

    test::FakeRHIDevice device;
    device._listUnsupportedFormat      = { RHIFormat::BC7_UNORM_SRGB };
    const TextureFormatFamily* pFamily = TextureFormatFamilyTestAccess::selectFamily( listFamily, device );
    SW_REQUIRE_TRUE( pFamily != nullptr );
    SW_EXPECT_EQUAL( string( ".astc" ), pFamily->_suffix );

    device._listUnsupportedFormat.push_back( RHIFormat::ASTC_4x4_UNORM_SRGB );
    SW_EXPECT_TRUE( TextureFormatFamilyTestAccess::selectFamily( listFamily, device ) == nullptr );

    settings._mapFamily["ASTC"]._color = "ASTC_4x4_UNORM_SRGB";
    SW_EXPECT_FALSE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Web", listFamily ) );
}

/**
 * @brief [TextureFormatSelectionTest] 실행은 빌드 플랫폼을 적은 대상 하나를 고르고, 없거나 둘이면 오류다(데스크톱으로 대신 고르지 않는다)
 */
SW_TEST_CASE( TextureFormatSelectionTest, PlatformPicksExactlyOneTarget )
{
    SW_EXPECT_LOG( "TextureFormats.PlatformTarget" );
    TextureFormatSettings settings = TextureFormatSelectionTestUtil::makeSettings();
    SW_EXPECT_EQUAL( string( "Web" ), TextureFormatFamilyTestAccess::findPlatformTarget( settings, "Web" ) );
    SW_EXPECT_EQUAL( string( "Web" ), TextureFormatFamilyTestAccess::findPlatformTarget( settings, "web" ) ); // `--cook-platform` 은 소문자다
    SW_EXPECT_TRUE( TextureFormatFamilyTestAccess::findPlatformTarget( settings, "Android" ).empty() );

    TextureFormatTargetSettings& other = settings._mapTarget["Other"];
    other._listPlatform                = { "Web" };
    other._listFamily                  = { "BC" };
    SW_EXPECT_TRUE( TextureFormatFamilyTestAccess::findPlatformTarget( settings, "Web" ).empty() );
}

/**
 * @brief [TextureFormatSelectionTest] 쿠킹은 모든 대상의 접미사 묶음을 겹치지 않게 한 번에 굽는다 — 임포트한 DDS 묶음(BC)은 빠진다
 */
SW_TEST_CASE( TextureFormatSelectionTest, CookFamiliesAreTheUnionOfSuffixedFamilies )
{
    TextureFormatSettings        settings = TextureFormatSelectionTestUtil::makeSettings();
    TextureFormatTargetSettings& mobile   = settings._mapTarget["Mobile"];
    mobile._listPlatform                  = { "Android" };
    mobile._listFamily                    = { "ASTC" };
    vector<TextureFormatFamily> listFamily;
    SW_REQUIRE_TRUE( TextureFormatFamilyTestAccess::tryResolveCookFamilies( settings, listFamily ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFamily.size() );
    SW_EXPECT_EQUAL( string( ".astc" ), listFamily[0]._suffix );
}

/**
 * @brief [TextureFormatSelectionTest] BC 를 적지 않은 대상의 팩은 원본 이름을 첫 묶음 변형으로 채우고 대상 밖 변형을 뺀다. BC 를 적는 대상(데스크톱 · 웹)의 팩은 그대로다
 */
SW_TEST_CASE( TextureFormatSelectionTest, PlatformPackKeepsOnlyTargetTextures )
{
    SW_EXPECT_LOG( "TextureFormats.PlatformTarget" );
    TextureFormatSettings settings = TextureFormatSelectionTestUtil::makeSettings();
    settings._mapFamily["ETC2"]    = settings._mapFamily["ASTC"];
    TextureFormatTargetSettings& android = settings._mapTarget["Android"];
    android._listPlatform                = { "Android" };
    android._listFamily                  = { "ASTC", "ETC2" };
    // a 는 두 변형이 다 있고, b 는 변형이 없고, c 는 ETC2 변형이 없다.
    const unordered_set<string> uniqueAssetID{ "t/a.dds", "t/a.astc.dds", "t/a.etc2.dds", "t/b.dds", "t/c.dds", "t/c.astc.dds", "t/d.mesh" };

    TexturePackPlan plan;
    SW_REQUIRE_TRUE( TextureFormatFamily::tryPlanPlatformPack( settings, "android", uniqueAssetID, {}, plan ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), plan._mapSlotSuffix.size() );
    SW_EXPECT_EQUAL( string( ".astc" ), plan._mapSlotSuffix["t/a.dds"] );
    SW_EXPECT_TRUE( plan._listDropped == vector<string>{ "t/a.astc.dds" } );

    SW_REQUIRE_TRUE( TextureFormatFamily::tryPlanPlatformPack( settings, "web", uniqueAssetID, {}, plan ) );
    SW_EXPECT_TRUE( plan._mapSlotSuffix.empty() && plan._listDropped.empty() );

    android._listFamily = { "ETC2" };
    SW_REQUIRE_TRUE( TextureFormatFamily::tryPlanPlatformPack( settings, "android", uniqueAssetID, {}, plan ) );
    SW_EXPECT_EQUAL( string( ".etc2" ), plan._mapSlotSuffix["t/a.dds"] );
    SW_EXPECT_TRUE( plan._listDropped == ( vector<string>{ "t/a.astc.dds", "t/a.etc2.dds", "t/c.astc.dds" } ) );

    SW_EXPECT_FALSE( TextureFormatFamily::tryPlanPlatformPack( settings, "console", uniqueAssetID, {}, plan ) );
}

/**
 * @brief [TextureFormatSelectionTest] 플랫폼 전용 파일이 덮은 원본은 변형으로 채우지 않고, 기본 파일에서 구운 변형은 BC 를 적는 대상에서도 뺀다. 변형을 덮는 전용 파일은 오류다
 */
SW_TEST_CASE( TextureFormatSelectionTest, PlatformFileReplacesItsVariants )
{
    SW_EXPECT_LOG( "TextureFormats.PlatformFileIsVariant" );
    TextureFormatSettings        settings = TextureFormatSelectionTestUtil::makeSettings();
    TextureFormatTargetSettings& android  = settings._mapTarget["Android"];
    android._listPlatform                 = { "Android" };
    android._listFamily                   = { "ASTC" };
    const unordered_set<string> uniqueAssetID{ "t/a.dds", "t/a.astc.dds", "t/b.dds", "t/b.astc.dds" };
    const unordered_set<string> uniquePlatformFile{ "t/a.dds", "t/d.mesh" };

    TexturePackPlan plan;
    SW_REQUIRE_TRUE( TextureFormatFamily::tryPlanPlatformPack( settings, "android", uniqueAssetID, uniquePlatformFile, plan ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), plan._mapSlotSuffix.size() );
    SW_EXPECT_EQUAL( string( ".astc" ), plan._mapSlotSuffix["t/b.dds"] );
    SW_EXPECT_TRUE( plan._listDropped == ( vector<string>{ "t/a.astc.dds", "t/b.astc.dds" } ) );

    SW_REQUIRE_TRUE( TextureFormatFamily::tryPlanPlatformPack( settings, "web", uniqueAssetID, uniquePlatformFile, plan ) );
    SW_EXPECT_TRUE( plan._mapSlotSuffix.empty() );
    SW_EXPECT_TRUE( plan._listDropped == vector<string>{ "t/a.astc.dds" } );

    SW_EXPECT_FALSE( TextureFormatFamily::tryPlanPlatformPack( settings, "android", uniqueAssetID, { "t/b.astc.dds" }, plan ) );
}

/**
 * @brief [TextureFormatSelectionTest] 표에 없는 대상 · 묶음 · 형식 이름은 조용히 넘어가지 않고 오류다(반쯤 푼 목록을 남기지 않는다)
 */
SW_TEST_CASE( TextureFormatSelectionTest, UnknownNamesAreErrors )
{
    SW_EXPECT_LOG( "TextureFormats.UnknownTarget" );
    SW_EXPECT_LOG( "TextureFormats.UnknownFamily" );
    SW_EXPECT_LOG( "TextureFormats.UnknownFormat" );
    vector<TextureFormatFamily> listFamily;

    TextureFormatSettings settings = TextureFormatSelectionTestUtil::makeSettings();
    SW_EXPECT_FALSE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Console", listFamily ) );

    settings._mapTarget["Web"]._listFamily = { "BC", "PVRTC" };
    SW_EXPECT_FALSE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Web", listFamily ) );
    SW_EXPECT_TRUE( listFamily.empty() );

    settings                         = TextureFormatSelectionTestUtil::makeSettings();
    settings._mapFamily["ASTC"]._hdr = "ASTC_HDR";
    SW_EXPECT_FALSE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Web", listFamily ) );
    SW_EXPECT_TRUE( listFamily.empty() );
}

/**
 * @brief [TextureFormatSelectionTest] 엔진 설정 파일의 묶음은 모두 코드의 접미사 표로 풀리고, 접미사가 있는 묶음은 곁 파일 규칙이 있다(없으면 쿠킹한 변형이 팩에 담기지 않는다).
 *        표에 없는 묶음 이름은 접미사를 짐작하지 않고 오류다
 */
SW_TEST_CASE( TextureFormatSelectionTest, CompanionsCoverEveryFamilySuffix )
{
    SW_EXPECT_LOG( "TextureFormats.NoVariantSuffix" );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Config/Engine/EngineConfig.json" ), text ).has_value() );
    EngineConfig config;
    SW_REQUIRE_TRUE( ConfigReader::readConfigJSON( config, text, "EngineConfig.json" ) );
    vector<TextureFormatFamily> listFamily;
    SW_REQUIRE_TRUE( TextureFormatFamilyTestAccess::tryResolveCookFamilies( config._textureFormats, listFamily ) );
    SW_REQUIRE_TRUE( listFamily.empty() == false );

    vector<string> listCompanion;
    AssetCompanionRule::appendCompanionPaths( "engine/textures/a.dds", listCompanion );
    for ( const TextureFormatFamily& family : listFamily )
    {
        const string&                           suffix  = family._suffix;
        const string                            variant = TextureFormatFamily::makeVariantPath( "engine/textures/a.dds", suffix );
        fixed_string<constant::buffer::kMax256> message;
        formatstring( message, "no AssetCompanionRule for the format suffix %#", suffix );
        SW_EXPECT_TRUE_MSG( VectorUtil::contains( listCompanion, variant ), message );
        // 변형 자신은 곁 파일이 없다(`a.astc.astc.dds` 를 찾지 않는다).
        vector<string> listNested;
        AssetCompanionRule::appendCompanionPaths( variant, listNested );
        SW_EXPECT_FALSE( VectorUtil::contains( listNested, TextureFormatFamily::makeVariantPath( variant, suffix ) ) );
    }
    SW_EXPECT_TRUE( TextureFormatFamily::makeVariantPath( "engine/textures/a.png", ".astc" ).empty() );

    TextureFormatSettings settings         = TextureFormatSelectionTestUtil::makeSettings();
    settings._mapFamily["PVRTC"]           = settings._mapFamily["ASTC"];
    settings._mapTarget["Web"]._listFamily = { "BC", "PVRTC" };
    SW_EXPECT_FALSE( TextureFormatFamilyTestAccess::tryResolveTarget( settings, "Web", listFamily ) );
}

/**
 * @brief [TextureFormatSelectionTest] 플랫폼 덮어쓰기가 대상 하나의 묶음만 바꾸고 다른 대상 · 묶음 표는 엔진 설정 파일 그대로 둔다. 옛 배열 꼴은 읽기에서 거절된다
 */
SW_TEST_CASE( TextureFormatSelectionTest, PlatformOverrideChangesOneTargetOnly )
{
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    string baseJSON;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ProcessRoots::get()._project.join( "Config/Engine/EngineConfig.json" ), baseJSON ).has_value() );
    string merged;
    SW_REQUIRE_TRUE( PlatformConfigOverride::apply( baseJSON, R"({ "_textureFormats": { "_mapTarget": { "Android": { "_listFamily": [ "ETC2" ] } } } })", "test override", merged ) );
    EngineConfig config;
    SW_REQUIRE_TRUE( ConfigReader::readConfigJSON( config, merged, "merged" ) );
    const TextureFormatSettings& settings = config._textureFormats;
    SW_REQUIRE_TRUE( settings._mapTarget.count( "Android" ) == 1 && settings._mapTarget.count( "Desktop" ) == 1 && settings._mapTarget.count( "Web" ) == 1 );
    SW_EXPECT_TRUE( settings._mapTarget.at( "Android" )._listFamily == vector<string>{ "ETC2" } );
    SW_EXPECT_TRUE( settings._mapTarget.at( "Android" )._listPlatform == vector<string>{ "Android" } ); // 대상 안의 다른 칸도 남는다
    SW_EXPECT_TRUE( settings._mapTarget.at( "Desktop" )._listFamily == vector<string>{ "BC" } );
    SW_EXPECT_EQUAL( size_t( 3 ), settings._mapFamily.size() );

    TextureFormatSettings oldForm;
    SW_EXPECT_FALSE( ConfigReader::readConfigJSON( oldForm, R"({ "_listTarget": [ { "_name": "Web", "_listPlatform": [ "Web" ], "_listFamily": [ "BC" ] } ] })", "old form" ) );
}

/**
 * @brief [TextureFormatSelectionTest] 쿠킹 변형 DDS(DX10 머리의 엔진 번호)를 로더가 읽고 `Texture2D` 가 그 RHIFormat 으로 받는다 — 밉 사슬 바이트 셈이 블록 크기 표와 맞는다
 */
SW_TEST_CASE( TextureFormatSelectionTest, CookedVariantDDSRoundTrips )
{
    constexpr uint32    kWidth  = 8;
    constexpr uint32    kHeight = 8;
    const vector<uint8> payload( size_t{ 4 + 1 + 1 + 1 } * 16, 0x5A ); // 8x8 · 4x4 · 2x2 · 1x1 = 블록 4 + 1 + 1 + 1
    const AbsolutePath  root = test::TestRunner::makeScratchPath( "TextureVariantDDS" );
    const AbsolutePath  path = root.join( "a.astc.dds" );
    const optional<uint32> dxgiFormat = DDSFormat::findDXGIFormatOf( RHIFormat::ASTC_4x4_UNORM );
    SW_REQUIRE_TRUE( dxgiFormat.has_value() );
    SW_REQUIRE_TRUE( ImageFileWriter::writeDDS( path, payload, kWidth, kHeight, 4, *dxgiFormat ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, bytes ).has_value() );

    DDSImageData image;
    SW_REQUIRE_TRUE( DDSLoader::loadFromMemory( bytes.data(), bytes.size(), image ) );
    SW_EXPECT_EQUAL( 4u, image._mipCount );
    SW_EXPECT_TRUE( image._bCompressed != SW_FALSE );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( image._dxgiFormat ) == RHIFormat::ASTC_4x4_UNORM );
    // 엔진이 정한 ETC2 · EAC 번호는 쿠킹한 파일에 남아 있다 — 값을 글자로 고정한다
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( 1001 ) == RHIFormat::ETC2_RGBA8_UNORM );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( 1002 ) == RHIFormat::EAC_R11_UNORM );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( 1003 ) == RHIFormat::EAC_RG11_UNORM );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [TextureFormatSelectionTest] 세 채널 실수 이미지는 텍셀마다 알파 1 을 붙여 네 채널로 펴고, 다른 형식은 펴지 않는다
 */
SW_TEST_CASE( TextureFormatSelectionTest, ExpandsThreeChannelFloatToFour )
{
    constexpr uint32 kDXGIR32G32B32 = 6;
    const float32    arrSource[]    = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    DDSImageData     image;
    image._width      = 2;
    image._height     = 1;
    image._dxgiFormat = kDXGIR32G32B32;
    image._bytes.resize( sizeof( arrSource ) );
    Memory::copy( image._bytes.data(), arrSource, sizeof( arrSource ) );

    DDSImageData expanded;
    SW_REQUIRE_TRUE( Texture2DTestAccess::expandToFourChannels( image, expanded ) );
    SW_EXPECT_TRUE( Texture2D::toRHIFormatFromDXGI( expanded._dxgiFormat ) == RHIFormat::R32G32B32A32_FLOAT );
    SW_REQUIRE_EQUAL( size_t{ 32 }, expanded._bytes.size() );
    float32 arrResult[8]{};
    Memory::copy( arrResult, expanded._bytes.data(), sizeof( arrResult ) );
    const float32 arrExpected[] = { 1.0f, 2.0f, 3.0f, 1.0f, 4.0f, 5.0f, 6.0f, 1.0f };
    for ( size_t index = 0; index < 8; ++index )
    {
        SW_EXPECT_EQUAL( arrExpected[index], arrResult[index] );
    }

    DDSImageData notFloat = image;
    notFloat._dxgiFormat  = DDSFormat::kDXGIFormatR8G8B8A8Unorm;
    SW_EXPECT_FALSE( Texture2DTestAccess::expandToFourChannels( notFloat, expanded ) );
}

SW_TEST_FILE_END()
