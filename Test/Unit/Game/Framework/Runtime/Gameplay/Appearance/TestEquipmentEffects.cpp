// EquipmentEffectsTest — 낀 장비 · 끼운 아이템의 지속 이펙트와 능력치가 어빌리티 시스템에 걸리고, 벗으면 거두며, 밖에서 거둬지면 다시 걸고, 저장 · 불러오기를 견딘다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityClassRegistryTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestEquipmentEffects )

using namespace sw;

namespace
{
    /** @brief 오래 도는 어빌리티입니다 — 저장하는 순간 실행 중이다. */
    class HoldAbility final : public Ability
    {
    public:
        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            (void)pTriggerEvent;
            (void)AbilityTestAccess::waitDelay( *this, Duration::fromSeconds( 10.0f ), SW_DELEGATE_METHOD( Delegate<void()>, &HoldAbility::handleDelayFinished, this ) );
        }

    private:
        void handleDelayFinished() { AbilityTestAccess::endAbility( *this ); }
    };

    /** @brief 아이템 · 어빌리티 카탈로그와 게임 서비스를 세우고 장비 · 어빌리티 시스템을 가진 캐릭터를 만듭니다. */
    struct EquipmentEffectsFixture
    {
        ItemCatalog          _items;
        AppearanceDatabase   _database;
        AbilityCatalog       _abilities;
        AbilityClassRegistry _classes;
        Subscription         _holdClass;
        SubsystemCollection  _scope;
        uint8                _bReady : 1;

        EquipmentEffectsFixture()
            : _bReady{ SW_FALSE }
        {
            bool bLoaded = _items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="helm" slot="Head" wornEffects="GE_Vigor" sockets="Gem"><Stats armor="3"/></Item>
  <Item id="oathhelm" slot="Head" wornEffects="GE_Oath"><Stats armor="3"/></Item>
  <Item id="gem" socketType="Gem" wornEffects="GE_Gem"/>
  <StatAttribute id="armor" attribute="Armor"/>
</ItemCatalog>)",
                                                                  "EquipmentEffectsTest" );
            bLoaded                = bLoaded && _database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)", "EquipmentEffectsTest" );
            bLoaded                = bLoaded && AppearanceDatabaseTestAccess::finishLoad( _database, _items );
            bLoaded                = bLoaded && _abilities.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_EquipmentStats" durationPolicy="Infinite"/>
  <AbilityEffect id="GE_HeroStats" durationPolicy="Infinite"/>
  <AbilityEffect id="GE_Vigor" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="10"/></AbilityEffect>
  <AbilityEffect id="GE_Gem" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="5"/></AbilityEffect>
  <AbilityEffect id="GE_Oath" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="20"/><GrantAbility id="GA_Hold"/></AbilityEffect>
  <Ability id="GA_Hold" class="Hold"/>
</AbilityCatalog>)",
                                                                                 "EquipmentEffectsTest" );
            _holdClass             = AbilityClassRegistryTestAccess::registerAbilityClass( _classes, hashed_string( "Hold" ), []() -> unique_ptr<Ability>
            { return make_unique<HoldAbility>(); } );
            const bool bRegistered = _holdClass.isActive() && _scope.registerBorrowed( &_database );
            _bReady                = bLoaded && bRegistered ? SW_TRUE : SW_FALSE;
        }

        CharacterEquipmentComponent* makeHero( GameObjectManager& manager, const utf8* pName, AbilitySystemComponent*& pOutAbility )
        {
            GameObject* const                  pHero      = manager.createGameObject( hashed_string( pName ) );
            CharacterEquipmentComponent* const pEquipment = pHero->addComponent<CharacterEquipmentComponent>();
            pOutAbility                                    = pHero->addComponent<AbilitySystemComponent>();
            pOutAbility->setCatalog( &_abilities );
            pOutAbility->setClassRegistry( &_classes );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *pOutAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            return pEquipment;
        }

        /** @brief 저장한 순서의 반대가 아닌, 어빌리티 시스템을 장비보다 먼저 되돌립니다(새 판의 장비는 비어 있다). */
        [[nodiscard]] static bool copyState( CharacterEquipmentComponent& sourceEquipment, AbilitySystemComponent& sourceAbility, CharacterEquipmentComponent& targetEquipment,
                                             AbilitySystemComponent& targetAbility )
        {
            vector<uint8> abilityBytes;
            vector<uint8> equipmentBytes;
            if ( StateIO::writeBytes( sourceAbility, abilityBytes ) == false || StateIO::writeBytes( sourceEquipment, equipmentBytes ) == false )
                return false;
            ComponentStateCodec::restoreComponent( targetAbility, std::move( abilityBytes ) );
            ComponentStateCodec::restoreComponent( targetEquipment, std::move( equipmentBytes ) );
            return true;
        }
    };

    struct EquipmentEffectsTestUtil
    {
        static float32 readAttribute( const AbilitySystemComponent& ability, const utf8* pName ) { return ability.getAttributeValue( hashed_string( pName ) ).value_or( -1.0f ); }

        static InventoryCommandResult equip( CharacterEquipmentComponent& equipment, int32 from, const utf8* pEquipSlot )
        {
            return equipment.equipItem( from, pEquipSlot ).value_or( InventoryCommandResult::InvalidSlot );
        }
    };
} // namespace

/** @brief [EquipmentEffectsTest] 끼면 능력치 · 착용 · 끼운 아이템의 효과가 걸리고, 밖에서 거두면 겹치지 않게 다시 걸며, 빼고 벗으면 거둔다 */
SW_TEST_CASE( EquipmentEffectsTest, WornAndSocketedEffectsFollowTheEquipment )
{
    EquipmentEffectsFixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SceneSubsystem& sceneManager = fixture._scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ fixture._scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/equipmenteffects.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    AbilitySystemComponent*            pAbility   = nullptr;
    CharacterEquipmentComponent* const pEquipment = fixture.makeHero( manager, "Hero", pAbility );
    SW_REQUIRE_TRUE( pEquipment != nullptr && pAbility != nullptr );
    AbilitySystemComponent*            pOtherAbility   = nullptr;
    CharacterEquipmentComponent* const pOtherEquipment = fixture.makeHero( manager, "Other", pOtherAbility );
    SW_REQUIRE_TRUE( pOtherEquipment != nullptr && pOtherAbility != nullptr );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_REQUIRE_TRUE( pEquipment->receiveItem( hashed_string( "helm" ), 1 ) == ItemGrantResult::Granted );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pEquipment, 0, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_NEAR( 3.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "Armor" ), 0.001f );
    SW_EXPECT_EQUAL( 1, pEquipment->countAppliedEffects() );

    SW_REQUIRE_TRUE( pEquipment->receiveItem( hashed_string( "gem" ), 1 ) == ItemGrantResult::Granted );
    const int32 gemSlot = pEquipment->requireBag().findFirstSlot( hashed_string( "gem" ) ).value_or( InventoryCommand::kNoSlot );
    SW_REQUIRE_TRUE( pEquipment->socketItem( "Head", InventoryCommand::kNoSlot, gemSlot, 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 115.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_EQUAL( 2, pEquipment->countAppliedEffects() );
    SW_EXPECT_EQUAL( 3u, pAbility->effects().getCount() ); // 능력치 1 + 착용 2

    vector<ActiveEffectHandle> listHandle;
    for ( const auto& pEffect : pAbility->effects().getList() )
    {
        listHandle.push_back( pEffect->_handle );
    }
    for ( const ActiveEffectHandle handle : listHandle )
    {
        SW_EXPECT_TRUE( pAbility->removeActiveEffect( handle, AbilitySystemComponent::kAllStacks ) );
    }
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 3u, pAbility->effects().getCount() ); // 다시 걸되 겹치지 않는다
    SW_EXPECT_NEAR( 115.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );

    // 끼운 것은 장비 개체를 따라간다 — 벗어서 주운 길(`receiveStack`)로 넘겨 끼면 받은 쪽에 걸린다
    SW_EXPECT_TRUE( pEquipment->unequipToBag( hashed_string( "Head" ) ) );
    const int32 helmSlot = pEquipment->requireBag().findFirstSlot( hashed_string( "helm" ) ).value_or( InventoryCommand::kNoSlot );
    SW_REQUIRE_TRUE( helmSlot != InventoryCommand::kNoSlot );
    SW_REQUIRE_TRUE( pOtherEquipment->receiveStack( pEquipment->requireBag().getSlot( helmSlot ) ) == ItemGrantResult::Granted );
    const int32 otherHelmSlot = pOtherEquipment->requireBag().findFirstSlot( hashed_string( "helm" ) ).value_or( InventoryCommand::kNoSlot );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pOtherEquipment, otherHelmSlot, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 115.0f, EquipmentEffectsTestUtil::readAttribute( *pOtherAbility, "MaxHealth" ), 0.001f );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pEquipment, helmSlot, "Head" ) == InventoryCommandResult::Ok );

    SW_REQUIRE_TRUE( pEquipment->unsocketItem( "Head", InventoryCommand::kNoSlot, 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_TRUE( pEquipment->unequipToBag( hashed_string( "Head" ) ) );
    SW_EXPECT_EQUAL( 0u, pAbility->effects().getCount() );
    SW_EXPECT_NEAR( 100.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_NEAR( 0.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "Armor" ), 0.001f );
    manager.endPlay();
}

/** @brief [EquipmentEffectsTest] 능력치는 컴포넌트의 칸이 고른 이펙트로 걸고, 카탈로그에 없는 이펙트면 걸지 않고 오류다 */
SW_TEST_CASE( EquipmentEffectsTest, StatEffectComesFromTheComponentField )
{
    EquipmentEffectsFixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SceneSubsystem& sceneManager = fixture._scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ fixture._scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/equipmentstateffect.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    AbilitySystemComponent*            pAbility          = nullptr;
    AbilitySystemComponent*            pBrokenAbility    = nullptr;
    CharacterEquipmentComponent* const pEquipment        = fixture.makeHero( manager, "Hero", pAbility );
    CharacterEquipmentComponent* const pBrokenEquipment  = fixture.makeHero( manager, "Broken", pBrokenAbility );
    test::ReflectedFieldRead::write( *pEquipment, "_statEffectID", hashed_string( "GE_HeroStats" ) );
    test::ReflectedFieldRead::write( *pBrokenEquipment, "_statEffectID", hashed_string( "GE_Nowhere" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_REQUIRE_TRUE( pEquipment->receiveItem( hashed_string( "helm" ), 1 ) == ItemGrantResult::Granted );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pEquipment, 0, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 3.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "Armor" ), 0.001f );
    bool bApplied = false;
    for ( const auto& pEffect : pAbility->effects().getList() )
    {
        bApplied = bApplied || pEffect->_spec._pDef->_id == hashed_string( "GE_HeroStats" );
    }
    SW_EXPECT_TRUE( bApplied );

    SW_REQUIRE_TRUE( pBrokenEquipment->receiveItem( hashed_string( "helm" ), 1 ) == ItemGrantResult::Granted );
    SW_EXPECT_LOG( "CharacterEquipment.StatEffectMissing" );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pBrokenEquipment, 0, "Head" ) == InventoryCommandResult::Ok );
    SW_EXPECT_NEAR( 0.0f, EquipmentEffectsTestUtil::readAttribute( *pBrokenAbility, "Armor" ), 0.001f );
    manager.endPlay();
}

/** @brief [EquipmentEffectsTest] 다른 가방에서 끼면 부옵션째 옮겨 가 능력치에 들고, 없는 아이템은 거절한다 */
SW_TEST_CASE( EquipmentEffectsTest, WearingFromAnotherBagKeepsTheRolledOption )
{
    EquipmentEffectsFixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SceneSubsystem& sceneManager = fixture._scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ fixture._scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/equipmentwear.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    AbilitySystemComponent*            pAbility   = nullptr;
    CharacterEquipmentComponent* const pEquipment = fixture.makeHero( manager, "Hero", pAbility );
    SW_REQUIRE_TRUE( pEquipment != nullptr && pAbility != nullptr );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    Inventory     source{ fixture._items, 4 };
    InventorySlot helm;
    helm._itemID = hashed_string( "helm" );
    helm._count  = 1;
    RolledOption option;
    option._id    = hashed_string( "armor" );
    option._value = 4;
    helm._listRoll.push_back( option );
    SW_REQUIRE_TRUE( source.addStack( helm ) );

    SW_EXPECT_FALSE( pEquipment->wearFrom( source, hashed_string( "gem_missing" ) ) );
    SW_REQUIRE_TRUE( pEquipment->wearFrom( source, hashed_string( "helm" ) ) );
    SW_EXPECT_EQUAL( 0, source.getItemCount( hashed_string( "helm" ) ) );
    SW_EXPECT_NEAR( 7.0f, EquipmentEffectsTestUtil::readAttribute( *pAbility, "Armor" ), 0.001f ); // 기본 3 + 부옵션 4
    manager.endPlay();
}

/** @brief [EquipmentEffectsTest] 장비가 올린 최대치까지 찬 체력은 불러와도 잘리지 않고, 불러온 효과는 장비가 겹쳐 걸지 않는다 */
SW_TEST_CASE( EquipmentEffectsTest, SaveLoadKeepsHealthRaisedByEquipment )
{
    EquipmentEffectsFixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SceneSubsystem& sceneManager = fixture._scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ fixture._scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/equipmentsave.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    AbilitySystemComponent*            pSourceAbility = nullptr;
    AbilitySystemComponent*            pTargetAbility = nullptr;
    CharacterEquipmentComponent* const pSource        = fixture.makeHero( manager, "Source", pSourceAbility );
    CharacterEquipmentComponent* const pTarget        = fixture.makeHero( manager, "Target", pTargetAbility );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_REQUIRE_TRUE( pSource->receiveItem( hashed_string( "helm" ), 1 ) == ItemGrantResult::Granted );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pSource, 0, "Head" ) == InventoryCommandResult::Ok );
    SW_REQUIRE_TRUE( pSourceAbility->setAttributeBaseValue( hashed_string( "Health" ), 110.0f ) );

    SW_REQUIRE_TRUE( EquipmentEffectsFixture::copyState( *pSource, *pSourceAbility, *pTarget, *pTargetAbility ) );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pTargetAbility, "Health" ), 0.001f );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 2u, pTargetAbility->effects().getCount() ); // 능력치 1 + 착용 1
    SW_EXPECT_EQUAL( 1, pTarget->countAppliedEffects() );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pTargetAbility, "MaxHealth" ), 0.001f );
    SW_EXPECT_NEAR( 3.0f, EquipmentEffectsTestUtil::readAttribute( *pTargetAbility, "Armor" ), 0.001f );
    SW_EXPECT_NEAR( 110.0f, EquipmentEffectsTestUtil::readAttribute( *pTargetAbility, "Health" ), 0.001f );
    manager.endPlay();
}

/** @brief [EquipmentEffectsTest] 장비가 준 어빌리티가 도는 중에 저장한 상태를 새 캐릭터가 불러오면 거절하지 않고 이어 돈다 */
SW_TEST_CASE( EquipmentEffectsTest, SaveLoadResumesAbilityGrantedByEquipment )
{
    EquipmentEffectsFixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SceneSubsystem& sceneManager = fixture._scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ fixture._scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/equipmentgrant.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    AbilitySystemComponent*            pSourceAbility = nullptr;
    AbilitySystemComponent*            pTargetAbility = nullptr;
    CharacterEquipmentComponent* const pSource        = fixture.makeHero( manager, "Source", pSourceAbility );
    CharacterEquipmentComponent* const pTarget        = fixture.makeHero( manager, "Target", pTargetAbility );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_REQUIRE_TRUE( pSource->receiveItem( hashed_string( "oathhelm" ), 1 ) == ItemGrantResult::Granted );
    SW_REQUIRE_TRUE( EquipmentEffectsTestUtil::equip( *pSource, 0, "Head" ) == InventoryCommandResult::Ok );
    const AbilitySpecHandle sourceHold = pSourceAbility->abilities().findHandle( hashed_string( "GA_Hold" ) );
    SW_REQUIRE_TRUE( pSourceAbility->tryActivateAbility( sourceHold ) == AbilityActivationResult::Activated );

    SW_REQUIRE_TRUE( EquipmentEffectsFixture::copyState( *pSource, *pSourceAbility, *pTarget, *pTargetAbility ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    const AbilitySpecHandle targetHold = pTargetAbility->abilities().findHandle( hashed_string( "GA_Hold" ) );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isAbilityActive( *pTargetAbility, targetHold ) );
    SW_EXPECT_EQUAL( 1u, pTargetAbility->abilities().getCount() );
    SW_EXPECT_NEAR( 120.0f, EquipmentEffectsTestUtil::readAttribute( *pTargetAbility, "MaxHealth" ), 0.001f );
    manager.endPlay();
}

SW_TEST_FILE_END()
