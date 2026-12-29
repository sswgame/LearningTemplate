// DebugOverlaySubsystem — 그릴 줄은 키 사전순이고 float 은 소수 둘째 자리, 빈 문자열은 빠진다.
#include "pch.h"

#include "Engine/System/Console/DebugOverlaySubsystem.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct DebugOverlaySubsystemTestAccess @brief `DebugOverlaySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebugOverlaySubsystemTestAccess
    {
        static void setString( DebugOverlaySubsystem& self, const hashed_string& key, string_view value )
        {
            self._stringMap[key] = string( value );
        }

        static void remove( DebugOverlaySubsystem& self, const hashed_string& key )
        {
            self._floatMap.erase( key );
            self._stringMap.erase( key );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDebugOverlaySubsystem )

using namespace sw;

/**
 * @brief [DebugOverlayStateTest] 그릴 줄은 키 사전순이고 float 은 소수 둘째 자리, 빈 문자열은 빠진다
 * @details 에디터 게임 뷰가 이 줄을 그대로 그린다. 순서가 맵 순서를 따르면 프레임마다 줄이 뒤섞여 읽을 수 없다.
 */
SW_TEST_CASE( DebugOverlayStateTest, RowsAreSortedAndFormatted )
{
    DebugOverlaySubsystem overlay;
    overlay.setFloat( "hud.fade", 0.5f );
    DebugOverlaySubsystemTestAccess::setString( overlay, "hud.dialogue", "Hello" );
    overlay.setFloat( "arena.wave", 3.0f );
    DebugOverlaySubsystemTestAccess::setString( overlay, "empty", "" );

    vector<DebugOverlayRow> rows;
    overlay.collectRows( rows );
    SW_REQUIRE_EQUAL( size_t( 3 ), rows.size() );
    SW_EXPECT_EQUAL( string( "arena.wave" ), rows[0]._key );
    SW_EXPECT_EQUAL( string( "3.00" ), rows[0]._value );
    SW_EXPECT_EQUAL( string( "hud.dialogue" ), rows[1]._key );
    SW_EXPECT_EQUAL( string( "Hello" ), rows[1]._value );
    SW_EXPECT_EQUAL( string( "hud.fade" ), rows[2]._key );
    SW_EXPECT_EQUAL( string( "0.50" ), rows[2]._value );

    DebugOverlaySubsystemTestAccess::remove( overlay, "hud.fade" );
    DebugOverlaySubsystemTestAccess::remove( overlay, "hud.dialogue" );
    overlay.collectRows( rows );
    SW_REQUIRE_EQUAL( size_t( 1 ), rows.size() );
    SW_EXPECT_EQUAL( string( "arena.wave" ), rows[0]._key );
}

SW_TEST_FILE_END()
