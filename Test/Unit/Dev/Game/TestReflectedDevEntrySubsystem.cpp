// ReflectedDevEntrySubsystemTest — `FUNCTION( Watch | DevCommand )` · `PROPERTY( Watch )` 메타데이터만으로 감시 값 · 개발 명령 줄이 서고, 감시 값은 대상 오브젝트의 컴포넌트를 이름으로 찾아 읽는다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Game/ReflectedDevEntrySubsystem.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Dev/Game/ReflectedDevEntryTestComponent.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReflectedDevEntrySubsystem )

using namespace sw;

namespace
{
    /** @struct ReflectedDevEntrySubsystemTestAccess @brief `ReflectedDevEntrySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectedDevEntrySubsystemTestAccess
    {
        static constexpr const utf8* kCollectEntries = "collectEntries";

        static void collectEntries( const TypeInfo& type, bool bComponent, vector<unique_ptr<ReflectedDevEntrySubsystem::Entry>>& outListEntry ) { test::ReflectedMethod<void( const TypeInfo&, bool, vector<unique_ptr<ReflectedDevEntrySubsystem::Entry>>& )>::callStatic<ReflectedDevEntrySubsystem>( kCollectEntries, type, bComponent, outListEntry ); }
    };
} // namespace

/**
 * @brief [ReflectedDevEntrySubsystemTest] 형식의 메서드 · 필드에서 감시 값 · 명령 줄을 짓는다 — 이름 · 설명 · 컴포넌트 대상 · 사용법(기본값 있는 인자는 대괄호)
 * @details 변이: 메타데이터 칸(함수 `_watch` · `_devCommand`, 필드 `_watch`)을 읽지 않으면 줄 수가, 사용법에서 `<object>` 나 대괄호를 빠뜨리면 사용법 기대가 진다.
 */
SW_TEST_CASE( ReflectedDevEntrySubsystemTest, EntriesComeFromFunctionMetadata )
{
    const TypeInfo* const pType = ReflectedDevEntryTestComponent::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    vector<unique_ptr<ReflectedDevEntrySubsystem::Entry>> listEntry;
    ReflectedDevEntrySubsystemTestAccess::collectEntries( *pType, true, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 7 }, listEntry.size() );
    uint32 commandCount = 0;
    uint32 watchCount   = 0;
    for ( const unique_ptr<ReflectedDevEntrySubsystem::Entry>& pEntry : listEntry )
    {
        SW_EXPECT_TRUE( pEntry->_bComponent == SW_TRUE );
        SW_EXPECT_FALSE( pEntry->_help.empty() );
        if ( pEntry->_bWatch == SW_TRUE )
        {
            ++watchCount;
            // 필드 감시 값은 필드에서, 계산하는 감시 값은 함수에서 지었다
            const bool bField = pEntry->_name == "Test.ReflectedCount";
            const bool bWall  = pEntry->_name == "Test.ReflectedLabelLength";
            const bool bKey   = pEntry->_name == "Test.ReflectedLabelFind";
            SW_EXPECT_TRUE( bField || bWall || bKey || pEntry->_name == "Test.ReflectedHasLabel" );
            SW_EXPECT_EQUAL( bField, pEntry->_bProperty == SW_TRUE );
            // `WallWatch` 는 글 길이 감시 값에만 적었다
            SW_EXPECT_EQUAL( bWall, pEntry->_bWallClock == SW_TRUE );
            // 인자 하나를 받는 감시 함수만 단계의 key 를 받는다
            SW_EXPECT_EQUAL( bKey, pEntry->_bTakesKey == SW_TRUE );
        }
        else if ( pEntry->_name == "test.reflected.add" )
        {
            ++commandCount;
            SW_EXPECT_EQUAL( string( "test.reflected.add <object> <amount> [times]" ), pEntry->_usage );
        }
        else if ( pEntry->_name == "test.reflected.require" )
        {
            ++commandCount;
            SW_EXPECT_EQUAL( string( "test.reflected.require <object>" ), pEntry->_usage );
        }
        else
        {
            // 글 뷰 인자도 다른 인자처럼 이름으로 적힌다(기본값이 있으면 대괄호)
            ++commandCount;
            SW_EXPECT_EQUAL( string( "test.reflected.label" ), pEntry->_name );
            SW_EXPECT_EQUAL( string( "test.reflected.label <object> <label> [suffix]" ), pEntry->_usage );
        }
    }
    SW_EXPECT_EQUAL( 3u, commandCount );
    SW_EXPECT_EQUAL( 4u, watchCount );
}

/**
 * @brief [ReflectedDevEntrySubsystemTest] 올린 필드 감시 값은 단계의 대상 오브젝트에서 그 형식의 컴포넌트를 찾아 private 필드를 읽고, 서브시스템을 내리면 빠진다
 * @details 개발 모듈이 이미 색인을 세운 실행이면 그 줄을 쓴다(같은 이름을 둘 올리지 않는다). 변이: 대상 컴포넌트를 형식으로 찾지 않거나 필드를 읽지 않으면 값이 없다.
 */
SW_TEST_CASE( ReflectedDevEntrySubsystemTest, WatchReadsTheTargetComponent )
{
    unique_ptr<ReflectedDevEntrySubsystem> pOwnIndex;
    if ( AutomationWatchRegistry::find( "Test.ReflectedCount" ) == nullptr )
    {
        pOwnIndex = make_unique<ReflectedDevEntrySubsystem>();
        SW_REQUIRE_TRUE( pOwnIndex->initializeSubsystem() == SubsystemInitResult::Succeeded );
    }
    const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( "Test.ReflectedCount" );
    SW_REQUIRE_NOT_NULL( pWatch );

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "ReflectedTarget" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    ReflectedDevEntryTestComponent* const pComponent = pObject->addComponent<ReflectedDevEntryTestComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    pComponent->add( 3, 2 );

    AutomationWatchValue value;
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", {} ), value ) );
    SW_EXPECT_FALSE( value._bText );
    SW_EXPECT_EQUAL( 6.0, value._number );
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( &manager, "NoSuchObject", {} ), value ) );
    SW_EXPECT_FALSE( pWatch->_bNeedsTarget );

    // 대상을 적지 않으면 그 형식을 가진 오브젝트 가운데 번호가 가장 작은 것(먼저 만든 것)을 읽는다 — 나중 것의 값이 나오면 진다
    GameObject* const pLater = manager.createGameObject( hashed_string( "ReflectedLater" ) );
    SW_REQUIRE_NOT_NULL( pLater );
    ReflectedDevEntryTestComponent* const pLaterComponent = pLater->addComponent<ReflectedDevEntryTestComponent>();
    SW_REQUIRE_NOT_NULL( pLaterComponent );
    pLaterComponent->add( 10 );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( &manager, {}, {} ), value ) );
    SW_EXPECT_EQUAL( 6.0, value._number );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( &manager, "ReflectedLater", {} ), value ) );
    SW_EXPECT_EQUAL( 10.0, value._number );
    // 씬에 그 형식이 없으면 값이 없다
    GameObjectManager emptyManager;
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( &emptyManager, {}, {} ), value ) );

    // 오브젝트를 바로 쥔 질의는 이름으로 다시 찾지 않고, 모으기는 키가 필요하거나 바깥 일을 따르는 것을 뺀다
    vector<const AutomationWatchRegistration*> listWatch;
    AutomationWatchRegistry::collectObjectWatches( *pLater, listWatch );
    SW_EXPECT_EQUAL( size_t{ 3 }, listWatch.size() );
    SW_EXPECT_TRUE( VectorUtil::contains( listWatch, pWatch ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listWatch, AutomationWatchRegistry::find( "Test.ExtendedLabelDouble" ) ) ); // 짝 클래스의 것도 그 오브젝트의 감시 값이다
    SW_EXPECT_TRUE( VectorUtil::contains( listWatch, AutomationWatchRegistry::find( "Test.ReflectedHasLabel" ) ) );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::makeForObject( manager, *pLater ), value ) );
    SW_EXPECT_EQUAL( 10.0, value._number );

    // `WallWatch` 는 등록의 벽시계 칸으로 간다
    const AutomationWatchRegistration* const pWallWatch = AutomationWatchRegistry::find( "Test.ReflectedLabelLength" );
    SW_REQUIRE_NOT_NULL( pWallWatch );
    SW_EXPECT_TRUE( pWallWatch->_bWallClock );
    SW_EXPECT_FALSE( pWatch->_bWallClock );

    // bool 을 돌려주는 함수 감시 값은 글 `true` 가 아니라 수 1 · 0 이다 — 시나리오가 `equals="1"` 로 본다
    const AutomationWatchRegistration* const pBoolWatch = AutomationWatchRegistry::find( "Test.ReflectedHasLabel" );
    SW_REQUIRE_NOT_NULL( pBoolWatch );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pBoolWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", {} ), value ) );
    SW_EXPECT_FALSE( value._bText );
    SW_EXPECT_EQUAL( 0.0, value._number );
    pComponent->setLabel( "named" );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pBoolWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", {} ), value ) );
    SW_EXPECT_FALSE( value._bText );
    SW_EXPECT_EQUAL( 1.0, value._number );

    // key 를 받는 감시 함수는 단계의 key 를 인자로 받고, optional 이 비면 값이 없다. key 를 빠뜨리거나 key 를 받지 않는 감시 값에 주면 진다
    const AutomationWatchRegistration* const pKeyWatch = AutomationWatchRegistry::find( "Test.ReflectedLabelFind" );
    SW_REQUIRE_NOT_NULL( pKeyWatch );
    SW_EXPECT_TRUE( pKeyWatch->_bNeedsKey );
    SW_EXPECT_FALSE( pBoolWatch->_bNeedsKey );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pKeyWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", "med" ), value ) );
    SW_EXPECT_FALSE( value._bText );
    SW_EXPECT_EQUAL( 2.0, value._number );
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pKeyWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", "absent" ), value ) );
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pKeyWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", {} ), value ) );
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pBoolWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", "med" ), value ) );

    // 짝 클래스의 감시 값도 대상 컴포넌트에서 읽고, 대상을 고르는 규칙은 컴포넌트에 둔 감시 값과 같다
    const AutomationWatchRegistration* const pExtendedWatch = AutomationWatchRegistry::find( "Test.ExtendedLabelDouble" );
    SW_REQUIRE_NOT_NULL( pExtendedWatch );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pExtendedWatch, AutomationWatchQuery::make( &manager, "ReflectedTarget", {} ), value ) );
    SW_EXPECT_EQUAL( 10.0, value._number ); // "named" 의 두 배
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pExtendedWatch, AutomationWatchQuery::make( &manager, {}, {} ), value ) );
    SW_EXPECT_EQUAL( 10.0, value._number );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pExtendedWatch, AutomationWatchQuery::make( &manager, "ReflectedLater", {} ), value ) );
    SW_EXPECT_EQUAL( 0.0, value._number );
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pExtendedWatch, AutomationWatchQuery::make( &emptyManager, {}, {} ), value ) );

    if ( pOwnIndex != nullptr )
    {
        pOwnIndex->shutdownSubsystem();
        SW_EXPECT_NULL( AutomationWatchRegistry::find( "Test.ReflectedCount" ) );
    }
}

/**
 * @brief [ReflectedDevEntrySubsystemTest] 짝 클래스는 등록 줄 없이 스스로 올라 대상 형식을 답하고, 개발 명령은 대상 인스턴스를 얹어 부른다
 * @details 변이: `DevEntryExtension` 의 생성자가 정적 등록자를 끌어오지 않으면 대상 형식이 짝 클래스 자신으로 나온다.
 */
SW_TEST_CASE( ReflectedDevEntrySubsystemTest, ExtensionCommandActsOnTheTarget )
{
    const TypeInfo* const pExtensionType = ReflectedDevEntryTestExtension::StaticType();
    const TypeInfo* const pTargetType    = ReflectedDevEntryTestComponent::StaticType();
    SW_REQUIRE_NOT_NULL( pExtensionType );
    SW_REQUIRE_NOT_NULL( pTargetType );
    SW_EXPECT_TRUE( DevEntryExtensionRegistration::findTargetType( *pExtensionType ) == pTargetType );
    SW_EXPECT_TRUE( DevEntryExtensionRegistration::findTargetType( *pTargetType ) == pTargetType ); // 짝 클래스가 아니면 자신이다
    vector<const TypeInfo*> listExtensionType;
    DevEntryExtensionRegistration::collectExtensionTypes( *pTargetType, listExtensionType );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listExtensionType.size() );
    SW_EXPECT_TRUE( listExtensionType[0] == pExtensionType );

    const FunctionInfo* const pFunction = pExtensionType->findMethod( hashed_string( "addTwice" ) );
    SW_REQUIRE_NOT_NULL( pFunction );
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "ExtendedTarget" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    ReflectedDevEntryTestComponent* const pComponent = pObject->addComponent<ReflectedDevEntryTestComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    ReflectedValue returned;
    SW_EXPECT_TRUE( DevEntryExtensionRegistration::callWithText( *pExtensionType, *pFunction, pComponent, { "4" }, &returned ) == ReflectCallResult::Ok );
    SW_REQUIRE_NOT_NULL( returned.findValue<bool>() );
    SW_EXPECT_TRUE( *returned.findValue<bool>() );
    SW_EXPECT_EQUAL( 8, ReflectedFieldRead::read<int32>( *pComponent, "_count" ) );
    SW_EXPECT_TRUE( DevEntryExtensionRegistration::callWithText( *pExtensionType, *pFunction, nullptr, { "4" }, &returned ) == ReflectCallResult::NullInstance );
}

/**
 * @brief [ReflectedDevEntrySubsystemTest] 엔진 시계 · 되감기의 감시 값과 명령은 Dev 의 짝 클래스가 런타임 상태에서 계산한다 — 배속 명령을 부르면 `Time.Scale` 이 바뀌고, 흐른 시간만큼 `Time.LocalSeconds` · `Rewind.RecordedSeconds` 가 는다
 * @details 변이: 짝이 마지막 기록 뒤의 시간을 더하지 않거나 시계 번호로 배속을 묻지 않으면 진다.
 */
SW_TEST_CASE( ReflectedDevEntrySubsystemTest, EngineClockEntriesReadTheRuntimeState )
{
    unique_ptr<ReflectedDevEntrySubsystem> pOwnIndex;
    if ( AutomationWatchRegistry::find( "Time.Scale" ) == nullptr )
    {
        pOwnIndex = make_unique<ReflectedDevEntrySubsystem>();
        SW_REQUIRE_TRUE( pOwnIndex->initializeSubsystem() == SubsystemInitResult::Succeeded );
    }
    const AutomationWatchRegistration* const pScale    = AutomationWatchRegistry::find( "Time.Scale" );
    const AutomationWatchRegistration* const pLocal    = AutomationWatchRegistry::find( "Time.LocalSeconds" );
    const AutomationWatchRegistration* const pRecorded = AutomationWatchRegistry::find( "Rewind.RecordedSeconds" );
    SW_REQUIRE_NOT_NULL( pScale );
    SW_REQUIRE_NOT_NULL( pLocal );
    SW_REQUIRE_NOT_NULL( pRecorded );

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Clocked" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SceneComponent>() );
    TimeClockComponent* const pClock = pObject->addComponent<TimeClockComponent>();
    SW_REQUIRE_NOT_NULL( pClock );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<RewindComponent>() );
    const AutomationWatchQuery query = AutomationWatchQuery::make( &manager, "Clocked", {} );
    AutomationWatchValue       value;
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pScale, query, value ) );
    SW_EXPECT_NEAR( 1.0, value._number, 1.0e-6 ); // 시작 전이라 시계를 받지 않았다
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pRecorded, query, value ) );
    SW_EXPECT_NEAR( 0.0, value._number, 1.0e-6 );

    manager.beginPlay();
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        manager.update( GameSeconds{ 0.02f } );
    }
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pLocal, query, value ) );
    SW_EXPECT_NEAR( 0.06, value._number, 1.0e-4 );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pRecorded, query, value ) );
    SW_EXPECT_NEAR( 0.04, value._number, 1.0e-4 ); // 첫 프레임이 첫 기록이고, 기록 간격(0.05 초)이 차지 않은 뒤 두 프레임은 마지막 기록 뒤의 시간이다

    vector<const TypeInfo*> listExtensionType;
    DevEntryExtensionRegistration::collectExtensionTypes( *TimeClockComponent::StaticType(), listExtensionType );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listExtensionType.size() );
    const FunctionInfo* const pSetScale = listExtensionType[0]->findMethod( hashed_string( "setTimeScale" ) );
    SW_REQUIRE_NOT_NULL( pSetScale );
    ReflectedValue returned;
    SW_EXPECT_TRUE( DevEntryExtensionRegistration::callWithText( *listExtensionType[0], *pSetScale, pClock, { "0.25" }, &returned ) == ReflectCallResult::Ok );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pScale, query, value ) );
    SW_EXPECT_NEAR( 0.25, value._number, 1.0e-6 );

    if ( pOwnIndex != nullptr )
        pOwnIndex->shutdownSubsystem();
}

/**
 * @brief [ReflectedDevEntrySubsystemTest] 로컬 저장소의 완료(디스크 워커)를 따르는 세이브 감시 값은 벽시계로 선언돼 있다 — 프레임 · 게임 초 시한의 `<WaitUntil>` 이 시나리오 읽기 오류가 된다.
 * @details 실행기 배속 뒤로 프레임 시한 120 은 호스트 프레임 15 개라 디스크 쓰기를 기다리던 `game.gameplay.hide_seek` 이 졌다. `Save.Written` · `Save.Loaded` 는 시계를 적지 못하는
 *          `PROPERTY( Watch )` 였다. 변이: 세 감시 값 가운데 하나를 `Watch` 로 되돌리거나 자동 저장 수를 `SW_AUTOMATION_WATCH` 로 되돌리면 진다.
 */
SW_TEST_CASE( ReflectedDevEntrySubsystemTest, LocalStoreWatchesFollowTheWallClock )
{
    const TypeInfo* const pType = SaveGameSubsystem::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    // 도구만 읽는 감시 값은 Dev 의 짝 클래스가, 게임도 읽는 것(`Save.Blocked`)은 대상 형식이 든다.
    vector<const TypeInfo*> listType;
    DevEntryExtensionRegistration::collectExtensionTypes( *pType, listType );
    listType.push_back( pType );
    vector<unique_ptr<ReflectedDevEntrySubsystem::Entry>> listEntry;
    for ( const TypeInfo* const pEntryType : listType )
    {
        ReflectedDevEntrySubsystemTestAccess::collectEntries( *pEntryType, false, listEntry );
    }
    uint32 wallWatchCount = 0;
    for ( const unique_ptr<ReflectedDevEntrySubsystem::Entry>& pEntry : listEntry )
    {
        const bool bStoreWatch = pEntry->_name == "Save.Written" || pEntry->_name == "Save.Loaded" || pEntry->_name == "Save.Blocked";
        if ( bStoreWatch && pEntry->_bWallClock == SW_TRUE )
            ++wallWatchCount;
    }
    SW_EXPECT_EQUAL( 3u, wallWatchCount );

    const AutomationWatchRegistration* const pAutosaveCount = AutomationWatchRegistry::find( "Autosave.SaveCount" );
    SW_REQUIRE_NOT_NULL( pAutosaveCount );
    SW_EXPECT_TRUE( pAutosaveCount->_bWallClock );
}

SW_TEST_FILE_END()
