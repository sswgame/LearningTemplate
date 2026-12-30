// RefusedStatsDialogTest — 읽지 못한 통계 파일이 있으면 기동 때 버릴지 묻는 창이 열리고, [취소]는 파일을 두고 [버리기]만 덮는다(nogpu, 임시 폴더의 파일 저장소).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Screen/UIScreenStack.h"

#include "Game/Framework/Runtime/Base/Flow/IGameInstanceClientHook.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Progression/ProgressFileFixture.h"

SW_TEST_FILE_BEGIN( TestRefusedStatsDialog )

using namespace sw;

namespace
{
    struct RefusedStatsDialogTestInternal
    {
        /** @brief 맨 위 화면의 단추 @p pCommand 를 누릅니다. 화면이나 단추가 없으면 false 입니다. */
        [[nodiscard]] static bool press( UISubsystem& ui, const utf8* pCommand )
        {
            if ( ui.getScreenStack().getScreens().empty() )
                return false;
            UIScreen&     screen  = *ui.getScreenStack().getScreens().back();
            Widget* const pButton = screen.getTree().findWidgetByName( hashed_string( pCommand ) );
            return pButton != nullptr && screen.onCommand( hashed_string( pCommand ), *pButton );
        }
    };
} // namespace

/**
 * @brief [RefusedStatsDialogTest] 거절한 통계 파일이 있을 때만 창이 열리고 기본 포커스는 [취소]다. [취소]는 파일을 그대로 두고, [버리기]는 지금 값으로 덮어 다음 실행이 읽는다
 * @details 결함 자리: `discardRefusedStats` 를 부르는 배포 화면이 없어 깨진 `stats.bin` 은 손으로 지우기 전까지 실행마다 거절되고 통계가 저장되지 않았다.
 */
SW_TEST_CASE( RefusedStatsDialogTest, OnlyTheDiscardButtonOverwritesTheUnreadableFile )
{
    using Internal                       = RefusedStatsDialogTestInternal;
    IGameInstanceClientHook* const pHook = IGameInstanceClientHook::find();
    SW_REQUIRE_NOT_NULL( pHook );
    test::ProgressFileFixture fixture{ "progress_stats_dialog" };
    SW_REQUIRE_TRUE( fixture.loadStatSettings() );
    { const test::ProgressFileRun run{ fixture };
        SW_REQUIRE_TRUE( run._stats->initializeSubsystem() == SubsystemInitResult::Succeeded );
    } // 소멸이 통계 · 업적 파일을 한 번 쓴다
    vector<uint8> garbage;
    SW_REQUIRE_TRUE( fixture.corruptCloudFile( PlayerStatsSubsystem::kStatsCloudFile, garbage ) );

    SW_EXPECT_LOG( "LocalPlatformServices.CloudFileUnreadable" );
    SW_EXPECT_LOG( "PlayerStatsSubsystem.StatsUnreadable" );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        {
            test::ProgressFileRun run{ fixture };
            SW_REQUIRE_TRUE( run._scope.registerBorrowed( &uiSystem ) );
            SW_REQUIRE_TRUE( run._stats->initializeSubsystem() == SubsystemInitResult::Succeeded );
            SW_REQUIRE_TRUE( run._stats->hasRefusedStats() );

            pHook->offerRefusedStatsDiscard();
            SW_REQUIRE_EQUAL( size_t{ 1 }, uiSystem.getScreenStack().getScreens().size() );
            SW_EXPECT_TRUE( uiSystem.getScreenStack().getScreens().back()->getDesc()._defaultFocus == hashed_string( ConfirmDialogScreen::kCancelCommand ) );
            SW_REQUIRE_TRUE( Internal::press( uiSystem, ConfirmDialogScreen::kCancelCommand ) );
            SW_EXPECT_TRUE( run._stats->hasRefusedStats() );

            pHook->offerRefusedStatsDiscard(); // 다음 실행의 창
            SW_REQUIRE_TRUE( Internal::press( uiSystem, ConfirmDialogScreen::kAcceptCommand ) );
            SW_EXPECT_FALSE( run._stats->hasRefusedStats() );
        }
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );

    vector<uint8> kept;
    SW_REQUIRE_TRUE( FileUtil::readFile( fixture.makeCloudPath( PlayerStatsSubsystem::kStatsCloudFile ), kept ).has_value() );
    SW_EXPECT_FALSE( kept == garbage );
}

SW_TEST_FILE_END()
