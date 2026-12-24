#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LifeCareerComponent.h"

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
    SW_EXPECT_EQ( life.takeShift( 1.0f, nullptr ).value_or( 0 ), 10 );
    SW_EXPECT_FALSE( life.takeShift( 1.0f, nullptr ).has_value() );
    life.advanceDay( 1 );
    SW_EXPECT_EQ( life.takeShift( 1.0f, nullptr ).value_or( 0 ), 10 );
    SW_EXPECT_EQ( life.getCareerLevel(), 2 );
    SW_EXPECT_EQ( life.getPerformance(), LifeCareerComponent::kStartPerformance );
    SW_EXPECT_EQ( life.getEarned(), 20 );
}

SW_TEST_CASE( LifeCareerTest, AgingRetiresAndEnds )
{
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_TRUE( life.joinCareer( hashed_string( "cook" ) ) );
    life.advanceDay( 2 );
    // 이틀 결근: 50 - 2 * 20
    SW_EXPECT_EQ( life.getPerformance(), 10 );
    life.advanceDay( 3 );
    SW_EXPECT_EQ( life.getCareerLevel(), 0 );
    SW_EXPECT_FALSE( life.joinCareer( hashed_string( "cook" ) ) );
    life.advanceDay( 5 );
    SW_EXPECT_TRUE( life.findStage() == nullptr );
}

SW_TEST_FILE_END()
