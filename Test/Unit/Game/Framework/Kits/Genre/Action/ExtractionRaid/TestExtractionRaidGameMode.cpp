// ExtractionRaidGameModeTest — 출격 · 탈출 디렉터: 보관함을 남기는 판이라 진행 파일 이름 없이는 열지 않는다(nogpu, 고철 원정 데이터).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/Component/ExtractionRaidGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"

SW_TEST_FILE_BEGIN( TestExtractionRaidGameMode )

using namespace sw;

/** @brief [ExtractionRaidGameModeTest] 결함: 진행 파일 이름(`_progressFile`)을 빠뜨린 판이 오류 로그만 남기고 열려 보관함을 저장 없이 돌렸다. 이름이 있으면 열리고 없으면 열지 않는다 */
SW_TEST_CASE( ExtractionRaidGameModeTest, RaidWithoutAProgressFileDoesNotOpen )
{
    test::ProgressFileStartCheck::runOnCatalog<ExtractionRaidGameModeComponent, ExtractionRaidCatalog>(
        "game/definitions/scrap_run/yard.extractionraid.xml",
        R"(<ExtractionRaidGameModeComponent _progressFile="extraction_raid_test.stash" _itemDataPath="game/definitions/scrap_run/scrap_run.items.xml" _seed="7"
            _fireSound="MonsterHuntStep" _hurtSound="MonsterHuntHurt" _lootSound="MonsterHuntHit"/>)" );
}

SW_TEST_FILE_END()
