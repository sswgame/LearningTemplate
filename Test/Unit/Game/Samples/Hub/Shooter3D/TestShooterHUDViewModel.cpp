// ShooterHUDViewModelTest — 거리 측정기 줄: 잰 거리는 내림한 미터로 제 줄에 보이고, 재지 않으면 줄이 숨는다(nogpu, 화면 없음).
#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterHUDViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestShooterHUDViewModel )

using namespace sw;

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(HUD 문서 `shooter_3d/hud.ui.xml` 의 `{bind:…}` 와 같은 이름이다).
    constexpr const utf8* kAimDistanceVisibilityField = "_aimDistanceVisibility";

    WidgetVisibility readAimDistanceVisibility( const ShooterHUDViewModel& viewModel )
    {
        return test::ReflectedFieldRead::read<WidgetVisibility>( viewModel, kAimDistanceVisibilityField );
    }
} // namespace

/**
 * @brief [ShooterHUDViewModelTest] 거리 측정기의 거리는 무기 이름 줄과 따로 든다 — 재는 동안만 보이고 수는 내림한 미터다
 * @details 결함: 거리 줄이 재지 않는 동안 무기 이름을 한 번 더 보여 HUD 에 같은 이름이 두 줄이었다.
 */
SW_TEST_CASE( ShooterHUDViewModelTest, AimDistanceShowsOnlyWhileMeasured )
{
    ShooterHUDViewModel viewModel;
    viewModel.set( viewModel._weaponName, "Rifle" );
    SW_EXPECT_TRUE( readAimDistanceVisibility( viewModel ) == WidgetVisibility::Collapsed );
    SW_EXPECT_EQUAL( 0, viewModel._aimDistance );

    viewModel.setAimDistance( 12.7f );
    SW_EXPECT_TRUE( readAimDistanceVisibility( viewModel ) == WidgetVisibility::HitTestInvisible );
    SW_EXPECT_EQUAL( 12, viewModel._aimDistance );

    viewModel.setAimDistance( 0.0f ); // 조준을 풀거나 닿는 것이 없다
    SW_EXPECT_TRUE( readAimDistanceVisibility( viewModel ) == WidgetVisibility::Collapsed );
    SW_EXPECT_EQUAL( 0, viewModel._aimDistance );
}

SW_TEST_FILE_END()
