// AutomationScenarioSnapshotTest — 자동화 단계 지문의 비교: 새로 남은 상태와 늘어난 수를 이름으로 대고, 처음 센 수 · 줄어든 수 · 같은 상태는 새지 않은 것이다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioSnapshot.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationScenarioSnapshot )

using namespace sw;

/**
 * @brief [AutomationScenarioSnapshotTest] 앞 단계가 남긴 상태 · 늘어난 수만 이름으로 낸다. 결함이면 새는 상태가 다음 단계의 골든이 우연히 갈릴 때만 보이거나, 정상인 단계가 진다
 */
SW_TEST_CASE( AutomationScenarioSnapshotTest, NamesNewStatesAndGrownCounts )
{
    AutomationScenarioSnapshot baseline;
    baseline._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "Localization", "missing localization keys", nullopt } );
    baseline._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "EventDispatcherSubsystem subscribers", {}, uint64{ 12 } } );
    baseline._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "SceneSubsystem loaded scenes", {}, uint64{ 1 } } );
    SW_EXPECT_TRUE( AutomationScenarioSnapshot::describeLeaks( baseline, baseline ).empty() );

    AutomationScenarioSnapshot current;
    current._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "UISubtitles", "subtitles", nullopt } );
    current._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "Localization", "missing localization keys", nullopt } );
    current._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "EventDispatcherSubsystem subscribers", {}, uint64{ 13 } } );
    current._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "SceneSubsystem loaded scenes", {}, uint64{ 0 } } );
    current._listEntry.push_back( AutomationScenarioSnapshot::Entry{ "SceneSubsystem preview scenes", {}, uint64{ 4 } } ); // 처음 센 값이다
    const vector<string> listLeak = AutomationScenarioSnapshot::describeLeaks( baseline, current );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLeak.size() );
    SW_EXPECT_EQUAL( string( "UISubtitles: subtitles" ), listLeak[0] );
    SW_EXPECT_EQUAL( string( "EventDispatcherSubsystem subscribers: 12 -> 13" ), listLeak[1] );
}

SW_TEST_FILE_END()
