// BeastHuntGameModeTest — 수렵 디렉터: 야영지(재료 · 식사)를 남기는 판이라 진행 파일 이름 없이는 열지 않는다(nogpu, 늪의 폭군 데이터).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/Component/BeastHuntGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"

SW_TEST_FILE_BEGIN( TestBeastHuntGameMode )

using namespace sw;

/** @brief [BeastHuntGameModeTest] 결함: 진행 파일 이름(`_progressFile`)을 빠뜨린 판이 오류 로그만 남기고 열려 야영지를 저장 없이 돌렸다. 이름이 있으면 열리고 없으면 열지 않는다 */
SW_TEST_CASE( BeastHuntGameModeTest, HuntWithoutAProgressFileDoesNotOpen )
{
    test::ProgressFileStartCheck::runOnCatalog<BeastHuntGameModeComponent, BeastHuntCatalog>(
        "game/definitions/beast_hunt/fen.beasthunt.xml",
        R"(<BeastHuntGameModeComponent _progressFile="beast_hunt_test.camp" _seed="7" _monster="fen_tyrant" _lootPath="game/definitions/beast_hunt/fen.loot.xml"
            _chooseSound="MonsterHuntStep" _hitSound="MonsterHuntHit" _hurtSound="MonsterHuntHurt" _roarSound="MonsterHuntMonster"/>)" );
}

SW_TEST_FILE_END()
