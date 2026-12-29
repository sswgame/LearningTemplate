#include "pch.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief 늘 열린 자기 플래그를 내는 플래그 주인입니다. */
    REFLECT( HideInMenu )
    struct FlagsOwnerTestComponent : public Component
    {
        REFLECT_BODY();
        GameFlags                                   _flags;
        PROPERTY( Interface = IGameFlagsOwner )
        GameFlagsOwnerPort<FlagsOwnerTestComponent> _gameFlagsOwnerPort{ *this };

        explicit FlagsOwnerTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief 자기 `_flags` 를 냅니다(포트가 넘긴다). */
        GameFlags* findOpenFlags() { return &_flags; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGameStateOpen )

using namespace sw;

namespace
{
    /** @struct GameStateComponentTestAccess @brief `GameStateComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameStateComponentTestAccess
    {
        static constexpr const utf8* kOpenOnOwnerWithResult = "openOnOwnerWithResult";

        static GameStateComponent* openOnOwner( const Component& component, const GameStateDesc& settings, GameStateInitResult& outResult ) { return test::ReflectedMethod<GameStateComponent*( const Component&, const GameStateDesc&, GameStateInitResult& )>::callStatic<GameStateComponent>( kOpenOnOwnerWithResult, component, settings, outResult ); }
    };
} // namespace

/**
 * @brief [GameStateOpenTest] 오브젝트에 붙지 않은(판 상태를 찾을 수 없는) 디렉터는 판을 열지 못하고 오류와 Refused 를 받는다
 */
SW_TEST_CASE( GameStateOpenTest, MissingStateIsRefused )
{
    SW_EXPECT_LOG( "GameState.MissingOnOwner" );
    GameObject looseOwner;
    GameStateComponent  loose{ looseOwner };
    GameStateInitResult result = GameStateInitResult::Fresh;

    SW_EXPECT_TRUE( GameStateComponentTestAccess::openOnOwner( loose, GameStateDesc{}, result ) == nullptr );
    SW_EXPECT_TRUE( result == GameStateInitResult::Refused );
    SW_EXPECT_TRUE( GameStateComponent::openOnOwner( loose, GameStateDesc{} ) == nullptr );
}

/**
 * @brief [GameStateOpenTest] 월드 상태는 씬에 하나다 — 같은 씬의 둘째 판 상태는 등록에서 오류로 거절되어(`onRegister`) 레지스트리에 오르지 않고 열리지도 않으며,
 *        찾는 쪽(`findOpen`)은 첫 판만 본다(하위 레벨 미니게임이 바탕 씬에 판 상태를 두어도 시계 · 날씨가 갈리지 않는다)
 */
SW_TEST_CASE( GameStateOpenTest, SecondStateInSceneIsRefused )
{
    SW_EXPECT_LOG( "GameState.SecondInScene" );
    GameObjectManager         manager;
    GameStateComponent* const pFirst  = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    GameStateComponent* const pSecond = manager.createGameObject( hashed_string( "CardTable" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_REQUIRE_TRUE( pFirst->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( pSecond->initialize( GameStateDesc{} ) == GameStateInitResult::Refused );
    SW_EXPECT_FALSE( pSecond->isInitialized() );
    SW_EXPECT_TRUE( GameStateComponent::findOpen( &manager ) == pFirst );
    SW_EXPECT_FALSE( GameStateComponent::findOpen( &manager ) == pSecond ); // 목록에는 둘 다 있어도 열린 것은 첫 판뿐이다
}

/**
 * @brief [GameStateOpenTest] 월드 플래그 소유자가 씬에 둘 열려 있으면 찾는 쪽(`IGameFlagsOwner::findOpen`, 활성자 볼륨의 진행 플래그)이 오류로 멈춘다. 등록 순서로 고르지 않는다
 * @details 판 상태는 둘째 열기를 거절하므로, 같은 계약을 내보내는 다른 컴포넌트(`FlagsOwnerTestComponent`)로 "둘 열림" 을 만든다(하위 레벨이 둘째 소유자를 연 경우).
 */
SW_TEST_CASE( GameStateOpenTest, SecondOpenFlagsOwnerIsAnError )
{
    SW_EXPECT_LOG( "GameFlagsOwner.SeveralOpen" );
    GameObjectManager         manager;
    GameStateComponent* const pScene = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_NOT_NULL( pScene );
    SW_REQUIRE_TRUE( pScene->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( IGameFlagsOwner::findOpen( &manager ) == &pScene->getFlags() );

    GameObject* const              pLevel = manager.createGameObject( hashed_string( "SubLevel" ) );
    FlagsOwnerTestComponent* const pLoose = pLevel->addComponent<FlagsOwnerTestComponent>(); // 같은 계약의 둘째 주인 — 레지스트리 인터페이스 칸에 저절로 오른다
    SW_REQUIRE_NOT_NULL( pLoose );
    SW_EXPECT_NULL( IGameFlagsOwner::findOpen( &manager ) );
    SW_REQUIRE_TRUE( pLevel->removeComponent( pLoose ) );
    SW_EXPECT_TRUE( IGameFlagsOwner::findOpen( &manager ) == &pScene->getFlags() );
}

/** @brief [GameStateOpenTest] `_flag` 를 적은 콘텐츠 규칙의 적용 값은 월드 플래그가 되어 조건식이 읽고, 값이 바뀌면 따라간다 */
SW_TEST_CASE( GameStateOpenTest, ContentRuleFlagMirrorsIntoWorldFlags )
{
    GameObjectManager         manager;
    GameStateComponent* const pState = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_NOT_NULL( pState );
    SW_REQUIRE_TRUE( pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    ContentRulesComponent* const pRules = manager.createGameObject( hashed_string( "Rules" ) )->addComponent<ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    ContentRuleDef rule;
    rule._id           = hashed_string( "mirrored" );
    rule._defaultValue = 1;
    rule._flag         = test::TestRunner::declareTestFlag( "rules.mirrored" );
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );

    test::ReflectedMethod<void()>::call( *pRules, "mirrorFlags" );
    SW_EXPECT_EQUAL( 1, pState->getFlags().getFlag( rule._flag ) );
    SW_EXPECT_TRUE( pRules->setRule( rule._id, 0 ) );
    test::ReflectedMethod<void()>::call( *pRules, "mirrorFlags" );
    SW_EXPECT_EQUAL( 0, pState->getFlags().getFlag( rule._flag ) );
}

SW_TEST_FILE_END()

#include "TestGameStateOpen.cpp.gen.inl"
