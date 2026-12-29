// UIThemeSubsystemTest — 지금 테마를 고르는 차례: 기본이 아닌 사용자 설정(고대비) → 게임이 건 테마 → 기본 테마. 서비스만 만든다(nogpu).
#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestUIThemeSubsystem )

using namespace sw;

namespace
{
    /** @struct UIThemeSubsystemTestAccess @brief `UIThemeSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIThemeSubsystemTestAccess
    {
        static constexpr const utf8* kSetCatalog = "setCatalog";

        static void setCatalog( UIThemeSubsystem& self, const UIThemeCatalog& catalog ) { test::ReflectedMethod<void( const UIThemeCatalog& )>::call( self, kSetCatalog, catalog ); }
    };

    struct UIThemeSubsystemTestUtil
    {
        /** @brief 이름만 있는 테마 셋(기본 `default`)의 목록입니다. */
        static UIThemeCatalog makeCatalog()
        {
            UIThemeCatalog catalog;
            catalog._defaultTheme = hashed_string( "default" );
            for ( const utf8* const pName : { "default", "highcontrast", "pixel" } )
            {
                UIThemeDef theme;
                theme._name = hashed_string( pName );
                catalog._listTheme.push_back( theme );
            }
            return catalog;
        }
    };
    using Util = UIThemeSubsystemTestUtil;
} // namespace

/** @brief [UIThemeSubsystemTest] 게임 테마는 걸 때 · 풀 때 알리고, 풀면 기본 테마로 돌아온다. 목록에 없는 이름은 오류이고 건 테마를 바꾸지 않는다 */
SW_TEST_CASE( UIThemeSubsystemTest, GameThemeAppliesUntilReleased )
{
    GlobalVariableInfo* const pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_uiTheme" );
    SW_REQUIRE_NOT_NULL( pInfo );
    const test::ScopedGlobalVariableValue setting{ *pInfo, "default" };

    UIThemeSubsystem themes;
    UIThemeSubsystemTestAccess::setCatalog( themes, Util::makeCatalog() );
    uint32             changedCount = 0;
    const Subscription subscription = themes.onThemeChanged().add( SW_DELEGATE_LAMBDA( Delegate<void()>, [&changedCount]()
    { ++changedCount; } ) );

    SW_EXPECT_TRUE( themes.setGameTheme( hashed_string( "pixel" ) ) );
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "pixel" ) );
    SW_EXPECT_EQUAL( 1u, changedCount );

    SW_EXPECT_LOG( "UIThemeSubsystem.UnknownGameTheme" );
    SW_EXPECT_FALSE( themes.setGameTheme( hashed_string( "typo" ) ) );
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "pixel" ) );
    SW_EXPECT_EQUAL( 1u, changedCount );

    SW_EXPECT_TRUE( themes.setGameTheme( hashed_string{} ) );
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "default" ) );
    SW_EXPECT_EQUAL( 2u, changedCount );
}

/**
 * @brief [UIThemeSubsystemTest] 사용자가 고른 고대비가 게임 테마를 이기고, 설정을 기본으로 되돌리면 아직 걸린 게임 테마가 보인다
 * @details 변이: 게임 테마를 `setTheme` 으로 바로 걸면 고대비가 풀리고, 설정을 되돌렸을 때 기본 테마가 된다.
 */
SW_TEST_CASE( UIThemeSubsystemTest, UserHighContrastBeatsGameTheme )
{
    GlobalVariableInfo* const pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_uiTheme" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue setting{ *pInfo, "highcontrast" };

    UIThemeSubsystem themes;
    UIThemeSubsystemTestAccess::setCatalog( themes, Util::makeCatalog() );
    SW_EXPECT_TRUE( themes.setGameTheme( hashed_string( "pixel" ) ) );
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "highcontrast" ) );

    SW_REQUIRE_TRUE( setting.set( "default" ) );
    themes.syncSetting();
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "pixel" ) );

    SW_REQUIRE_TRUE( setting.set( "highcontrast" ) );
    themes.syncSetting();
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "highcontrast" ) );

    SW_EXPECT_TRUE( themes.setGameTheme( hashed_string{} ) );
    SW_EXPECT_TRUE( themes.getThemeName() == hashed_string( "highcontrast" ) );
}

SW_TEST_FILE_END()
