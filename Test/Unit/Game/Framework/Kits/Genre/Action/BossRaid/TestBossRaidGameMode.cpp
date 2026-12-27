// BossRaidGameModeTest — 보스 레이드 디렉터: 주간 보상 진행을 남기는 판이라 진행 파일 이름 없이는 열지 않는다(nogpu, 잿불 성채 데이터).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/Component/BossRaidGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"

SW_TEST_FILE_BEGIN( TestBossRaidGameMode )

using namespace sw;

/** @brief [BossRaidGameModeTest] 결함: 진행 파일 이름(`_progressFile`)을 빠뜨린 판이 오류 로그만 남기고 열려 주간 보상 · 아이템 레벨을 저장 없이 돌렸다. 이름이 있으면 열리고 없으면 열지 않는다 */
SW_TEST_CASE( BossRaidGameModeTest, RaidWithoutAProgressFileDoesNotOpen )
{
    test::ProgressFileStartCheck::runOnCatalog<BossRaidGameModeComponent, BossRaidCatalog>(
        "game/definitions/boss_raid/ember_keep.raid.xml",
        R"(<BossRaidGameModeComponent _progressFile="boss_raid_test.progress" _tripodTreePath="game/definitions/boss_raid/ember_keep.skilltrees.xml"
            _chooseSound="CardBattlePlay" _counterSound="CardBattleEndTurn" _staggerSound="CardBattleEndTurn" _gimmickSound="CardBattleRefused"/>)" );
}

SW_TEST_FILE_END()
