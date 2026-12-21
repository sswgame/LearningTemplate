// ScheduleDebugTextTest — 일정 설명 글: 지금 시각을 덮는 루틴 후보의 판정 · 끼어들기 없음 · 시간표 머리, 범위 밖 NPC 는 빈 글(nogpu).
#include "pch.h"

#include "Dev/Game/Character/AI/Schedule/ScheduleDebugText.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestScheduleDebugText )

using namespace sw;

namespace
{
    constexpr const utf8* kTextCatalogXML = R"(<Schedules>
  <Place id="home" position="0 0 0"/>
  <Place id="yard" position="4 0 0" radius="1"/>
  <NPC id="schedule_text_test_npc" home="home" speed="10">
    <Routine id="work"><Block start="9:00" end="17:00" activity="WorkAt" place="yard"/></Routine>
  </NPC>
</Schedules>)";
} // namespace

SW_TEST_CASE( ScheduleDebugTextTest, DescribesTheCandidateAndTheTimeline )
{
    ScheduleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTextCatalogXML, "ScheduleDebugTextTest" ) );
    ScheduleSimulation system;
    SW_REQUIRE_TRUE( system.initialize( catalog, ScheduleSimulationRules{}, 10 * 60 ) );

    string text;
    ScheduleDebugText::describeNPC( system, 0, text );
    SW_EXPECT_TRUE( text.find( "npc 'schedule_text_test_npc' day 0" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "interruptions: none" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "+ routine 'work'" ) != string::npos );

    ScheduleDebugText::describeTimeline( system, 0, text );
    SW_EXPECT_TRUE( text.find( "timeline 'schedule_text_test_npc' day 0" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "WorkAt" ) != string::npos );
}

// 계획의 후보 모으기는 참가자가 아닌 행사를 건너뛴다. 설명 글이 그 행사를 후보로 적으면 계획과 다르게 보인다.
SW_TEST_CASE( ScheduleDebugTextTest, EventsOfOtherNPCsAreNotCandidates )
{
    constexpr const utf8* kEventCatalogXML = R"(<Schedules>
  <Place id="home" position="0 0 0"/>
  <Place id="yard" position="4 0 0" radius="1"/>
  <NPC id="schedule_text_test_npc" home="home" speed="10">
    <Routine id="work"><Block start="9:00" end="17:00" activity="WorkAt" place="yard"/></Routine>
  </NPC>
  <NPC id="schedule_text_other_npc" home="home" speed="10">
    <Routine id="work"><Block start="9:00" end="17:00" activity="WorkAt" place="yard"/></Routine>
  </NPC>
  <Event id="other_only_party" priority="100" npcs="schedule_text_other_npc">
    <Block start="9:00" end="17:00" activity="Attend" place="yard"/>
  </Event>
</Schedules>)";
    ScheduleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEventCatalogXML, "ScheduleDebugTextTest" ) );
    ScheduleSimulation system;
    SW_REQUIRE_TRUE( system.initialize( catalog, ScheduleSimulationRules{}, 10 * 60 ) );

    string text;
    ScheduleDebugText::describeNPC( system, 0, text );
    SW_EXPECT_TRUE( text.find( "event 'other_only_party'" ) == string::npos );
    ScheduleDebugText::describeNPC( system, 1, text );
    SW_EXPECT_TRUE( text.find( "event 'other_only_party'" ) != string::npos );
}

SW_TEST_CASE( ScheduleDebugTextTest, OutOfRangeNPCWritesNothing )
{
    ScheduleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTextCatalogXML, "ScheduleDebugTextTest" ) );
    ScheduleSimulation system;
    SW_REQUIRE_TRUE( system.initialize( catalog, ScheduleSimulationRules{}, 10 * 60 ) );

    string text = "stale";
    ScheduleDebugText::describeNPC( system, 7, text );
    SW_EXPECT_TRUE( text.empty() );
    text = "stale";
    ScheduleDebugText::describeTimeline( system, -1, text );
    SW_EXPECT_TRUE( text.empty() );
}

SW_TEST_FILE_END()
