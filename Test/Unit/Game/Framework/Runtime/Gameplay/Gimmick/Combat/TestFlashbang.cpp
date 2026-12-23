// FlashbangTest — 섬광의 세기(거리 · 시선 각 · 가림), 눈 멂 · 귀 먹음이 풀리는 것, 광과민 설정, AI 감각 마비, 폭발이 낸 연막 구멍을 본다(nogpu).
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/FlashbangComponent.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFlashbang )

using namespace sw;

namespace
{
    struct FlashbangTestUtil
    {
        static FlashReactionComponent* addVictim( GameObjectManager& manager )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "Victim" ) );
            pObject->addComponent<SceneComponent>();
            return pObject->addComponent<FlashReactionComponent>();
        }

        static void stepSeconds( FlashReactionComponent& victim, int32 seconds )
        {
            for ( int32 step = 0; step < seconds * 60; ++step )
            {
                victim.stepOnce();
            }
        }
    };
    using Util = FlashbangTestUtil;
} // namespace

/** @brief [FlashbangTest] 화면 섬광은 벽 뒤 · 최대 거리 밖이면 0 이고, 멀수록 · 등질수록 · 연막이 짙을수록 약하다. 굉음은 벽 뒤에서 절반이다 */
SW_TEST_CASE( FlashbangTest, IntensityFallsWithDistanceAngleAndOcclusion )
{
    SW_EXPECT_NEAR( 1.0f, FlashbangComponent::computeScreenIntensity( 3.0f, 1.0f, false, 1.0f, 4.0f, 14.0f ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.5f, FlashbangComponent::computeScreenIntensity( 9.0f, 1.0f, false, 1.0f, 4.0f, 14.0f ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.15f, FlashbangComponent::computeScreenIntensity( 3.0f, -1.0f, false, 1.0f, 4.0f, 14.0f ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.25f, FlashbangComponent::computeScreenIntensity( 3.0f, 1.0f, false, 0.25f, 4.0f, 14.0f ), 1.0e-4f );
    SW_EXPECT_EQUAL( 0.0f, FlashbangComponent::computeScreenIntensity( 3.0f, 1.0f, true, 1.0f, 4.0f, 14.0f ) );
    SW_EXPECT_EQUAL( 0.0f, FlashbangComponent::computeScreenIntensity( 20.0f, 1.0f, false, 1.0f, 4.0f, 14.0f ) );
    SW_EXPECT_NEAR( 0.5f, FlashbangComponent::computeDeafness( 3.0f, true, 4.0f, 14.0f ), 1.0e-4f );
}

/** @brief [FlashbangTest] 신관이 다 타면 터져 앞을 보는 대상의 눈 · 귀를 다 멀게 하고, 시간이 지나면 풀린다 */
SW_TEST_CASE( FlashbangTest, DetonationBlindsAndRecovers )
{
    GameObjectManager       manager;
    FlashReactionComponent* pVictim  = Util::addVictim( manager );
    GameObject*             pBomb = manager.createGameObject( hashed_string( "Grenade" ) );
    pBomb->addComponent<SceneComponent>()->setLocalPosition( float3{ 0.0f, 1.6f, 3.0f } );
    FlashbangComponent* pFlash = pBomb->addComponent<FlashbangComponent>();
    SW_REQUIRE_NOT_NULL( pVictim );
    SW_REQUIRE_NOT_NULL( pFlash );
    manager.beginPlay();

    for ( int32 step = 0; step < 90; ++step ) // 기본 신관 1.5 초
    {
        pFlash->stepOnce();
    }
    SW_REQUIRE_TRUE( pFlash->hasExploded() );
    SW_EXPECT_NEAR( 1.0f, pVictim->getBlindness(), 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, pVictim->getDeafness(), 1.0e-4f );

    Util::stepSeconds( *pVictim, 7 );
    SW_EXPECT_EQUAL( 0.0f, pVictim->getBlindness() );
    SW_EXPECT_EQUAL( 0.0f, pVictim->getDeafness() );
}

/** @brief [FlashbangTest] 광과민 설정은 화면 덧칠만 낮추고 눈 멂(AI · 판정)은 그대로다 */
SW_TEST_CASE( FlashbangTest, PhotosensitivitySettingDimsOnlyTheScreen )
{
    GlobalVariableManager* pVariables = game::findSubsystem<GlobalVariableManager>();
    SW_REQUIRE_NOT_NULL( pVariables );
    GlobalVariableInfo* pVariable = pVariables->findVariable( "gv_flashIntensityScale" );
    SW_REQUIRE_NOT_NULL( pVariable );
    const test::ScopedGlobalVariableValue scale{ *pVariable, "0.25" };
    SW_REQUIRE_TRUE( scale.isApplied() );

    GameObjectManager       manager;
    FlashReactionComponent* pVictim = Util::addVictim( manager );
    SW_REQUIRE_NOT_NULL( pVictim );
    pVictim->applyFlash( 1.0f, 0.0f );

    SW_EXPECT_NEAR( 1.0f, pVictim->getBlindness(), 1.0e-4f );
    SW_EXPECT_NEAR( 0.25f, pVictim->getScreenWeight(), 1.0e-4f );
}

/** @brief [FlashbangTest] 눈이 먼 AI 는 앞의 대상을 보지 못하고, 풀리면 다시 본다 */
SW_TEST_CASE( FlashbangTest, BlindedPerceptionSeesNothingUntilRecovered )
{
    GameObjectManager       manager;
    FlashReactionComponent* pVictim = Util::addVictim( manager );
    GameObject*             pTarget = manager.createGameObject( hashed_string( "Target" ) );
    pTarget->addComponent<SceneComponent>()->setLocalPosition( float3{ 3.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pTarget->addComponent<AIStimulusSourceComponent>() );
    SW_REQUIRE_NOT_NULL( pVictim );

    AIPerception perception;
    pVictim->applyFlash( 1.0f, 1.0f );
    FlashReactionComponent::applyTo( perception, pVictim->getOwner() );
    perception.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    SW_EXPECT_TRUE( perception.findTarget( pTarget->getObjectID() ) == nullptr );

    Util::stepSeconds( *pVictim, 7 );
    FlashReactionComponent::applyTo( perception, pVictim->getOwner() );
    perception.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    const AIPerceivedTarget* pSeen = perception.findTarget( pTarget->getObjectID() );
    SW_REQUIRE_NOT_NULL( pSeen );
    SW_EXPECT_TRUE( pSeen->_bSeen != SW_FALSE );
}

SW_TEST_FILE_END()
