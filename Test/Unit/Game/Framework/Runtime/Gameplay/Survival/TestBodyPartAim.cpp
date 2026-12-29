#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Survival/BodyPartAimComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestBodyPartAim )

using namespace sw;

namespace
{
    /** @struct BodyPartAimComponentTestAccess @brief `BodyPartAimComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BodyPartAimComponentTestAccess
    {
        static constexpr const utf8* kToggleAim = "toggleAim";
        static constexpr const utf8* kCyclePart = "cyclePart";

        static bool toggleAim( BodyPartAimComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kToggleAim ); }
        static void cyclePart( BodyPartAimComponent& self ) { test::ReflectedMethod<void()>::call( self, kCyclePart ); }
    };
} // namespace

/** @brief [BodyPartAimTest] 머리를 고른 공격은 몸통 피해를 곱하고 겨누기를 끝냅니다. */
SW_TEST_CASE( BodyPartAimTest, HeadStrikeScalesDamageAndEndsTheAim )
{
    GameObjectManager     manager;
    GameObject*           pSurvivor = manager.createGameObject( hashed_string( "Survivor" ) );
    BodyPartAimComponent* pAim      = pSurvivor->addComponent<BodyPartAimComponent>();
    float32               body      = 50.0f;
    float32               leg       = 0.0f;
    SW_EXPECT_FALSE( pAim->consumeAim( 50.0f, body, leg ) );
    SW_EXPECT_NEAR( 50.0f, body, 1.0e-3f );

    SW_EXPECT_TRUE( BodyPartAimComponentTestAccess::toggleAim( *pAim ) );
    BodyPartAimComponentTestAccess::cyclePart( *pAim );
    SW_EXPECT_TRUE( pAim->getPart() == AimPart::Head );
    SW_EXPECT_TRUE( pAim->consumeAim( 50.0f, body, leg ) );
    SW_EXPECT_NEAR( 150.0f, body, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, leg, 1.0e-3f );
    SW_EXPECT_FALSE( pAim->isAiming() );
    SW_EXPECT_FALSE( BodyPartAimComponentTestAccess::toggleAim( *pAim ) ); // 다시 켜기 대기
}

SW_TEST_FILE_END()
