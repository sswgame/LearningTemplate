// ContentRulesTest — 콘텐츠 규칙의 선언 범위 · 연령 제한 · 지역 등급 상한(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Gameplay/ContentRule/ContentRuleDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestContentRules )

using namespace sw;

/** @brief [ContentRulesTest] 값은 선언 범위로 맞추고, 허용 나이가 제한 나이보다 낮은 제한이 모두 걸려 가장 낮은 상한이 남는다 */
SW_TEST_CASE( ContentRulesTest, AgeLimitsLowerTheValue )
{
    ContentRuleDef blood;
    blood._maxValue = 2;
    blood._listAgeLimit.resize( 2 );
    blood._listAgeLimit[0]._belowAge = 18;
    blood._listAgeLimit[0]._maxValue = 1;
    blood._listAgeLimit[1]._belowAge = 12;
    blood._listAgeLimit[1]._maxValue = 0;
    SW_EXPECT_EQUAL( 2, blood.limitValue( 9, 18 ) );
    SW_EXPECT_EQUAL( 1, blood.limitValue( 2, 15 ) );
    SW_EXPECT_EQUAL( 0, blood.limitValue( 2, 11 ) );
    SW_EXPECT_EQUAL( 0, blood.limitValue( -3, 18 ) );
}

/** @brief [ContentRulesTest] 허용 나이는 지역 등급 · 확인한 나이 · 보호자 상한 가운데 가장 작고, 모르는 지역은 가장 낮은 등급이다 */
SW_TEST_CASE( ContentRulesTest, AllowedAgeIsTheStrictest )
{
    vector<ContentRegionRating> listRating;
    listRating.resize( 2 );
    listRating[0]._region = hashed_string( "kr" );
    listRating[0]._age    = 15;
    listRating[1]._region = hashed_string( "us" );
    listRating[1]._age    = 17;
    constexpr int32 kNone = ContentRegionRating::kUnknownAge;

    SW_EXPECT_EQUAL( 17, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "us" ), kNone, kNone ) );
    SW_EXPECT_EQUAL( 15, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "jp" ), kNone, kNone ) );
    SW_EXPECT_EQUAL( 13, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "us" ), 13, kNone ) );
    SW_EXPECT_EQUAL( 12, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "us" ), 30, 12 ) );
    SW_EXPECT_EQUAL( MathUtil::kMaxInt32, ContentRegionRating::computeAllowedAge( {}, hashed_string( "kr" ), kNone, kNone ) );
}

SW_TEST_FILE_END()
