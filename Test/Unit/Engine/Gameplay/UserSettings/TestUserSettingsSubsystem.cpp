// UserSettingsSubsystem — 확인 대기의 되돌릴 값, 설정 하나만 확정하기, 언어 설정 빈 값("게임 기본")으로 돌아가기, 해상도 선택지를 읽는 때, 핸들러 레지스트리 콜백이 자기 줄을 지울 때(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestRunner.h"
#include "Unit/Engine/Gameplay/UserSettings/UserSettingsSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Window/FakeWindow.h"
#include "Unit/Engine/Text/Localization/LocalizationSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestUserSettingsSubsystem )

using namespace sw;

namespace
{
    /** @brief 핸들러가 마지막으로 받은 값을 적어 두는 대상입니다. */
    struct UserSettingsHandlerTestState
    {
        string _lastValue{};
        uint32 _callCount{ 0 };

        bool apply( const UserSettingApplyParams& context )
        {
            _lastValue    = string( context._value );
            ++_callCount;
            return true;
        }
    };

    constexpr const char* kHandlerSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"test\"/>"
                                            "<Setting id=\"test.handled\" category=\"test\" type=\"String\" default=\"\" targetType=\"Handler\" target=\"test.sink\"/>"
                                            "<Setting id=\"test.plain\" category=\"test\" type=\"Bool\" default=\"true\"/>"
                                            "</UserSettingsSchema>";

    constexpr const char* kConfirmSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"test\"/>"
                                              "<Setting id=\"test.mode\" category=\"test\" type=\"Enum\" default=\"a\" confirm=\"15\"><Option value=\"a\"/><Option value=\"b\"/><Option value=\"c\"/></Setting>"
                                              "</UserSettingsSchema>";

    constexpr const char* kLanguageSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"language\"/>"
                                               "<Setting id=\"language.text\" category=\"language\" type=\"Enum\" default=\"\" optionsFrom=\"localization.languages\" apply=\"Immediate\" "
                                               "targetType=\"Handler\" target=\"localization.language\"/>"
                                               "</UserSettingsSchema>";

    constexpr const char* kResolutionSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"display\"/>"
                                                 "<Setting id=\"display.resolution\" category=\"display\" type=\"Enum\" default=\"1280x720\" optionsFrom=\"display.resolutions\" "
                                                 "targetType=\"Handler\" target=\"display.resolution\"><Option value=\"1280x720\"/></Setting>"
                                                 "</UserSettingsSchema>";

    /** @brief 모니터 하나를 내고 모드를 열거한 수를 세는 창입니다. */
    class MonitorCountingWindow final : public FakeWindow
    {
    public:
        int2           _largest{ 1920, 1080 };
        mutable uint32 _enumerateCount{ 0 };

        bool tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const override
        {
            ++_enumerateCount;
            WindowMonitor monitor;
            monitor._listResolution = { int2{ 1280, 720 }, _largest };
            outListMonitor.clear();
            outListMonitor.push_back( std::move( monitor ) );
            return true;
        }
        /** @brief 더 큰 모니터로 바뀐 것처럼 합니다(Win32 `WM_DISPLAYCHANGE`). */
        void simulateMonitorChange( const int2& largest )
        {
            _largest = largest;
            notifyMonitorsChanged();
        }
    };

    /** @brief 부르면 자기 구독을 풀고 자기 표지를 적는 콜백입니다. 세 델리게이트가 같은 형식을 품어, 지운 줄 자리로 당겨진 뒤 줄의 표지가 읽히면 드러난다. */
    struct SelfReleasingCallback
    {
        Subscription* _pOwn;
        int32         _tag;
        int32*        _pSeen;

        void run() const
        {
            _pOwn->reset();
            *_pSeen = _tag;
        }
    };

    UserSettingHandlerDelegate makeSelfReleasingHandler( const SelfReleasingCallback& callback )
    {
        return SW_DELEGATE_LAMBDA( UserSettingHandlerDelegate, [callback]( const UserSettingApplyParams& )
        {
            callback.run();
            return true;
        } );
    }

    UserSettingValueFilterDelegate makeSelfReleasingFilter( const SelfReleasingCallback& callback )
    {
        return SW_DELEGATE_LAMBDA( UserSettingValueFilterDelegate, [callback]( string_view )
        {
            callback.run();
            return true;
        } );
    }

    UserSettingOptionProviderDelegate makeSelfReleasingProvider( const SelfReleasingCallback& callback )
    {
        return SW_DELEGATE_LAMBDA( UserSettingOptionProviderDelegate, [callback]( vector<UserSettingOption>& )
        { callback.run(); } );
    }
} // namespace

/** @brief [UserSettingsConfirmTest] 확인 대기 중에 다시 바꿔도 되돌릴 값은 처음 확정 값이다. 사용자 파일 읽기는 카운트다운과 되돌릴 값을 함께 끝낸다 */
SW_TEST_CASE( UserSettingsConfirmTest, HeldValueLivesAndEndsWithTheCountdown )
{
    const hashed_string   settingID( "test.mode" );
    UserSettingsSubsystem manager;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kConfirmSchemaXML, "test" ) );
    const auto applyMode = [&manager, &settingID]( string_view value )
    {
        SW_EXPECT_TRUE( manager.setPendingValue( settingID, value ) == UserSettingSetResult::Accepted );
        SW_EXPECT_TRUE( manager.applyPending()._bAwaitingConfirm );
    };

    applyMode( "b" );
    applyMode( "c" );
    manager.update( RealSeconds{ 20.0f } );
    SW_EXPECT_FALSE( manager.isAwaitingConfirm() );
    SW_EXPECT_TRUE( manager.getAppliedValue( settingID ) == "a" );

    applyMode( "b" );
    SW_EXPECT_TRUE( UserSettingsSubsystemTestAccess::loadUserFromDetachedText( manager, R"({ "versions": { "engine": 1 }, "values": { "test.mode": "c" } })", "test" ) == UserSettingsFileReadResult::Read );
    SW_EXPECT_FALSE( manager.isAwaitingConfirm() );
    manager.update( RealSeconds{ 20.0f } );
    SW_EXPECT_TRUE( manager.getAppliedValue( settingID ) == "c" );
}

/** @brief [UserSettingsLanguageTest] 언어 설정의 빈 값은 "게임 기본 언어" 다 — 다른 언어를 골랐다가 빈 값을 고르면 처음 정한 언어로 돌아온다 */
SW_TEST_CASE( UserSettingsLanguageTest, EmptyLanguageReturnsToStartupLanguage )
{
    LocalizationSubsystem localization;
    const hashed_string   key( "GREETING" );
    localization.setString( "en", key, "Hello" );
    localization.setString( "fr", key, "Bonjour" );
    LocalizationSubsystemTestAccess::setStartupLanguage( localization, "en" ); // 기동(`initialize`)이 고른 게임 기본 언어 자리
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );

    UserSettingsSubsystem manager;
    UserSettingsTargets   targets;
    targets._pLocalizationManager = &localization;
    UserSettingsSubsystemTestAccess::initialize( manager, targets );
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kLanguageSchemaXML, "test" ) );

    const hashed_string settingID( "language.text" );
    SW_EXPECT_TRUE( manager.setPendingValue( settingID, "fr" ) == UserSettingSetResult::Accepted );
    (void)manager.applyPending();
    SW_EXPECT_TRUE( localization.getCurrentLanguage() == "fr" );
    SW_EXPECT_TRUE( localization.getStartupLanguage() == "en" ); // 사용자가 고른 언어는 기본을 바꾸지 않는다
    SW_EXPECT_TRUE( LocalizationSubsystemTestAccess::getUserLanguage( localization ) == "fr" ); // 게임을 다시 시작할 때 `initialize` 가 쓴다

    SW_EXPECT_TRUE( manager.setPendingValue( settingID, "" ) == UserSettingSetResult::Accepted );
    (void)manager.applyPending();
    SW_EXPECT_TRUE( localization.getCurrentLanguage() == "en" );
    SW_EXPECT_TRUE( LocalizationSubsystemTestAccess::getUserLanguage( localization ).empty() );
    UserSettingsSubsystemTestAccess::shutdown( manager );
}

/** @brief [UserSettingsApplyValueTest] 설정 하나만 확정한다 — 다른 설정의 보류 값은 그대로 보류다(시점 순환 키가 메뉴의 보류를 확정하지 않는다) */
SW_TEST_CASE( UserSettingsApplyValueTest, AppliesOnlyThatSetting )
{
    UserSettingsSubsystem        manager;
    UserSettingsHandlerTestState testState;
    const Subscription           registration = UserSettingsSubsystemTestAccess::getRegistry( manager ).registerHandler( hashed_string( "test.sink" ),
                                                                                                                         SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsHandlerTestState::apply, &testState ) );
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kHandlerSchemaXML, "test" ) );
    SW_EXPECT_TRUE( manager.setPendingValue( hashed_string( "test.plain" ), "false" ) == UserSettingSetResult::Accepted );

    SW_EXPECT_TRUE( manager.applyValue( hashed_string( "test.handled" ), "chosen" ) == UserSettingSetResult::Accepted );
    SW_EXPECT_TRUE( testState._lastValue == "chosen" );
    SW_EXPECT_TRUE( manager.getAppliedValue( hashed_string( "test.handled" ) ) == "chosen" );
    SW_EXPECT_TRUE( manager.isPending( hashed_string( "test.plain" ) ) ); // 남의 보류는 그대로
    SW_EXPECT_TRUE( manager.getAppliedValue( hashed_string( "test.plain" ) ) == "true" );

    SW_EXPECT_TRUE( manager.applyValue( hashed_string( "test.handled" ), "chosen" ) == UserSettingSetResult::Unchanged );
    SW_EXPECT_TRUE( manager.applyValue( hashed_string( "test.missing" ), "x" ) == UserSettingSetResult::Unknown );
}

/** @brief [UserSettingsSaveTest] 저장은 다른 스레드가 쓰지만 종료가 남은 쓰기를 마치고, 잇따른 저장은 맡긴 차례를 지켜 마지막 값이 파일에 남는다 */
SW_TEST_CASE( UserSettingsSaveTest, ShutdownFinishesQueuedWritesInOrder )
{
    const AbsolutePath    path = test::TestRunner::makeScratchPath( "usersettings.json" );
    const hashed_string   settingID( "test.mode" );
    UserSettingsSubsystem manager;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kConfirmSchemaXML, "test" ) );
    manager.setUserFilePath( path );
    for ( const utf8* pValue : { "b", "c" } )
    {
        SW_EXPECT_TRUE( manager.setPendingValue( settingID, pValue ) == UserSettingSetResult::Accepted );
        (void)manager.applyPending(); // 확인 전이라 옛 값을 쓴다
        manager.confirmChanges();     // 새 값을 쓴다
    }
    UserSettingsSubsystemTestAccess::shutdown( manager );

    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    UserSettingsSubsystem reloaded;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( reloaded, kConfirmSchemaXML, "test" ) );
    SW_EXPECT_TRUE( UserSettingsSubsystemTestAccess::loadUserFromDetachedText( reloaded, text, "test" ) == UserSettingsFileReadResult::Read );
    SW_EXPECT_TRUE( reloaded.getAppliedValue( settingID ) == "c" );
}

/** @brief [UserSettingsResolutionTest] 해상도 선택지는 호스트의 프레임 시작이 모니터가 바뀐 때만 읽어 둔다 — 설정 화면이 선택지를 물을 때는 열거하지 않는다 */
SW_TEST_CASE( UserSettingsResolutionTest, MonitorModesAreReadAtFrameStartNotByTheMenu )
{
    const hashed_string   settingID( "display.resolution" );
    UserSettingsSubsystem manager;
    UserSettingsSubsystemTestAccess::initialize( manager, UserSettingsTargets{} );
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, kResolutionSchemaXML, "test" ) );
    MonitorCountingWindow window;

    manager.applyDisplayRequest( nullptr, window );
    manager.applyDisplayRequest( nullptr, window );
    SW_EXPECT_EQUAL( 1u, window._enumerateCount );
    vector<UserSettingOption> listChoice;
    manager.collectChoices( settingID, listChoice );
    SW_EXPECT_TRUE( UserSettingOption::find( listChoice, "1920x1080" ) != nullptr );
    SW_EXPECT_EQUAL( 1u, window._enumerateCount );

    window.simulateMonitorChange( int2{ 2560, 1440 } );
    manager.applyDisplayRequest( nullptr, window );
    SW_EXPECT_EQUAL( 2u, window._enumerateCount );
    manager.collectChoices( settingID, listChoice );
    SW_EXPECT_TRUE( UserSettingOption::find( listChoice, "2560x1440" ) != nullptr );
    SW_EXPECT_TRUE( UserSettingOption::find( listChoice, "1920x1080" ) == nullptr );
    UserSettingsSubsystemTestAccess::shutdown( manager );
}

/**
 * @brief [UserSettingsHandlerRegistryTest] 결함: 필터 · 선택지 공급자를 벡터 줄 안에서 제자리로 불러, 콜백이 자기 구독을 풀면 뒤 줄이 그 자리로 당겨진 채 실행이 이어졌다.
 *        핸들러 · 필터 · 공급자 모두 사본을 부르므로 콜백은 끝까지 자기 값을 읽는다
 */
SW_TEST_CASE( UserSettingsHandlerRegistryTest, CallbackMayReleaseItsOwnEntry )
{
    UserSettingsHandlerRegistry registry;
    const hashed_string         firstName( "test.first" );
    const hashed_string         secondName( "test.second" );
    int32                       seen = 0;

    {
        Subscription first;
        Subscription second;
        first  = registry.registerHandler( firstName, makeSelfReleasingHandler( { &first, 1, &seen } ) );
        second = registry.registerHandler( secondName, makeSelfReleasingHandler( { &second, 2, &seen } ) );
        SW_EXPECT_TRUE( registry.invokeHandler( firstName, UserSettingApplyParams{} ) );
        SW_EXPECT_EQUAL( int32( 1 ), seen );
        SW_EXPECT_FALSE( registry.hasHandler( firstName ) );
        SW_EXPECT_TRUE( registry.hasHandler( secondName ) );
    }

    {
        Subscription first;
        Subscription second;
        first  = registry.registerHandler( firstName, {}, makeSelfReleasingFilter( { &first, 3, &seen } ) );
        second = registry.registerHandler( secondName, {}, makeSelfReleasingFilter( { &second, 4, &seen } ) );
        SW_EXPECT_TRUE( registry.canAcceptValue( firstName, "x" ) );
        SW_EXPECT_EQUAL( int32( 3 ), seen );
        SW_EXPECT_FALSE( registry.hasHandler( firstName ) );
    }

    {
        Subscription first;
        Subscription second;
        first  = registry.registerOptionProvider( firstName, makeSelfReleasingProvider( { &first, 5, &seen } ) );
        second = registry.registerOptionProvider( secondName, makeSelfReleasingProvider( { &second, 6, &seen } ) );
        vector<UserSettingOption> listChoice;
        SW_EXPECT_TRUE( registry.collectChoices( firstName, listChoice ) );
        SW_EXPECT_EQUAL( int32( 5 ), seen );
        SW_EXPECT_FALSE( registry.hasOptionProvider( firstName ) );
        SW_EXPECT_TRUE( registry.hasOptionProvider( secondName ) );
    }
}

/** @brief [UserSettingsHandlerRegistryTest] 엔진 핸들러 · 공급자를 덮은 모듈의 등록이 풀리면 엔진 것으로 돌아간다(덮을 때 엔진 것을 버리면 그 설정이 대상을 잃는다) */
SW_TEST_CASE( UserSettingsHandlerRegistryTest, ReleasedOverrideRestoresEarlierEntry )
{
    UserSettingsHandlerRegistry  registry;
    const hashed_string          name( "test.shared" );
    UserSettingsHandlerTestState engineState;
    UserSettingsHandlerTestState moduleState;
    const Subscription           engineHandler = registry.registerHandler( name, SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsHandlerTestState::apply, &engineState ) );
    Subscription                 moduleHandler = registry.registerHandler( name, SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsHandlerTestState::apply, &moduleState ) );
    SW_EXPECT_TRUE( registry.invokeHandler( name, UserSettingApplyParams{} ) );
    moduleHandler.reset();
    SW_EXPECT_TRUE( registry.invokeHandler( name, UserSettingApplyParams{} ) );
    SW_EXPECT_EQUAL( uint32( 1 ), moduleState._callCount );
    SW_EXPECT_EQUAL( uint32( 1 ), engineState._callCount );

    int32              seen           = 0;
    const Subscription engineProvider = registry.registerOptionProvider( name, SW_DELEGATE_LAMBDA( UserSettingOptionProviderDelegate, [&seen]( vector<UserSettingOption>& )
    { seen = 1; } ) );
    Subscription       moduleProvider = registry.registerOptionProvider( name, SW_DELEGATE_LAMBDA( UserSettingOptionProviderDelegate, [&seen]( vector<UserSettingOption>& )
    { seen = 2; } ) );
    moduleProvider.reset();
    vector<UserSettingOption> listChoice;
    SW_EXPECT_TRUE( registry.collectChoices( name, listChoice ) );
    SW_EXPECT_EQUAL( int32( 1 ), seen );
}

SW_TEST_FILE_END()
