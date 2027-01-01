#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIFormatInfo )

using namespace sw;

/**
 * @brief [RHIFormatInfoTest] 쿠킹 변형 형식(ASTC · ETC2 계열)은 모두 DDS 번호가 있고 그 번호가 같은 형식으로 돌아온다
 * @details 변이: 형식 목록의 변형 DDS 번호를 0 으로 둔다.
 */
SW_TEST_CASE( RHIFormatInfoTest, EveryMobileFormatHasItsOwnDDSNumber )
{
    for ( const RHIFormat format : EnumRange<RHIFormat>{} )
    {
        const RHIBlockCompression compression = RHIFormatInfo::getCompression( format );
        if ( compression != RHIBlockCompression::ASTC && compression != RHIBlockCompression::ETC2 )
            continue;
        const optional<uint32> number = DDSFormat::findDXGIFormatOf( format );
        SW_REQUIRE_TRUE( number.has_value() );
        const DDSFormatRow* pRow = DDSFormat::findRow( *number );
        SW_REQUIRE_TRUE( pRow != nullptr );
        SW_EXPECT_TRUE( pRow->_format == format );
    }
}

/** @brief [RHIFormatInfoTest] 표가 예전 손 표(블록 · 렌더 가능 · 깊이 · 실수)와 같은 답을 냅니다. */
SW_TEST_CASE( RHIFormatInfoTest, RowsAnswerTheFormatFacts )
{
    SW_EXPECT_EQUAL( 8u, RHIFormatInfo::getBlockInfo( RHIFormat::R16G16B16A16_FLOAT )._blockBytes );
    SW_EXPECT_EQUAL( 12u, RHIFormatInfo::getBytesPerPixel( RHIFormat::R32G32B32_FLOAT ) );
    SW_EXPECT_EQUAL( 4u, RHIFormatInfo::getBlockInfo( RHIFormat::EAC_R11_UNORM )._blockWidth );
    SW_EXPECT_EQUAL( 0u, RHIFormatInfo::getBytesPerPixel( RHIFormat::BC7_UNORM ) );
    SW_EXPECT_EQUAL( 0u, RHIFormatInfo::getBytesPerPixel( RHIFormat::D24_UNORM_S8_UINT ) );

    SW_EXPECT_TRUE( RHIFormatInfo::isRenderable( RHIFormat::R16G16_SNORM ) );
    SW_EXPECT_FALSE( RHIFormatInfo::isRenderable( RHIFormat::R32G32B32_FLOAT ) );
    SW_EXPECT_TRUE( RHIFormatInfo::isDepth( RHIFormat::D24_UNORM_S8_UINT ) );
    SW_EXPECT_FALSE( RHIFormatInfo::isDepth( RHIFormat::R32_FLOAT ) );
    SW_EXPECT_TRUE( RHIFormatInfo::isFloatTexel( RHIFormat::R32G32_FLOAT ) );
    SW_EXPECT_FALSE( RHIFormatInfo::isFloatTexel( RHIFormat::BC6H_UF16 ) );

    SW_EXPECT_EQUAL( 6u, RHIFormatInfo::getBlockInfo( RHIFormat::ASTC_6x6_UNORM )._blockWidth );
    SW_EXPECT_TRUE( RHIFormatInfo::getCompression( RHIFormat::ASTC_6x6_UNORM ) == RHIBlockCompression::ASTC );
    SW_EXPECT_TRUE( RHIFormatInfo::getCompression( RHIFormat::EAC_RG11_UNORM ) == RHIBlockCompression::ETC2 );
    SW_EXPECT_TRUE( RHIFormatInfo::getCompression( RHIFormat::BC7_UNORM_SRGB ) == RHIBlockCompression::BC );
    SW_EXPECT_TRUE( RHIFormatInfo::getCompression( RHIFormat::R8_UNORM ) == RHIBlockCompression::Raw );
}

/** @brief [RHIFormatInfoTest] sRGB 짝은 서로를 가리키고 블록이 같으며, 짝이 없는 형식은 sRGB 로 바꾸지 못합니다. sRGB 형식은 첨부로 만들지 않습니다. */
SW_TEST_CASE( RHIFormatInfoTest, ColorSpacePairsRoundTrip )
{
    const RHIFormat arrLinear[] = { RHIFormat::R8G8B8A8_UNORM, RHIFormat::B8G8R8A8_UNORM, RHIFormat::BC1_UNORM, RHIFormat::BC2_UNORM, RHIFormat::BC3_UNORM, RHIFormat::BC7_UNORM, RHIFormat::ASTC_4x4_UNORM, RHIFormat::ASTC_6x6_UNORM, RHIFormat::ETC2_RGBA8_UNORM };
    for ( const RHIFormat linear : arrLinear )
    {
        const optional<RHIFormat> srgb = RHIFormatInfo::toSRGB( linear );
        SW_REQUIRE_TRUE( srgb.has_value() );
        SW_EXPECT_TRUE( RHIFormatInfo::isSRGB( *srgb ) );
        SW_EXPECT_FALSE( RHIFormatInfo::isSRGB( linear ) );
        SW_EXPECT_TRUE( RHIFormatInfo::toLinear( *srgb ) == linear );
        SW_EXPECT_TRUE( RHIFormatInfo::toLinear( linear ) == linear );
        SW_EXPECT_TRUE( *RHIFormatInfo::toSRGB( *srgb ) == *srgb );
        SW_EXPECT_EQUAL( RHIFormatInfo::getBlockInfo( linear )._blockBytes, RHIFormatInfo::getBlockInfo( *srgb )._blockBytes );
        SW_EXPECT_FALSE( RHIFormatInfo::isRenderable( *srgb ) );
    }
    const RHIFormat arrNoPair[] = { RHIFormat::BC4_UNORM, RHIFormat::BC5_UNORM, RHIFormat::BC6H_UF16, RHIFormat::R8_UNORM, RHIFormat::EAC_R11_UNORM, RHIFormat::R16G16B16A16_FLOAT, RHIFormat::D24_UNORM_S8_UINT, RHIFormat::Unknown };
    for ( const RHIFormat format : arrNoPair )
    {
        SW_EXPECT_FALSE( RHIFormatInfo::toSRGB( format ).has_value() );
        SW_EXPECT_TRUE( RHIFormatInfo::toLinear( format ) == format );
    }
}

/**
 * @brief [RHIFormatInfoTest] 형식의 번호는 그대로입니다(`RHIFormat` 은 기존 번호를 바꾸지 않는다).
 * @details 변이: 형식 목록(`SW_RHI_FORMAT_LIST`)의 가운데에 줄을 끼우면 그 뒤 형식의 번호가 하나씩 밀린다.
 */
SW_TEST_CASE( RHIFormatInfoTest, ListKeepsTheFormatNumbers )
{
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( RHIFormat::R8G8B8A8_UNORM ) );
    SW_EXPECT_EQUAL( 7u, static_cast<uint32>( RHIFormat::Unknown ) );
    SW_EXPECT_EQUAL( 16u, static_cast<uint32>( RHIFormat::R16G16_SNORM ) );
    SW_EXPECT_EQUAL( 23u, static_cast<uint32>( RHIFormat::R10G10B10A2_UNORM ) );
    SW_EXPECT_EQUAL( 31u, static_cast<uint32>( RHIFormat::ETC2_RGBA8_UNORM_SRGB ) );
    SW_EXPECT_EQUAL( 33u, static_cast<uint32>( RHIFormat::ASTC_6x6_UNORM_SRGB ) );
    SW_EXPECT_EQUAL( 34u, static_cast<uint32>( RHIFormat::R11G11B10_FLOAT ) );
}

namespace
{
    /** @brief sRGB 검사를 보는 작은 백엔드 표의 줄입니다. */
    struct SRGBNativeRow
    {
        uint32 _native;
    };
    /** @brief 형식마다 다른 값(200 + 번호)이고 ASTC 는 짝 둘 다 없다(0). @p bReuseLinear 이면 BC7 sRGB 줄이 선형 값을 다시 쓰고, @p bDropSRGB 이면 ETC2 sRGB 줄만 없다. */
    constexpr EnumArray<RHIFormat, SRGBNativeRow> makeSRGBNativeTable( bool bReuseLinear, bool bDropSRGB )
    {
        EnumArray<RHIFormat, SRGBNativeRow> table;
        for ( const RHIFormat format : EnumRange<RHIFormat>{} )
        {
            table[format]._native = 200u + static_cast<uint32>( format );
        }
        table[RHIFormat::ASTC_4x4_UNORM]._native      = 0u;
        table[RHIFormat::ASTC_4x4_UNORM_SRGB]._native = 0u;
        if ( bReuseLinear )
            table[RHIFormat::BC7_UNORM_SRGB]._native = table[RHIFormat::BC7_UNORM]._native;
        if ( bDropSRGB )
            table[RHIFormat::ETC2_RGBA8_UNORM_SRGB]._native = 0u;
        return table;
    }

    /** @brief 역매핑을 보는 작은 백엔드 표입니다. */
    struct NativeFormatRow
    {
        uint32 _native;
    };

    /** @brief 형식마다 다른 값(100 + 번호)을 두고 R8G8B8A8 은 37, B8G8R8A8 은 44, Unknown 은 0 인 표입니다. */
    constexpr EnumArray<RHIFormat, NativeFormatRow> makeNativeTable()
    {
        EnumArray<RHIFormat, NativeFormatRow> table;
        for ( const RHIFormat format : EnumRange<RHIFormat>{} )
        {
            table[format]._native = 100u + static_cast<uint32>( format );
        }
        table[RHIFormat::Unknown]._native        = 0u;
        table[RHIFormat::R8G8B8A8_UNORM]._native = 37u;
        table[RHIFormat::B8G8R8A8_UNORM]._native = 44u;
        return table;
    }
    constexpr EnumArray<RHIFormat, NativeFormatRow> kArrNativeRow = makeNativeTable();
} // namespace

/** @brief [RHIFormatInfoTest] 백엔드 표 검사는 sRGB 줄이 선형 값을 다시 쓰거나 빠진 표를 거절하고, 둘 다 없는 형식은 받습니다(DX 의 ASTC 자리). */
SW_TEST_CASE( RHIFormatInfoTest, BackendSRGBRowsMustDifferFromLinear )
{
    static_assert( RHIFormatInfo::isEverySRGBRowDistinct( makeSRGBNativeTable( false, false ), &SRGBNativeRow::_native, 0u ), "distinct table" );
    static_assert( RHIFormatInfo::isEverySRGBRowDistinct( makeSRGBNativeTable( true, false ), &SRGBNativeRow::_native, 0u ) == false, "reused linear value" );
    static_assert( RHIFormatInfo::isEverySRGBRowDistinct( makeSRGBNativeTable( false, true ), &SRGBNativeRow::_native, 0u ) == false, "missing sRGB value" );
    SW_EXPECT_TRUE( RHIFormatInfo::isEverySRGBRowDistinct( makeSRGBNativeTable( false, false ), &SRGBNativeRow::_native, 0u ) );
}

/** @brief [RHIFormatInfoTest] 범위 밖 값은 Unknown 행이고, 첨부도 업로드도 될 수 없습니다. */
SW_TEST_CASE( RHIFormatInfoTest, OutOfRangeReadsTheUnknownRow )
{
    const RHIFormat outOfRange = RHIFormat::Count;
    SW_EXPECT_TRUE( &RHIFormatInfoTable::find( outOfRange ) == &RHIFormatInfoTable::kArrRow[RHIFormat::Unknown] );
    SW_EXPECT_FALSE( RHIFormatInfo::isRenderable( outOfRange ) );
    SW_EXPECT_EQUAL( 0u, RHIFormatInfo::getBlockInfo( outOfRange )._blockBytes );
}

/** @brief [RHIFormatInfoTest] 첨부가 되는 형식은 압축이 아니고, 깊이는 첨부가 되며 CPU 바이트를 말하지 않습니다(읽기 배치는 kRHIDepthReadbackFormat 이 말한다). */
SW_TEST_CASE( RHIFormatInfoTest, EveryRowKeepsTheColumnsConsistent )
{
    for ( const RHIFormatInfo& row : RHIFormatInfoTable::kArrRow )
    {
        const bool bCompressed = row._block._blockWidth > 1;
        SW_EXPECT_FALSE( row._bRenderable != 0 && bCompressed );
        SW_EXPECT_FALSE( row._bFloatTexel != 0 && bCompressed );
        if ( row._bDepth != 0 )
        {
            SW_EXPECT_TRUE( row._bRenderable != 0 );
            SW_EXPECT_EQUAL( 0u, row._block._blockBytes );
        }
    }
}

/** @brief [RHIFormatInfoTest] 선호 형식이 없는 표면은 표면이 준 형식을 그대로 고르고 보고합니다. 고를 것이 없으면 실패입니다(예전엔 RGBA8 이라고 보고했다). */
SW_TEST_CASE( RHIFormatInfoTest, SwapChainPickReportsTheAdoptedFormat )
{
    const RHIFormat           arrHDROnly[] = { RHIFormat::R16G16B16A16_FLOAT };
    const optional<RHIFormat> hdr          = RHIFormatInfo::pickSwapChainFormat( RHIFormat::R8G8B8A8_UNORM, span<const RHIFormat>{ arrHDROnly } );
    SW_REQUIRE_TRUE( hdr.has_value() );
    SW_EXPECT_TRUE( *hdr == RHIFormat::R16G16B16A16_FLOAT );

    const RHIFormat           arrBoth[] = { RHIFormat::R8G8B8A8_UNORM, RHIFormat::B8G8R8A8_UNORM };
    const optional<RHIFormat> bgra      = RHIFormatInfo::pickSwapChainFormat( RHIFormat::R16G16B16A16_FLOAT, span<const RHIFormat>{ arrBoth } );
    SW_REQUIRE_TRUE( bgra.has_value() );
    SW_EXPECT_TRUE( *bgra == RHIFormat::B8G8R8A8_UNORM );

    const RHIFormat arrDepthOnly[] = { RHIFormat::D24_UNORM_S8_UINT };
    SW_EXPECT_FALSE( RHIFormatInfo::pickSwapChainFormat( RHIFormat::R8G8B8A8_UNORM, span<const RHIFormat>{ arrDepthOnly } ).has_value() );
    SW_EXPECT_FALSE( RHIFormatInfo::pickSwapChainFormat( RHIFormat::R8G8B8A8_UNORM, span<const RHIFormat>{} ).has_value() );
}

/** @brief [RHIFormatInfoTest] 백엔드 표의 역매핑은 정방향 표 하나로 찾고, 없는 값과 Unknown 행은 찾지 못합니다. */
SW_TEST_CASE( RHIFormatInfoTest, NativeReverseLookupUsesTheForwardTable )
{
    const optional<RHIFormat> bgra = RHIFormatInfo::findOfNative( kArrNativeRow, &NativeFormatRow::_native, 44u );
    SW_REQUIRE_TRUE( bgra.has_value() );
    SW_EXPECT_TRUE( *bgra == RHIFormat::B8G8R8A8_UNORM );
    SW_EXPECT_FALSE( RHIFormatInfo::findOfNative( kArrNativeRow, &NativeFormatRow::_native, 99u ).has_value() );
    SW_EXPECT_FALSE( RHIFormatInfo::findOfNative( kArrNativeRow, &NativeFormatRow::_native, 0u ).has_value() );
}

SW_TEST_FILE_END()
