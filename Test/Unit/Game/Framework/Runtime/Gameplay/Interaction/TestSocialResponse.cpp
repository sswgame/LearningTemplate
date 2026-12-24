#include "pch.h"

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

SW_TEST_FILE_END()
