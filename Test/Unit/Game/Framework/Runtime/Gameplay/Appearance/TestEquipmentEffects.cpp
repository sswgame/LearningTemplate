// EquipmentEffectsTest — 낀 장비 · 끼운 아이템의 지속 이펙트와 능력치가 어빌리티 시스템에 걸리고, 벗으면 거두며, 밖에서 거둬지면 다시 건다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

SW_TEST_FILE_BEGIN( TestEquipmentEffects )

using namespace sw;

namespace
{
    struct EquipmentEffectsTestUtil
    {
        static float32 readAttribute( const AbilitySystemComponent& ability, const utf8* pName ) { return ability.getAttributeValue( hashed_string( pName ) ).value_or( -1.0f ); }

        static InventoryCommandResult run( CharacterEquipmentComponent& equipment, InventoryCommandKind kind, int32 from, const utf8* pEquipSlot )
        {
            InventoryCommand command{};
            command._kind      = kind;
            command._fromSlot  = from;
            command._equipSlot = hashed_string( pEquipSlot );
            return equipment.applyCommand( command ).value_or( InventoryCommandResult::InvalidSlot );
        }
    };
} // namespace

/** @brief [EquipmentEffectsTest] 끼면 능력치 · 착용 · 끼운 아이템의 효과가 걸리고, 밖에서 거두면 겹치지 않게 다시 걸며, 빼고 벗으면 거둔다 */
SW_TEST_CASE( EquipmentEffectsTest, WornAndSocketedEffectsFollowTheEquipment )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="helm" slot="Head" wornEffects="GE_Vigor" sockets="Gem"><Stats armor="3"/></Item>
  <Item id="gem" socketKind="Gem" wornEffects="GE_Gem"/>
  <StatAttribute id="armor" attribute="Armor"/>
</ItemCatalog>)",
                                                   "EquipmentEffectsTest" ) );
    AppearanceDatabase database;
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)", "EquipmentEffectsTest" ) );
    SW_REQUIRE_TRUE( database.finishLoad( catalog ) );
    AbilityCatalog abilities;
    SW_REQUIRE_TRUE( abilities.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_Vigor" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="10"/></AbilityEffect>
  <AbilityEffect id="GE_Gem" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="5"/></AbilityEffect>
</AbilityCatalog>)",
                                                     "EquipmentEffectsTest" ) );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/equipmenteffects.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const                  pHero      = manager.createGameObject( hashed_string( "Hero" ) );
    CharacterEquipmentComponent* const pEquipment = pHero->addComponent<CharacterEquipmentComponent>();
    AbilitySystemComponent* const      pAbility   = pHero->addComponent<AbilitySystemComponent>();
    SW_REQUIRE_TRUE( pEquipment != nullptr && pAbility != nullptr );
    pAbility->setCatalog( &abilities );
    SW_REQUIRE_NOT_NULL( pAbility->addAttributeSet( test::CombatAttributeTestUtil::makeCombatAttributeSet() ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_REQUIRE_TRUE( pEquipment->receiveItem( hashed_string( "helm" ), 1 ) == ItemGrantResult::Granted );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::run( *pEquipment, InventoryCommandKind::Equip, 0, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_NEAR( 3.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "Armor" ), 0.001f );
    SW_EXPECT_EQUAL( 1, pEquipment->countAppliedEffects() );

    SW_REQUIRE_TRUE( pEquipment->receiveItem( hashed_string( "gem" ), 1 ) == ItemGrantResult::Granted );
    const int32 gemSlot = pEquipment->requireBag().findFirstSlot( hashed_string( "gem" ) ).value_or( InventoryCommand::kNoSlot );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::run( *pEquipment, InventoryCommandKind::Socket, gemSlot, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 115.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_EQUAL( 2, pEquipment->countAppliedEffects() );
    SW_EXPECT_EQUAL( 3u, pAbility->getActiveEffectCount() ); // 능력치 1 + 착용 2

    vector<ActiveEffectHandle> listHandle;
    for ( const auto& pEffect : pAbility->getActiveEffects() )
    {
        listHandle.push_back( pEffect->_handle );
    }
    for ( const ActiveEffectHandle handle : listHandle )
    {
        SW_EXPECT_TRUE( pAbility->removeActiveEffect( handle, AbilitySystemComponent::kAllStacks ) );
    }
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 3u, pAbility->getActiveEffectCount() ); // 다시 걸되 겹치지 않는다
    SW_EXPECT_NEAR( 115.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );

    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::run( *pEquipment, InventoryCommandKind::Unsocket, InventoryCommand::kNoSlot, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_TRUE( pEquipment->unequipToBag( hashed_string( "Head" ) ) );
    SW_EXPECT_EQUAL( 0u, pAbility->getActiveEffectCount() );
    SW_EXPECT_NEAR( 100.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_NEAR( 0.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "Armor" ), 0.001f );
    manager.endPlay();
}

SW_TEST_FILE_END()
