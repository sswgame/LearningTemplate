// StompAndShellTest — 밟기는 내려오는 몸만 치고, 껍질 적은 밟으면 멈추고 건드리면 반대쪽으로 미끄러진다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/KickableShellComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/StompTargetComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStompAndShell )

using namespace sw;

namespace
{
    /** @struct StompTargetComponentTestAccess @brief `StompTargetComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StompTargetComponentTestAccess
    {
        static constexpr const utf8* kComputeBounce = "computeBounce";

        static optional<float3> computeBounce( const float3& incoming, float32 bounceSpeed ) { return test::ReflectedMethod<optional<float3>( const float3&, float32 )>::callStatic<StompTargetComponent>( kComputeBounce, incoming, bounceSpeed ); }
    };

    /** @struct KickableShellComponentTestAccess @brief `KickableShellComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KickableShellComponentTestAccess
    {
        static constexpr const utf8* kComputeTouch = "computeTouch";
        static constexpr const utf8* kStepOnce = "stepOnce";
        static constexpr const utf8* kTouch = "touch";

        static KickShellTouch computeTouch( KickShellState state, bool bFromAbove ) { return test::ReflectedMethod<KickShellTouch( KickShellState, bool )>::callStatic<KickableShellComponent>( kComputeTouch, state, bFromAbove ); }
        static void           stepOnce( KickableShellComponent& self ) { test::ReflectedMethod<void()>::call( self, kStepOnce ); }
        static void           touch( KickableShellComponent& self, GameObject& other ) { test::ReflectedMethod<void( GameObject& )>::call( self, kTouch, other ); }
    };
} // namespace

/** @brief [StompTest] 내려오는 속도만 튕김이 되고, 가로 속도는 남는다 */
SW_TEST_CASE( StompTest, OnlyFallingBodiesBounce )
{
    SW_EXPECT_FALSE( StompTargetComponentTestAccess::computeBounce( float3{ 1.0f, 0.0f, 0.0f }, 7.0f ).has_value() );
    SW_EXPECT_FALSE( StompTargetComponentTestAccess::computeBounce( float3{ 0.0f, 3.0f, 0.0f }, 7.0f ).has_value() );
    const optional<float3> bounce = StompTargetComponentTestAccess::computeBounce( float3{ 2.0f, -4.0f, 0.0f }, 7.0f );
    SW_REQUIRE_TRUE( bounce.has_value() );
    SW_EXPECT_NEAR( 2.0f, bounce->_x, 1.0e-4f );
    SW_EXPECT_TRUE( bounce->_y >= 7.0f );
}

/** @brief [KickShellTest] 걷는 것은 위에서만 멈추고, 멈춘 것은 어디서든 차이며, 미끄러지는 것은 밟아야 멈춘다 */
SW_TEST_CASE( KickShellTest, TouchTable )
{
    SW_EXPECT_TRUE( KickableShellComponentTestAccess::computeTouch( KickShellState::Walking, true ) == KickShellTouch::Stomp );
    SW_EXPECT_TRUE( KickableShellComponentTestAccess::computeTouch( KickShellState::Walking, false ) == KickShellTouch::Damage );
    SW_EXPECT_TRUE( KickableShellComponentTestAccess::computeTouch( KickShellState::Idle, false ) == KickShellTouch::Kick );
    SW_EXPECT_TRUE( KickableShellComponentTestAccess::computeTouch( KickShellState::Idle, true ) == KickShellTouch::Kick );
    SW_EXPECT_TRUE( KickableShellComponentTestAccess::computeTouch( KickShellState::Sliding, true ) == KickShellTouch::Stop );
    SW_EXPECT_TRUE( KickableShellComponentTestAccess::computeTouch( KickShellState::Sliding, false ) == KickShellTouch::Damage );
}

/** @brief [KickShellTest] 밟고 옆에서 차면 찬 쪽 반대로 미끄러진다 */
SW_TEST_CASE( KickShellTest, StompThenKickSlidesAway )
{
    GameObjectManager         manager;
    GameObject* const         pShellObject = manager.createGameObject( hashed_string( "Shell" ) );
    GameObject* const         pKicker      = manager.createGameObject( hashed_string( "Kicker" ) );
    SceneComponent* const     pShellRoot   = pShellObject->addComponent<SceneComponent>();
    SceneComponent* const     pKickerRoot  = pKicker->addComponent<SceneComponent>();
    KickableShellComponent* const pShell       = pShellObject->addComponent<KickableShellComponent>();
    manager.beginPlay();

    pKickerRoot->setLocalPosition( float3{ 0.0f, 1.0f, 0.0f } );
    KickableShellComponentTestAccess::touch( *pShell, *pKicker );
    SW_EXPECT_TRUE( pShell->getShellState() == KickShellState::Idle );

    pKickerRoot->setLocalPosition( float3{ 0.5f, 0.0f, 0.0f } );
    KickableShellComponentTestAccess::touch( *pShell, *pKicker );
    SW_EXPECT_TRUE( pShell->getShellState() == KickShellState::Sliding );
    KickableShellComponentTestAccess::stepOnce( *pShell );
    SW_EXPECT_TRUE( pShellRoot->getWorldPosition()._x < 0.0f );
}

SW_TEST_FILE_END()
