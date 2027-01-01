// ClosestName — 모르는 이름의 오류 글에 붙이는 비슷한 이름(편집 거리 · 한도 · 동률).
#include "pch.h"

#include "Core/String/ClosestName.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestClosestName )

using namespace sw;

/** @brief [ClosestNameTest] 빠진 글자 · 이웃 뒤바꾸기 · 대소문자만 다른 이름은 그 후보를 고른다 */
SW_TEST_CASE( ClosestNameTest, SuggestsTypos )
{
    const vector<string> listCandidate = { "hasKey", "bossDefeated", "metLinus" };
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "hasKe", listCandidate ) == " - 비슷한 이름: 'hasKey'" );
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "metLinsu", listCandidate ) == " - 비슷한 이름: 'metLinus'" );
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "BossDefeated", listCandidate ) == " - 비슷한 이름: 'bossDefeated'" );
}

/** @brief [ClosestNameTest] 먼 이름 · 빈 이름 · 모든 글자가 다른 한 글자 이름은 아무것도 붙이지 않는다 */
SW_TEST_CASE( ClosestNameTest, KeepsSilentForUnrelatedNames )
{
    const vector<string> listCandidate = { "hasKey", "b" };
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "treasure", listCandidate ).empty() );
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "", listCandidate ).empty() );
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "a", listCandidate ).empty() );
}

/** @brief [ClosestNameTest] 거리가 같으면 후보를 넣는 차례와 무관하게 바이트 차례가 앞선 이름이다 */
SW_TEST_CASE( ClosestNameTest, TieDoesNotDependOnOrder )
{
    const vector<string> listForward  = { "doorA", "doorB" };
    const vector<string> listBackward = { "doorB", "doorA" };
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "doorC", listForward ) == " - 비슷한 이름: 'doorA'" );
    SW_EXPECT_TRUE( ClosestName::makeHintFrom( "doorC", listBackward ) == " - 비슷한 이름: 'doorA'" );
}

SW_TEST_FILE_END()
