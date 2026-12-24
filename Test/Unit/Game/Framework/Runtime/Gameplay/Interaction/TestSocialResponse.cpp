#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SocialResponseComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSocialResponse )

// SocialResponseTest — 말 걸기 행동이 기분을 바꾸는 규칙과 반응 단계(nogpu).

SW_TEST_CASE( SocialResponseTest, ProvokingAngersAndCalmingOnlyLiftsABadMood )
{
    using Component = sw::SocialResponseComponent;
    sw::int32 mood = Component::computeMood( 0, sw::SocialVerb::Provoke, -40 );
    SW_EXPECT_TRUE( Component::computeState( mood ) == sw::SocialMood::Annoyed );
    mood = Component::computeMood( mood, sw::SocialVerb::Provoke, -40 );
    SW_EXPECT_TRUE( Component::computeState( mood ) == sw::SocialMood::Angry );
    mood = Component::computeMood( mood, sw::SocialVerb::Calm, 30 );
    SW_EXPECT_EQUAL( mood, -50 );
    SW_EXPECT_EQUAL( Component::computeMood( -10, sw::SocialVerb::Calm, 30 ), 0 );
    SW_EXPECT_EQUAL( Component::computeMood( 25, sw::SocialVerb::Calm, 30 ), 25 );
}

SW_TEST_CASE( SocialResponseTest, GreetingPleasesOnlyThoseNotUpsetAndMoodStaysInRange )
{
    using Component = sw::SocialResponseComponent;
    SW_EXPECT_EQUAL( Component::computeMood( -25, sw::SocialVerb::Greet, 25 ), -25 );
    SW_EXPECT_TRUE( Component::computeState( Component::computeMood( 0, sw::SocialVerb::Greet, 25 ) ) == sw::SocialMood::Friendly );
    SW_EXPECT_EQUAL( Component::computeMood( -90, sw::SocialVerb::Taunt, -25 ), -Component::kMaxMood );
}

/** @brief [SocialResponseTest] 때 · 피가 차림새 점수를 깎아 반응을 바꾸고, 점수를 더한 말솜씨가 난이도를 넘어야 설득한다 */
SW_TEST_CASE( SocialResponseTest, FilthSoursTheImpressionAndPersuasion )
{
    sw::GameObjectManager        manager;
    sw::SocialResponseComponent* pClean = manager.createGameObject( sw::hashed_string( "Clean" ) )->addComponent<sw::SocialResponseComponent>();
    sw::SocialResponseComponent* pDirty = manager.createGameObject( sw::hashed_string( "Dirty" ) )->addComponent<sw::SocialResponseComponent>();

    // 기본 가중치: 때 10, 피 20
    const sw::float32 clean = pClean->computeAppearanceScore( 0.0f, 0.0f, 6.0f );
    const sw::float32 dirty = pDirty->computeAppearanceScore( 0.5f, 0.5f, 6.0f );
    SW_EXPECT_NEAR( 6.0f, clean, 0.0001f );
    SW_EXPECT_NEAR( -9.0f, dirty, 0.0001f );

    pClean->respondToAppearance( 0.0f, 0.0f, 6.0f );
    pDirty->respondToAppearance( 0.5f, 0.5f, 6.0f );
    SW_EXPECT_TRUE( pClean->getMoodState() == sw::SocialMood::Friendly );
    SW_EXPECT_TRUE( pDirty->getMoodState() == sw::SocialMood::Annoyed );
    SW_EXPECT_TRUE( pClean->tryPersuade( 5.0f, clean ) );
    SW_EXPECT_FALSE( pDirty->tryPersuade( 5.0f, dirty ) );
}

SW_TEST_FILE_END()
