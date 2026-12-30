#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/AutoHuntComponent.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutoHuntComponent )

using namespace sw;

namespace
{
    /** @struct AutoHuntComponentTestAccess @brief `AutoHuntComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutoHuntComponentTestAccess
    {
        static constexpr const utf8* kSetOn = "setOn";

        static void setOn( AutoHuntComponent& self, bool bOn ) { test::ReflectedMethod<void( bool )>::call( self, kSetOn, bOn ); }

        static constexpr const utf8* kStopReasonField = "_stopReason";

        static AutoHuntStopReason getStopReason( const AutoHuntComponent& self ) { return test::ReflectedFieldRead::readReference<AutoHuntStopReason>( self, kStopReasonField ); }
    };

    /** @brief 칸 하나짜리 가방과 자동 사냥, 블랙보드를 갖춘 판입니다. */
    struct AutoHuntWorld
    {
        GameObjectManager   _manager{};
        ItemCatalog         _catalog{};
        Blackboard          _blackboard{};
        GameObject*         _pBagOwner{ nullptr };
        InventoryComponent* _pBag{ nullptr };
        AutoHuntComponent*  _pHunt{ nullptr };

        AutoHuntWorld()
        {
            _pBagOwner = _manager.createGameObject( hashed_string( "PlayerState" ) );
            _pBag      = _pBagOwner->addComponent<InventoryComponent>();
            _pHunt     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<AutoHuntComponent>();
            _blackboard.declare( PickupComponent::kPositionKey, PickupComponent::kDistanceKey );
        }

        [[nodiscard]] bool initializeBag()
        {
            InventoryDesc settings;
            settings._slotCount = 1;
            return _pBag->initialize( _catalog, settings ) == GameStateInitResult::Fresh;
        }

        void dropItem( const float3& position )
        {
            GameObject*     pObject = _manager.createGameObject( hashed_string( "Drop" ) );
            SceneComponent* pRoot   = pObject->addComponent<SceneComponent>();
            pRoot->setWorldPosition( position );
            InventorySlot slot;
            slot._itemID = hashed_string( "Sword" );
            slot._count  = 1;
            PickupComponentTestAccess::setItem( *pObject->addComponent<PickupComponent>(), slot );
        }

        void update( const float3& position, bool bAlive ) { _pHunt->updateHunt( _blackboard, _manager, _pBagOwner, position, bAlive ); }
    };
} // namespace

/** @brief [AutoHuntTest] 토글 액션 이름은 코드 기본값이 없다 — 입력 맵에 적힌 이름을 씬이 준다(코드에 사본이 있으면 맵의 이름을 바꿔도 조용히 어긋난다) */
SW_TEST_CASE( AutoHuntTest, ToggleActionHasNoCodeDefault )
{
    AutoHuntWorld world;
    SW_EXPECT_TRUE( world._pHunt->getToggleAction().empty() );
}

/** @brief [AutoHuntTest] 토글로 켜고, 이동 · 버튼 조작은 수동으로 돌리며, 꺼져 있을 때의 조작은 아무것도 바꾸지 않는다 */
SW_TEST_CASE( AutoHuntTest, ManualInputReturnsControl )
{
    AutoHuntWorld world;
    AutoHuntComponent&                   hunt = *world._pHunt;

    hunt.applyPlayerInput( false, true, 1.0f );
    SW_EXPECT_TRUE( AutoHuntComponentTestAccess::getStopReason( hunt ) == AutoHuntStopReason::None );
    hunt.applyPlayerInput( true, false, 0.0f );
    SW_REQUIRE_TRUE( hunt.isOn() );
    hunt.applyPlayerInput( false, false, 0.1f ); // 데드존 안의 흔들림은 조작이 아니다
    SW_EXPECT_TRUE( hunt.isOn() );
    hunt.applyPlayerInput( false, false, 0.5f );
    SW_EXPECT_TRUE( hunt.isOn() == false );
    SW_EXPECT_TRUE( AutoHuntComponentTestAccess::getStopReason( hunt ) == AutoHuntStopReason::Manual );
    hunt.applyPlayerInput( true, false, 0.0f );
    hunt.applyPlayerInput( false, true, 0.0f );
    SW_EXPECT_TRUE( hunt.isOn() == false );
}

/** @brief [AutoHuntTest] 쓰러지거나 시작 자리에서 범위 밖으로 나가면 그 까닭으로 멈춘다 */
SW_TEST_CASE( AutoHuntTest, StopsOnDeathAndLeash )
{
    AutoHuntWorld world;
    AutoHuntComponent&                   hunt = *world._pHunt;

    AutoHuntComponentTestAccess::setOn( hunt, true );
    world.update( float3{}, true );
    SW_EXPECT_TRUE( hunt.isInLeash( float3{ 11.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( hunt.isInLeash( float3{ 13.0f, 0.0f, 0.0f } ) == false );
    world.update( float3{ 13.0f, 0.0f, 0.0f }, true );
    SW_EXPECT_TRUE( AutoHuntComponentTestAccess::getStopReason( hunt ) == AutoHuntStopReason::OutOfRange );

    AutoHuntComponentTestAccess::setOn( hunt, true );
    world.update( float3{}, false );
    SW_EXPECT_TRUE( AutoHuntComponentTestAccess::getStopReason( hunt ) == AutoHuntStopReason::Died );
}

/** @brief [AutoHuntTest] 꺼져 있으면 줍지 않고, 켜면 먼 것은 칸에 적고 닿으면 가방에 넣으며, 가방이 받지 않으면 멈춘다 */
SW_TEST_CASE( AutoHuntTest, LootsAndStopsWhenBagIsFull )
{
    SW_EXPECT_LOG( "Pickup.NotGranted" );
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 시험 주제는 줍기라 토글 액션(씬이 적는 필수 칸) 없이 플레이를 시작한다
    AutoHuntWorld world;
    AutoHuntComponent&                   hunt = *world._pHunt;
    SW_REQUIRE_TRUE( world.initializeBag() );
    world.dropItem( float3{ 3.0f, 0.0f, 0.0f } );
    world._manager.beginPlay();

    world.update( float3{}, true );
    SW_EXPECT_TRUE( world._blackboard.get( PickupComponent::kDistanceKey ).has_value() == false );
    AutoHuntComponentTestAccess::setOn( hunt, true );
    world.update( float3{}, true );
    SW_REQUIRE_TRUE( world._blackboard.get( PickupComponent::kDistanceKey ).has_value() );
    SW_EXPECT_NEAR( 3.0f, *world._blackboard.get( PickupComponent::kDistanceKey ), 0.001f );
    world.update( float3{ 2.5f, 0.0f, 0.0f }, true );
    SW_EXPECT_EQUAL( 1, world._pBag->requireInventory().getItemCount( hashed_string( "Sword" ) ) );
    SW_EXPECT_TRUE( hunt.isOn() );

    world.dropItem( float3{ 2.5f, 0.0f, 0.0f } );
    world.update( float3{ 2.5f, 0.0f, 0.0f }, true );
    SW_EXPECT_TRUE( AutoHuntComponentTestAccess::getStopReason( hunt ) == AutoHuntStopReason::BagFull );
}

SW_TEST_FILE_END()
