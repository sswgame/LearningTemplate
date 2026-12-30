#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Survival/PowerArmorComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPowerArmor )

using namespace sw;

namespace
{
    /** @struct PowerArmorComponentTestAccess @brief `PowerArmorComponent` 의 비공개 값을 테스트에 엽니다. */
    struct PowerArmorComponentTestAccess
    {
        static constexpr const utf8* kChargeField = "_charge";

        static float32 getCharge( const PowerArmorComponent& self ) { return test::ReflectedFieldRead::read<float32>( self, kChargeField ); }
    };
} // namespace

/** @brief [PowerArmorTest] 입은 강화복은 동력이 남은 동안 물기를 받고, 다하면 무거워지기만 합니다. */
SW_TEST_CASE( PowerArmorTest, PoweredSuitTakesBitesUntilTheCoreRunsOut )
{
    GameObjectManager    manager;
    GameObject*          pSurvivor = manager.createGameObject( hashed_string( "Survivor" ) );
    PowerArmorComponent* pArmor  = pSurvivor->addComponent<PowerArmorComponent>();
    SW_EXPECT_FALSE( pArmor->absorbBite() );

    test::ReflectedFieldRead::write( *pArmor, "_bWorn", uint8{ SW_TRUE } );
    test::ReflectedFieldRead::write( *pArmor, "_charge", 30.0f );
    SW_EXPECT_NEAR( 0.85f, MovementConstraint::read( *pSurvivor )._speedScale, 1.0e-3f );
    SW_EXPECT_TRUE( pArmor->absorbBite() );
    SW_EXPECT_NEAR( 10.0f, PowerArmorComponentTestAccess::getCharge( *pArmor ), 1.0e-3f );
    SW_EXPECT_TRUE( pArmor->absorbBite() );
    SW_EXPECT_FALSE( pArmor->absorbBite() );
    SW_EXPECT_NEAR( 0.5f, MovementConstraint::read( *pSurvivor )._speedScale, 1.0e-3f );
}

SW_TEST_FILE_END()
