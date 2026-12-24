#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Progression/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/SkillTreeCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSurvivalPerk )

using namespace sw;

/** @brief [SurvivalPerkTest] 올린 랭크의 `<Stats>` 가 특전 수치로 더해집니다. */
SW_TEST_CASE( SurvivalPerkTest, LearnedRankAddsItsStats )
{
    SkillTreeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<SkillTreeCatalog><Tree id="survivor"><Skill id="brawler"><Stats meleeDamage="50"/></Skill></Tree></SkillTreeCatalog>)", "PerkTest" ) );
    GameObjectManager         manager;
    GameObject*               pObject = manager.createGameObject( hashed_string( "Survivor" ) );
    CharacterGrowthComponent* pGrowth = pObject->addComponent<CharacterGrowthComponent>();
    pGrowth->setSkillTreeCatalog( &catalog );
    pGrowth->setSkillTreeID( hashed_string( "survivor" ) );

    StatBlock stats;
    pGrowth->computeSkillStats( stats );
    SW_EXPECT_NEAR( 0.0f, stats.getValue( "meleeDamage" ), 1.0e-3f );

    SW_EXPECT_EQUAL( 1, pGrowth->addExperience( 100 ) );
    SW_EXPECT_TRUE( pGrowth->rankUpSkill( hashed_string( "brawler" ) ) == SkillResult::Ok );
    pGrowth->computeSkillStats( stats );
    SW_EXPECT_NEAR( 50.0f, stats.getValue( "meleeDamage" ), 1.0e-3f );
}

SW_TEST_FILE_END()
