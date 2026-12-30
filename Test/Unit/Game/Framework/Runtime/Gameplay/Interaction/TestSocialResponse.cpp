#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SocialResponseComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSocialResponse )
using namespace sw;

namespace
{
    /** @struct SocialResponseComponentTestAccess @brief `SocialResponseComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SocialResponseComponentTestAccess
    {
        static constexpr const utf8* kComputeMood = "computeMood";
        static constexpr const utf8* kComputeState = "computeState";
        static constexpr const utf8* kIsRememberedOn = "isRememberedOn";

        static int32      computeMood( int32 mood, SocialVerb verb, int32 change ) { return test::ReflectedMethod<int32( int32, SocialVerb, int32 )>::callStatic<SocialResponseComponent>( kComputeMood, mood, verb, change ); }
        static SocialMood computeState( int32 mood ) { return test::ReflectedMethod<SocialMood( int32 )>::callStatic<SocialResponseComponent>( kComputeState, mood ); }
        static bool       isRememberedOn( int32 rememberEnd, int32 day ) { return test::ReflectedMethod<bool( int32, int32 )>::callStatic<SocialResponseComponent>( kIsRememberedOn, rememberEnd, day ); }
    };
} // namespace

// SocialResponseTest — 말 걸기 행동이 기분을 바꾸는 규칙과 반응 단계(nogpu).

SW_TEST_CASE( SocialResponseTest, ProvokingAngersAndCalmingOnlyLiftsABadMood )
{
    int32 mood = SocialResponseComponentTestAccess::computeMood( 0, sw::SocialVerb::Provoke, -40 );
    SW_EXPECT_TRUE( SocialResponseComponentTestAccess::computeState( mood ) == sw::SocialMood::Annoyed );
    mood = SocialResponseComponentTestAccess::computeMood( mood, sw::SocialVerb::Provoke, -40 );
    SW_EXPECT_TRUE( SocialResponseComponentTestAccess::computeState( mood ) == sw::SocialMood::Angry );
    mood = SocialResponseComponentTestAccess::computeMood( mood, sw::SocialVerb::Calm, 30 );
    SW_EXPECT_EQUAL( mood, -50 );
    SW_EXPECT_EQUAL( SocialResponseComponentTestAccess::computeMood( -10, sw::SocialVerb::Calm, 30 ), 0 );
    SW_EXPECT_EQUAL( SocialResponseComponentTestAccess::computeMood( 25, sw::SocialVerb::Calm, 30 ), 25 );
}

SW_TEST_CASE( SocialResponseTest, GreetingPleasesOnlyThoseNotUpsetAndMoodStaysInRange )
{
    using Component = sw::SocialResponseComponent;
    SW_EXPECT_EQUAL( SocialResponseComponentTestAccess::computeMood( -25, sw::SocialVerb::Greet, 25 ), -25 );
    SW_EXPECT_TRUE( SocialResponseComponentTestAccess::computeState( SocialResponseComponentTestAccess::computeMood( 0, sw::SocialVerb::Greet, 25 ) ) == sw::SocialMood::Friendly );
    SW_EXPECT_EQUAL( SocialResponseComponentTestAccess::computeMood( -90, sw::SocialVerb::Taunt, -25 ), -Component::kMaxMood );
}

/** @brief [SocialResponseTest] 때 · 피가 차림새 점수를 깎아 반응을 바꾸고, 점수를 더한 말솜씨가 난이도를 넘어야 설득한다 */
SW_TEST_CASE( SocialResponseTest, FilthSoursTheImpressionAndPersuasion )
{
    sw::GameObjectManager        manager;
    sw::SocialResponseComponent* pClean = manager.createGameObject( sw::hashed_string( "Clean" ) )->addComponent<sw::SocialResponseComponent>();
    sw::SocialResponseComponent* pDirty = manager.createGameObject( sw::hashed_string( "Dirty" ) )->addComponent<sw::SocialResponseComponent>();

    // 기본 가중치: 때 10, 피 20
    const float32 clean = pClean->computeAppearanceScore( 0.0f, 0.0f, 6.0f );
    const float32 dirty = pDirty->computeAppearanceScore( 0.5f, 0.5f, 6.0f );
    SW_EXPECT_NEAR( 6.0f, clean, 0.0001f );
    SW_EXPECT_NEAR( -9.0f, dirty, 0.0001f );

    pClean->respondToAppearance( 0.0f, 0.0f, 6.0f );
    pDirty->respondToAppearance( 0.5f, 0.5f, 6.0f );
    SW_EXPECT_TRUE( pClean->getMoodState() == sw::SocialMood::Friendly );
    SW_EXPECT_TRUE( pDirty->getMoodState() == sw::SocialMood::Annoyed );
    SW_EXPECT_TRUE( pClean->tryPersuade( 5.0f, clean ) );
    SW_EXPECT_FALSE( pDirty->tryPersuade( 5.0f, dirty ) );
    SW_EXPECT_FALSE( pDirty->tryPersuade( 5.0f, clean ) ); // 씻고 다시 와도 며칠 기억한다
}

/** @brief [SocialResponseTest] 놀림은 며칠 기억해 달랜 뒤의 인사도 받지 않고, 지나면 받는다 */
SW_TEST_CASE( SocialResponseTest, MockeryIsRememberedForDays )
{
    using Component = sw::SocialResponseComponent;
    SW_EXPECT_FALSE( SocialResponseComponentTestAccess::isRememberedOn( 0, 0 ) );
    SW_EXPECT_TRUE( SocialResponseComponentTestAccess::isRememberedOn( 4, 2 ) );
    SW_EXPECT_FALSE( SocialResponseComponentTestAccess::isRememberedOn( 4, 3 ) );

    sw::GameObjectManager manager;
    Component*            pPerson = manager.createGameObject( sw::hashed_string( "Person" ) )->addComponent<Component>();
    pPerson->respond( sw::SocialVerb::Taunt );
    pPerson->respond( sw::SocialVerb::Calm );
    pPerson->respond( sw::SocialVerb::Greet );
    SW_EXPECT_EQUAL( pPerson->getMood(), 0 );
    SW_EXPECT_TRUE( pPerson->hasMemory() );
}

SW_TEST_FILE_END()
