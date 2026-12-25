#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBond )

using namespace sw;

// BondTest — 관계 규칙: 활동의 하루 · 주 횟수, 취향, 하루 상한, 방치 감소.

namespace
{
    constexpr const utf8* kBondXML = R"(<ReputationCatalog>
  <Faction id="friend" min="0" max="100" start="20" decay="5" idleOnly="true" dailyCap="25">
    <Activity id="talk" points="4" perDay="2"/>
    <Activity id="gift" points="10" perDay="1" perWeek="2"/>
    <Taste item="cake" points="18"/>
    <Taste item="mud" points="-12"/>
  </Faction>
  <Faction id="party" min="0" max="1000" birthday="3" birthdayScale="8" yearDays="10">
    <Activity id="gift" points="10" firstBonus="7"/>
  </Faction>
</ReputationCatalog>)";

    const hashed_string kFriend{ "friend" };
    const hashed_string kTalk{ "talk" };
    const hashed_string kGift{ "gift" };
} // namespace

/** @brief [BondTest] 활동은 하루 · 주 횟수까지만 되고, 없는 세력 · 활동은 거절한다. 거절은 값을 바꾸지 않는다. */
SW_TEST_CASE( BondTest, ActivityLimitsPerDayAndWeek )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBondXML, "BondTest" ) );
    ReputationState state{ catalog };

    SW_EXPECT_TRUE( state.perform( "stranger", kTalk, 0 ) == BondResult::UnknownActivity );
    SW_EXPECT_TRUE( state.perform( kFriend, "dance", 0 ) == BondResult::UnknownActivity );
    SW_EXPECT_TRUE( state.perform( kFriend, kTalk, 0 ) == BondResult::Ok );
    SW_EXPECT_TRUE( state.perform( kFriend, kTalk, 0 ) == BondResult::Ok );
    SW_EXPECT_TRUE( state.perform( kFriend, kTalk, 0 ) == BondResult::DailyLimit );
    SW_EXPECT_EQUAL( 28, state.getValue( kFriend ) );

    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 1 ) == BondResult::Ok );
    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 2 ) == BondResult::Ok );
    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 3 ) == BondResult::WeeklyLimit );
    SW_EXPECT_TRUE( state.perform( kFriend, kGift, BondRules::kDaysPerWeek ) == BondResult::Ok ); // 다음 주
    SW_EXPECT_EQUAL( 58, state.getValue( kFriend ) );
}

/** @brief [BondTest] 코드가 부르는 활동이 세력 데이터에 없으면 오류로 알린다. 카탈로그 없이 연 평판은 활동을 세지 않아 알리지 않는다. */
SW_TEST_CASE( BondTest, RequiredActivityMissingFromTheDataIsAnError )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBondXML, "BondTest" ) );
    ReputationState state{ catalog };
    SW_EXPECT_TRUE( state.performRequired( kFriend, BondRules::kTalkActivity, 0 ) == BondResult::Ok );
    {
        SW_EXPECT_LOG( "Reputation.ActivityMissing" );
        SW_EXPECT_TRUE( state.performRequired( kFriend, BondRules::kPetActivity, 0 ) == BondResult::UnknownActivity );
    }
    // 판을 시작할 때 묻는 검사는 하나라도 없으면 거절한다
    SW_EXPECT_TRUE( state.hasRequiredActivities( kFriend, { BondRules::kTalkActivity, BondRules::kGiftActivity } ) );
    {
        SW_EXPECT_LOG( "Reputation.ActivityMissing" );
        SW_EXPECT_FALSE( state.hasRequiredActivities( kFriend, { BondRules::kTalkActivity, BondRules::kPetActivity } ) );
    }
    ReputationState open{ ReputationCatalog::getEmpty() };
    SW_EXPECT_TRUE( open.performRequired( kFriend, BondRules::kTalkActivity, 0 ) == BondResult::UnknownActivity );
}

/** @brief [BondTest] 취향은 활동 점수 대신이고(싫어하면 깎는다), 하루 상한은 오르는 양만 자른다. */
SW_TEST_CASE( BondTest, TasteAndDailyCap )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBondXML, "BondTest" ) );
    ReputationState state{ catalog };

    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 0, "mud" ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 8, state.getValue( kFriend ) );
    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 1, "cake" ) == BondResult::Ok );
    SW_EXPECT_TRUE( state.perform( kFriend, kTalk, 1 ) == BondResult::Ok );
    SW_EXPECT_TRUE( state.perform( kFriend, kTalk, 1 ) == BondResult::Ok ); // 18 + 4 + 3(상한 25)
    SW_EXPECT_EQUAL( 33, state.getValue( kFriend ) );
    SW_EXPECT_TRUE( state.canPerform( kFriend, kTalk, 2 ) == BondResult::Ok );
}

/** @brief [BondTest] `idleOnly` 관계는 활동이 있던 날에는 식지 않고, 없던 날에만 시작값 쪽으로 돌아간다. 상태 바이트가 횟수를 지닌다. */
SW_TEST_CASE( BondTest, NeglectDecayAndStateRoundTrip )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBondXML, "BondTest" ) );
    ReputationState state{ catalog };

    SW_REQUIRE_TRUE( state.perform( kFriend, kGift, 0 ) == BondResult::Ok );
    state.advanceDay();
    SW_EXPECT_EQUAL( 30, state.getValue( kFriend ) ); // 돌본 날
    state.advanceDay();
    SW_EXPECT_EQUAL( 25, state.getValue( kFriend ) ); // 방치한 날

    Archive written;
    state.writeState( written );
    ReputationState restored{ catalog };
    Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 25, restored.getValue( kFriend ) );
    SW_EXPECT_TRUE( restored.canPerform( kFriend, kGift, 0 ) == BondResult::DailyLimit );
}

/** @brief [BondTest] 생일 선물은 배율, 처음 한 활동은 첫 보상을 더한다 */
SW_TEST_CASE( BondTest, BirthdayAndFirstGift )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBondXML, "BondTest" ) );
    ReputationState     state{ catalog };
    const hashed_string party{ "party" };

    SW_REQUIRE_TRUE( state.perform( party, kGift, 0, "cake" ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 17, state.getValue( party ) ); // 처음: 10 + 7
    SW_REQUIRE_TRUE( state.perform( party, kGift, 13, "cake" ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 97, state.getValue( party ) ); // 13 일 = 한 해 10 일의 3 일: 10 × 8
}

/** @brief [BondTest] NPC id 세력의 단계가 일정의 호감도로 들어가 `minAffinity` 루틴을 연다. 세력이 없는 NPC 의 호감도는 그대로다. */
SW_TEST_CASE( BondTest, TierOpensScheduleRoutine )
{
    ScheduleCatalog schedules;
    SW_REQUIRE_TRUE( schedules.loadFromDetachedText( R"(<Schedules>
  <Place id="home" position="0 0 0"/><Place id="gate" position="5 0 0"/>
  <NPC id="friend" home="home" speed="10"><Routine id="visit" minAffinity="1"><Block start="9:00" end="12:00" activity="GoTo" place="gate"/></Routine></NPC>
  <NPC id="other" home="home" speed="10"><Routine id="nap"><Block start="9:00" end="12:00" activity="Sleep"/></Routine></NPC>
</Schedules>)",
                                                     "BondScheduleTest" ) );
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ReputationCatalog><Faction id="friend" min="0" max="100" start="0">
  <Tier name="Stranger" min="0"/><Tier name="Friend" min="10"/><Activity id="talk" points="12" perDay="1"/>
</Faction></ReputationCatalog>)",
                                                   "BondScheduleTest" ) );

    ScheduleSimulation schedule;
    SW_REQUIRE_TRUE( schedule.initialize( schedules, ScheduleSimulationRules{}, 8 * 60 ) );
    const int32 friendIndex = schedule.findNPCIndex( kFriend ).value();
    const int32 otherIndex  = schedule.findNPCIndex( hashed_string{ "other" } ).value();
    schedule.setNPCAffinity( otherIndex, 3 );

    ReputationState state{ catalog };
    SW_REQUIRE_TRUE( state.perform( kFriend, kTalk, 0 ) == BondResult::Ok );
    state.writeScheduleAffinity( schedule );
    SW_EXPECT_EQUAL( 1, schedule.getNPCAffinity( friendIndex ) );
    SW_EXPECT_EQUAL( 3, schedule.getNPCAffinity( otherIndex ) );
    schedule.advanceTo( 10 * 60 );
    SW_EXPECT_NEAR( 5.0f, schedule.getNPCView( friendIndex )._location._position._x, 0.01f );
}

SW_TEST_FILE_END()
