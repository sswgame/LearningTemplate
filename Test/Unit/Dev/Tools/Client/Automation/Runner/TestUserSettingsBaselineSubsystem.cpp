// UserSettingsBaselineSubsystemTest — 자동화 단계 경계의 사용자 설정 되돌리기(핸들러 대상 · 대상 없는 값 · 보류 · 확인 대기)와, 무인 실행의 기동 통보에서만 기준을 뜨는지(nogpu).
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"

#include "Dev/Tools/Client/Automation/Runner/UserSettingsBaselineSubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/UserSettings/UserSettingsSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestUserSettingsBaselineSubsystem )

using namespace sw;

namespace
{
    template <typename TName>
    constexpr UnboundPrivateField kBaselineTestField{};
    template <>
    constexpr PrivateField<&UserSettingsSubsystem::_onEvent> kBaselineTestField<struct BaselineTestEvent>{};

    /** @brief 핸들러가 마지막으로 받은 값을 적어 두는 대상입니다. */
    struct BaselineHandlerTestState
    {
        string _lastValue{};
        uint32 _callCount{ 0 };
        bool   _bLastStartup{ true };

        bool apply( const UserSettingApplyParams& context )
        {
            _lastValue    = string( context._value );
            _bLastStartup = context._bStartup;
            ++_callCount;
            return true;
        }
    };

    constexpr const char* kBaselineSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"test\"/>"
                                               "<Setting id=\"test.handled\" category=\"test\" type=\"String\" default=\"\" targetType=\"Handler\" target=\"test.sink\"/>"
                                               "<Setting id=\"test.plain\" category=\"test\" type=\"Bool\" default=\"true\"/>"
                                               "<Setting id=\"test.mode\" category=\"test\" type=\"Enum\" default=\"a\" confirm=\"15\"><Option value=\"a\"/><Option value=\"b\"/></Setting>"
                                               "</UserSettingsSchema>";

    /** @brief 스키마를 읽은 사용자 설정과 그 기준입니다. 엔진 기동 자리의 통보는 `finishStartup` 이 낸다. */
    struct BaselineTestScene
    {
        CommandLine                             _commandLine;
        UserSettingsSubsystem                   _manager;
        BaselineHandlerTestState                _handled;
        Subscription                            _registration;
        optional<UserSettingsBaselineSubsystem> _baseline;

        explicit BaselineTestScene( const utf8* pRunArgument )
        {
            _commandLine.initialize();
            utf8* argv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( pRunArgument ) };
            _commandLine.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
            _registration = UserSettingsSubsystemTestAccess::getRegistry( _manager ).registerHandler( hashed_string( "test.sink" ),
                                                                                                      SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &BaselineHandlerTestState::apply, &_handled ) );
            SW_EXPECT_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( _manager, kBaselineSchemaXML, "test" ) );
            _baseline.emplace( _manager, _commandLine );
        }

        void finishStartup() { kBaselineTestField<BaselineTestEvent>.edit( _manager ).broadcast( UserSettingEvent{ {}, UserSettingEventType::StartupApplied } ); }
    };
} // namespace

/** @brief [UserSettingsBaselineSubsystemTest] 단계 경계는 앞 단계가 바꾼 확정 값을 기준으로 되돌리고 핸들러 대상에도 다시 넣는다 — 바뀐 것이 없으면 아무것도 부르지 않는다 */
SW_TEST_CASE( UserSettingsBaselineSubsystemTest, RestoresChangedSettingsAndTheirTargets )
{
    BaselineTestScene scene( "-unattended" );
    SW_EXPECT_EQUAL( uint32( 0 ), scene._baseline->restore() ); // 기준이 없으면 아무 일도 없다
    scene.finishStartup();

    SW_EXPECT_TRUE( scene._manager.setPendingValue( hashed_string( "test.handled" ), "changed" ) == UserSettingSetResult::Accepted );
    SW_EXPECT_TRUE( scene._manager.setPendingValue( hashed_string( "test.plain" ), "false" ) == UserSettingSetResult::Accepted );
    (void)scene._manager.applyPending();
    SW_EXPECT_TRUE( scene._handled._lastValue == "changed" );

    const uint32 callsBefore = scene._handled._callCount;
    SW_EXPECT_EQUAL( uint32( 2 ), scene._baseline->restore() );
    SW_EXPECT_TRUE( scene._manager.getValue( hashed_string( "test.handled" ) ) == "" );
    SW_EXPECT_TRUE( scene._manager.getValue( hashed_string( "test.plain" ) ) == "true" );
    SW_EXPECT_EQUAL( callsBefore + 1, scene._handled._callCount );
    SW_EXPECT_TRUE( scene._handled._lastValue.empty() );
    SW_EXPECT_FALSE( scene._handled._bLastStartup ); // 핸들러 대상은 메뉴에서 바꾼 것처럼 넣는다(빈 값 = 기본으로 돌아가기가 듣는다)

    SW_EXPECT_EQUAL( uint32( 0 ), scene._baseline->restore() );
    SW_EXPECT_EQUAL( callsBefore + 1, scene._handled._callCount );
}

/** @brief [UserSettingsBaselineSubsystemTest] 보류만 한 값(`Immediate` 미리 보기로 이미 대상에 들어간 값)도 되돌린다 */
SW_TEST_CASE( UserSettingsBaselineSubsystemTest, RestoresPendingPreview )
{
    BaselineTestScene scene( "-unattended" );
    scene.finishStartup();
    SW_EXPECT_TRUE( scene._manager.setPendingValue( hashed_string( "test.plain" ), "false" ) == UserSettingSetResult::Accepted );
    SW_EXPECT_TRUE( scene._manager.isPending( hashed_string( "test.plain" ) ) );
    SW_EXPECT_EQUAL( uint32( 1 ), scene._baseline->restore() );
    SW_EXPECT_FALSE( scene._manager.hasPendingChanges() );
    SW_EXPECT_TRUE( scene._manager.getValue( hashed_string( "test.plain" ) ) == "true" );
}

/** @brief [UserSettingsBaselineSubsystemTest] 확인을 기다리는 값도 되돌리고 카운트다운을 함께 끝낸다 */
SW_TEST_CASE( UserSettingsBaselineSubsystemTest, RestoresUnconfirmedValueAndEndsCountdown )
{
    BaselineTestScene   scene( "-unattended" );
    const hashed_string settingID( "test.mode" );
    scene.finishStartup();
    SW_EXPECT_TRUE( scene._manager.setPendingValue( settingID, "b" ) == UserSettingSetResult::Accepted );
    SW_EXPECT_TRUE( scene._manager.applyPending()._bAwaitingConfirm );
    SW_EXPECT_EQUAL( uint32( 1 ), scene._baseline->restore() );
    SW_EXPECT_FALSE( scene._manager.isAwaitingConfirm() );
    SW_EXPECT_TRUE( scene._manager.getAppliedValue( settingID ) == "a" );
}

/** @brief [UserSettingsBaselineSubsystemTest] 사람이 켠 실행은 기준을 뜨지 않아 되돌리기가 사용자의 값을 건드리지 않는다 */
SW_TEST_CASE( UserSettingsBaselineSubsystemTest, AttendedRunKeepsUserValues )
{
    BaselineTestScene scene( "W=1920" );
    scene.finishStartup();
    SW_EXPECT_TRUE( scene._manager.setPendingValue( hashed_string( "test.plain" ), "false" ) == UserSettingSetResult::Accepted );
    (void)scene._manager.applyPending();
    SW_EXPECT_EQUAL( uint32( 0 ), scene._baseline->restore() );
    SW_EXPECT_TRUE( scene._manager.getValue( hashed_string( "test.plain" ) ) == "false" );
}

SW_TEST_FILE_END()
