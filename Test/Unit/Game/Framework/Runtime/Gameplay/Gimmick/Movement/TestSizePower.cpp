// SizePowerTest — 커지면 몸 배율이 커지고, 큰 동안 맞으면 작아지며, 작아진 직후에는 다시 맞지 않는다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Character/Movement/IBodyScaleSource.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/SizePowerUpComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSizePower )

using namespace sw;

namespace
{
    /** @struct SizePowerUpComponentTestAccess @brief `SizePowerUpComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SizePowerUpComponentTestAccess
    {
        static constexpr const utf8* kIsGrown = "isGrown";

        static bool isGrown( const SizePowerUpComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsGrown ); }
    };
} // namespace

/** @brief [SizePowerTest] 커지기는 한 번, 맞음은 큰 동안만 줄인다 */
SW_TEST_CASE( SizePowerTest, GrowThenHitShrinksOnce )
{
    GameObjectManager         manager;
    GameObject* const         pObject = manager.createGameObject( hashed_string( "Player" ) );
    SceneComponent* const     pRoot   = pObject->addComponent<SceneComponent>();
    SizePowerUpComponent* const pPower  = pObject->addComponent<SizePowerUpComponent>();
    manager.beginPlay();

    SW_EXPECT_TRUE( pPower->grow() );
    SW_EXPECT_FALSE( pPower->grow() );
    SW_EXPECT_NEAR( 1.4f, pRoot->getLocalScale()._y, 1.0e-4f );
    SW_EXPECT_NEAR( 1.4f, IBodyScaleSource::read( *pObject ), 1.0e-4f ); // 걷기 애니메이션 · 카메라가 커진 몸을 안다

    HitInfo hit;
    hit._damage = 1.0f;
    CharacterHitResult::deliverHit( *pObject, hit );
    SW_EXPECT_FALSE( SizePowerUpComponentTestAccess::isGrown( *pPower ) );
    SW_EXPECT_NEAR( 1.0f, pRoot->getLocalScale()._y, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, IBodyScaleSource::read( *pObject ), 1.0e-4f );

    SW_EXPECT_TRUE( pPower->grow() );
    CharacterHitResult::deliverHit( *pObject, hit ); // 막 작아진 뒤라 잠시 맞지 않는다
    SW_EXPECT_TRUE( SizePowerUpComponentTestAccess::isGrown( *pPower ) );
}

SW_TEST_CASE( SizePowerTest, HitTakesTheGlideAbilityBeforeTheSize )
{
    GameObjectManager                 manager;
    GameObject* const                 pObject = manager.createGameObject( hashed_string( "Player" ) );
    SceneComponent* const             pRoot   = pObject->addComponent<SceneComponent>();
    CharacterMovementComponent* const pMove   = pObject->addComponent<CharacterMovementComponent>();
    SizePowerUpComponent* const         pPower  = pObject->addComponent<SizePowerUpComponent>();
    manager.beginPlay();

    SW_EXPECT_TRUE( pPower->grow() );
    SW_EXPECT_TRUE( pPower->grantGlide() );
    SW_EXPECT_TRUE( pMove->getTraversalTuning()._bGlide );

    HitInfo hit;
    hit._damage = 1.0f;
    CharacterHitResult::deliverHit( *pObject, hit );
    SW_EXPECT_FALSE( pPower->hasGlide() );
    SW_EXPECT_FALSE( pMove->getTraversalTuning()._bGlide );
    SW_EXPECT_NEAR( 1.4f, pRoot->getLocalScale()._y, 1.0e-4f ); // 크기는 남는다
}

SW_TEST_FILE_END()
