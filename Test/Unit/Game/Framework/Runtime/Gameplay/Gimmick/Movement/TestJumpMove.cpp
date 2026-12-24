// JumpMoveTest — 점프의 착지는 다음 점프를 올리고, 찍기와 걸어서 떨어지기는 처음 높이로 돌린다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/JumpMoveComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestJumpMove )

using namespace sw;

/** @brief [JumpMoveTest] 셋째 점프까지 높아지고 그 착지에서 처음으로 돌아간다 */
SW_TEST_CASE( JumpMoveTest, LandingsRaiseTheNextJumpThenReset )
{
    GameObjectManager                 manager;
    GameObject* const                 pObject = manager.createGameObject( hashed_string( "Player" ) );
    CharacterMovementComponent* const pMove   = pObject->addComponent<CharacterMovementComponent>();
    JumpMoveComponent* const          pJump   = pObject->addComponent<JumpMoveComponent>();
    manager.beginPlay();
    const float32 base = pMove->getJumpSpeed();

    pJump->handleLeaveGround( base );
    pJump->handleLanding();
    SW_EXPECT_NEAR( base * 1.2f, pMove->getJumpSpeed(), 1.0e-4f );
    pJump->handleLeaveGround( base );
    pJump->handleLanding();
    SW_EXPECT_NEAR( base * 1.45f, pMove->getJumpSpeed(), 1.0e-4f );
    pJump->handleLeaveGround( base );
    pJump->handleLanding();
    SW_EXPECT_NEAR( base, pMove->getJumpSpeed(), 1.0e-4f );
}

/** @brief [JumpMoveTest] 찍기의 착지와 걸어서 떨어지기는 잇지 않는다 */
SW_TEST_CASE( JumpMoveTest, PoundAndWalkingOffResetTheChain )
{
    GameObjectManager                 manager;
    GameObject* const                 pObject = manager.createGameObject( hashed_string( "Player" ) );
    CharacterMovementComponent* const pMove   = pObject->addComponent<CharacterMovementComponent>();
    JumpMoveComponent* const          pJump   = pObject->addComponent<JumpMoveComponent>();
    manager.beginPlay();
    const float32 base = pMove->getJumpSpeed();

    pJump->handleLeaveGround( base );
    pJump->handleLanding();
    pJump->handleLeaveGround( 0.0f );
    SW_EXPECT_NEAR( base, pMove->getJumpSpeed(), 1.0e-4f );

    pJump->handleLeaveGround( base );
    pJump->startPound();
    SW_EXPECT_TRUE( pJump->isPounding() );
    pJump->handleLanding();
    SW_EXPECT_FALSE( pJump->isPounding() );
    SW_EXPECT_NEAR( base, pMove->getJumpSpeed(), 1.0e-4f );
}

SW_TEST_FILE_END()
