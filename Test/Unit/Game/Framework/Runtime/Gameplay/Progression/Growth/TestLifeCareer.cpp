#include "pch.h"

#include "Core/Base/expected.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeCareerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLifeCareer )

using namespace sw;

namespace
{
    /** @struct LifeCareerComponentTestAccess @brief `LifeCareerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LifeCareerComponentTestAccess
    {
        static constexpr const utf8* kAdvanceDay = "advanceDay";
        static constexpr const utf8* kJoinCareer = "joinCareer";
        static constexpr const utf8* kTakeShift = "takeShift";

        static int32           advanceDay( LifeCareerComponent& self, int32 day ) { return test::ReflectedMethod<int32( int32 )>::call( self, kAdvanceDay, day ); }
        static bool            joinCareer( LifeCareerComponent& self, const hashed_string& careerID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kJoinCareer, careerID ); }
        static optional<int32> takeShift( LifeCareerComponent& self, float32 mood, const LifeSkillComponent* pSkills ) { return test::ReflectedMethod<optional<int32>( float32, const LifeSkillComponent* )>::call( self, kTakeShift, mood, pSkills ); }

        static constexpr const utf8* kAgeDaysField = "_ageDays";
        static constexpr const utf8* kEarnedField = "_earned";
        static constexpr const utf8* kGenerationField = "_generation";
        static constexpr const utf8* kPerformanceField = "_performance";

        static int32 getAgeDays( const LifeCareerComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kAgeDaysField ); }
        static int32 getEarned( const LifeCareerComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kEarnedField ); }
        static int32 getGeneration( const LifeCareerComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kGenerationField ); }
        static int32 getPerformance( const LifeCareerComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kPerformanceField ); }
    };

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
        LifeCareerComponentTestAccess::advanceDay( life, 0 );
        return life;
    }
} // namespace

SW_TEST_CASE( LifeCareerTest, ShiftsBuildPerformanceAndPromote )
{
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_TRUE( LifeCareerComponentTestAccess::joinCareer( life, hashed_string( "cook" ) ) );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::takeShift( life, 1.0f, nullptr ).value_or( 0 ), 10 );
    SW_EXPECT_FALSE( LifeCareerComponentTestAccess::takeShift( life, 1.0f, nullptr ).has_value() );
    LifeCareerComponentTestAccess::advanceDay( life, 1 );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::takeShift( life, 1.0f, nullptr ).value_or( 0 ), 10 );
    SW_EXPECT_EQUAL( life.getCareerLevel(), 2 );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getPerformance( life ), LifeCareerComponent::kStartPerformance );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getEarned( life ), 20 );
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
    SW_EXPECT_TRUE( LifeCareerComponentTestAccess::joinCareer( life, hashed_string( "cook" ) ) );
    LifeCareerComponentTestAccess::advanceDay( life, 2 );
    // 이틀 결근: 50 - 2 * 20
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getPerformance( life ), 10 );
    LifeCareerComponentTestAccess::advanceDay( life, 3 );
    SW_EXPECT_EQUAL( life.getCareerLevel(), 0 );
    SW_EXPECT_FALSE( LifeCareerComponentTestAccess::joinCareer( life, hashed_string( "cook" ) ) );
    LifeCareerComponentTestAccess::advanceDay( life, 5 );
    // 삶(5 일)이 끝나면 다음 세대가 첫 단계에서 잇고 다시 일할 수 있다.
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getGeneration( life ), 2 );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getAgeDays( life ), 0 );
    SW_EXPECT_TRUE( LifeCareerComponentTestAccess::joinCareer( life, hashed_string( "cook" ) ) );
}

SW_TEST_CASE( LifeCareerTest, LongJumpCarriesLeftoverDaysAcrossGenerations )
{
    GameObjectManager    manager;
    LifeCareerComponent& life = makeLife( manager );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::advanceDay( life, 12 ), 12 );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getGeneration( life ), 3 );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getAgeDays( life ), 2 );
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
    life.getOwner().addComponent<NeedsComponent>()->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    SW_EXPECT_EQUAL( life.getMood(), 0.5f );
    SW_EXPECT_TRUE( LifeCareerComponentTestAccess::joinCareer( life, hashed_string( "cook" ) ) );
    SW_EXPECT_TRUE( LifeCareerComponentTestAccess::takeShift( life, life.getMood(), nullptr ).has_value() );
    SW_EXPECT_EQUAL( LifeCareerComponentTestAccess::getPerformance( life ), LifeCareerComponent::kStartPerformance + 15 );
}

SW_TEST_FILE_END()
