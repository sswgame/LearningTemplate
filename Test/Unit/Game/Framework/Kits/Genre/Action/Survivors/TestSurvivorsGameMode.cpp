// SurvivorsGameModeTest — 서바이버 디렉터: 계정 진행(영구 강화 · 금화)을 남기는 판이라 진행 파일 이름 없이는 열지 않는다(nogpu, 밤의 무리 데이터).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/Component/SurvivorsGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"

SW_TEST_FILE_BEGIN( TestSurvivorsGameMode )

using namespace sw;

/** @brief [SurvivorsGameModeTest] 결함: 진행 파일 이름(`_progressFile`)을 빠뜨린 판이 오류 로그만 남기고 열려 영구 강화 · 금화를 저장 없이 돌렸다. 이름이 있으면 열리고 없으면 열지 않는다 */
SW_TEST_CASE( SurvivorsGameModeTest, RunWithoutAProgressFileDoesNotOpen )
{
    test::ProgressFileStartCheck::runOnCatalog<SurvivorsGameModeComponent, RunUpgradeCatalog>(
        "game/definitions/survivors/night_swarm.runupgrades.xml",
        R"(<SurvivorsGameModeComponent _progressFile="survivors_test.progress" _seed="11" _chooseSound="CardBattlePlay" _levelUpSound="CardBattleEndTurn" _refusedSound="CardBattleRefused">
  <_rules _playerHP="100" _playerSpeed="4" _arenaHalfExtent="9" _contactRadius="0.6" _pickupRadius="0.7" _magnetRadius="4"
          _gemSpeed="10" _spawnRadius="10" _spawnPerSecond="2" _spawnGrowthPerSecond="0.45" _maxEnemyCount="3000"
          _enemyHP="10" _enemySpeed="2" _enemyDamagePerSecond="5" _gemXP="1" _eliteCount="3" _eliteScale="5" _hordeScale="1.5"
          _woundRatio="0.25" _segmentTime="40" _floorCount="4" _columnCount="3" _pathCount="3" _rerollCount="2" _banishCount="1"
          _killsPerGold="5" _heatGoldBonus="0.2" _heatBountyGold="50" _xpBase="5" _xpLinear="1" _maxLevel="40" _startWeaponID="knife" />
</SurvivorsGameModeComponent>)" );
}

SW_TEST_FILE_END()
