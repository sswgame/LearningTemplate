// GameFeatureTest: 게임 기능 범위(켜고 끄면 등록이 남지 않음, 두 범위를 차례로 켜도 앞 것이 새지 않음, 범위 밖으로 건 것은 해제 검사가 잡음(음성 대조)),
// 등록부로 기능 켜기(겹친 이름 · 모르는 이름 · 진 켜기 거절), 등록 구독(놓으면 빠짐), 카탈로그 선언 규칙(미니게임 목록 · 팩 데이터)(nogpu).
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureComponentSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureReceiverComponent.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestGameFeature )

using namespace sw;

namespace
{
    /** @struct GameFeatureComponentSubsystemTestAccess @brief `GameFeatureComponentSubsystem` 의 비공개 값을 테스트에 엽니다. */
    struct GameFeatureComponentSubsystemTestAccess
    {
        static constexpr const utf8* kReceiverField = "_listReceiver";

        static uint32 countAddedComponents( const GameFeatureComponentSubsystem& self )
        {
            uint32 count = 0;
            for ( const GameFeatureReceiverComponent* pReceiver : test::ReflectedFieldRead::readReference<vector<GameFeatureReceiverComponent *>>( self, kReceiverField ) )
            {
                count += pReceiver->getAddedCount();
            }
            return count;
        }
    };

    /** @brief 기능이 거는 서비스 대역입니다. */
    struct TestKitService
    {
        int32 _value{ 0 };
    };

    /** @brief 다른 기능이 거는 서비스 대역입니다. */
    struct TestOtherService
    {
        int32 _value{ 0 };
    };

    /** @brief 범위가 쥐는 서비스 대역입니다 — 지워진 수를 센다(`emplaceService`). */
    struct TestOwnedService
    {
        static inline int32 s_destroyedCount = 0;
        int32               _value{ 0 };
        ~TestOwnedService() { ++s_destroyedCount; }
    };

    /** @brief 등록부로 켜는 테스트 기능입니다 — 서비스 하나를 범위가 쥐고 건다. */
    bool activateTestFeature( ScopedGameFeature& scope )
    {
        return scope.emplaceService<TestOwnedService>();
    }

    /** @brief 켜기가 지는 테스트 기능입니다. */
    bool activateFailingTestFeature( ScopedGameFeature& scope )
    {
        (void)scope;
        return false;
    }

    /** @brief 범위 테스트의 바탕 — 게임 범위 · 전역 변수 하나 · 팩 설정 · 입력 맵을 지역으로 든다(엔진 서비스와 섞이지 않는다). */
    struct GameFeatureScopeFixture
    {
        SubsystemCollection   _gameScope;
        GlobalVariableManager _variables;
        GamePack              _gamePack;
        InputMap              _inputMap;
        GlobalValue<int32>    _volume;

        GameFeatureScopeFixture()
            : _gameScope{}
            , _variables{}
            , _gamePack{}
            , _inputMap{}
            , _volume{ 10 }
        {
            // 올랐는지는 케이스가 관리자에게 묻는다(`findVariable`) — 결과를 픽스처 깃발로 따로 들지 않는다
            (void)GlobalVariableManagerTestAccess::registerVariable( _variables, "gv_testGameFeatureVolume", _volume, int32{ 10 }, "Game feature scope test variable" );
        }

        /** @brief 이 바탕의 상태에 거는 범위를 만듭니다. */
        unique_ptr<ScopedGameFeature> makeScope( string_view name, ScopedGameFeature::CatalogRule rule = ScopedGameFeature::CatalogRule::OwnedData )
        {
            return make_unique<ScopedGameFeature>( _gameScope, _variables, _gamePack, &_inputMap, hashed_string( name ), rule );
        }
    };
} // namespace

/** @brief [GameFeatureTest] 켜고 끄면 건 서비스 · 전역 변수 · 되돌릴 일이 남지 않는다(되돌릴 일은 건 역순) */
SW_TEST_CASE( GameFeatureTest, ScopeDeactivateLeavesNothing )
{
    GameFeatureScopeFixture fixture;
    SW_REQUIRE_NOT_NULL( fixture._variables.findVariable( "gv_testGameFeatureVolume" ) );
    vector<int32> listOrder;
    {
        ScopedGameFeature scope( fixture._gameScope, fixture._variables, fixture._gamePack, &fixture._inputMap, hashed_string( "a" ), ScopedGameFeature::CatalogRule::OwnedData );
        SW_REQUIRE_TRUE( scope.emplaceService<TestKitService>() );
        SW_REQUIRE_TRUE( scope.overrideGlobalVariable( "gv_testGameFeatureVolume", "3" ) );
        scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [&listOrder]()
        { listOrder.push_back( 1 ); } ) );
        scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [&listOrder]()
        { listOrder.push_back( 2 ); } ) );
        SW_EXPECT_NOT_NULL( fixture._gameScope.find<TestKitService>() );
        SW_EXPECT_EQUAL( 3, static_cast<int32>( fixture._volume ) );

        SW_EXPECT_EQUAL( 0u, scope.deactivate() ); // 해제 검사: 남은 것이 없다
        SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
        SW_EXPECT_EQUAL( 10, static_cast<int32>( fixture._volume ) );
        SW_REQUIRE_TRUE( listOrder.size() == 2 );
        SW_EXPECT_EQUAL( 2, listOrder[0] );
        SW_EXPECT_EQUAL( 1, listOrder[1] );
    } // 끈 범위의 소멸은 아무것도 다시 부르지 않는다
    SW_EXPECT_TRUE( listOrder.size() == 2 );

    // 끄지 않고 사라진 범위도 거둔다.
    {
        ScopedGameFeature scope( fixture._gameScope, fixture._variables, fixture._gamePack, &fixture._inputMap, hashed_string( "b" ), ScopedGameFeature::CatalogRule::OwnedData );
        SW_REQUIRE_TRUE( scope.emplaceService<TestKitService>() );
        SW_REQUIRE_TRUE( scope.overrideGlobalVariable( "gv_testGameFeatureVolume", "7" ) );
    }
    SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
    SW_EXPECT_EQUAL( 10, static_cast<int32>( fixture._volume ) );
}

/** @brief [GameFeatureTest] 같은 타입을 두 번 걸거나 없는 전역 변수를 바꾸면 거절하고 앞의 것은 그대로다 */
SW_TEST_CASE( GameFeatureTest, ScopeRejectsConflicts )
{
    SW_EXPECT_LOG( "ScopedGameFeature.ServiceConflict" );
    SW_EXPECT_LOG( "ScopedGameFeature.UnknownGlobalVariable" );
    GameFeatureScopeFixture fixture;
    ScopedGameFeature       scope( fixture._gameScope, fixture._variables, fixture._gamePack, &fixture._inputMap, hashed_string( "a" ), ScopedGameFeature::CatalogRule::OwnedData );
    SW_REQUIRE_TRUE( scope.emplaceService<TestKitService>() );
    const TestKitService* const pFirst = fixture._gameScope.find<TestKitService>();
    SW_EXPECT_NOT_NULL( pFirst );
    SW_EXPECT_FALSE( scope.emplaceService<TestKitService>() );
    SW_EXPECT_FALSE( scope.emplaceService<const TestKitService>() ); // const 칸도 같은 타입이다
    SW_EXPECT_TRUE( fixture._gameScope.find<TestKitService>() == pFirst );
    SW_EXPECT_FALSE( scope.overrideGlobalVariable( "gv_noSuchGameFeatureVariable", "1" ) );
    scope.deactivate();
    SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
}

/** @brief [GameFeatureTest] 두 범위를 차례로 켜면 뒤의 것은 앞의 것이 건 서비스 · 전역 값을 보지 않고, 같은 타입을 다시 걸 수 있다 */
SW_TEST_CASE( GameFeatureTest, SequentialScopesDoNotLeak )
{
    GameFeatureScopeFixture fixture;
    SW_REQUIRE_NOT_NULL( fixture._variables.findVariable( "gv_testGameFeatureVolume" ) );
    {
        ScopedGameFeature first( fixture._gameScope, fixture._variables, fixture._gamePack, &fixture._inputMap, hashed_string( "first" ), ScopedGameFeature::CatalogRule::OwnedData );
        SW_REQUIRE_TRUE( first.emplaceService<TestKitService>() );
        SW_REQUIRE_TRUE( first.emplaceService<TestOtherService>() );
        SW_REQUIRE_TRUE( first.overrideGlobalVariable( "gv_testGameFeatureVolume", "1" ) );
    }
    ScopedGameFeature second( fixture._gameScope, fixture._variables, fixture._gamePack, &fixture._inputMap, hashed_string( "second" ), ScopedGameFeature::CatalogRule::OwnedData );
    SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
    SW_EXPECT_NULL( fixture._gameScope.find<TestOtherService>() );
    SW_EXPECT_EQUAL( 10, static_cast<int32>( fixture._volume ) );
    SW_REQUIRE_TRUE( second.emplaceService<TestKitService>() );
    SW_EXPECT_TRUE( fixture._gameScope.find<TestKitService>() != nullptr );
    second.deactivate();
    SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
}

/** @brief [GameFeatureTest] 해제 검사(음성 대조): 기능이 범위를 거치지 않고 건 서비스 · 입력 레이어 · 전역 값이 끈 뒤에 남으면 하나씩 오류로 알린다 */
SW_TEST_CASE( GameFeatureTest, LeakCheckCatchesBindingsOutsideScope )
{
    SW_EXPECT_LOG( "ScopedGameFeature.LeakedService" );
    SW_EXPECT_LOG( "ScopedGameFeature.LeakedInputLayer" );
    SW_EXPECT_LOG( "ScopedGameFeature.LeakedGlobalVariable" );
    GameFeatureScopeFixture fixture;
    SW_REQUIRE_NOT_NULL( fixture._variables.findVariable( "gv_testGameFeatureVolume" ) );
    TestOtherService                   leaked;
    const unique_ptr<ScopedGameFeature> pScope = fixture.makeScope( "leaky" );
    // 범위로 건 것 — 끌 때 거둔다
    SW_REQUIRE_TRUE( pScope->emplaceService<TestKitService>() );
    // 범위 밖으로 건 것 — 되돌릴 일이 없다
    SW_REQUIRE_TRUE( fixture._gameScope.registerBorrowed( &leaked ) );
    const Subscription leakedLayer = fixture._inputMap.pushLayer( hashed_string( "leakyLayer" ) );
    SW_REQUIRE_TRUE( fixture._variables.findVariable( "gv_testGameFeatureVolume" )->setValueFromString( "4" ) );
    pScope->finishActivation();

    SW_EXPECT_EQUAL( 3u, pScope->deactivate() );
    SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
    SW_EXPECT_TRUE( fixture._gameScope.find<TestOtherService>() == &leaked );
    SW_EXPECT_EQUAL( 0u, pScope->deactivate() ); // 검사는 한 번
    fixture._gameScope.unregisterBorrowed<TestOtherService>();
}

/** @brief [GameFeatureTest] 해제 검사: 켠 뒤에 범위 밖(빙의한 폰)이 같은 이름의 레이어를 밀어도 범위의 누수가 아니다. 누수는 이름이 아니라 push 요청으로 센다 */
SW_TEST_CASE( GameFeatureTest, LeakCheckIgnoresSameNameLayerPushedByOthers )
{
    GameFeatureScopeFixture            fixture;
    const hashed_string                movement( "movement" );
    const unique_ptr<ScopedGameFeature> pScope   = fixture.makeScope( "shared" );
    InputMap&                          inputMap = fixture._inputMap;
    pScope->holdSubscription( inputMap.pushLayer( movement ) );
    pScope->finishActivation();
    const Subscription pawnLayer = inputMap.pushLayer( movement );

    SW_EXPECT_EQUAL( 0u, pScope->deactivate() );
}

/** @brief [GameFeatureTest] 해제 검사(음성 대조): 스택에는 없는데 켜진 레이어(push 없이 켜고 되돌릴 일을 걸지 않았다)도 끈 뒤 남으면 알린다 — 빈 스택이 그 레이어를 살린다 */
SW_TEST_CASE( GameFeatureTest, LeakCheckCatchesLayersEnabledOutsideTheStack )
{
    SW_EXPECT_LOG( "ScopedGameFeature.LeakedEnabledInputLayer" );
    GameFeatureScopeFixture fixture;
    const hashed_string     town( "town" );
    const hashed_string     menu( "menu" );
    fixture._inputMap.editDef()->registerLayer( town, 0, false );
    fixture._inputMap.editDef()->registerLayer( menu, 0, false );
    const unique_ptr<ScopedGameFeature> pScope   = fixture.makeScope( "enabledleak" );
    InputMap&                          inputMap = fixture._inputMap;
    fixture._inputMap.editDef()->setLayerEnabled( town, true );        // 되돌릴 일이 없다
    pScope->holdSubscription( inputMap.pushLayer( menu ) ); // 범위로 건 것
    pScope->finishActivation();

    SW_EXPECT_EQUAL( 1u, pScope->deactivate() );
    SW_EXPECT_TRUE( fixture._inputMap.isLayerEnabled( town ) );
    SW_EXPECT_FALSE( fixture._inputMap.isLayerEnabled( menu ) );
}

/** @brief [GameFeatureTest] 해제 검사: 범위로 건 입력 레이어(되돌릴 일)는 끈 뒤 남지 않고, 켜기 전부터 있던 칸 · 레이어는 남은 것으로 세지 않는다 */
SW_TEST_CASE( GameFeatureTest, LeakCheckIgnoresScopedAndPriorState )
{
    GameFeatureScopeFixture fixture;
    TestOtherService        prior;
    SW_REQUIRE_TRUE( fixture._gameScope.registerBorrowed( &prior ) );
    const Subscription townLayer = fixture._inputMap.pushLayer( hashed_string( "town" ) );
    {
        const unique_ptr<ScopedGameFeature> pScope   = fixture.makeScope( "clean" );
        InputMap&                          inputMap = fixture._inputMap;
        pScope->holdSubscription( inputMap.pushLayer( hashed_string( "minigame" ) ) );
        pScope->finishActivation();
        SW_EXPECT_EQUAL( 0u, pScope->deactivate() );
    }
    vector<hashed_string> listStack;
    fixture._inputMap.getLayerStack().collectLayers( listStack );
    SW_REQUIRE_TRUE( listStack.size() == 1 );
    SW_EXPECT_TRUE( listStack[0] == hashed_string( "town" ) );
    SW_EXPECT_TRUE( fixture._gameScope.find<TestOtherService>() == &prior );
    fixture._gameScope.unregisterBorrowed<TestOtherService>();
}

/** @brief [GameFeatureTest] 게임 범위 위에 미니게임 범위를 켜고 끄면 미니게임이 쥔 서비스만 풀리고 지워지며, 게임 범위의 것은 남고 해제 검사에 걸리지 않는다(`emplaceService`) */
SW_TEST_CASE( GameFeatureTest, LayeredScopesReleaseOnlyTheirOwn )
{
    SW_EXPECT_LOG( "ScopedGameFeature.ServiceConflict" );
    GameFeatureScopeFixture fixture;
    TestOwnedService::s_destroyedCount = 0;
    unique_ptr<ScopedGameFeature> game  = fixture.makeScope( "game" );
    SW_REQUIRE_TRUE( game->emplaceService<TestKitService>() );
    game->finishActivation();
    const TestKitService* const pGameService = fixture._gameScope.find<TestKitService>();
    SW_REQUIRE_NOT_NULL( pGameService );

    unique_ptr<ScopedGameFeature> overlay = fixture.makeScope( "overlay" );
    SW_REQUIRE_TRUE( overlay->emplaceService<TestOwnedService>() );
    SW_EXPECT_FALSE( overlay->emplaceService<TestKitService>() ); // 게임 범위가 건 타입은 미니게임이 다시 걸지 못한다(게임 범위 것은 그대로)
    overlay->finishActivation();
    SW_EXPECT_NOT_NULL( fixture._gameScope.find<TestOwnedService>() );
    SW_EXPECT_EQUAL( 0u, overlay->deactivate() ); // 게임 범위가 건 것은 켜기 전부터 있었다 — 남은 것으로 세지 않는다
    SW_EXPECT_NULL( fixture._gameScope.find<TestOwnedService>() );
    SW_EXPECT_EQUAL( 1, TestOwnedService::s_destroyedCount ); // 끌 때 지웠다
    SW_EXPECT_TRUE( fixture._gameScope.find<TestKitService>() == pGameService );

    SW_EXPECT_EQUAL( 0u, game->deactivate() );
    SW_EXPECT_NULL( fixture._gameScope.find<TestKitService>() );
}

/** @brief [GameFeatureTest] 컴포넌트 규칙은 이름이 맞는 받는 쪽에만, 켜기 전 · 뒤에 시작한 것 모두에 붙고, 끄면 붙인 것만 떨어진다(프리팹이 저작한 것은 그대로) */
SW_TEST_CASE( GameFeatureTest, ComponentsFollowTheScope )
{
    GameFeatureScopeFixture fixture;
    fixture._gameScope.emplaceSubsystem<GameFeatureComponentSubsystem>();
    const game::ScopedGameScope scopedScope( fixture._gameScope );
    GameObjectManager           manager;
    const auto                  makeReceiver = [&manager]( const utf8* pName, const utf8* pReceiver )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        SW_EXPECT_TRUE( PropertyTestUtil::write( *pObject->addComponent<GameFeatureReceiverComponent>(), "_receiver", hashed_string( pReceiver ) ) );
        return pObject;
    };
    GameObject* pBefore   = makeReceiver( "Before", "Combatant" );
    GameObject* pOther    = makeReceiver( "Other", "Vehicle" );
    GameObject* pAuthored = makeReceiver( "Authored", "Combatant" );
    (void)pAuthored->addComponent<SignificanceSourceComponent>();
    manager.beginPlay();

    unique_ptr<ScopedGameFeature> pScope = fixture.makeScope( "kit" );
    SW_REQUIRE_TRUE( pScope->addComponent<SignificanceSourceComponent>( "Combatant" ) );
    pScope->finishActivation();
    SW_EXPECT_NOT_NULL( pBefore->getComponent<SignificanceSourceComponent>() );
    SW_EXPECT_NULL( pOther->getComponent<SignificanceSourceComponent>() );
    GameObject* pAfter = makeReceiver( "After", "Combatant" );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 새 오브젝트는 다음 틱 단계에서 시작한다
    SW_EXPECT_NOT_NULL( pAfter->getComponent<SignificanceSourceComponent>() );
    SW_EXPECT_EQUAL( 2u, GameFeatureComponentSubsystemTestAccess::countAddedComponents( *fixture._gameScope.find<GameFeatureComponentSubsystem>() ) );
    SW_EXPECT_TRUE( pBefore->getComponent<SignificanceSourceComponent>()->isTransient() );
    SW_EXPECT_FALSE( pAuthored->getComponent<SignificanceSourceComponent>()->isTransient() );

    // 세이브에 들지 않고, 제자리에서 다시 읽으면 받는 쪽이 다시 붙인다 — 들면 저작한 것처럼 남아 기능을 꺼도 떨어지지 않는다.
    vector<uint8> savedBytes;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pBefore, savedBytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pBefore, savedBytes.data(), savedBytes.size(), ObjectLoadContext{ SerializePurpose::Snapshot } ) != 0 );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_NOT_NULL( pBefore->getComponent<SignificanceSourceComponent>() );
    SW_EXPECT_TRUE( pBefore->getComponent<SignificanceSourceComponent>()->isTransient() );
    SW_EXPECT_EQUAL( 2u, GameFeatureComponentSubsystemTestAccess::countAddedComponents( *fixture._gameScope.find<GameFeatureComponentSubsystem>() ) );

    SW_EXPECT_EQUAL( 0u, pScope->deactivate() );
    SW_EXPECT_NULL( pBefore->getComponent<SignificanceSourceComponent>() );
    SW_EXPECT_NULL( pAfter->getComponent<SignificanceSourceComponent>() );
    SW_EXPECT_NOT_NULL( pAuthored->getComponent<SignificanceSourceComponent>() );
    SW_EXPECT_EQUAL( 0u, GameFeatureComponentSubsystemTestAccess::countAddedComponents( *fixture._gameScope.find<GameFeatureComponentSubsystem>() ) );
}

/** @brief [GameFeatureTest] 받는 이름이 비었거나 규칙 목록이 없는 범위(게임 인스턴스 밖)의 컴포넌트 규칙은 거절한다 */
SW_TEST_CASE( GameFeatureTest, ComponentRuleNeedsReceiverAndGameInstance )
{
    SW_EXPECT_LOG( "ScopedGameFeature.ComponentNotAdded" );
    GameFeatureScopeFixture fixture;
    SW_EXPECT_FALSE( fixture.makeScope( "alone" )->addComponent<SignificanceSourceComponent>( "Combatant" ) );
    fixture._gameScope.emplaceSubsystem<GameFeatureComponentSubsystem>();
    SW_EXPECT_FALSE( fixture.makeScope( "unnamed" )->addComponent<SignificanceSourceComponent>( "" ) );
}

/** @brief [GameFeatureTest] 등록된 기능을 이름으로 켜고(범위가 쥔 서비스가 걸린다) 끄면 거둔다. 겹친 이름 · 모르는 이름 · 켜기가 진 기능은 거절한다 */
SW_TEST_CASE( GameFeatureTest, ActivatesRegisteredFeaturesByName )
{
    SW_EXPECT_LOG( "ScopedGameFeature.DuplicateFeature" );
    SW_EXPECT_LOG( "ScopedGameFeature.UnknownFeature" );
    SW_EXPECT_LOG( "ScopedGameFeature.FeatureNotActivated" );
    GameFeatureSubsystem&                registry = GameInstanceSubsystem::getSubsystem<GameFeatureSubsystem>();
    static const GameFeatureSubsystem::Registration s_feature{ "TestGameFeature", &activateTestFeature };
    static const GameFeatureSubsystem::Registration s_failing{ "TestFailingGameFeature", &activateFailingTestFeature };
    const Subscription                   feature = registry.subscribeEntry( &s_feature );
    const Subscription                   failing = registry.subscribeEntry( &s_failing );
    SW_REQUIRE_TRUE( feature.isActive() );
    SW_REQUIRE_TRUE( failing.isActive() );
    GameFeatureScopeFixture fixture;
    TestOwnedService::s_destroyedCount = 0;
    {
        const unique_ptr<ScopedGameFeature> pScope = fixture.makeScope( "game", ScopedGameFeature::CatalogRule::PackData );
        SW_REQUIRE_TRUE( pScope->activateFeatures( { hashed_string( "testgamefeature" ) } ) ); // 이름은 대소문자를 가리지 않는다
        SW_EXPECT_NOT_NULL( fixture._gameScope.find<TestOwnedService>() );
        pScope->finishActivation();
        SW_EXPECT_EQUAL( 0u, pScope->deactivate() );
        SW_EXPECT_NULL( fixture._gameScope.find<TestOwnedService>() );
        SW_EXPECT_EQUAL( 1, TestOwnedService::s_destroyedCount );
    }
    SW_EXPECT_FALSE( fixture.makeScope( "twice" )->activateFeatures( { hashed_string( "TestGameFeature" ), hashed_string( "TestGameFeature" ) } ) );
    SW_EXPECT_FALSE( fixture.makeScope( "unknown" )->activateFeatures( { hashed_string( "NoSuchGameFeature" ) } ) );
    SW_EXPECT_FALSE( fixture.makeScope( "failing" )->activateFeatures( { hashed_string( "TestFailingGameFeature" ) } ) );
    SW_EXPECT_NULL( fixture._gameScope.find<TestOwnedService>() ); // 진 범위가 사라지며 거뒀다
    SW_EXPECT_TRUE( fixture.makeScope( "empty" )->activateFeatures( {} ) );
}

/** @brief [GameFeatureTest] 등록 구독: 구독한 기능은 이름으로 찾고, 같은 이름의 둘째 등록은 빈 구독이며, 첫 구독을 놓으면 빠진다 */
SW_TEST_CASE( GameFeatureTest, SubscriptionOwnsRegistration )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    GameFeatureSubsystem                 registry;
    static const GameFeatureSubsystem::Registration s_first{ "TestSubscribedFeature", &activateTestFeature };
    static const GameFeatureSubsystem::Registration s_twin{ "testsubscribedfeature", &activateFailingTestFeature };
    Subscription                         first = registry.subscribeEntry( &s_first );
    SW_REQUIRE_TRUE( first.isActive() );
    SW_EXPECT_TRUE( registry.findFeature( "TestSubscribedFeature" ) == &s_first );

    const Subscription twin = registry.subscribeEntry( &s_twin ); // 이름은 대소문자를 가리지 않아 겹친다
    SW_EXPECT_FALSE( twin.isActive() );
    SW_EXPECT_TRUE( registry.findFeature( "TestSubscribedFeature" ) == &s_first );

    first.reset();
    SW_EXPECT_NULL( registry.findFeature( "TestSubscribedFeature" ) );
}

SW_TEST_FILE_END()
