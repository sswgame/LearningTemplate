// AimAssistComponentTest — 조준 보조: 화면 가운데 대상 고르기, 패드 조준 보정(속도 상한), 좌우 전환, 해제, 가림(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Samples/Hub/Shooter3D/AimAssistComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAimAssistComponent )

using namespace sw;

namespace
{
    /** @struct AimAssistComponentTestAccess @brief `AimAssistComponent` 의 비공개 값을 테스트에 엽니다. */
    struct AimAssistComponentTestAccess
    {
        static constexpr const utf8* kAimErrorField = "_aimError";

        static float32 getAimError( const AimAssistComponent& self ) { return test::ReflectedFieldRead::read<float32>( self, kAimErrorField ); }
    };

    /** @brief 오른쪽 5.7 도의 대상 1 과 왼쪽 11.3 도의 대상 2 입니다. */
    vector<LockOnCandidate> makeCandidates( uint8 bFirstVisible = SW_TRUE )
    {
        return { LockOnCandidate{ float3{ 1.0f, 0.0f, 10.0f }, 1, 0.0f, bFirstVisible }, LockOnCandidate{ float3{ -2.0f, 0.0f, 10.0f }, 2, 0.0f, SW_TRUE } };
    }

    AimAssistComponent::Frame makeFrame( float32 step, bool bGamepad )
    {
        AimAssistComponent::Frame frame;
        frame._step     = step;
        frame._bAim  = true;
        frame._bGamepad = bGamepad;
        return frame;
    }

    constexpr float32 kFirstYaw = 0.0996687f; // atan( 0.1 )
} // namespace

/** @brief [AimAssistComponentTest] 조준하면 화면 가운데 가까운 대상을 잡는다. 패드만 끌어당기고 한 프레임에 속도 상한만큼이다. 조준을 풀면 놓는다 */
SW_TEST_CASE( AimAssistComponentTest, PicksCenterAndPullsGamepadOnly )
{
    GameObjectManager         manager;
    AimAssistComponent* const pAssist = manager.createGameObject( hashed_string( "Player" ) )->addComponent<AimAssistComponent>();

    const float2 mouseDelta = pAssist->update( makeFrame( 0.01f, false ), makeCandidates() );
    SW_EXPECT_EQUAL( uint64( 1 ), pAssist->getTarget() );
    SW_EXPECT_NEAR( kFirstYaw, AimAssistComponentTestAccess::getAimError( *pAssist ), 0.001f );
    SW_EXPECT_NEAR( 0.0f, mouseDelta._x, 0.0001f );

    const float2 slow = pAssist->update( makeFrame( 0.01f, true ), makeCandidates() );
    SW_EXPECT_NEAR( 0.012f, slow._x, 0.0001f ); // 1.2 rad/s × 0.01 s
    const float2 whole = pAssist->update( makeFrame( 1.0f, true ), makeCandidates() );
    SW_EXPECT_NEAR( kFirstYaw, whole._x, 0.001f ); // 남은 각을 넘지 않는다

    AimAssistComponent::Frame lowered = makeFrame( 0.01f, true );
    lowered._bAim       = false;
    const float2 released  = pAssist->update( lowered, makeCandidates() );
    SW_EXPECT_FALSE( pAssist->hasTarget() );
    SW_EXPECT_NEAR( 0.0f, released._x, 0.0001f );
}

/** @brief [AimAssistComponentTest] 좌우로 넘기고, 돌아서면 놓으며, 가려진 대상은 유예 동안 쥐되 끌어당기지 않는다 */
SW_TEST_CASE( AimAssistComponentTest, SwitchesReleasesAndStopsAtCover )
{
    GameObjectManager         manager;
    AimAssistComponent* const pAssist = manager.createGameObject( hashed_string( "Player" ) )->addComponent<AimAssistComponent>();
    (void)pAssist->update( makeFrame( 0.01f, true ), makeCandidates() );

    AimAssistComponent::Frame left = makeFrame( 0.01f, true );
    left._switchDirection = -1;
    const float2 toLeft   = pAssist->update( left, makeCandidates() );
    SW_EXPECT_EQUAL( uint64( 2 ), pAssist->getTarget() );
    SW_EXPECT_TRUE( toLeft._x < 0.0f );

    AimAssistComponent::Frame right = makeFrame( 0.01f, true );
    right._switchDirection = 1;
    (void)pAssist->update( right, makeCandidates() );
    SW_EXPECT_EQUAL( uint64( 1 ), pAssist->getTarget() );

    const float2 covered = pAssist->update( makeFrame( 0.1f, true ), makeCandidates( SW_FALSE ) );
    SW_EXPECT_EQUAL( uint64( 1 ), pAssist->getTarget() );
    SW_EXPECT_NEAR( 0.0f, covered._x, 0.0001f );

    AimAssistComponent::Frame back = makeFrame( 0.01f, true );
    back._yaw           = 3.14f;
    (void)pAssist->update( back, makeCandidates() );
    SW_EXPECT_FALSE( pAssist->hasTarget() );
}

SW_TEST_FILE_END()
