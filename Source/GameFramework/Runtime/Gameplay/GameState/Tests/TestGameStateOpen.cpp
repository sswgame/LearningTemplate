#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Runtime/Foundation/Condition/GameFlags.h"
#include "GameFramework/Runtime/Foundation/Condition/IGameFlagsOwner.h"
#include "GameFramework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "GameFramework/Runtime/Gameplay/GameState/StateSectionTableUtil.h"
#include "GameFramework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    /** @brief 늘 열린 자기 플래그를 내는 플래그 주인입니다. */
    REFLECT( HideInMenu )
    struct FlagsOwnerTestComponent : public Component
    {
        REFLECT_BODY();
        REFLECT_INTERFACE( IGameFlagsOwner, _gameFlagsOwnerPort );

        /** @brief 주인의 `_flags` 를 내는 포트입니다. */
        struct GameFlagsOwnerPort final : IGameFlagsOwner
        {
            GameFlags* findOpenFlags() override { return &getPortOwner<FlagsOwnerTestComponent>( *this, offsetof( FlagsOwnerTestComponent, _gameFlagsOwnerPort ) )._flags; }
        };

        GameFlags          _flags;
        GameFlagsOwnerPort _gameFlagsOwnerPort;
    };
} // namespace sw

using namespace sw;

/**
 * @brief [GameStateOpenTest] 오브젝트에 붙지 않은(판 상태를 찾을 수 없는) 디렉터는 판을 열지 못하고 오류와 Refused 를 받는다
 */
SW_TEST_CASE( GameStateOpenTest, MissingStateIsRefused )
{
    SW_EXPECT_LOG( "GameState.MissingOnOwner" );
    GameStateComponent  loose;
    GameStateInitResult result = GameStateInitResult::Fresh;

    SW_EXPECT_TRUE( GameStateComponent::openOnOwner( loose, GameStateSettings{}, result ) == nullptr );
    SW_EXPECT_TRUE( result == GameStateInitResult::Refused );
    SW_EXPECT_TRUE( GameStateComponent::openOnOwner( loose, GameStateSettings{} ) == nullptr );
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
    SW_REQUIRE_TRUE( pFirst->initialize( GameStateSettings{} ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( pSecond->initialize( GameStateSettings{} ) == GameStateInitResult::Refused );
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
    SW_REQUIRE_TRUE( pScene->initialize( GameStateSettings{} ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( IGameFlagsOwner::findOpen( &manager ) == &pScene->getFlags() );

    GameObject* const              pLevel = manager.createGameObject( hashed_string( "SubLevel" ) );
    FlagsOwnerTestComponent* const pLoose = pLevel->addComponent<FlagsOwnerTestComponent>(); // 같은 계약의 둘째 주인 — 레지스트리 인터페이스 칸에 저절로 오른다
    SW_REQUIRE_NOT_NULL( pLoose );
    SW_EXPECT_NULL( IGameFlagsOwner::findOpen( &manager ) );
    SW_REQUIRE_TRUE( pLevel->removeComponent( pLoose ) );
    SW_EXPECT_TRUE( IGameFlagsOwner::findOpen( &manager ) == &pScene->getFlags() );
}

#include "TestGameStateOpen.cpp.gen.inl"
