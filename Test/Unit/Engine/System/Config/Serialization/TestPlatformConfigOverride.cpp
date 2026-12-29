// 렌더 품질 단계 표(`RenderQualityOverride`)의 이름 읽기와 단계 고르기.
#include "pch.h"

#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPlatformConfigOverride )

using namespace sw;

namespace
{
    /** @struct RenderQualityOverrideTestAccess @brief `RenderQualityOverride` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderQualityOverrideTestAccess
    {
        static constexpr const utf8* kTryMakeOverrideJSON = "tryMakeOverrideJSON";

        static bool tryMakeOverrideJSON( string_view tiersJSON, string_view tierName, const utf8* pLabel, string& outOverrideJSON ) { return test::ReflectedMethod<bool( string_view, string_view, const utf8*, string& )>::callStatic<RenderQualityOverride>( kTryMakeOverrideJSON, tiersJSON, tierName, pLabel, outOverrideJSON ); }
    };
} // namespace

/** @brief [RenderQualityOverrideTest] 단계 이름은 표에 적은 순서로 나오고, 그 이름마다 덮어쓰기 글이 만들어진다. 표가 객체가 아니면 오류다 */
SW_TEST_CASE( RenderQualityOverrideTest, TierNamesComeFromTheTable )
{
    constexpr string_view          kTiers       = R"({ "Low": { "_shadow": 1 }, "High": { "_shadow": 4 } })";
    const optional<vector<string>> listTierName = RenderQualityOverride::readTierNames( kTiers, "tiers" );
    SW_REQUIRE_TRUE( listTierName.has_value() );
    SW_EXPECT_TRUE( *listTierName == ( vector<string>{ "Low", "High" } ) );
    for ( const string& tierName : *listTierName )
    {
        string overrideJSON;
        SW_EXPECT_TRUE( RenderQualityOverrideTestAccess::tryMakeOverrideJSON( kTiers, tierName, "tiers", overrideJSON ) );
        SW_EXPECT_FALSE( overrideJSON.empty() );
    }

    SW_EXPECT_LOG( "Config.RenderQualityNotObject" );
    SW_EXPECT_FALSE( RenderQualityOverride::readTierNames( "[ 1 ]", "tiers" ).has_value() );
}

SW_TEST_FILE_END()
