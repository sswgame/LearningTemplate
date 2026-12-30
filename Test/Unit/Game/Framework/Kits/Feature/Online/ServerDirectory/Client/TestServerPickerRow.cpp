// ServerPickerRowTest — 서버 고르기 화면의 줄 위젯: 받지 않는 서버의 단추는 꺼지고 글에 지역 · 혼잡 · 상태가 보이며, 같은 줄을 다른 서버에 다시 이어도 앞 값이 남지 않는다(가상 목록이 줄을 다시 쓴다). 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Memory/WeakRef.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Widget/ButtonWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Client/ServerBrowserScreen.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryTypes.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestServerPickerRow )

using namespace sw;

namespace
{
    /** @struct ServerBrowserScreenTestAccess @brief `ServerBrowserScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerBrowserScreenTestAccess
    {
        static constexpr const utf8* kMakeRow = "makeRow";
        static constexpr const utf8* kBindRow = "bindRow";

        static unique_ptr<Widget> makeRow() { return test::ReflectedMethod<unique_ptr<Widget>()>::callStatic<ServerBrowserScreen>( kMakeRow ); }
        static void               bindRow( Widget& row, const ServerListEntry& server ) { test::ReflectedMethod<void( Widget&, const ServerListEntry& )>::callStatic<ServerBrowserScreen>( kBindRow, row, server ); }
    };

    struct ServerPickerRowTestUtil
    {
        static ServerListEntry makeServer( const utf8* pRegion, uint8 fillPercent, ServerState state )
        {
            ServerListEntry server;
            server._region      = pRegion;
            server._fillPercent = fillPercent;
            server._state       = state;
            return server;
        }
    };
    using Util = ServerPickerRowTestUtil;
} // namespace

/** @brief [ServerPickerRowTest] 줄 하나를 두 서버에 차례로 이으면 글과 켜짐이 그 서버의 것이다. 줄은 키와 인자를 들므로 보이는 글은 표로 푼 글이다 */
SW_TEST_CASE( ServerPickerRowTest, ReusedRowShowsTheServerItIsBoundTo )
{
    LocalizationSubsystem localization; // 엔진 표(engine.strings.xml)와 같은 원문 서식
    localization.setString( "en", hashed_string( "ServerPicker.Row" ), "{region}  {fill}%  {state}" );
    localization.setString( "en", hashed_string( "Enum.ServerState.Open" ), "open" );
    localization.setString( "en", hashed_string( "Enum.ServerState.Maintenance" ), "maintenance" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );
    unique_ptr<Widget>  row    = ServerBrowserScreenTestAccess::makeRow();
    const ButtonWidget& button = static_cast<const ButtonWidget&>( *row );
    SW_REQUIRE_EQUAL( 1u, button.getChildCount() );
    const TextWidget& label = static_cast<const TextWidget&>( *button.getChild( 0 ) );

    ServerBrowserScreenTestAccess::bindRow( *row, Util::makeServer( "eu", 40, ServerState::Open ) );
    SW_EXPECT_TRUE( row->isEnabled() );
    SW_EXPECT_EQUAL( string( "eu  40%  open" ), LocalizedText::resolve( &localization, label.getText() ) );

    ServerBrowserScreenTestAccess::bindRow( *row, Util::makeServer( "us", 95, ServerState::Maintenance ) );
    SW_EXPECT_FALSE( row->isEnabled() );
    SW_EXPECT_EQUAL( string( "us  95%  maintenance" ), LocalizedText::resolve( &localization, label.getText() ) );
}

/** @brief [ServerPickerRowTest] 화면이 든 약한 참조는 모델이 사라지면 빈다 — 화면(엔진 UI 소유)이 게임 쪽 모델보다 오래 살아도 사라진 모델을 부르지 않는다 */
SW_TEST_CASE( ServerPickerRowTest, ScreenReferenceEmptiesWhenTheModelIsDestroyed )
{
    WeakRef<ServerList> reference;
    {
        ServerList model;
        reference = WeakRef<ServerList>{ model };
        SW_EXPECT_TRUE( reference.get() == &model );
    }
    SW_EXPECT_NULL( reference.get() );
}

SW_TEST_FILE_END()
