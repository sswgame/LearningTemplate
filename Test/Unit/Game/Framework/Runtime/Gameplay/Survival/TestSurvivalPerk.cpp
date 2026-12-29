#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Survival/SurvivorMeleeComponent.h"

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
    SW_EXPECT_NEAR( 0.0f, stats.getValue( SurvivorMeleeComponent::kStrikeDamageStat ), 1.0e-3f );

    SW_EXPECT_EQUAL( 1, pGrowth->addExperience( 100 ) );
    SW_EXPECT_TRUE( pGrowth->rankUpSkill( hashed_string( "brawler" ) ) == SkillResult::Ok );
    pGrowth->computeSkillStats( stats );
    SW_EXPECT_NEAR( 50.0f, stats.getValue( SurvivorMeleeComponent::kStrikeDamageStat ), 1.0e-3f );
}

/** @brief [SurvivalPerkTest] 근접 공격이 읽지 않는 이름의 특전은 오류다. 점수만 쓰고 아무 일도 없던 특전이다 */
SW_TEST_CASE( SurvivalPerkTest, PerkStatNothingReadsIsAnError )
{
    SkillTreeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<SkillTreeCatalog><Tree id="good"><Skill id="brawler"><Stats meleeDamage="50"/></Skill></Tree><Tree id="typo"><Skill id="sweeper"><Stats kikDamage="40"/></Skill></Tree></SkillTreeCatalog>)", "PerkTest" ) );
    GameObjectManager         manager;
    GameObject*               pObject = manager.createGameObject( hashed_string( "Survivor" ) );
    CharacterGrowthComponent* pGrowth = pObject->addComponent<CharacterGrowthComponent>();
    pGrowth->setSkillTreeCatalog( &catalog );
    pGrowth->setSkillTreeID( hashed_string( "good" ) );
    SW_EXPECT_TRUE( pGrowth->validateSkillStatNames( SurvivorMeleeComponent::kArrStatName ) );

    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    pGrowth->addExtraSkillTreeID( hashed_string( "typo" ) );
    SW_EXPECT_FALSE( pGrowth->validateSkillStatNames( SurvivorMeleeComponent::kArrStatName ) );
    SW_EXPECT_FALSE( catalog.validateStatNames( SurvivorMeleeComponent::kArrStatName ) );
}

SW_TEST_FILE_END()
