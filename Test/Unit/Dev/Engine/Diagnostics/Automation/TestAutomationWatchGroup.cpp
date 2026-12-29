// AutomationWatchGroupTest — 감시 값 묶음은 `<묶음>.` 으로 시작하는 씬 감시 값만 모은다(디버그 HUD 범주가 보이는 것, nogpu).
#include "pch.h"

#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/Pack/PackHeader.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Text/Localization/LocalizationSubsystemTestAccess.h"
#include "Unit/Engine/Text/Localization/LocalizationTestUtil.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAutomationWatchGroup )

using namespace sw;

namespace
{
    bool readOne( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
    {
        outValue.setNumber( 1.0 );
        return true;
    }

    template <typename T, typename = void>
    struct CanSetNumber : std::false_type
    {
    };
    template <typename T>
    struct CanSetNumber<T, std::void_t<decltype( std::declval<AutomationWatchValue&>().setNumber( std::declval<T>() ) )>> : std::true_type
    {
    };
    static_assert( CanSetNumber<float64>::value && CanSetNumber<int32>::value, "numbers go through setNumber" );
    static_assert( CanSetNumber<PackLayoutMode>::value == false, "an enum must not reach setNumber - its number shifts when an enumerator is added" );

    bool readQuery( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
    {
        outValue.setNumber( 2.0 );
        return true;
    }

    bool readNaN( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
    {
        outValue.setNumber( std::numeric_limits<float64>::quiet_NaN() );
        return true;
    }

    bool readInfinity( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
    {
        outValue.setNumber( std::numeric_limits<float64>::infinity() );
        return true;
    }
} // namespace

/** @brief [AutomationWatchGroupTest] 앞만 같은 이름 · 대상이 필요한 값 · 바깥 일을 따르는 값은 빠진다 */
SW_TEST_CASE( AutomationWatchGroupTest, OnlySceneWatchesOfTheGroup )
{
    const AutomationWatchRegistration watchArray[] = {
        {     "WatchGroupTest.A", "", &readOne,    nullptr, false, false, false, nullptr, nullptr, false, AutomationReadSource::Simulation},
        {     "WatchGroupTest.B", "",  nullptr, &readQuery, false, false, false, nullptr, nullptr, false, AutomationReadSource::Simulation},
        {     "WatchGroupTest.C", "", &readOne,    nullptr, false, false,  true, nullptr, nullptr, false, AutomationReadSource::Simulation},
        {"WatchGroupTestOther.D", "", &readOne,    nullptr, false, false, false, nullptr, nullptr, false, AutomationReadSource::Simulation},
    };
    Subscription registrations[SW_COUNT_OF( watchArray )];
    for ( size_t index = 0; index < SW_COUNT_OF( watchArray ); ++index )
    {
        registrations[index] = AutomationWatchRegistry::subscribeEntry( &watchArray[index] );
        SW_EXPECT_TRUE( registrations[index].isActive() );
    }
    vector<const AutomationWatchRegistration*> watchList;
    AutomationWatchRegistry::collectSceneWatches( "WatchGroupTest", watchList );
    for ( Subscription& registration : registrations )
    {
        registration.reset();
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), watchList.size() );
    SW_EXPECT_TRUE( watchList[0] == &watchArray[0] );
}

/**
 * @brief [AutomationWatchGroupTest] 유한하지 않은 수(NaN · 무한)를 낸 감시 값은 값이 없고 까닭 글을 남긴다. 유한한 수는 그대로 읽는다
 * @details 변이: 읽기가 NaN 을 그대로 넘기면 `differsFrom` 이 늘 통과하고 `<Record>` 의 "nan" 글끼리 같다고 본다.
 */
SW_TEST_CASE( AutomationWatchGroupTest, NonFiniteNumberIsNoValue )
{
    const AutomationWatchQuery        query = AutomationWatchQuery::make( nullptr, {}, {} );
    const AutomationWatchRegistration finite{ "WatchFiniteTest.A", "", &readOne, nullptr, false, false, false, nullptr, nullptr, false, AutomationReadSource::Simulation };
    AutomationWatchValue              value;
    SW_REQUIRE_TRUE( AutomationWatchRegistry::read( finite, query, value ) );
    SW_EXPECT_EQUAL( 1.0, value._number );

    const AutomationWatchRegistration notANumber{ "WatchFiniteTest.B", "", &readNaN, nullptr, false, false, false, nullptr, nullptr, false, AutomationReadSource::Simulation };
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( notANumber, query, value ) );
    SW_EXPECT_TRUE( value._bText );
    SW_EXPECT_TRUE( value.getText().find( "유한하지 않은" ) != string::npos );

    const AutomationWatchRegistration infinite{ "WatchFiniteTest.C", "", nullptr, &readInfinity, false, false, false, nullptr, nullptr, false, AutomationReadSource::Simulation };
    AutomationWatchValue              infiniteValue;
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( infinite, query, infiniteValue ) );
    SW_EXPECT_TRUE( infiniteValue._bText );
}

/** @brief [AutomationWatchGroupTest] 열거 값은 열거자 이름 글이고, 이름이 없는 값은 그 사실을 적은 글이다(번호를 내지 않는다) */
SW_TEST_CASE( AutomationWatchGroupTest, EnumValueIsEnumeratorName )
{
    AutomationWatchValue value;
    value.setEnum( CompressionCodecType::Zlib );
    SW_EXPECT_TRUE( value._bText );
    SW_EXPECT_EQUAL( string( "Zlib" ), value.getText() );
    value.setEnum( static_cast<CompressionCodecType>( 7 ) );
    SW_EXPECT_TRUE( value._bText );
    SW_EXPECT_TRUE( value.getText().find( "no ENUM() name" ) != string::npos );
}

/**
 * @brief [AutomationWatchGroupTest] 글 칸은 뷰모델 글 칸과 같은 꼴을 받는다 — 현지화 메시지는 화면처럼 풀고, `literal` 은 그 글이며, 맨 글(식별자)은 그대로다
 * @details 변이: `setText` 가 메시지를 그대로 담으면 구분 문자가 든 본문이 시나리오의 `is` 와 어긋난다.
 */
SW_TEST_CASE( AutomationWatchGroupTest, TextSlotResolvesLocalizedMessages, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    using test::LocalizationTestUtil;
    SW_EXPECT_LOG( "Localization.MissingKey" ); // 글을 하나라도 올린 실행에서만 난다. 앞 케이스가 올린 글에 기대지 않게 격리하고 직접 올린다
    const test::ScopedScratchDomain domain;
    LocalizationTestUtil::writeSourceTable( domain.getFolder(), "en", R"("ui.title": { "source": "Title" })" );
    const AbsolutePath projectPath = LocalizationTestUtil::writeProject( domain.getFolder(), "en", "[]" );
    LocalizationSubsystem& localization = engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>();
    SW_REQUIRE_TRUE( localization.mountProject( test::ScopedScratchDomain::toID( projectPath ), LocalizationScope::Game ) );

    AutomationWatchValue value;
    value.setText( LocalizedMessage( "ui.title" ).str() );
    SW_EXPECT_EQUAL( string( "Title" ), value.getText() );
    value.setText( LocalizedMessage( "Test.Unlisted" ).str() );
    SW_EXPECT_EQUAL( string( "Test.Unlisted" ), value.getText() ); // 표에 없는 키는 키다
    value.setText( LocalizedMessage::literal( "Menu.Resume" ) );
    SW_EXPECT_EQUAL( string( "Menu.Resume" ), value.getText() );
    value.setText( "Resume" );
    SW_EXPECT_EQUAL( string( "Resume" ), value.getText() );
    LocalizationSubsystemTestAccess::clearMissingKeys( localization ); // 일부러 놓친 키를 남기면 격리한 케이스도 "프로세스 상태를 남겼다" 로 진다
}

SW_TEST_FILE_END()
