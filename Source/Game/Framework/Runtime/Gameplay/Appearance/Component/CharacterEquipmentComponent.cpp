#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectedValue.h"

namespace sw
{
    /** @brief `equipment.wear(item)` 의 칸입니다. */
    REFLECT()
    struct EquipmentItemActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Equipment item id" )
        hashed_string _item{};
    };

    namespace
    {
        /** @brief 행동 대상의 가방(`InventoryComponent`)에서 아이템을 꺼내 대상의 장비에 낍니다. */
        ActionResult runEquipmentWear( ActionContext& context, const EquipmentItemActionParams& params )
        {
            GameObject* const                  pTarget    = context._world.find<ActionTargetContextKey>();
            CharacterEquipmentComponent* const pEquipment = pTarget != nullptr ? pTarget->getComponent<CharacterEquipmentComponent>() : nullptr;
            InventoryComponent* const          pBag       = pTarget != nullptr ? InventoryComponent::findForUser( *pTarget ) : nullptr;
            const bool                         bReady     = pEquipment != nullptr && pBag != nullptr && pBag->isOpen();
            return bReady && pEquipment->wearFrom( pBag->requireInventory(), params._item ) ? ActionResult::Succeeded : ActionResult::Failed;
        }

        SW_GAME_ACTION( EquipmentWear, "equipment.wear", EquipmentItemActionParams, &runEquipmentWear );

        /** @brief 장비 칸과 가방을 게임 세이브에 싣습니다(모든 게임 — 게임마다 올리지 않는다). */
        const StatefulComponentAutoRegister<CharacterEquipmentComponent> s_characterEquipmentComponentStateRegistration{ "CharacterEquipmentComponent" };

        /** @brief 강화 난수의 씨앗에 섞는 값입니다. 작은 씨앗(1)을 그대로 쓰면 xorshift 의 첫 굴림이 0 에 가까워 첫 강화가 늘 성공한다. */
        constexpr uint32 kEnhanceSeedSalt = 0x454E4843u;

        /** @brief 장비가 건 이펙트의 건 길 앞말입니다. 세이브가 건 길째 싣고, 불러온 장비는 이 이름으로 다시 찾아 든다(핸들을 따로 들지 않는다). */
        constexpr const utf8* kEquipmentSourcePrefix = "equip:";
        constexpr const utf8* kStatSource            = "equip:stats";

        /** @brief 건 길 · 이펙트가 같고 아직 @p listClaimed 가 가져가지 않은 걸린 이펙트입니다. 없으면 nullptr 입니다. */
        const ActiveEffect* findUnclaimedEffect( const AbilitySystemComponent& ability, const hashed_string& effectID, const hashed_string& source,
                                                 const vector<ActiveEffectHandle>& listClaimed )
        {
            for ( const unique_ptr<ActiveEffect>& pEffect : ability.effects().getList() )
            {
                const bool bSame = pEffect->_bPendingRemove == SW_FALSE && pEffect->_spec._context._sourceName == source && pEffect->_spec._pDef->_id == effectID;
                if ( bSame && VectorUtil::contains( listClaimed, pEffect->_handle ) == false )
                    return pEffect.get();
            }
            return nullptr;
        }

        /** @brief 장비가 걸 수 있는 이펙트(쌓지 않는 무한)이면 true 입니다. */
        bool isLastingEffect( const AbilityEffectDef* pDef )
        {
            return pDef != nullptr && pDef->_durationPolicy == EffectDurationPolicy::Infinite && pDef->_stackingPolicy == EffectStackingPolicy::None;
        }

        bool isFromEquipment( const ActiveEffect& effect )
        {
            return StringUtil::startsWith( effect._spec._context._sourceName.view(), kEquipmentSourcePrefix );
        }

        /** @brief 이름 표에 없는 글을 받은 명령 인자의 이름입니다. 어느 칸 · 아이템 · 오브젝트와도 같지 않다. */
        constexpr const utf8* kUnknownCommandName = "(unknown command name)";

        /**
         * @brief 명령이 받은 이름 글(장비 칸 · 아이템 · 오브젝트)을 이름으로 바꿉니다. 이름 표에 새로 넣지 않습니다 — 원격 호출의 글은 클라이언트가 고른다(표는 지우지 않는다).
         * @details 빈 글은 빈 이름("고르지 않음")이고, 표에 없는 글은 `kUnknownCommandName` 이다. 그래서 모르는 이름이 "고르지 않음" 으로 읽히지 않고 규칙의 거절로 간다.
         */
        hashed_string toCommandName( string_view text )
        {
            if ( text.empty() )
                return hashed_string{};
            const hashed_string name = hashed_string::findInterned( text );
            return name.empty() ? hashed_string( kUnknownCommandName ) : name;
        }

        /** @brief 검증 짝이 보는 이름 인자의 꼴입니다 — 명령 호출이 싣는 글의 상한(`GameCommandCall::kMaxNameBytes`) 안이다. */
        bool isCommandName( string_view name )
        {
            return name.size() <= static_cast<size_t>( GameCommandCall::kMaxNameBytes );
        }

        /** @brief 검증 짝이 보는 대상 인자의 꼴입니다 — 장비 칸 이름을 적었거나, 비우고 가방 칸(0 이상)을 적었다. */
        bool isCommandTarget( string_view equipSlot, int32 targetSlot )
        {
            const bool bBagTarget  = equipSlot.empty() && targetSlot >= 0;
            const bool bWornTarget = equipSlot.empty() == false && targetSlot >= InventoryCommand::kNoSlot;
            return isCommandName( equipSlot ) && ( bBagTarget || bWornTarget );
        }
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
        , _bApplyingCommand{ SW_FALSE }
        , _remoteSender{}
    {
        setCanEverTick( false ); // 장비 효과를 뒤로 미룬 동안만 켠다
    }

    CharacterEquipmentComponent::~CharacterEquipmentComponent() = default;

    bool CharacterEquipmentComponent::applyBagRules( const InventoryRules& rules, int32 slotCount )
    {
        Inventory* const pBag = findStartedBag();
        if ( pBag == nullptr )
            return false;
        pBag->applyRules( rules );
        return pBag->resize( slotCount );
    }

    bool CharacterEquipmentComponent::removeStack( const InventorySlot& stack )
    {
        Inventory* const pBag = findStartedBag();
        return pBag != nullptr && pBag->removeStack( stack );
    }

    bool CharacterEquipmentComponent::consumeItem( const hashed_string& item, int32 count )
    {
        Inventory* const pBag = findStartedBag();
        return pBag != nullptr && pBag->consumeItem( item, count );
    }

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

    optional<float32> CharacterEquipmentComponent::findBagEnhanceChance( int32 bagSlot ) const
    {
        if ( _bag.has_value() == false || _equipment.has_value() == false )
            return nullopt;
        return ItemWorkshop::findEnhanceChancePercent( *_bag, *_equipment, hashed_string{}, bagSlot );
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
            const hashed_string item = pWorn->getSocketed( socket )._itemID;
            if ( socket > 0 )
                text.append( ',' );
            text.append( item.empty() ? "-" : item.c_str() );
        }
        return text.toString();
    }

    optional<int32> CharacterEquipmentComponent::findWornTagCount( string_view tag ) const
    {
        const optional<TagID> tagID = TagRegistry::find( tag );
        if ( tagID.has_value() == false || _equipment.has_value() == false )
            return nullopt; // 태그 표에 없는 이름을 0 으로 답하면 철자 실수가 통과한다(`AbilitySystemComponent::findOwnsTag`)
        return Equipment::countWornTag( _equipment->getSlots(), _equipment->getCatalog(), *tagID );
    }

    string CharacterEquipmentComponent::describeLastEnhance() const
    {
        return string( EnumNameCache::getEnumName( _lastEnhance ) );
    }

    void CharacterEquipmentComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _tagSubscription = GameObjectEvents::listen<&CharacterEquipmentComponent::handleTagsChanged>( *this, &GameObjectEvents::_tagsChanged );
    }

    void CharacterEquipmentComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const AppearanceDatabase* pDatabase = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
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
        // 세이브의 차림을 놓기 전에 캐릭터를 안다 — 외형이 아직 조립하지 않아도 전개는 알 수 있다.
        CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        ExpandedAppearance            spec;
        if ( pAppearance != nullptr && pAppearance->tryComputeSpec( spec ) )
            setCharacterSpec( spec );
        rebuildCharacter( getOwner().getTags() );
        _bStarted = SW_TRUE;          // 위 `setCharacterSpec` 은 시작 전이라 효과를 맞추지 않는다 — 빈 차림에 맞추면 불러온 장비 효과가 거둬진다
        (void)_restore.open( *this ); // 카탈로그가 선 뒤라야 칸을 id 로 찾는다
        handleEquipmentChanged();
        if ( ContentRatingSubsystem* const pRating = GameInstanceSubsystem::findSubsystem<ContentRatingSubsystem>() )
        {
            _ratingSubscription = pRating->registerProfileChanged( SW_DELEGATE_METHOD( Delegate<void()>, &CharacterEquipmentComponent::handleRatingChanged, this ) );
            handleRatingChanged();
        }
    }

    void CharacterEquipmentComponent::onEndPlay()
    {
        // 외형이 빌린 장비를 놓게 한다 — 이 컴포넌트가 먼저 사라지면 외형이 해제된 장비를 본다.
        _bStarted = SW_FALSE;
        _effectRemovedSubscription.reset();
        _ratingSubscription.reset();
        _remoteTarget.reset();
        _remoteSender = nullptr;
        setCanEverTick( false );
        handleEquipmentChanged(); // 시작하지 않은 상태는 장비를 nullptr 로 빌려 주고 걸어 둔 효과를 거둔다
        Component::onEndPlay();
    }

    void CharacterEquipmentComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        setCanEverTick( false ); // 맞출 일이 남으면 `syncEquipmentEffects` 가 다시 켠다
        syncEquipmentEffects();
        // 벗기기는 명령(외형 · 리플레이 기록)이라 병렬 틱 밖에서 한다
        context.deferPostTickOnComponent( *this, []( CharacterEquipmentComponent& component )
        { component.unequipRestrictedItems(); } );
    }

    void CharacterEquipmentComponent::handleRatingChanged()
    {
        setCanEverTick( true );
    }

    void CharacterEquipmentComponent::unequipRestrictedItems()
    {
        if ( _bStarted == SW_FALSE )
            return;
        vector<hashed_string> listSlot;
        for ( const EquipmentSlot& slot : _equipment->getSlots() )
        {
            const ItemDef* const pDef = slot._item.isEmpty() ? nullptr : _equipment->getCatalog().find( slot._item._itemID );
            if ( pDef != nullptr && ContentRatingSubsystem::isAllowed( pDef->_contentRule ) == false )
                listSlot.push_back( slot._name );
        }
        for ( const hashed_string& slot : listSlot )
        {
            (void)unequipToBag( slot ); // shortcut: 가방이 차면 낀 채로 남는다. 늘어나면 외형 조립에서 가린다
        }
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
        setCanEverTick( true ); // 몸 종류가 바뀌면 장비 개정 없이도 세트 효과가 달라진다. 상태를 되돌리는 중에도 올 수 있어 다음 틱에 맞춘다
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
            _effectRemovedSubscription = pAbility->events().registerEffectRemoved( SW_DELEGATE_METHOD( AbilitySystemComponent::EffectDelegate, &CharacterEquipmentComponent::handleEffectRemoved, this ) );
        _bSyncingEffects = SW_TRUE;
        vector<ActiveEffectHandle> listKept;
        syncStatEffect( *pAbility, listKept );
        syncWornEffects( *pAbility, listKept );
        // 새 것을 모두 건 뒤에 남는 것을 거둔다 — 먼저 거두면 최대치가 잠깐 내려가 체력이 잘린 채 남는다.
        vector<ActiveEffectHandle> listStale;
        for ( const unique_ptr<ActiveEffect>& pEffect : pAbility->effects().getList() )
        {
            const bool bEquipment = pEffect->_bPendingRemove == SW_FALSE && isFromEquipment( *pEffect );
            if ( bEquipment && VectorUtil::contains( listKept, pEffect->_handle ) == false )
                listStale.push_back( pEffect->_handle );
        }
        for ( const ActiveEffectHandle handle : listStale )
        {
            (void)pAbility->removeActiveEffect( handle, AbilitySystemComponent::kAllStacks ); // 앞의 해제가 먼저 거뒀으면 없다
        }
        _bSyncingEffects = SW_FALSE;
    }

    void CharacterEquipmentComponent::syncWornEffects( AbilitySystemComponent& ability, vector<ActiveEffectHandle>& inoutListKept )
    {
        vector<EquipmentWornEffect> listDesired;
        if ( _bStarted == SW_TRUE )
            _equipment->collectWornEffects( listDesired );
        const AbilityCatalog* const pCatalog = ability.findCatalog();
        for ( const EquipmentWornEffect& desired : listDesired )
        {
            StringBuilder<constant::buffer::kMax128> text;
            text.appendFormat( "%#%#", kEquipmentSourcePrefix, desired._source.c_str() );
            const hashed_string source( text.c_str() );
            // 걸려 있는 같은 것(불러온 세이브의 것 포함)은 그대로 둔다 — 다시 걸면 두 겹이 되고 부여한 어빌리티가 끊긴다.
            if ( const ActiveEffect* const pKept = findUnclaimedEffect( ability, desired._effectID, source, inoutListKept ) )
            {
                inoutListKept.push_back( pKept->_handle );
                continue;
            }
            const shared_ptr<const AbilityEffectDef> pDef = pCatalog != nullptr ? pCatalog->findEffect( desired._effectID ) : nullptr;
            if ( isLastingEffect( pDef.get() ) == false )
            {
                SW_LOG_ERROR_ID( "CharacterEquipment.WornEffectUnusable", "'%#' 의 장비 효과 '%#'(%#)를 걸 수 없다 - AbilityCatalog 에 쌓지 않는 무한 이펙트가 있어야 한다", getOwnerName().c_str(),
                                 desired._effectID.c_str(), desired._source.c_str() );
                continue;
            }
            AbilityEffectSpec spec          = ability.makeOutgoingSpec( pDef );
            spec._context._sourceName       = source;
            const ActiveEffectHandle handle = ability.applyEffectSpecToSelf( spec );
            if ( handle.isValid() )
                inoutListKept.push_back( handle );
        }
    }

    void CharacterEquipmentComponent::syncStatEffect( AbilitySystemComponent& ability, vector<ActiveEffectHandle>& inoutListKept )
    {
        vector<AbilityEffectModifier> listModifier;
        if ( _bStarted == SW_TRUE )
        {
            StatBlock stats;
            _equipment->computeStats( stats );
            for ( const ItemStatAttributeDef& mapping : _equipment->getCatalog().getStatAttributes() )
            {
                const float32 value = stats.getValue( mapping._id );
                if ( MathUtil::abs( value ) <= MathUtil::kLooseEpsilon || ability.attributes().has( mapping._attribute ) == false )
                    continue;
                AbilityEffectModifier modifier;
                modifier._attribute                    = mapping._attribute;
                modifier._scalableMagnitude._baseValue = value;
                listModifier.push_back( modifier );
            }
        }
        if ( listModifier.empty() )
            return;
        const hashed_string source( kStatSource );
        if ( const ActiveEffect* const pApplied = findUnclaimedEffect( ability, _statEffectID, source, inoutListKept ) )
        {
            bool bSame = pApplied->_listEvaluatedModifier.size() == listModifier.size();
            for ( size_t index = 0; bSame && index < listModifier.size(); ++index )
            {
                const EvaluatedModifier& applied = pApplied->_listEvaluatedModifier[index];
                bSame                            = applied._attribute == listModifier[index]._attribute && MathUtil::abs( applied._magnitude - listModifier[index]._scalableMagnitude._baseValue ) <= MathUtil::kEpsilon;
            }
            if ( bSame )
            {
                inoutListKept.push_back( pApplied->_handle );
                return;
            }
        }
        const AbilityCatalog* const              pCatalog = ability.findCatalog();
        const shared_ptr<const AbilityEffectDef> pBase    = pCatalog != nullptr ? pCatalog->findEffect( _statEffectID ) : nullptr;
        if ( isLastingEffect( pBase.get() ) == false )
        {
            SW_LOG_ERROR_ID( "CharacterEquipment.StatEffectMissing", "'%#' 의 장비 능력치를 걸 수 없다 - AbilityCatalog 에 쌓지 않는 무한 이펙트 '%#' 가 있어야 한다", getOwnerName().c_str(), _statEffectID.c_str() );
            return;
        }
        const shared_ptr<AbilityEffectDef> pDef = make_shared<AbilityEffectDef>( *pBase );
        pDef->_listModifier                     = std::move( listModifier );
        AbilityEffectSpec spec                  = ability.makeOutgoingSpec( pDef );
        spec._context._sourceName               = source;
        const ActiveEffectHandle handle         = ability.applyEffectSpecToSelf( spec );
        if ( handle.isValid() )
            inoutListKept.push_back( handle );
    }

    int32 CharacterEquipmentComponent::countAppliedEffects() const
    {
        const AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
            return 0;
        const hashed_string statSource( kStatSource );
        int32               count = 0;
        for ( const unique_ptr<ActiveEffect>& pEffect : pAbility->effects().getList() )
        {
            const bool bEquipment = pEffect->_bPendingRemove == SW_FALSE && isFromEquipment( *pEffect );
            if ( bEquipment && pEffect->_spec._context._sourceName != statSource )
                ++count;
        }
        return count;
    }

    void CharacterEquipmentComponent::handleEffectRemoved( const ActiveEffect& effect )
    {
        if ( _bSyncingEffects == SW_FALSE && isFromEquipment( effect ) )
            setCanEverTick( true );
    }

    bool CharacterEquipmentComponent::trySpendGold( int32 gold )
    {
        if ( gold <= 0 )
            return true;
        // 강화 · 재설정 비용은 게임 안 돈(지갑의 통화)만 받는다 — 유료 화폐와 잇지 않는다.
        // 씬의 지갑을 찾으면(`PlayerComponentUtil::findOpen`) 서버에서 접속한 플레이어의 강화가 남의 돈을 쓴다.
        WalletComponent* const pWallet = WalletComponent::findForObject( getOwner().getManager(), getOwner() );
        return pWallet != nullptr && pWallet->getWallet().trySpend( pWallet->getCurrency(), gold );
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

    bool CharacterEquipmentComponent::wearFrom( Inventory& source, const hashed_string& item )
    {
        if ( _bStarted == SW_FALSE )
            return false;
        const ItemDef* const pDef = _equipment->getCatalog().find( item );
        if ( pDef == nullptr || ContentRatingSubsystem::isAllowed( pDef->_contentRule ) == false )
            return false;
        for ( int32 slot = 0; slot < source.getSlotCount(); ++slot )
        {
            const InventorySlot* const pSlot = source.findFilledSlot( slot );
            if ( pSlot == nullptr || pSlot->_itemID != item )
                continue;
            if ( _equipment->equipFromInventory( source, slot, hashed_string{} ) != EquipResult::Ok )
                return false;
            handleEquipmentChanged();
            return true;
        }
        return false;
    }

    template <typename... TArgs>
    optional<InventoryCommandResult> CharacterEquipmentComponent::submitCommand( string_view function, const TArgs&... args )
    {
        if ( isRemote() )
        {
            const vector<ReflectedValue> listArgument{ ReflectedValue::make( args )... };
            if ( _remoteSender( function, listArgument ) == false )
                recordCommandResult( InventoryCommandResult::Refused, EnhanceResult::None );
            return nullopt;
        }
        BitWriter bytes;
        if ( GameCommandCall::write( bytes, function, args... ) == false )
            return nullopt;
        optional<InventoryCommandResult> result = nullopt;
        // 라이브도 적은 바이트를 되읽어 부른다 — 기록이 싣는 것과 재생이 부르는 것이 같은 길이다.
        (void)ControlSystem::acceptCommand( getOwner(), bytes, [this, &bytes, &result]( const AcceptedGameCommand& /*accepted*/ )
        {
            BitReader reader( bytes.getBytes().data(), bytes.getByteCount() );
            result = runRecordedCommand( reader );
        } );
        return result;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::runRecordedCommand( BitReader& reader )
    {
        if ( _bStarted == SW_FALSE )
        {
            recordCommandResult( InventoryCommandResult::InvalidSlot, EnhanceResult::None );
            return InventoryCommandResult::InvalidSlot;
        }
        const TypeInfo* const pType = getCachedTypeInfo();
        if ( pType == nullptr )
            return nullopt;
        const uint32        equipmentRevision = _equipment->getRevision();
        const EnhanceResult previousEnhance   = _lastEnhance;
        _lastEnhance                          = EnhanceResult::None; // 이 명령이 굴렸는지 가른다
        _bApplyingCommand                     = SW_TRUE;
        // 컴포넌트는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        const optional<InventoryCommandResult> result = GameCommandCall::invoke<InventoryCommandResult>( reader, *pType, this );
        _bApplyingCommand                             = SW_FALSE;
        const EnhanceResult rolled                    = _lastEnhance;
        _lastEnhance                                  = previousEnhance;
        if ( result.has_value() )
            recordCommandResult( *result, rolled );
        if ( _equipment->getRevision() != equipmentRevision )
            handleEquipmentChanged();
        // 명령이 비운 칸으로 넘친 아이템(벗겨진 장비 · 줄어든 가방의 세이브)을 돌려받는다. 명령마다 한 번이라 플레이어가 칸을 비우면 꺼낼 수 있다.
        (void)_bag->moveOverflowToSlots();
        return result;
    }

    void CharacterEquipmentComponent::recordCommandResult( InventoryCommandResult result, EnhanceResult enhance )
    {
        ++_lastReport._count;
        _lastReport._result  = result;
        _lastReport._enhance = enhance;
        if ( enhance != EnhanceResult::None )
            _lastEnhance = enhance;
    }

    bool CharacterEquipmentComponent::writeOwnerState( vector<uint8>& outBytes )
    {
        const ScopedRollback<DeterministicRandom32> hiddenRandom( _enhanceRandom, DeterministicRandom32{} );
        return StateIO::writeBytes( *this, outBytes );
    }

    void CharacterEquipmentComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& /*accepted*/ )
    {
        if ( runRecordedCommand( reader ).has_value() == false )
            SW_LOG_ERROR_ID( "CharacterEquipment.RecordedCommandBroken", "'%#' got a broken recorded inventory command - skipped", getOwnerName().c_str() );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::moveItem( int32 fromSlot, int32 toSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, fromSlot, toSlot );
        return InventoryCommand::moveItem( *_bag, fromSlot, toSlot );
    }

    bool CharacterEquipmentComponent::validateMoveItem( int32 fromSlot, int32 toSlot ) const
    {
        return fromSlot >= 0 && toSlot >= 0;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::splitItem( int32 fromSlot, int32 count )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, fromSlot, count );
        return InventoryCommand::splitItem( *_bag, fromSlot, count );
    }

    bool CharacterEquipmentComponent::validateSplitItem( int32 fromSlot, int32 count ) const
    {
        return fromSlot >= 0 && count >= 1;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::dropItem( int32 fromSlot, int32 count )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, fromSlot, count );
        vector<InventorySlot>        listDropped;
        const InventoryCommandResult result = InventoryCommand::dropItem( *_bag, fromSlot, count, listDropped );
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
        return result;
    }

    bool CharacterEquipmentComponent::validateDropItem( int32 fromSlot, int32 count ) const
    {
        return fromSlot >= 0 && count >= 1;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::equipItem( int32 fromSlot, string_view equipSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, fromSlot, equipSlot );
        const hashed_string          slot    = toCommandName( equipSlot );
        const InventoryCommandResult checked = InventoryCommand::evaluateEquipItem( *_bag, *_equipment, fromSlot, slot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        // 이미 낀 것은 `unequipRestrictedItems` 가 벗긴다. 외형 프리셋이 입힌 옷은 아이템이 아니라 여기 닿지 않는다
        const ItemDef* const pDef = _equipment->getCatalog().find( _bag->getSlot( fromSlot )._itemID );
        if ( pDef != nullptr && ContentRatingSubsystem::isAllowed( pDef->_contentRule ) == false )
            return InventoryCommandResult::Refused;
        return InventoryCommand::equipItem( *_bag, *_equipment, fromSlot, slot );
    }

    bool CharacterEquipmentComponent::validateEquipItem( int32 fromSlot, string_view equipSlot ) const
    {
        return fromSlot >= 0 && isCommandName( equipSlot );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::unequipItem( string_view equipSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot );
        return InventoryCommand::unequipItem( *_bag, *_equipment, toCommandName( equipSlot ) );
    }

    bool CharacterEquipmentComponent::validateUnequipItem( string_view equipSlot ) const
    {
        return equipSlot.empty() == false && isCommandName( equipSlot );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::useItem( int32 fromSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, fromSlot );
        const InventoryCommandResult checked = InventoryCommand::evaluateUseItem( *_bag, fromSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        const ItemDef* const pDef = _equipment->getCatalog().find( _bag->getSlot( fromSlot )._itemID ); // 판정을 지났으면 정의가 있다
        if ( ContentRatingSubsystem::isAllowed( pDef->_contentRule ) == false )
            return InventoryCommandResult::Refused;
        // 쓰임 이펙트는 아이템을 꺼내기 전에 찾는다 — 걸 수 없으면 소비하지 않는다.
        AbilitySystemComponent* const      pAbility = getOwner().getComponent<AbilitySystemComponent>();
        const AbilityCatalog* const        pCatalog = pAbility != nullptr ? pAbility->findCatalog() : nullptr;
        shared_ptr<const AbilityEffectDef> pUseEffect;
        if ( pCatalog != nullptr )
            pUseEffect = pCatalog->findEffect( pDef->_useEffect.key() );
        if ( pUseEffect == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterEquipment.UseEffectUnavailable", "'%#' cannot use '%#': no AbilitySystemComponent with effect '%#' - the item is kept", getOwnerName().c_str(),
                             pDef->_id.c_str(), pDef->_useEffect.c_str() );
            return InventoryCommandResult::Refused;
        }
        const InventoryCommandResult result = InventoryCommand::useItem( *_bag, fromSlot );
        if ( result == InventoryCommandResult::Ok )
            (void)pAbility->applyEffectSpecToSelf( pAbility->makeOutgoingSpec( pUseEffect ) ); // 대상 태그에 막히면 쓰고도 효과가 없다(언리얼 GAS 와 같다)
        return result;
    }

    bool CharacterEquipmentComponent::validateUseItem( int32 fromSlot ) const
    {
        return fromSlot >= 0;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::sortItems()
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME );
        _bag->sortSlots();
        return InventoryCommandResult::Ok;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::giveItem( string_view itemID, int32 count )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, itemID, count );
        return InventoryCommand::giveItem( *_bag, toCommandName( itemID ), count );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::dyeItem( string_view equipSlot, string_view parameter, string_view option, float32 red, float32 green, float32 blue, float32 alpha )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, parameter, option, red, green, blue, alpha );
        const hashed_string        slot  = toCommandName( equipSlot );
        const InventorySlot* const pWorn = _equipment->findEquipped( slot );
        if ( pWorn == nullptr || pWorn->isEmpty() )
            return InventoryCommandResult::EmptySlot;
        CustomizationValue value;
        value._parameter = toCommandName( parameter );
        value._option    = toCommandName( option );
        value._number._x = red;
        value._number._y = green;
        value._number._z = blue;
        value._number._w = alpha;
        return setEquippedValue( slot, value ) ? InventoryCommandResult::Ok : InventoryCommandResult::Refused;
    }

    bool CharacterEquipmentComponent::validateDyeItem( string_view equipSlot, string_view parameter, string_view option, float32 /*red*/, float32 /*green*/, float32 /*blue*/, float32 /*alpha*/ ) const
    {
        // 수는 호출 층이 유한한 값만 넘긴다. 범위는 스키마가 그 매개변수의 것으로 본다(`CustomizationSchemaDef::applyValue`).
        const bool bSlotNamed      = equipSlot.empty() == false && isCommandName( equipSlot );
        const bool bParameterNamed = parameter.empty() == false && isCommandName( parameter );
        return bSlotNamed && bParameterNamed && isCommandName( option );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::pickUpItem( string_view pickupName )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, pickupName );
        GameObjectManager* const pManager = getOwner().getMutableManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( toCommandName( pickupName ) ) : nullptr;
        PickupComponent* const   pPickup  = pObject != nullptr ? pObject->getComponent<PickupComponent>() : nullptr;
        if ( pPickup == nullptr )
            return InventoryCommandResult::InvalidSlot;
        const SceneComponent* const pBody        = getOwner().getPrimarySceneComponent();
        const SceneComponent* const pPickupPlace = pObject->getPrimarySceneComponent();
        const bool                  bPlaced      = pBody != nullptr && pPickupPlace != nullptr;
        const bool                  bInReach     = bPlaced && float3::getDistance( pBody->getWorldPosition(), pPickupPlace->getWorldPosition() ) <= _pickupReach;
        if ( bInReach == false )
            return InventoryCommandResult::OutOfReach;
        return pPickup->pickUp( *_bag, getOwner() );
    }

    bool CharacterEquipmentComponent::validatePickUpItem( string_view pickupName ) const
    {
        return pickupName.empty() == false && isCommandName( pickupName );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::socketItem( string_view equipSlot, int32 targetSlot, int32 gemSlot, int32 socket )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, targetSlot, gemSlot, socket );
        return ItemWorkshop::socket( *_bag, *_equipment, toCommandName( equipSlot ), targetSlot, gemSlot, socket );
    }

    bool CharacterEquipmentComponent::validateSocketItem( string_view equipSlot, int32 targetSlot, int32 gemSlot, int32 socket ) const
    {
        return isCommandTarget( equipSlot, targetSlot ) && gemSlot >= 0 && socket >= 0;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::unsocketItem( string_view equipSlot, int32 targetSlot, int32 socket )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, targetSlot, socket );
        return ItemWorkshop::unsocket( *_bag, *_equipment, toCommandName( equipSlot ), targetSlot, socket );
    }

    bool CharacterEquipmentComponent::validateUnsocketItem( string_view equipSlot, int32 targetSlot, int32 socket ) const
    {
        return isCommandTarget( equipSlot, targetSlot ) && socket >= 0;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::enhanceItem( string_view equipSlot, int32 targetSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, targetSlot );
        const hashed_string          slot    = toCommandName( equipSlot );
        const InventoryCommandResult checked = ItemWorkshop::evaluateEnhance( *_bag, *_equipment, slot, targetSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        const EnhanceLevelDef* const pNext = ItemWorkshop::findNextEnhanceLevel( *_bag, *_equipment, slot, targetSlot );
        if ( trySpendGold( pNext->_gold ) == false )
            return InventoryCommandResult::Refused;
        return ItemWorkshop::enhance( *_bag, *_equipment, slot, targetSlot, _enhanceRandom, _lastEnhance );
    }

    bool CharacterEquipmentComponent::validateEnhanceItem( string_view equipSlot, int32 targetSlot ) const
    {
        return isCommandTarget( equipSlot, targetSlot );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::disassembleItem( int32 fromSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, fromSlot );
        return ItemWorkshop::disassemble( *_bag, fromSlot );
    }

    bool CharacterEquipmentComponent::validateDisassembleItem( int32 fromSlot ) const
    {
        return fromSlot >= 0;
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::evolveItem( string_view equipSlot, int32 targetSlot, string_view formID )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, targetSlot, formID );
        return ItemWorkshop::evolve( *_bag, *_equipment, toCommandName( equipSlot ), targetSlot, toCommandName( formID ) );
    }

    bool CharacterEquipmentComponent::validateEvolveItem( string_view equipSlot, int32 targetSlot, string_view formID ) const
    {
        return isCommandTarget( equipSlot, targetSlot ) && formID.empty() == false && isCommandName( formID );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::devolveItem( string_view equipSlot, int32 targetSlot )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, targetSlot );
        return ItemWorkshop::devolve( *_bag, *_equipment, toCommandName( equipSlot ), targetSlot );
    }

    bool CharacterEquipmentComponent::validateDevolveItem( string_view equipSlot, int32 targetSlot ) const
    {
        return isCommandTarget( equipSlot, targetSlot );
    }

    optional<InventoryCommandResult> CharacterEquipmentComponent::rerollItem( string_view equipSlot, int32 targetSlot, int32 lockedCount )
    {
        if ( _bApplyingCommand == SW_FALSE )
            return submitCommand( SW_CURRENT_FUNCTION_NAME, equipSlot, targetSlot, lockedCount );
        const hashed_string          slot    = toCommandName( equipSlot );
        const InventoryCommandResult checked = ItemWorkshop::evaluateReroll( *_bag, *_equipment, slot, targetSlot, lockedCount );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        const InventorySlot* const pTarget = ItemWorkshop::findTarget( *_bag, *_equipment, slot, targetSlot );
        if ( trySpendGold( _bag->getCatalog().find( pTarget->_itemID )->_rerollGold ) == false )
            return InventoryCommandResult::Refused;
        return ItemWorkshop::reroll( *_bag, *_equipment, slot, targetSlot, lockedCount, _enhanceRandom );
    }

    bool CharacterEquipmentComponent::validateRerollItem( string_view equipSlot, int32 targetSlot, int32 lockedCount ) const
    {
        return isCommandTarget( equipSlot, targetSlot ) && lockedCount >= 0;
    }

    bool CharacterEquipmentComponent::unequipToBag( const hashed_string& slot )
    {
        const optional<InventoryCommandResult> result = unequipItem( slot.view() );
        return result.has_value() && *result == InventoryCommandResult::Ok;
    }

    bool CharacterEquipmentComponent::setEquippedValue( const hashed_string& slot, const CustomizationValue& value )
    {
        if ( _bStarted == SW_FALSE )
            return false;
        const InventorySlot* pWorn       = _equipment->findEquipped( slot );
        const bool           bSlotFilled = pWorn != nullptr && pWorn->isEmpty() == false;
        if ( bSlotFilled == false )
            return false;
        const AppearanceDatabase*     pDatabase = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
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
        vector<EquipmentSlot> listWorn; // 낀 칸마다 칸 이름 + 인스턴스(`Equipment::serializeWorn`)
        if ( io.isWriting() )
        {
            _equipment->serializeWorn( io, listWorn );
            if ( io.validateFilled( _bag ) )
                io.value( *_bag );
            io.value( _enhanceRandom );
            return;
        }
        // 지역 사본에 읽고 끝까지 맞으면 바꾼다(반쯤 읽은 장비를 남기지 않는다). 카탈로그가 선 뒤에만 읽는다(`_restore`).
        if ( io.validate( _bStarted == SW_TRUE ) == false )
            return;
        _equipment->serializeWorn( io, listWorn ); // `_bStarted` 가 장비와 가방을 보장한다
        Inventory bag = *_bag;
        io.value( bag );
        DeterministicRandom32 enhanceRandom = _enhanceRandom;
        io.value( enhanceRandom );
        if ( io.isOk() == false )
            return;
        // 읽은 인스턴스 값을 그 아이템 스키마의 지금 판으로 올린다(패치 뒤 첫 불러오기) — 뜻이 없는 값은 그 값만 빼고 알린다. 더 새 판(다운그레이드)이면 읽지 않는다.
        const AppearanceDatabase* pDatabase = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        if ( pDatabase != nullptr )
        {
            for ( EquipmentSlot& slot : listWorn )
            {
                if ( io.validate( upgradeSavedItem( *pDatabase, slot._item ) ) == false )
                    return;
            }
            for ( int32 bagSlot = 0; bagSlot < bag.getSlotCount(); ++bagSlot )
            {
                InventorySlot item = bag.getSlot( bagSlot );
                if ( item.getCustomization().isEmpty() )
                    continue;
                if ( io.validate( upgradeSavedItem( *pDatabase, item ) && bag.setSlotCustomization( bagSlot, item.getCustomization() ) ) == false )
                    return;
            }
        }
        _equipment->restoreWorn( listWorn, bag );
        *_bag          = std::move( bag );
        _enhanceRandom = enhanceRandom;
    }

    void CharacterEquipmentComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return;
        handleEquipmentChanged();
        setCanEverTick( true ); // 세이브가 입힌 것도 지금 연령 규칙으로 다시 본다
    }
} // namespace sw

#include "CharacterEquipmentComponent.cpp.gen.inl"
