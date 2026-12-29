// ConfigText — 설정 JSON 글에서 섹션 · 점 경로 값만 떼어 내기와 그 거절(nogpu).
#include "pch.h"

#include "Engine/System/Config/Serialization/ConfigText.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestConfigText )

namespace
{
    constexpr const utf8* kConfigText = R"({ "_window": { "_width": 640 }, "_mapKit": { "account": { "_listSeed": [ { "_name": "a" } ] } }, "_title": "T" })";
}

/** @brief [ConfigTextTest] 섹션은 객체 하나이고, 점 경로는 안쪽의 객체 · 배열 · 스칼라를 글로 준다 */
SW_TEST_CASE( ConfigTextTest, ExtractsASectionAndANestedValue )
{
    const sw::expected<sw::string> section = sw::ConfigText::extractSection( kConfigText, "probe.json", "_window" );
    SW_REQUIRE_TRUE( section.has_value() );
    SW_EXPECT_EQUAL( sw::string( R"({"_width":640})" ), *section );

    const sw::expected<sw::string> list = sw::ConfigText::extractValue( kConfigText, "probe.json", "_mapKit.account._listSeed" );
    SW_REQUIRE_TRUE( list.has_value() );
    SW_EXPECT_EQUAL( sw::string( R"([{"_name":"a"}])" ), *list );

    const sw::expected<sw::string> scalar = sw::ConfigText::extractValue( kConfigText, "probe.json", "_window._width" );
    SW_REQUIRE_TRUE( scalar.has_value() );
    SW_EXPECT_EQUAL( sw::string( "640" ), *scalar );
}

/** @brief [ConfigTextTest] 끊긴 경로는 NotFound, 객체가 아닌 섹션 · JSON 이 아닌 글은 InvalidArgument 다 */
SW_TEST_CASE( ConfigTextTest, RefusesMissingAndMalformed )
{
    const sw::expected<sw::string> missing = sw::ConfigText::extractValue( kConfigText, "probe.json", "_mapKit.absent._listSeed" );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().type() == sw::Error::Type::NotFound );

    const sw::expected<sw::string> notObject = sw::ConfigText::extractSection( kConfigText, "probe.json", "_title" );
    SW_REQUIRE_FALSE( notObject.has_value() );
    SW_EXPECT_TRUE( notObject.error().type() == sw::Error::Type::InvalidArgument );

    const sw::expected<sw::string> notRoot = sw::ConfigText::extractSection( "[1]", "probe.json", "_title" );
    SW_REQUIRE_FALSE( notRoot.has_value() );
    SW_EXPECT_TRUE( notRoot.error().type() == sw::Error::Type::InvalidArgument );
}

SW_TEST_FILE_END()
