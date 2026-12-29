#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeCareerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestLifeCareer )

using namespace sw;

namespace
{
    LifeStageDef makeStage( const utf8* pName, int32 days, bool bEmployable )
    {
        LifeStageDef stage;
        stage._id       = hashed_string( pName );
        stage._days     = days;
        stage._bEmployable = bEmployable;
        return stage;
    }

    LifeCareerComponent& makeLife( GameObjectManager& manager )
    {
        LifeCareerComponent& life = *manager.createGameObject( hashed_string( "Sim" ) )->addComponent<LifeCareerComponent>();
        life.addStage( makeStage( "Adult", 3, true ) );
        life.addStage( makeStage( "Elder", 2, false ) );
        LifeCareerDef career;
        career._id = hashed_string( "cook" );
        for ( const int32 pay : { 10, 20 } )
        {
            LifeCareerLevelDef level;
            level._pay = pay;
            career._listLevel.push_back( level );
        }
        life.addCareer( career );
        life.advanceDay( 0 );
        return life;
    }
} // namespace

SW_TEST_CASE( LifeCareerTest, ShiftsBuildPerformanceAndPromote )
{
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_TRUE( life.joinCareer( hashed_string( "cook" ) ) );
    SW_EXPECT_EQUAL( life.takeShift( 1.0f, nullptr ).value_or( 0 ), 10 );
    SW_EXPECT_FALSE( life.takeShift( 1.0f, nullptr ).has_value() );
    life.advanceDay( 1 );
    SW_EXPECT_EQUAL( life.takeShift( 1.0f, nullptr ).value_or( 0 ), 10 );
    SW_EXPECT_EQUAL( life.getCareerLevel(), 2 );
    SW_EXPECT_EQUAL( life.getPerformance(), LifeCareerComponent::kStartPerformance );
    SW_EXPECT_EQUAL( life.getEarned(), 20 );
    // 요약은 풀지 않은 현지화 메시지다(그리는 쪽이 푼다) — 키와 인자를 본다.
    const string expected = SW_LOCALIZED_MESSAGE( "LifeCareer", "Summary" )
                                .addText( "stage", "Adult" )
                                .addInteger( "generation", 1 )
                                .addText( "career", "cook" )
                                .addInteger( "level", 2 )
                                .addInteger( "performance", LifeCareerComponent::kStartPerformance )
                                .addInteger( "full", LifeCareerComponent::kFullPerformance )
                                .str();
    SW_EXPECT_TRUE( life.makeSummary() == expected );
}

SW_TEST_CASE( LifeCareerTest, AgingRetiresAndEnds )
{
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_TRUE( life.joinCareer( hashed_string( "cook" ) ) );
    life.advanceDay( 2 );
    // 이틀 결근: 50 - 2 * 20
    SW_EXPECT_EQUAL( life.getPerformance(), 10 );
    life.advanceDay( 3 );
    SW_EXPECT_EQUAL( life.getCareerLevel(), 0 );
    SW_EXPECT_FALSE( life.joinCareer( hashed_string( "cook" ) ) );
    life.advanceDay( 5 );
    // 삶(5 일)이 끝나면 다음 세대가 첫 단계에서 잇고 다시 일할 수 있다.
    SW_EXPECT_EQUAL( life.getGeneration(), 2 );
    SW_EXPECT_EQUAL( life.getAgeDays(), 0 );
    SW_EXPECT_TRUE( life.joinCareer( hashed_string( "cook" ) ) );
}

SW_TEST_CASE( LifeCareerTest, LongJumpCarriesLeftoverDaysAcrossGenerations )
{
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_EQUAL( life.advanceDay( 12 ), 12 );
    SW_EXPECT_EQUAL( life.getGeneration(), 3 );
    SW_EXPECT_EQUAL( life.getAgeDays(), 2 );
}

SW_TEST_CASE( LifeCareerTest, MoodFollowsTheLowestNeed )
{
    NeedDef hunger;
    hunger._id         = hashed_string( "hunger" );
    hunger._startRatio = 0.5f;
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.addNeed( hunger ) );
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_EQUAL( life.getMood(), 1.0f ); // 욕구가 없으면 1
    life.getOwner().addComponent<NeedsComponent>()->setCatalog( SharedAssetRef<NeedCatalog>::borrow( &needs ) );
    SW_EXPECT_EQUAL( life.getMood(), 0.5f );
    SW_EXPECT_TRUE( life.joinCareer( hashed_string( "cook" ) ) );
    SW_EXPECT_TRUE( life.takeShift( life.getMood(), nullptr ).has_value() );
    SW_EXPECT_EQUAL( life.getPerformance(), LifeCareerComponent::kStartPerformance + 15 );
}

SW_TEST_FILE_END()
