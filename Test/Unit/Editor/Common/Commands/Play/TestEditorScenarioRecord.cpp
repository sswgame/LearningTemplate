// EditorScenarioRecordTest — 시나리오 녹화의 주인(`EditorScenarioRecordSubsystem`)이 앞 녹화를 말없이 버리지 않는지 봅니다(nogpu).
#include "pch.h"

#include "Editor/Common/Commands/Play/EditorScenarioRecordCommands.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorScenarioRecord )

/**
 * @brief [EditorScenarioRecordTest] 녹화 중에 다시 시작하면 거절하고 앞 녹화와 그 경로를 그대로 둔다
 * @details 결함: 두 번째 `start` 가 녹화기를 다시 시작해 그때까지의 입력을 말없이 버렸다.
 */
SW_TEST_CASE( EditorScenarioRecordTest, StartWhileRecordingIsRefused )
{
    sw::editor::EditorScenarioRecordSubsystem recorder;
    SW_REQUIRE_TRUE( recorder.start( "Saved/Automation/Recorded/first.scenario.xml" ).has_value() );
    SW_EXPECT_TRUE( recorder.isRecording() );

    const sw::expected<void> second = recorder.start( "Saved/Automation/Recorded/second.scenario.xml" );
    SW_EXPECT_FALSE( second.has_value() );
    SW_EXPECT_TRUE( recorder.isRecording() );
    SW_EXPECT_TRUE( recorder.getOutputPath() == "Saved/Automation/Recorded/first.scenario.xml" );
}

SW_TEST_FILE_END()
