// GameSceneSubsystemTest — 씬 흐름의 씬 판정(타이틀 씬)은 씬 경로를 에셋 id 로 견준다(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameSceneSubsystem )

using namespace sw;

/**
 * @brief [GameSceneSubsystemTest] 타이틀 씬 판정은 대소문자 · 구분자 철자가 다른 같은 에셋 id 도 타이틀로 본다 — 미니게임 흐름이 이 판정으로 지난 게임의 보상을 지운다
 * @details 변이: `isTitleScene` 을 글자 그대로의 비교로 되돌리면 철자가 다른 두 경로가 진다.
 */
SW_TEST_CASE( GameSceneSubsystemTest, TitleSceneMatchesAsAssetID )
{
    GameSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( "<GameSettings>"
                                                    "<startMap>game/probe/maps/start.scene.xml</startMap>"
                                                    "<titleScene>game/probe/maps/title.scene.xml</titleScene>"
                                                    "<defaultLanguage>ko_kr</defaultLanguage>"
                                                    "</GameSettings>",
                                                    "GameSceneSubsystemTest" ) );
    ScreenTransitionSubsystem transition;
    SaveBlockList                  saveBlockList;
    const GameSceneSubsystem  flow( settings, transition, nullptr, saveBlockList );

    SW_EXPECT_TRUE( flow.isTitleScene( "game/probe/maps/title.scene.xml" ) );
    SW_EXPECT_TRUE( flow.isTitleScene( "Game/Probe/Maps/Title.scene.xml" ) );
    SW_EXPECT_TRUE( flow.isTitleScene( "game\\probe\\maps\\title.scene.xml" ) );
    SW_EXPECT_FALSE( flow.isTitleScene( "game/probe/maps/start.scene.xml" ) );
}

SW_TEST_FILE_END()
