#include "pch.h"

#include "Engine/Data/Content/AssetGUID.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetGUID )

using namespace sw;

namespace
{
    constexpr string_view kSampleText = "0123456789abcdef0011223344556677";
} // namespace

SW_TEST_CASE( AssetGUIDTest, TextRoundTripsAndCreateGivesDistinctValues )
{
    const optional<AssetGUID> parsed = AssetGUID::tryParse( kSampleText );
    SW_REQUIRE_TRUE( parsed.has_value() );
    SW_EXPECT_EQUAL( string( kSampleText ), parsed->toString() );

    const AssetGUID first  = AssetGUID::create();
    const AssetGUID second = AssetGUID::create();
    SW_EXPECT_TRUE( first != second );
    const optional<AssetGUID> parsedAgain = AssetGUID::tryParse( first.toString() );
    SW_REQUIRE_TRUE( parsedAgain.has_value() );
    SW_EXPECT_TRUE( *parsedAgain == first );
    SW_EXPECT_EQUAL( first.computeHash(), parsedAgain->computeHash() );
}

/**
 * @brief [AssetGUIDTest] 이름 기반 GUID 는 같은 이름(대소문자 무관)이면 같고, 이름이 다르면 다르며, 글 표기로 왕복한다 — 임포트 결과의 정체성이다
 */
SW_TEST_CASE( AssetGUIDTest, FromNameIsDeterministicAndDistinct )
{
    const AssetGUID first = AssetGUID::fromName( "common/models/kaykit/knight/knight/knight.skeleton.xml" );
    SW_EXPECT_TRUE( first == AssetGUID::fromName( "common/models/kaykit/knight/knight/knight.skeleton.xml" ) );
    SW_EXPECT_TRUE( first == AssetGUID::fromName( "Common/Models/KayKit/Knight/Knight/Knight.skeleton.xml" ) );
    SW_EXPECT_TRUE( first != AssetGUID::fromName( "common/models/kaykit/knight/knight/knight.animset.xml" ) );
    SW_EXPECT_TRUE( first != AssetGUID::fromName( "common/models/kaykit/adventurers/rogue/rogue.skeleton.xml" ) );
    const optional<AssetGUID> parsed = AssetGUID::tryParse( first.toString() );
    SW_REQUIRE_TRUE( parsed.has_value() );
    SW_EXPECT_TRUE( *parsed == first );
}

/**
 * @brief [AssetGUIDTest] 이름공간 + 이름의 GUID(임포트 산출물)는 원본 GUID 와 산출물 이름만 본다 — 값은 파이썬 도구(`asset_guid.py` 의 자체 검사)와 같은 글이다
 */
SW_TEST_CASE( AssetGUIDTest, OutputIdentityComesFromSourceAndOutputName )
{
    const AssetGUID source = *AssetGUID::tryParse( "0123456789abcdef0011223344556677" );
    const AssetGUID mesh   = AssetGUID::fromName( source, ".mesh" );
    SW_EXPECT_TRUE( mesh == AssetGUID::fromName( source, ".MESH" ) );
    SW_EXPECT_TRUE( mesh != AssetGUID::fromName( source, "/materials/mi_eyes.material" ) );
    SW_EXPECT_TRUE( mesh != AssetGUID::fromName( AssetGUID::create(), ".mesh" ) );
    SW_EXPECT_TRUE( mesh == AssetGUID::fromName( "0123456789abcdef0011223344556677.mesh" ) );
    SW_EXPECT_EQUAL( string( "28016f06802dfbf1a257d90c3347b2fb" ), mesh.toString() );
    // 커밋한 `vrm_character_textures/14e2857fcdbad500.png.meta` 산출물 표의 줄이다. 식이 바뀌면 커밋한 표의 GUID 1674 줄과 어긋난다
    const AssetGUID committedSource = *AssetGUID::tryParse( "d9ed600a167bad934702f36c3592934b" );
    SW_EXPECT_EQUAL( string( "0aca38b81bc717fbf1700db82f217064" ), AssetGUID::fromName( committedSource, ".dds" ).toString() );
}

SW_TEST_CASE( AssetGUIDTest, RejectsOtherSpellingsAndTheZeroValue )
{
    SW_EXPECT_FALSE( AssetGUID::tryParse( "0123456789ABCDEF0011223344556677" ).has_value() );     // 대문자
    SW_EXPECT_FALSE( AssetGUID::tryParse( "01234567-89ab-cdef-0011-223344556677" ).has_value() ); // 하이픈
    SW_EXPECT_FALSE( AssetGUID::tryParse( "0123456789abcdef001122334455667" ).has_value() );      // 짧다
    SW_EXPECT_FALSE( AssetGUID::tryParse( "0123456789abcdef0011223344556677a" ).has_value() );    // 길다
    SW_EXPECT_FALSE( AssetGUID::tryParse( "0123456789abcdeg0011223344556677" ).has_value() );     // 16진 아님
    SW_EXPECT_FALSE( AssetGUID::tryParse( "00000000000000000000000000000000" ).has_value() );     // 빈 값
    SW_EXPECT_FALSE( AssetGUID::tryParse( "" ).has_value() );
}

/**
 * @brief [AssetGUIDTest] 와이어의 두 반쪽에서 같은 정체성으로 돌아오고, 모두 0 인 값은 받지 않는다(합성 대조 메시지 `NetAssetDigestBody`)
 */
SW_TEST_CASE( AssetGUIDTest, WireHalvesRoundTripAndRejectTheZeroValue )
{
    const AssetGUID           guid = *AssetGUID::tryParse( kSampleText );
    const optional<AssetGUID> back = AssetGUID::tryFromGUID( sw::GUID{ guid.getGUID().getHigh(), guid.getGUID().getLow() } ); // 전역 이름공간의 Windows `GUID` 와 갈린다
    SW_REQUIRE_TRUE( back.has_value() );
    SW_EXPECT_TRUE( *back == guid );
    SW_EXPECT_FALSE( AssetGUID::tryFromGUID( sw::GUID{ 0, 0 } ).has_value() );
}

SW_TEST_FILE_END()
