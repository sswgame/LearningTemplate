#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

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

    constexpr const utf8* kGiftItemXML = R"(<ItemCatalog>
  <Item id="cake"/><Item id="mud"/><Item id="rock"/>
  <Item id="egg" tags="Test.Produce.Egg"/><Item id="fine_egg" tags="Test.Produce.Egg" quality="2"/>
</ItemCatalog>)";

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
    (void)"Test.Produce.Egg"_tag;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kGiftItemXML, "BondTest" ) );
    ReputationState state{ catalog };

    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 0, items.find( "mud" ) ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 8, state.getValue( kFriend ) );
    SW_EXPECT_TRUE( state.perform( kFriend, kGift, 1, items.find( "cake" ) ) == BondResult::Ok );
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
    (void)"Test.Produce.Egg"_tag;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kGiftItemXML, "BondTest" ) );
    const ItemDef* const pGift = items.find( "cake" );
    ReputationState      state{ catalog };
    const hashed_string  party{ "party" };

    SW_REQUIRE_TRUE( state.perform( party, kGift, 0, pGift ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 17, state.getValue( party ) ); // 처음: 10 + 7
    SW_REQUIRE_TRUE( state.perform( party, kGift, 13, pGift ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 97, state.getValue( party ) ); // 13 일 = 한 해 10 일의 3 일: 10 × 8
}

/** @brief [BondTest] 태그 취향은 하위 태그와 품질 하한으로 고르고, 아이템을 적은 줄이 태그 줄보다 앞선다. 태그 줄끼리는 먼저 적은 것이다 */
SW_TEST_CASE( BondTest, TasteMatchesTagAndQuality )
{
    (void)"Test.Produce.Egg"_tag;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kGiftItemXML, "BondTest" ) );
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ReputationCatalog>
  <Faction id="cook" min="0" max="1000"><Activity id="gift" points="1"/>
    <Taste tag="Test.Produce" minQuality="2" points="100"/><Taste tag="Test.Produce" points="10"/></Faction>
  <Faction id="guard" min="0" max="1000" start="500"><Activity id="gift" points="1"/>
    <Taste tag="Test.Produce" points="10"/><Taste item="egg" points="-5"/></Faction>
</ReputationCatalog>)",
                                                   "BondTest" ) );
    ReputationState     state{ catalog };
    const hashed_string cook{ "cook" };
    const hashed_string guard{ "guard" };

    SW_REQUIRE_TRUE( state.perform( cook, kGift, 0, items.find( "fine_egg" ) ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 100, state.getValue( cook ) );
    SW_REQUIRE_TRUE( state.perform( cook, kGift, 0, items.find( "egg" ) ) == BondResult::Ok ); // 품질 0 은 둘째 줄
    SW_EXPECT_EQUAL( 110, state.getValue( cook ) );
    SW_REQUIRE_TRUE( state.perform( cook, kGift, 0, items.find( "rock" ) ) == BondResult::Ok ); // 태그가 없으면 활동 점수
    SW_EXPECT_EQUAL( 111, state.getValue( cook ) );
    SW_REQUIRE_TRUE( state.perform( cook, kGift, 0, items.find( "egg" ), 2 ) == BondResult::Ok ); // 건넨 묶음의 품질 2 는 첫 줄
    SW_EXPECT_EQUAL( 211, state.getValue( cook ) );

    SW_REQUIRE_TRUE( state.perform( guard, kGift, 0, items.find( "egg" ) ) == BondResult::Ok );
    SW_EXPECT_EQUAL( 495, state.getValue( guard ) );
}

/** @brief [BondTest] item 과 tag 를 함께 적거나 둘 다 빠뜨린 취향, item 에 붙은 품질 하한, 조건이 같은 줄 둘은 읽지 않는다 */
SW_TEST_CASE( BondTest, BrokenTasteIsRejected )
{
    (void)"Test.Produce.Egg"_tag;
    const utf8* const arrBadTaste[] = {
        R"(<ReputationCatalog><Faction id="a"><Taste item="egg" tag="Test.Produce" points="1"/></Faction></ReputationCatalog>)",
        R"(<ReputationCatalog><Faction id="a"><Taste points="1"/></Faction></ReputationCatalog>)",
        R"(<ReputationCatalog><Faction id="a"><Taste item="egg" minQuality="1" points="1"/></Faction></ReputationCatalog>)",
    };
    for ( const utf8* pXML : arrBadTaste )
    {
        SW_EXPECT_LOG( "Reputation.TasteConditionInvalid" );
        SW_EXPECT_LOG( "Reputation.FactionInvalidFieldsSkipped" );
        ReputationCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pXML, "BondTest" ) );
    }
    SW_EXPECT_LOG( "Reputation.FactionDuplicateRow" );
    SW_EXPECT_LOG( "Reputation.FactionInvalidFieldsSkipped" );
    ReputationCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        R"(<ReputationCatalog><Faction id="a"><Taste tag="Test.Produce" points="1"/><Taste tag="Test.Produce" points="2"/></Faction></ReputationCatalog>)", "BondTest" ) );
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
