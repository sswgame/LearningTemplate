// ShooterWeaponReloadTest — 무기 표가 다시 읽히면 든 총의 정의와 패드 방아쇠 효과가 새 표를 따르고 탄약은 남는 것(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Samples/Hub/Shooter3D/ShooterServerTestWorld.h"

SW_TEST_FILE_BEGIN( TestShooterWeaponReload )

using namespace sw;

/**
 * @brief [ShooterWeaponReloadTest] 같은 총을 든 채 게임 범위의 무기 표가 새 판으로 바뀌면 정의 · 방아쇠 효과가 바뀌고 탄창은 그대로다
 * @details 회귀: 총은 정의의 사본을 들고 방아쇠 효과는 무기 번호가 바뀔 때만 다시 걸어, 표를 고쳐도 총을 다시 세울 때까지 옛 값이었다.
 */
SW_TEST_CASE( ShooterWeaponReloadTest, HeldWeaponFollowsTheReloadedTable )
{
    SW_EXPECT_LOG( "PrefabPool.PrefabPoolCannotSpawn" ); // 효과 프리팹이 없다(에셋 없는 테스트)
    constexpr const utf8* kReloadedXML = R"xml(<WeaponCatalog><Weapon id="rifle" item="scifi_rifle" projectile="round" accepts="tag(Ammo.Rifle)" magazineSize="40"><TriggerEffect trigger="Right" mode="Weapon" start="0.25" end="0.5" strength="1"/></Weapon></WeaponCatalog>)xml";
    WeaponCatalog         reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( kReloadedXML, "ShooterWeaponReload" ) );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Present };
        SW_REQUIRE_TRUE( world._scope.registerBorrowed<InputSubsystem>( &input ) );
        game::ScopedGameScope scopedScope( world._scope );
        world._manager.beginPlay();
        world.advance();
        // 방아쇠 효과는 사람이 쥔 몸에만 건다.
        PlayerControllerComponent* const pController = ControlSystem::getOrCreatePlayerController( world._manager, 0 );
        SW_REQUIRE_NOT_NULL( pController );
        pController->possess( *world._pPlayer->getComponent<PawnComponent>() );
        world.advanceFrame();
        const ShooterPlayerComponent* const pPlayer  = world._pPlayer->getComponent<ShooterPlayerComponent>();
        const int32                         magazine = pPlayer->getCurrentWeapon().getMagazineAmmo();
        SW_REQUIRE_TRUE( pPlayer->getCurrentWeapon().getDef()._magazineSize != 40 );
        SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} );

        SW_REQUIRE_TRUE( world._scope.rebindBorrowed<WeaponCatalog>( &reloaded ) );
        world.advanceFrame();
        SW_EXPECT_EQUAL( 40, pPlayer->getCurrentWeapon().getDef()._magazineSize );
        SW_EXPECT_EQUAL( magazine, pPlayer->getCurrentWeapon().getMagazineAmmo() );
        SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right )._mode == GamepadTriggerEffectMode::Weapon );
    }
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} ); // 플레이가 끝나면 풀린다
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
