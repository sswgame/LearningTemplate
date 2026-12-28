// HarborMissionRulesTest — 항구 심부름꾼의 심부름 받기 · 심부름 셋(배달 · 미행 · 도주) 판정 · 벌금(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Base/Duration.h"

#include "Game/Samples/Hub/HarborRunner/HarborMissionRules.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHarborMissionRules )

using namespace sw;

namespace
{
    /** @brief 테스트가 쓰는 규칙 값입니다(씬 데이터와 무관하게 여기서 정한다). */
    HarborMissionRules makeRules()
    {
        HarborMissionRules rules;
        rules._reachRadius    = 5.0f;
        rules._acceptRadius   = 1.5f;
        rules._detectDistance  = 4.0f;
        rules._loseDistance   = 20.0f;
        rules._detectGrace     = Duration::fromSeconds( 1 );
        rules._loseGrace      = Duration::fromSeconds( 3 );
        rules._arrestDistance = 1.5f;
        return rules;
    }
} // namespace

SW_TEST_CASE( HarborMissionRulesTest, DeliveryCountsOnlyInsideTheSpotAndBehindTheWheel )
{
    const HarborMissionRules rules = makeRules();
    // 배달(Drive): 반경 안이어도 걸어서 닿은 것은 세지 않는다 — 짐은 차에 실려 있다.
    SW_EXPECT_TRUE( rules.evaluateArrival( 5.0f, true, true ) == HarborMissionResult::Done );
    SW_EXPECT_TRUE( rules.evaluateArrival( 5.1f, true, true ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateArrival( 1.0f, false, true ) == HarborMissionResult::Ongoing );
    // 걸어서 닿기(Reach): 타고 있든 아니든 반경만 본다.
    SW_EXPECT_TRUE( rules.evaluateArrival( 1.0f, false, false ) == HarborMissionResult::Done );
    SW_EXPECT_TRUE( rules.evaluateArrival( 1.0f, true, false ) == HarborMissionResult::Done );
    SW_EXPECT_TRUE( rules.evaluateArrival( 9.0f, false, false ) == HarborMissionResult::Ongoing );
}

SW_TEST_CASE( HarborMissionRulesTest, TailSucceedsWhenTheTargetArrivesWhileInSight )
{
    const HarborMissionRules rules = makeRules();
    HarborTailTimer         timer;
    SW_EXPECT_TRUE( rules.evaluateTail( timer, 10.0f, false, GameSeconds{ 0.5f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_EQUAL( 0.0f, timer._tooCloseTime );
    SW_EXPECT_EQUAL( 0.0f, timer._tooFarTime );
    SW_EXPECT_TRUE( rules.evaluateTail( timer, 10.0f, true, GameSeconds{ 0.5f } ) == HarborMissionResult::Done );
    // 대상이 닿았어도 놓칠 거리 밖이면 아직이다 — 유예 안에 따라붙으면 이룬다.
    SW_EXPECT_TRUE( rules.evaluateTail( timer, 25.0f, true, GameSeconds{ 1.0f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateTail( timer, 19.0f, true, GameSeconds{ 1.0f } ) == HarborMissionResult::Done );
}

SW_TEST_CASE( HarborMissionRulesTest, TailFailsWhenSpookedOrLostPastTheGrace )
{
    const HarborMissionRules rules = makeRules();
    // 들킴: 4 m 안에 1 초 넘게 머문다.
    HarborTailTimer detected;
    SW_EXPECT_TRUE( rules.evaluateTail( detected, 3.0f, false, GameSeconds{ 0.6f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateTail( detected, 3.0f, false, GameSeconds{ 0.6f } ) == HarborMissionResult::Failed );
    // 놓침: 20 m 밖에 3 초 넘게 머문다.
    HarborTailTimer lost;
    SW_EXPECT_TRUE( rules.evaluateTail( lost, 30.0f, false, GameSeconds{ 2.0f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateTail( lost, 30.0f, false, GameSeconds{ 1.5f } ) == HarborMissionResult::Failed );
    // 띠 안으로 돌아오면 시간은 처음부터다 — 잠깐씩 벗어난 것은 쌓이지 않는다.
    HarborTailTimer recovered;
    SW_EXPECT_TRUE( rules.evaluateTail( recovered, 3.0f, false, GameSeconds{ 0.8f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateTail( recovered, 6.0f, false, GameSeconds{ 0.1f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_EQUAL( 0.0f, recovered._tooCloseTime );
    SW_EXPECT_TRUE( rules.evaluateTail( recovered, 3.0f, false, GameSeconds{ 0.8f } ) == HarborMissionResult::Ongoing );
    // 대상이 닿은 걸음이라도 들킨 채면 실패가 먼저다.
    SW_EXPECT_TRUE( rules.evaluateTail( recovered, 3.0f, true, GameSeconds{ 0.8f } ) == HarborMissionResult::Failed );
}

SW_TEST_CASE( HarborMissionRulesTest, EscapeEndsWhenTheWantedLevelClearsAndFailsOnArrest )
{
    const HarborMissionRules rules = makeRules();
    // 수배 중: 보안관이 없거나 멀면 쫓기는 중이고, 체포 거리 안이면 붙잡힌다.
    SW_EXPECT_TRUE( rules.evaluateEscape( 2, nullopt ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateEscape( 2, optional<float32>{ 8.0f } ) == HarborMissionResult::Ongoing );
    SW_EXPECT_TRUE( rules.evaluateEscape( 1, optional<float32>{ 1.5f } ) == HarborMissionResult::Failed );
    // 수배가 풀렸으면 곁에 보안관이 있어도 끝난 것이다(쫓을 까닭이 없다).
    SW_EXPECT_TRUE( rules.evaluateEscape( 0, optional<float32>{ 0.5f } ) == HarborMissionResult::Done );
    SW_EXPECT_TRUE( rules.evaluateEscape( 0, nullopt ) == HarborMissionResult::Done );
}

SW_TEST_CASE( HarborMissionRulesTest, ErrandIsTakenOnFootInsideTheMarker )
{
    const HarborMissionRules rules = makeRules();
    SW_EXPECT_TRUE( rules.canAccept( 1.5f, false ) );
    SW_EXPECT_FALSE( rules.canAccept( 1.6f, false ) );
    // 차로 표식을 지나가는 것은 받는 것이 아니다.
    SW_EXPECT_FALSE( rules.canAccept( 0.0f, true ) );
}

SW_TEST_CASE( HarborMissionRulesTest, FineNeverTakesMoreThanTheRunnerHas )
{
    SW_EXPECT_EQUAL( int64{ 40 }, HarborMissionRules::computeFine( 40, 200 ) );
    SW_EXPECT_EQUAL( int64{ 15 }, HarborMissionRules::computeFine( 40, 15 ) );
    SW_EXPECT_EQUAL( int64{ 0 }, HarborMissionRules::computeFine( 40, 0 ) );
    SW_EXPECT_EQUAL( int64{ 0 }, HarborMissionRules::computeFine( 0, 200 ) );
}

SW_TEST_FILE_END()
