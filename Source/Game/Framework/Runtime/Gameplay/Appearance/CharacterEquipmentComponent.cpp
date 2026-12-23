#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ItemVisualCatalog.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 장비 칸과 가방을 게임 세이브에 싣습니다(모든 게임 — 게임마다 올리지 않는다). */
        const StatefulComponentRegistrar<CharacterEquipmentComponent> s_characterEquipmentComponentStateRegistration{ "CharacterEquipmentComponent" };

        /** @brief 강화 난수의 씨앗에 섞는 값입니다. 작은 씨앗(1)을 그대로 쓰면 xorshift 의 첫 굴림이 0 에 가까워 첫 강화가 늘 성공한다. */
        constexpr uint32 kEnhanceSeedSalt = 0x454E4843u;
    } // namespace

    CharacterEquipmentComponent::CharacterEquipmentComponent( GameObject& owner )
        : Component{ owner }
        , _character{}
        , _specTags{}
        , _tagSubscription{}
        , _equipment{}
        , _bag{}
        , _restore{}
        , _bStarted{ SW_FALSE }
        , _bSyncingEffects{ SW_FALSE }
    {
        setCanEverTick( false ); // 장비 효과를 뒤로 미룬 동안만 켠다
    }

    CharacterEquipmentComponent::~CharacterEquipmentComponent() = default;

    optional<int32> CharacterEquipmentComponent::findBagSlotCount( int32 bagSlot ) const
    {
        if ( _bag.has_value() == false )
            return nullopt;
        if ( bagSlot < 0 || bagSlot >= _bag->getSlotCount() )
            return nullopt;
        return _bag->getSlot( bagSlot )._count;
    }

    string CharacterEquipmentComponent::describeWornItem( const hashed_string& slot ) const
    {
        const InventorySlot* const pWorn = _equipment.has_value() ? _equipment->findEquipped( slot ) : nullptr;
        return pWorn != nullptr && pWorn->isEmpty() == false ? string( pWorn->_itemID.c_str() ) : string( "(empty)" );
    }

    float32 CharacterEquipmentComponent::computeEquippedStat( const hashed_string& stat ) const
    {
        StatBlock stats;
        if ( _equipment.has_value() )
            _equipment->computeStats( stats );
        return stats.getValue( stat );
    }

    optional<int32> CharacterEquipmentComponent::findWornEnhanceLevel( const hashed_string& slot ) const
    {
        const InventorySlot* const pWorn = _equipment.has_value() ? _equipment->findEquipped( slot ) : nullptr;
        if ( pWorn == nullptr || pWorn->isEmpty() )
            return nullopt;
        return pWorn->_enhanceLevel;
    }

    optional<int32> CharacterEquipmentComponent::findBagEnhanceLevel( int32 bagSlot ) const
    {
        const InventorySlot* const pItem = _bag.has_value() ? _bag->findFilledSlot( bagSlot ) : nullptr;
        if ( pItem == nullptr )
            return nullopt;
        return pItem->_enhanceLevel;
    }

    string CharacterEquipmentComponent::describeWornSockets( const hashed_string& slot ) const
    {
        const InventorySlot* const pWorn = _equipment.has_value() ? _equipment->findEquipped( slot ) : nullptr;
        const ItemDef* const       pDef  = pWorn != nullptr && pWorn->isEmpty() == false ? _equipment->getCatalog().find( pWorn->_itemID ) : nullptr;
        if ( pDef == nullptr || pDef->_listSocket.empty() )
            return string( "(none)" );
        StringBuilder<constant::buffer::kMax256> text;
        for ( int32 socket = 0; socket < static_cast<int32>( pDef->_listSocket.size() ); ++socket )
        {
            const hashed_string item = pWorn->getSocketed( socket );
            if ( socket > 0 )
                text.append( ',' );
            text.append( item.empty() ? "-" : item.c_str() );
        }
        return string( text.c_str() );
    }

    string CharacterEquipmentComponent::describeLastEnhance() const
    {
        return string( getEnumName( _lastEnhance ) );
    }

    void CharacterEquipmentComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _tagSubscription = GameObjectEvents::listen<&CharacterEquipmentComponent::handleTagsChanged>( *this, &GameObjectEvents::_tagsChanged );
    }

    void CharacterEquipmentComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const AppearanceDatabase* pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( pDatabase == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterEquipment.NoAppearanceDatabase", "'%#' has equipment but there is no AppearanceDatabase game service - nothing can be worn", getOwnerName().c_str() );
            return;
        }
        const ItemCatalog& catalog                   = pDatabase->requireItemCatalog();
        const uint32       previousEquipmentRevision = _equipment.has_value() ? _equipment->getRevision() : 0; // 다시 시작해도 개정 번호는 거꾸로 가지 않는다(화면이 번호로 갱신을 판정한다)
        const uint32       previousBagRevision       = _bag.has_value() ? _bag->getRevision() : 0;
        _equipment.emplace( catalog, pDatabase->getSlotCatalog().makeEquipmentLayout(), &pDatabase->getSets(), &_character );
        _equipment->continueRevisionAfter( previousEquipmentRevision );
        _bag.emplace( catalog, _bagSlotCount, _bagMaxWeight ); // 범위는 `PROPERTY( Min )` 가 거른다
        _bag->continueRevisionAfter( previousBagRevision );
        _enhanceRandom.setSeed( DeterministicRandom32::deriveSeed( WorldSeed::makeForWorld( *this, _enhanceSeed ).getValue(), kEnhanceSeedSalt ) ); // 받은 상태가 있으면 아래 `_restore.open` 이 덮는다
        _bStarted = SW_TRUE;
        // 세이브의 차림을 놓기 전에 캐릭터를 안다 — 외형이 아직 조립하지 않아도 전개는 알 수 있다.
        CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        ExpandedAppearance            spec;
        if ( pAppearance != nullptr && pAppearance->computeSpec( spec ) )
            setCharacterSpec( spec );
        rebuildCharacter( getOwner().getTags() );
        (void)_restore.open( *this ); // 카탈로그가 선 뒤라야 칸을 id 로 찾는다
        handleEquipmentChanged();
    }

    void CharacterEquipmentComponent::onEndPlay()
    {
        // 외형이 빌린 장비를 놓게 한다 — 이 컴포넌트가 먼저 사라지면 외형이 해제된 장비를 본다.
        _bStarted = SW_FALSE;
        _effectRemovedSubscription.reset();
        setCanEverTick( false );
        handleEquipmentChanged(); // 시작하지 않은 상태는 장비를 nullptr 로 빌려 주고 걸어 둔 효과를 거둔다
        Component::onEndPlay();
    }

    void CharacterEquipmentComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        setCanEverTick( false ); // 맞출 일이 남으면 `syncEquipmentEffects` 가 다시 켠다
        syncEquipmentEffects();
    }

    void CharacterEquipmentComponent::setCharacterSpec( const ExpandedAppearance& spec )
    {
        _character._bodyType  = spec._bodyType;
        _character._bodyShape = spec._bodyShape;
        _specTags             = spec._tags;
        if ( _bStarted == SW_FALSE )
            return;
        rebuildCharacter( getOwner().getTags() );
        _equipment->settleCharacterChange( *_bag );
        syncEquipmentEffects(); // 몸 종류가 바뀌면 장비 개정 없이도 세트 효과가 달라진다(외형은 부르는 쪽이 지금 조립한다)
    }

    void CharacterEquipmentComponent::handleTagsChanged( const TagContainer& tags )
    {
        if ( _bStarted == SW_FALSE )
            return;
        const uint32 revision = _equipment->getRevision();
        rebuildCharacter( tags );
        _equipment->settleCharacterChange( *_bag );
        if ( _equipment->getRevision() != revision )
            handleEquipmentChanged();
    }

    void CharacterEquipmentComponent::handleEquipmentChanged()
    {
        updateAppearance();
        syncEquipmentEffects();
    }

    void CharacterEquipmentComponent::syncEquipmentEffects()
    {
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
            return; // 어빌리티 시스템이 없는 캐릭터는 외형 · 능력치 합만 받는다
        const bool bAbilityPending = _bStarted == SW_TRUE && pAbility->hasBegunPlay() == false;
        if ( bAbilityPending || _bSyncingEffects == SW_TRUE )
        {
            setCanEverTick( true ); // 어트리뷰트 세트는 어빌리티 시스템이 시작할 때 선다 · 맞추는 중에 온 변화는 다음 틱에
            return;
        }
        if ( _bStarted == SW_TRUE && _effectRemovedSubscription.isActive() == false )
            _effectRemovedSubscription = pAbility->registerEffectRemoved( SW_DELEGATE_METHOD( AbilitySystemComponent::EffectDelegate, &CharacterEquipmentComponent::handleEffectRemoved, this ) );
        _bSyncingEffects = SW_TRUE;
        syncStatEffect( *pAbility );
        syncWornEffects( *pAbility );
        _bSyncingEffects = SW_FALSE;
    }

    void CharacterEquipmentComponent::syncWornEffects( AbilitySystemComponent& ability )
    {
        vector<EquipmentWornEffect> listDesired;
        if ( _bStarted == SW_TRUE )
            _equipment->collectWornEffects( listDesired );
        const AbilityCatalog* const pCatalog = ability.findCatalog();
        vector<AppliedEffect>       listNext;
        listNext.reserve( listDesired.size() );
        for ( const EquipmentWornEffect& desired : listDesired )
        {
            // 걸려 있는 같은 것은 그대로 둔다 — 다시 걸면 부여한 어빌리티가 끊긴다.
            AppliedEffect* pKept = nullptr;
            for ( AppliedEffect& applied : _listAppliedEffect )
            {
                const bool bSameWorn = applied._worn == desired && ability.isActiveEffect( applied._handle );
                if ( pKept == nullptr && bSameWorn )
                    pKept = &applied;
            }
            if ( pKept != nullptr )
            {
                listNext.push_back( *pKept );
                pKept->_handle = ActiveEffectHandle{}; // 아래에서 거두지 않는다
                continue;
            }
            const shared_ptr<const AbilityEffectDef> pDef     = pCatalog != nullptr ? pCatalog->findEffect( desired._effectID ) : nullptr;
            const bool                               bLasting = pDef != nullptr && pDef->_durationPolicy == EffectDurationPolicy::Infinite && pDef->_stackingPolicy == EffectStackingPolicy::None;
            if ( bLasting == false )
            {
                SW_LOG_ERROR_ID( "CharacterEquipment.WornEffectUnusable", "'%#' 의 장비 효과 '%#'(%#)를 걸 수 없다 - AbilityCatalog 에 쌓지 않는 무한 이펙트가 있어야 한다", getOwnerName().c_str(),
                                 desired._effectID.c_str(), desired._source.c_str() );
                continue;
            }
            StringBuilder<constant::buffer::kMax128> source;
            source.appendFormat( "equip:%#", desired._source.c_str() );
            AbilityEffectSpec spec          = ability.makeOutgoingSpec( pDef );
            spec._context._bTransientOwner  = SW_TRUE; // 세이브에 싣지 않는다 — 불러온 장비에서 다시 건다
            spec._context._sourceName       = hashed_string( source.c_str() );
            const ActiveEffectHandle handle = ability.applyGameplayEffectSpecToSelf( spec );
            if ( handle.isValid() )
                listNext.push_back( AppliedEffect{ desired, handle } );
        }
        for ( const AppliedEffect& stale : _listAppliedEffect )
        {
            if ( stale._handle.isValid() )
                (void)ability.removeActiveEffect( stale._handle, AbilitySystemComponent::kAllStacks ); // 밖에서 먼저 거뒀으면 없다
        }
        _listAppliedEffect = std::move( listNext );
    }

    void CharacterEquipmentComponent::syncStatEffect( AbilitySystemComponent& ability )
    {
        vector<AbilityEffectModifier> listModifier;
        if ( _bStarted == SW_TRUE )
        {
            StatBlock stats;
            _equipment->computeStats( stats );
            for ( const ItemStatAttributeDef& mapping : _equipment->getCatalog().getStatAttributes() )
            {
                const float32 value = stats.getValue( mapping._id );
                if ( MathUtil::abs( value ) <= MathUtil::kLooseEpsilon || ability.hasAttribute( mapping._attribute ) == false )
                    continue;
                AbilityEffectModifier modifier;
                modifier._attribute                    = mapping._attribute;
                modifier._scalableMagnitude._baseValue = value;
                listModifier.push_back( modifier );
            }
        }
        const bool bActive = ability.isActiveEffect( _statEffectHandle );
        bool       bSame   = bActive && _pStatEffect->_listModifier.size() == listModifier.size();
        for ( size_t index = 0; bSame && index < listModifier.size(); ++index )
        {
            const AbilityEffectModifier& applied = _pStatEffect->_listModifier[index];
            bSame                                = applied._attribute == listModifier[index]._attribute && MathUtil::abs( applied._scalableMagnitude._baseValue - listModifier[index]._scalableMagnitude._baseValue ) <= MathUtil::kEpsilon;
        }
        if ( bSame )
            return;
        const ActiveEffectHandle previous = _statEffectHandle;
        _statEffectHandle                 = ActiveEffectHandle{};
        _pStatEffect                      = nullptr;
        if ( listModifier.empty() == false )
        {
            const shared_ptr<AbilityEffectDef> pDef = make_shared<AbilityEffectDef>();
            pDef->_id                               = hashed_string( "Equipment.Stats" );
            pDef->_durationPolicy                   = EffectDurationPolicy::Infinite;
            pDef->_listModifier                     = std::move( listModifier );
            _pStatEffect                            = pDef;
            AbilityEffectSpec spec                  = ability.makeOutgoingSpec( _pStatEffect );
            spec._context._bTransientOwner          = SW_TRUE;
            spec._context._sourceName               = hashed_string( "equip:stats" );
            _statEffectHandle                       = ability.applyGameplayEffectSpecToSelf( spec );
        }
        // 새 것을 먼저 건다 — 먼저 거두면 최대치가 잠깐 내려가 체력이 잘린 채 남는다.
        if ( bActive )
            (void)ability.removeActiveEffect( previous, AbilitySystemComponent::kAllStacks );
    }

    void CharacterEquipmentComponent::handleEffectRemoved( const ActiveGameplayEffect& effect )
    {
        if ( _bSyncingEffects == SW_TRUE )
            return;
        bool bFromEquipment = effect._handle == _statEffectHandle;
        for ( const AppliedEffect& applied : _listAppliedEffect )
        {
            bFromEquipment = bFromEquipment || applied._handle == effect._handle;
        }
        if ( bFromEquipment )
            setCanEverTick( true );
    }

    InventoryCommandResult CharacterEquipmentComponent::enhanceItem( const InventoryCommand& command )
    {
        const InventoryCommandResult checked = command.validate( *_bag, *_equipment );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        const EnhanceLevelDef* const pNext = ItemWorkshop::findNextEnhanceLevel( *_bag, *_equipment, command._equipSlot, command._toSlot );
        if ( pNext->_gold > 0 )
        {
            // 강화 비용은 게임 안 돈(기본 화폐)만 받는다 — 유료 화폐와 잇지 않는다.
            WalletComponent* const pWallet = PlayerComponentUtil::findOpen<WalletComponent>( getOwner().getMutableManager() );
            if ( pWallet == nullptr || pWallet->getWallet().trySpend( Wallet::getDefaultCurrency(), pNext->_gold ) == false )
                return InventoryCommandResult::Refused;
        }
        return ItemWorkshop::enhance( *_bag, *_equipment, command._equipSlot, command._toSlot, _enhanceRandom, _lastEnhance );
    }

    void CharacterEquipmentComponent::rebuildCharacter( const TagContainer& ownerTags )
    {
        _character._tags = ownerTags;
        for ( const TagID& tag : _specTags.getTags() )
        {
            _character._tags.addTag( tag );
        }
    }

    bool CharacterEquipmentComponent::addToBag( const InventorySlot& item )
    {
        return _bStarted == SW_TRUE && _bag->addStack( item );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::applyCommand( const InventoryCommand& command )
    {
        GameObject& owner = getOwner();
        BitWriter   bytes;
        if ( command.write( bytes ) == false )
            return nullopt;
        optional<InventoryCommandResult> result = nullopt;
        (void)ControlSystem::acceptCommand( owner, bytes, [this, &command, &result]( const AcceptedGameCommand& /*accepted*/ )
        { result = runCommand( command ); } );
        return result;
    }

    InventoryCommandResult CharacterEquipmentComponent::runCommand( const InventoryCommand& command )
    {
        if ( _bStarted == SW_FALSE )
            return InventoryCommandResult::InvalidSlot;
        if ( command._kind == InventoryCommandKind::SetCustomization )
        {
            const InventoryCommandResult checked = command.validate( *_bag, *_equipment );
            if ( checked != InventoryCommandResult::Ok )
                return checked;
            return setEquippedValue( command._equipSlot, command._value ) ? InventoryCommandResult::Ok : InventoryCommandResult::Refused;
        }
        if ( command._kind == InventoryCommandKind::PickUp )
            return pickUpWorldItem( command._pickupName );
        // 쓰임 이펙트는 아이템을 꺼내기 전에 찾는다 — 걸 수 없으면 소비하지 않는다.
        AbilitySystemComponent*            pAbility = nullptr;
        shared_ptr<const AbilityEffectDef> pUseEffect;
        if ( command._kind == InventoryCommandKind::Use )
        {
            const InventoryCommandResult checked = command.validate( *_bag, *_equipment );
            if ( checked != InventoryCommandResult::Ok )
                return checked;
            const ItemDef* pDef            = _equipment->getCatalog().find( _bag->getSlot( command._fromSlot )._itemID );
            pAbility                       = getOwner().getComponent<AbilitySystemComponent>();
            const AbilityCatalog* pCatalog = pAbility != nullptr ? pAbility->findCatalog() : nullptr;
            pUseEffect                     = pCatalog != nullptr ? pCatalog->findEffect( pDef->_useEffect.key() ) : nullptr;
            if ( pUseEffect == nullptr )
            {
                SW_LOG_ERROR_ID( "CharacterEquipment.UseEffectUnavailable", "'%#' cannot use '%#': no AbilitySystemComponent with effect '%#' - the item is kept",
                                 getOwnerName().c_str(), pDef->_id.c_str(), pDef->_useEffect.c_str() );
                return InventoryCommandResult::Refused;
            }
        }
        vector<InventorySlot>        listDropped;
        const uint32                 equipmentRevision = _equipment->getRevision();
        const InventoryCommandResult result            = command._kind == InventoryCommandKind::Enhance ? enhanceItem( command ) : command.apply( *_bag, *_equipment, listDropped );
        if ( pUseEffect != nullptr && result == InventoryCommandResult::Ok )
            (void)pAbility->applyGameplayEffectSpecToSelf( pAbility->makeOutgoingSpec( pUseEffect ) ); // 대상 태그에 막히면 쓰고도 효과가 없다(언리얼 GAS 와 같다)
        if ( _equipment->getRevision() != equipmentRevision )
            handleEquipmentChanged();
        // 꺼낸 조각은 캐릭터 앞에 줍는 아이템으로 놓는다. 재생도 이 길을 지나 같은 픽업이 선다.
        constexpr float32           kDropForward = 1.0f; // 캐릭터 기준(m) 발 앞 한 걸음
        GameObjectManager* const    pManager     = getOwner().getMutableManager();
        const SceneComponent* const pScene       = getOwner().getPrimarySceneComponent();
        float3                      place        = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        place._z += kDropForward;
        for ( const InventorySlot& dropped : listDropped )
        {
            const GameObject* pPickup = pManager != nullptr ? PickupComponent::spawn( *pManager, getPickupPrefab(), dropped, place ) : nullptr;
            // 세우지 못한 조각(프리팹 없음)은 가방에 돌려준다. 방금 꺼낸 것이라 자리가 있다.
            if ( pPickup == nullptr && addToBag( dropped ) == false )
                SW_LOG_ERROR_ID( "CharacterEquipment.DroppedItemLost", "Dropped %# x%# could neither be placed in the world nor returned to the bag", dropped._itemID.c_str(), dropped._count );
        }
        // 명령이 비운 칸으로 넘친 아이템(벗겨진 장비 · 줄어든 가방의 세이브)을 돌려받는다. 명령마다 한 번이라 플레이어가 칸을 비우면 꺼낼 수 있다.
        (void)_bag->moveOverflowToSlots();
        return result;
    }

    void CharacterEquipmentComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& /*accepted*/ )
    {
        InventoryCommand command{};
        if ( command.read( reader ) == false )
        {
            SW_LOG_ERROR_ID( "CharacterEquipment.RecordedCommandBroken", "'%#' got a broken recorded inventory command - skipped", getOwnerName().c_str() );
            return;
        }
        (void)runCommand( command );
    }

    bool CharacterEquipmentComponent::unequipToBag( const hashed_string& slot )
    {
        InventoryCommand command{};
        command._kind                                 = InventoryCommandKind::Unequip;
        command._equipSlot                            = slot;
        const optional<InventoryCommandResult> result = applyCommand( command );
        return result.has_value() && *result == InventoryCommandResult::Ok;
    }

    InventoryCommandResult CharacterEquipmentComponent::pickUpWorldItem( const hashed_string& pickupName )
    {
        GameObjectManager* const pManager = getOwner().getMutableManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( pickupName ) : nullptr;
        PickupComponent* const   pPickup  = pObject != nullptr ? pObject->getComponent<PickupComponent>() : nullptr;
        if ( pPickup == nullptr )
            return InventoryCommandResult::InvalidSlot;
        return pPickup->pickUp( *_bag ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
    }

    bool CharacterEquipmentComponent::setEquippedValue( const hashed_string& slot, const CustomizationValue& value )
    {
        if ( _bStarted == SW_FALSE )
            return false;
        const InventorySlot* pWorn       = _equipment->findEquipped( slot );
        const bool           bSlotFilled = pWorn != nullptr && pWorn->isEmpty() == false;
        if ( bSlotFilled == false )
            return false;
        const AppearanceDatabase*     pDatabase = game::findSubsystem<AppearanceDatabase>();
        const CustomizationSchemaDef* pSchema   = pDatabase != nullptr ? pDatabase->findItemSchema( pWorn->_itemID ) : nullptr;
        InventorySlot                 dyed      = *pWorn;
        CustomizationValueSet         values    = dyed.getCustomization();
        const bool                    bApplied  = pSchema != nullptr && pSchema->applyValue( value, false, values );
        if ( bApplied == false || dyed.setCustomization( values ) == false )
            return false;
        if ( _equipment->setEquippedInstance( slot, dyed ) == false )
            return false;
        updateAppearance();
        return true;
    }

    CharacterEquipmentComponent* CharacterEquipmentComponent::findStarted( GameObjectManager& manager, const hashed_string& objectName )
    {
        GameObject*                  pObject    = manager.findGameObjectByName( objectName );
        CharacterEquipmentComponent* pCharacter = pObject != nullptr ? pObject->getComponent<CharacterEquipmentComponent>() : nullptr;
        return pCharacter != nullptr && pCharacter->isStarted() ? pCharacter : nullptr;
    }

    bool CharacterEquipmentComponent::upgradeSavedItem( const AppearanceDatabase& database, InventorySlot& inoutItem )
    {
        const CustomizationSchemaDef* pSchema = database.findItemSchema( inoutItem._itemID );
        if ( pSchema == nullptr || inoutItem.getCustomization().isEmpty() )
            return true; // 스키마가 없는 아이템의 값은 그릴 때도 쓰이지 않는다
        CustomizationValueSet upgraded;
        vector<hashed_string> listDropped;
        const expected<void>  result = pSchema->migrate( inoutItem.getCustomization(), upgraded, &listDropped );
        if ( result.has_value() == false )
        {
            SW_LOG_WARNING_ID( "CharacterEquipment.SavedItemFromNewerSchema", "Saved '%#' has customization of schema '%#' version %# newer than this content (%#) - the equipment state is not loaded", inoutItem._itemID.c_str(),
                               pSchema->_id.c_str(), inoutItem.getCustomization().getSchemaVersion().value_or( 0 ), pSchema->getVersion() );
            return false;
        }
        for ( const hashed_string& dropped : listDropped )
        {
            SW_LOG_ERROR_ID( "CharacterEquipment.SavedValueDropped", "Saved '%#' value '%#' has no meaning in schema '%#' version %# - only that value is dropped (a schema change without a migration step)",
                             inoutItem._itemID.c_str(), dropped.c_str(), pSchema->_id.c_str(), pSchema->getVersion() );
        }
        return inoutItem.setCustomization( upgraded );
    }

    void CharacterEquipmentComponent::updateAppearance()
    {
        CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr )
            pAppearance->setEquipment( _bStarted == SW_TRUE ? &*_equipment : nullptr );
    }

    void CharacterEquipmentComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return; // 시작 전에는 받아 둔 바이트만 쓴다(가방이 아직 없다)
        io.header( kStateFormat );
        // 낀 칸마다 칸 이름 + 인스턴스(`Inventory::serializeSlot` — 가방 · 판 상태의 인벤토리와 같은 바이트)
        constexpr uint32 kWornMinBytes = 4 + Inventory::kSlotStateMinBytes;
        if ( io.isWriting() )
        {
            vector<EquipmentSlot> listWorn;
            for ( const EquipmentSlot& slot : _equipment->getSlots() )
            {
                if ( slot._item.isEmpty() == false )
                    listWorn.push_back( slot );
            }
            uint32 count = static_cast<uint32>( listWorn.size() );
            io.count( kWornMinBytes, count );
            for ( EquipmentSlot& slot : listWorn )
            {
                io.value( slot._name );
                Inventory::serializeSlot( io, slot._item );
            }
            if ( io.validateFilled( _bag ) )
                io.value( *_bag );
            io.value( _enhanceRandom );
            return;
        }
        // 지역 사본에 읽고 끝까지 맞으면 바꾼다(반쯤 읽은 장비를 남기지 않는다). 카탈로그가 선 뒤에만 읽는다(`_restore`).
        if ( io.check( _bStarted == SW_TRUE ) == false )
            return;
        uint32 count = 0;
        io.count( kWornMinBytes, count );
        vector<EquipmentSlot> listWorn( count );
        for ( EquipmentSlot& slot : listWorn )
        {
            io.value( slot._name );
            Inventory::serializeSlot( io, slot._item );
        }
        Inventory bag = *_bag; // `_bStarted` 가 가방을 보장한다
        io.value( bag );
        DeterministicRandom32 enhanceRandom = _enhanceRandom;
        io.value( enhanceRandom );
        if ( io.isOk() == false )
            return;
        // 읽은 인스턴스 값을 그 아이템 스키마의 지금 판으로 올린다(패치 뒤 첫 불러오기) — 뜻이 없는 값은 그 값만 빼고 알린다. 더 새 판(다운그레이드)이면 읽지 않는다.
        const AppearanceDatabase* pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( pDatabase != nullptr )
        {
            for ( EquipmentSlot& slot : listWorn )
            {
                if ( io.check( upgradeSavedItem( *pDatabase, slot._item ) ) == false )
                    return;
            }
            for ( int32 bagSlot = 0; bagSlot < bag.getSlotCount(); ++bagSlot )
            {
                InventorySlot item = bag.getSlot( bagSlot );
                if ( item.getCustomization().isEmpty() )
                    continue;
                if ( io.check( upgradeSavedItem( *pDatabase, item ) && bag.setSlotCustomization( bagSlot, item.getCustomization() ) ) == false )
                    return;
            }
        }
        _equipment->restoreWorn( listWorn, bag );
        *_bag          = std::move( bag );
        _enhanceRandom = enhanceRandom;
    }

    void CharacterEquipmentComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored )
            handleEquipmentChanged();
    }
} // namespace sw
