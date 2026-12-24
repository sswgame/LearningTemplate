#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/Hit/CharacterRayHit.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/Interface/IDamageNumberSink.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySaveState.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"

#include "Foundation/Reflection/TypeInfo.h"

/**
 * @file AbilitySystemComponent.cpp
 * @brief 어빌리티 컴포넌트의 수명 · 시간 진행 · 태그 차단 · 모듈 언로드 · 스펙 · 어트리뷰트 · 이펙트 · 상태 저장을 구현합니다(절 번호 주석으로 가른다).
 */
namespace sw
{
    // ------------------------------------------------------------------------------
    // 0) 수명
    // ------------------------------------------------------------------------------
    AbilitySystemComponent::ScopedListLock::ScopedListLock( AbilitySystemComponent& owner )
        : _owner{ owner }
    {
        ++_owner._listLockDepth;
    }

    AbilitySystemComponent::ScopedListLock::~ScopedListLock()
    {
        --_owner._listLockDepth;
        if ( _owner._listLockDepth == 0 && _owner._bHasPendingRemoval == SW_TRUE )
            _owner.compactPendingRemovals();
    }

    AbilitySystemComponent::AbilitySystemComponent( GameObject& owner )
        : Component{ owner }
        , _listAttributeSet{}
        , _activeEffects{}
        , _abilitySpecs{}
        , _ownedTagCounts{}
        , _ownedTagSubscription{}
        , _moduleUnloadingSubscription{}
        , _blockedAbilityTagCounts{}
        , _mapAttributeChangedMulticast{}
        , _mapGameplayEventMulticast{}
        , _anyAttributeChangedMulticast{}
        , _effectAppliedMulticast{}
        , _effectRemovedMulticast{}
        , _abilityActivatedMulticast{}
        , _abilityEndedMulticast{}
        , _gameplayCueMulticast{}
        , _pCatalog{ nullptr }
        , _pClassRegistry{ nullptr }
        , _time{ 0.0f }
        , _handleIDAllocator{}
        , _listEffectLog{}
        , _listLockDepth{ 0 }
        , _blockedHealthDecreaseCount{ 0 }
        , _pExecutingContext{ nullptr }
        , _listModifierScratch{}
        , _bHasPendingRemoval{ SW_FALSE }
        , _bRefreshingOngoingTags{ SW_FALSE }
        , _bRestoringState{ SW_FALSE }
        , _bWantsTick{ SW_FALSE }
        , _bManualTime{ SW_FALSE }
        , _restore{}
        , _healthAttribute{ CombatAttributes::health() } // 프레임워크 공용 어트리뷰트 세트의 이름(엔진 상수) — 다른 세트를 쓰는 데이터가 덮는다
        , _maxHealthAttribute{ CombatAttributes::maxHealth() }
        , _bShowDamageNumbers{ SW_FALSE }
        , _bTimeCatchUp{ SW_TRUE }
    {
        // 결정: 태그가 바뀌는 길(이펙트 · 어빌리티 · 이펙트 없이 붙인 태그)은 여럿이지만 알림은 집합 하나에서 나온다 — 걸린 동안의 조건과
        // 태그로 발동하는 어빌리티는 그 알림 하나에 건다. 소멸자의 `unregisterAllChanged` 가 함께 푼다.
        _ownedTagSubscription = _ownedTagCounts.registerChanged( SW_DELEGATE_METHOD( TagCountContainer::TagChangedDelegate, &AbilitySystemComponent::onOwnedTagChanged, this ) );
        setCanEverTick( false ); // 쉬는 컴포넌트는 틱하지 않는다 — 이펙트 · 어빌리티가 생기면 `refreshTickEnabled` 가 켠다
    }

    AbilitySystemComponent::~AbilitySystemComponent()
    {
        // 순서는 다음과 같다. 먼저 순회가 더 일어나지 않게 하고, 바깥 구독을 해제한다(지우는 중에 게임 코드를 부르지 않기 위해서다). 그다음 어빌리티를 지우고(작업이 이 컴포넌트에서 구독을 해제한다), 마지막에 나머지를 지운다.
        _anyAttributeChangedMulticast.removeAll();
        _ownedTagCounts.unregisterAllChanged();
        _effectAppliedMulticast.removeAll();
        _effectRemovedMulticast.removeAll();
        _abilityActivatedMulticast.removeAll();
        _abilityEndedMulticast.removeAll();
        _gameplayCueMulticast.removeAll();
        _mapAttributeChangedMulticast.clear();
        _bManualTime = SW_TRUE; // 지우는 동안 틱 설정을 건드리지 않는다(`refreshTickEnabled` 가 아무것도 하지 않는다) — 소유 오브젝트가 해체 중일 수 있다
        _bWantsTick  = SW_FALSE;
        clearAllAbilities();
        _activeEffects.clear();
        _listAttributeSet.clear();
        _mapGameplayEventMulticast.clear();
    }

    void AbilitySystemComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _abilitySetID.empty() == false )
            (void)giveAbilitySet( _abilitySetID.key() ); // 실패는 안에서 알린다
        (void)_restore.open( *this );                    // 세트가 어트리뷰트 · 시작 이펙트를 만든 뒤에 덮는다. 없으면 새 판이다
        advanceTime( _pendingCatchUp );
        _pendingCatchUp = GameSeconds{};
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
    }

    void AbilitySystemComponent::onEndPlay()
    {
        _restore.close();
        cancelAllAbilities();
        Component::onEndPlay();
    }

    SpawnStateReset AbilitySystemComponent::resetToSpawnState()
    {
        {
            const ScopedListLock lock{ *this };
            clearAllAbilities();
            (void)removeActiveEffectsIf( AbilityEffectLogKind::RemovedExplicitly, []( const ActiveGameplayEffect& )
            { return true; } );
        }
        // 이펙트 · 어빌리티가 준 몫을 걷은 뒤 남은 태그는 코드가 붙인 것(쓰러짐 표시)이다 — 개수째 거둔다(사라짐 알림은 보낸다).
        _ownedTagCounts.removeAll();
        _blockedAbilityTagCounts.removeAll();
        _listAttributeSet.clear();
        _restore.reset();
        _pendingCatchUp = GameSeconds{};
        _time           = 0.0f;
        _listEffectLog.clear();
        _blockedHealthDecreaseCount = 0;
        if ( hasBegunPlay() && _abilitySetID.empty() == false )
            (void)giveAbilitySet( _abilitySetID.key() ); // 실패는 안에서 알린다 — `onBeginPlay` 와 같다
        return SpawnStateReset::Reset;
    }

    void AbilitySystemComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        advanceTime( context.getDeltaTime() );
    }

    void AbilitySystemComponent::compactPendingRemovals()
    {
        _bHasPendingRemoval = SW_FALSE;

        // 지울 것을 목록 밖으로 먼저 옮긴다. 소멸자(어빌리티의 작업 정리)가 이 컴포넌트를 불러도 목록은 이미 정리된 상태이다.
        vector<unique_ptr<ActiveGameplayEffect>> listRemovedEffect;
        _activeEffects.takePendingRemovals( listRemovedEffect );
        vector<unique_ptr<AbilitySpec>> listRemovedSpec;
        _abilitySpecs.takePendingRemovals( listRemovedSpec );

        // 소멸 중에 다시 지우기가 표시되면(드문 경우) 잠금 밖이므로 한 번 더 정리한다.
        ++_listLockDepth;
        listRemovedSpec.clear();
        listRemovedEffect.clear();
        --_listLockDepth;
        if ( _bHasPendingRemoval == SW_TRUE )
            compactPendingRemovals();
    }

    // ------------------------------------------------------------------------------
    // 1) 시간, 카탈로그, 세트
    // ------------------------------------------------------------------------------
    void AbilitySystemComponent::setManualTime( bool bManualTime )
    {
        _bManualTime = bManualTime ? SW_TRUE : SW_FALSE;
        refreshTickEnabled();
    }

    bool AbilitySystemComponent::needsTick() const
    {
        const size_t effectCount = _activeEffects.size();
        for ( size_t effectIndex = 0; effectIndex < effectCount; ++effectIndex )
        {
            const ActiveGameplayEffect& activeEffect = *_activeEffects[effectIndex];
            const AbilityEffectDef&     def          = *activeEffect._spec._pDef;
            const bool                  bTimed       = def.isPeriodic() || def._durationPolicy == EffectDurationPolicy::HasDuration;
            if ( activeEffect._bPendingRemove == SW_FALSE && bTimed )
                return true;
        }
        const size_t specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount; ++specIndex )
        {
            const AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_FALSE && spec._pAbility->isActive() )
                return true;
        }
        return false;
    }

    void AbilitySystemComponent::refreshTickEnabled()
    {
        // 결정: 쉬는 캐릭터마다 빈 틱에 워커를 쓰지 않는다(언리얼 GAS 는 기간 이펙트마다 타이머를 걸어 같은 일을 한다). 요청 값이 바뀔 때만 부른다 — 틱 중이면 미뤄진다.
        const uint8 wantsTick = ( _bManualTime == SW_FALSE && needsTick() ) ? SW_TRUE : SW_FALSE;
        if ( _bWantsTick == wantsTick )
            return;
        _bWantsTick = wantsTick;
        setCanEverTick( wantsTick == SW_TRUE );
    }

    void AbilitySystemComponent::advanceTime( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;

        const ScopedListLock lock{ *this };
        _time += deltaTime;
        updateActiveEffects( deltaTime );
        updateActiveAbilities( frameTime );
    }

    void AbilitySystemComponent::catchUpTime( GameSeconds away )
    {
        if ( _bTimeCatchUp == SW_FALSE )
            return;
        if ( hasBegunPlay() )
            advanceTime( away );
        else
            _pendingCatchUp = away;
    }

    const AbilityCatalog* AbilitySystemComponent::findCatalog() const
    {
        if ( _pCatalog != nullptr ) // 재정의 칸이다(필수 값이 아니다): 게임 서비스 없이 도는 단위 테스트 5 파일이 지역 카탈로그를 건다(세이브 테스트는 중간에 바꾼다). 둘 다 없으면 nullptr 를 돌려 호출자가 거절한다
            return _pCatalog;
        return game::findSubsystem<const AbilityCatalog>();
    }

    const AbilityClassRegistry* AbilitySystemComponent::findClassRegistry() const
    {
        if ( _pClassRegistry != nullptr )
            return _pClassRegistry;
        return game::findSubsystem<AbilityClassRegistry>();
    }

    bool AbilitySystemComponent::giveAbilitySet( const hashed_string& setID )
    {
        return giveAbilitySet( setID, AbilitySetAttributeSetEntry{} ); // 클래스 이름이 빈 행은 "행 없음" 이다
    }

    bool AbilitySystemComponent::giveAbilitySet( const hashed_string& setID, const AbilitySetAttributeSetEntry& rowValues )
    {
        const AbilityCatalog* pCatalog = findCatalog();
        if ( pCatalog == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.GiveAbilitySetNoAbilityCatalogSetCatalog", "giveAbilitySet '%#': no AbilityCatalog (setCatalog or bind it as a game service)", setID.c_str() );
            return false;
        }
        const AbilitySetDef* pSet = pCatalog->findAbilitySet( setID );
        if ( pSet == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.GiveAbilitySetNoAbilitySet", "giveAbilitySet: no ability set '%#' in the catalog", setID.c_str() );
            return false;
        }
        const AbilityClassRegistry* pClasses = findClassRegistry();
        if ( pClasses == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.GiveAbilitySetNoClassRegistry", "giveAbilitySet '%#': no AbilityClassRegistry (setClassRegistry or bind it as a game service)", setID.c_str() );
            return false;
        }

        // 세트의 기본값은 붙이기 전에 정한다. 붙인 뒤에 정하면 "체력 ≤ 최대 체력" 같은 훅이 값을 정하는 순서에 따라 값을 잘라 버린다.
        // 모든 세트를 먼저 만들고 본 뒤에 붙인다 — 뒤 세트가 틀려 거절할 때 앞 세트만 붙은 반쪽 주인이 남지 않는다.
        const auto defineEntry = []( AttributeSet& attributeSet, const AbilitySetAttributeEntry& attributeEntry )
        {
            attributeSet.defineAttribute( attributeEntry._attribute, attributeEntry._baseValue );
            if ( attributeEntry._minValue.has_value() || attributeEntry._maxValue.has_value() )
                attributeSet.setAttributeRange( attributeEntry._attribute, attributeEntry._minValue.value_or( -MathUtil::kMaxFloat ), attributeEntry._maxValue.value_or( MathUtil::kMaxFloat ) );
        };
        bool                             bRowUsed = rowValues._className.empty(); // 행이 없으면 쓸 자리도 필요 없다
        vector<unique_ptr<AttributeSet>> listCreated;
        for ( const AbilitySetAttributeSetEntry& setEntry : pSet->_listAttributeSet )
        {
            unique_ptr<AttributeSet> pAttributeSet = pClasses->createAttributeSet( setEntry._className );
            if ( pAttributeSet == nullptr )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.GiveAbilitySetAttributeSetClass", "giveAbilitySet '%#': 어트리뷰트 세트 클래스 '%#' 가 등록되지 않았다 - 어빌리티 세트를 주지 않는다", setID.c_str(), setEntry._className.c_str() );
                return false;
            }
            for ( const AbilitySetAttributeEntry& attributeEntry : setEntry._listAttribute )
            {
                defineEntry( *pAttributeSet, attributeEntry );
            }
            if ( rowValues._className.empty() == false && rowValues._className == setEntry._className )
            {
                bRowUsed = true;
                for ( const AbilitySetAttributeEntry& rowEntry : rowValues._listAttribute )
                {
                    // 세트가 이미 적은 어트리뷰트를 행이 또 적으면 정본이 둘이다 — 어느 쪽이 이기는지 정하지 않고 거절한다.
                    const AbilitySetAttributeEntry* const pWrittenBySet = VectorUtil::findIf( setEntry._listAttribute, [&rowEntry]( const AbilitySetAttributeEntry& setAttribute )
                    { return setAttribute._attribute == rowEntry._attribute; } );
                    if ( pWrittenBySet != nullptr )
                    {
                        SW_LOG_ERROR_ID( "AbilitySystemComponent.GiveAbilitySetRowOverlapsSet", "giveAbilitySet '%#': 어트리뷰트 '%#' 의 값을 세트와 행이 함께 적었다 - 어빌리티 세트를 주지 않는다", setID.c_str(),
                                         rowEntry._attribute.c_str() );
                        return false;
                    }
                    defineEntry( *pAttributeSet, rowEntry );
                }
            }
            if ( pAttributeSet->getUndefinedAttributes().empty() == false )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.GiveAbilitySetIncomplete", "giveAbilitySet '%#': 어트리뷰트 세트 '%#' 에 값이 빠졌다(첫 이름 '%#') - 어빌리티 세트를 주지 않는다", setID.c_str(), setEntry._className.c_str(),
                                 pAttributeSet->getUndefinedAttributes().front().c_str() );
                return false;
            }
            listCreated.push_back( std::move( pAttributeSet ) );
        }
        if ( bRowUsed == false )
        {
            SW_LOG_ERROR_ID( "AbilitySystemComponent.GiveAbilitySetRowClassNotInSet", "giveAbilitySet '%#': 행의 어트리뷰트 세트 클래스 '%#' 가 세트에 없다 - 어빌리티 세트를 주지 않는다", setID.c_str(),
                             rowValues._className.c_str() );
            return false;
        }
        for ( unique_ptr<AttributeSet>& pAttributeSet : listCreated )
        {
            (void)addAttributeSet( std::move( pAttributeSet ) ); // 빠진 값은 위에서 보았다 — 붙지 않을 까닭이 없다
        }

        for ( const TagID& tag : pSet->_looseTags.getTags() )
        {
            _ownedTagCounts.updateCount( tag, 1 );
        }
        for ( const AbilitySetAbilityEntry& abilityEntry : pSet->_listAbility )
        {
            (void)giveAbilityByID( abilityEntry._abilityID, abilityEntry._level, abilityEntry._inputID ); // 실패는 안에서 알린다
        }
        for ( const AbilitySetEffectEntry& effectEntry : pSet->_listEffect )
        {
            (void)applyGameplayEffectToSelf( effectEntry._effectID, effectEntry._level ); // 태그 조건에 막힌 시작 이펙트는 걸리지 않는다
        }
        return true;
    }

    // ------------------------------------------------------------------------------
    // 9) 내부: 태그
    // ------------------------------------------------------------------------------
    bool AbilitySystemComponent::isAbilityBlocked( const TagContainer& abilityTags ) const
    {
        return abilityTags.hasAnyTag( _blockedAbilityTagCounts.getTags() );
    }

    optional<bool> AbilitySystemComponent::findOwnsTag( string_view tag ) const
    {
        const optional<TagID> tagID = TagRegistry::find( tag );
        if ( tagID.has_value() == false )
            return nullopt; // 태그 표에 없는 이름이다 — 없는 태그를 "안 가짐" 으로 답하면 철자 실수가 통과한다
        return _ownedTagCounts.hasMatchingTag( *tagID );
    }

    void AbilitySystemComponent::onOwnedTagChanged( TagID tag, int32 newCount )
    {
        // 불러온 태그는 새로 생긴 일이 아니다 — 태그로 발동하는 어빌리티를 다시 쏘지 않고, 걸린 동안의 조건은 적용 끝에 한 번 본다(`applySaveState`).
        if ( _bRestoringState == SW_TRUE )
            return;
        refreshOngoingTagRequirements();
        if ( newCount <= 0 )
            return;

        // 태그가 생기면(0 → 1) 그 태그나 상위 태그를 `_ownedTagTriggerTags` 로 가진 어빌리티를 발동한다(언리얼 `OwnedTagAdded` 트리거).
        const ScopedListLock lock{ *this };
        AbilityEventData     eventData;
        eventData._eventTag    = tag;
        const size_t specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            const AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_TRUE )
                continue;
            if ( spec._pAbility->getDef()._ownedTagTriggerTags.hasTagOrAncestor( tag ) )
                (void)tryActivateAbility( spec._handle, &eventData ); // 조건에 막히면 발동하지 않는 것이 뜻이다
        }
    }

    void AbilitySystemComponent::refreshOngoingTagRequirements()
    {
        if ( _bRefreshingOngoingTags == SW_TRUE )
            return;
        _bRefreshingOngoingTags = SW_TRUE;
        {
            // 이펙트 하나를 떼고 붙이면 태그가 바뀌어 앞서 본 이펙트의 답이 달라질 수 있다 — 바뀐 것이 없을 때까지 다시 본다.
            // 서로의 태그를 조건으로 거는 이펙트가 번갈아 뒤집히면 끝나지 않으므로 이펙트 수 + 1 번에서 멈추고 알린다.
            const ScopedListLock lock{ *this };
            const size_t         maxPassCount = _activeEffects.size() + 1;
            bool                 bChanged     = true;
            size_t               passCount    = 0;
            while ( bChanged && passCount < maxPassCount )
            {
                bChanged = false;
                ++passCount;
                const size_t effectCount = _activeEffects.size();
                for ( size_t effectIndex = 0; effectIndex < effectCount && effectIndex < _activeEffects.size(); ++effectIndex )
                {
                    ActiveGameplayEffect& activeEffect = *_activeEffects[effectIndex];
                    if ( activeEffect._bPendingRemove == SW_TRUE )
                        continue;
                    const TagContainer& requiredTags = activeEffect._spec._pDef->_ongoingRequiredTags;
                    if ( requiredTags.getTagCount() == 0 )
                        continue;
                    const bool bShouldInhibit = _ownedTagCounts.hasAllMatchingTags( requiredTags ) == false;
                    const bool bInhibited     = activeEffect._bInhibited == SW_TRUE;
                    if ( bShouldInhibit == bInhibited )
                        continue;
                    bChanged = true;
                    if ( bShouldInhibit )
                    {
                        activeEffect._bInhibited = SW_TRUE;
                        removeActiveEffectGrants( activeEffect );
                    }
                    else
                    {
                        activeEffect._bInhibited = SW_FALSE;
                        addActiveEffectGrants( activeEffect );
                    }
                }
            }
            if ( bChanged )
                SW_LOG_ERROR_ID( "AbilitySystemComponent.RefreshOngoingTagRequirementsEffectsKeepInhibiting", "refreshOngoingTagRequirements: effects keep inhibiting each other through their ongoing required tags - stopped after %# passes", passCount );
        }
        _bRefreshingOngoingTags = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 11) 내부: 스레드, 연결된 UI, 모듈 코드
    // ------------------------------------------------------------------------------
    bool AbilitySystemComponent::canMutateNow() const
    {
        const GameObject&        owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || pManager->isStructuralMutationFrozen() == false )
            return true;
        return StructuralChangeBuffer::getTickingObject() == &owner;
    }

    void AbilitySystemComponent::spawnDamageNumber( float32 amount )
    {
        GameObject&              owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;

        // 위치는 지금 읽는다. 자기 오브젝트이므로 이 워커가 읽어도 된다. 숫자는 창구(`IDamageNumberSink`)가 낸다 — 틱 중이면 틱 직후에 만들고, 전용 서버는 창구가 없다.
        const SceneComponent* pRoot         = owner.getPrimarySceneComponent();
        const float3          position      = ( pRoot != nullptr ? pRoot->getWorldPosition() : float3{} ) + _damageNumberOffset;
        const int32           roundedDamage = MathUtil::roundToIntClamped<int32>( amount );
        if ( roundedDamage <= 0 )
            return;
        if ( IDamageNumberSink* pDamageNumbers = game::findSubsystem<IDamageNumberSink>() )
            pDamageNumbers->spawnDamageNumber( *pManager, position, roundedDamage );
    }

    void AbilitySystemComponent::onModuleUnloading( string_view moduleName )
    {
        const auto isOfModule = [moduleName]( const TypeInfo* pType )
        {
            return pType != nullptr && string_view( pType->_moduleName.c_str() ) == moduleName;
        };
        {
            const ScopedListLock lock{ *this };

            // 1) 어빌리티: 그 모듈 타입이면 코드가 아직 남아 있는 지금 제거한다. 작업이 등록한 이벤트 구독도 함께 해제된다.
            const size_t specCount = _abilitySpecs.size();
            for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
            {
                AbilitySpec& spec = *_abilitySpecs[specIndex];
                if ( spec._bPendingRemove == SW_FALSE && isOfModule( spec._pAbility->getTypeInfo() ) )
                    retireAbilitySpec( spec );
            }

            // 2) 그 모듈의 실행 계산을 쓰는 이펙트: 다음 주기에 언로드된 코드를 부르지 않도록 해제한다.
            const size_t effectCount = _activeEffects.size();
            for ( size_t effectIndex = 0; effectIndex < effectCount && effectIndex < _activeEffects.size(); ++effectIndex )
            {
                ActiveGameplayEffect& activeEffect = *_activeEffects[effectIndex];
                if ( activeEffect._bPendingRemove == SW_TRUE )
                    continue;
                for ( const shared_ptr<const IGameplayEffectExecution>& pExecution : activeEffect._spec._pDef->_listExecution )
                {
                    if ( isOfModule( pExecution->getTypeInfo() ) )
                    {
                        removeActiveEffectInternal( activeEffect, AbilityEffectLogKind::RemovedUnloaded );
                        break;
                    }
                }
            }
        }

        // 3) 그 모듈이 정의한 어트리뷰트 세트: 값도 함께 사라진다. 모듈을 다시 로드하면 게임이 세트를 다시 준다.
        VectorUtil::removeIf( _listAttributeSet, [&isOfModule]( const unique_ptr<AttributeSet>& pSet )
        { return isOfModule( pSet->getTypeInfo() ); } );
    }

    void AbilitySystemComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        // 모듈 내림은 이 컴포넌트만 듣는다(기반 가상 함수로 모든 컴포넌트를 훑지 않는다 — 언리얼 `FCoreUObjectDelegates` 구독 자리).
        _moduleUnloadingSubscription = game::getSubsystem<ModuleRegistrationHostSubsystem>().subscribeModulePhase(
            ModulePhase::Unloading, SW_DELEGATE_METHOD( ModuleRegistrationHostSubsystem::ModulePhaseDelegate, &AbilitySystemComponent::onModuleUnloading, this ) );
    }

    void AbilitySystemComponent::onUnregister( GameObjectManager& manager )
    {
        _moduleUnloadingSubscription = Subscription{};
        Component::onUnregister( manager );
    }

    MovementConstraint AbilitySystemComponent::readMovementConstraint() const
    {
        const TagCountContainer& tags = getOwnedTagCounts();
        MovementConstraint       constraint;
        constraint._bMoveBlocked      = tags.hasMatchingTag( MovementConstraint::getMoveBlockedTag() ) ? SW_TRUE : SW_FALSE;
        constraint._bJumpBlocked      = ( constraint._bMoveBlocked == SW_TRUE || tags.hasMatchingTag( MovementConstraint::getJumpBlockedTag() ) ) ? SW_TRUE : SW_FALSE;
        constraint._bSprintBlocked    = ( constraint._bMoveBlocked == SW_TRUE || tags.hasMatchingTag( MovementConstraint::getSprintBlockedTag() ) ) ? SW_TRUE : SW_FALSE;
        const optional<float32> scale = getAttributeValue( MovementConstraint::getSpeedScaleAttribute() );
        if ( scale.has_value() )
            constraint._speedScale = MathUtil::max( *scale, 0.0f );
        return constraint;
    }
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 5) 어빌리티
    // ------------------------------------------------------------------------------
    AbilitySpecHandle AbilitySystemComponent::giveAbility( unique_ptr<Ability> pAbility, int32 level, int32 inputID )
    {
        if ( pAbility == nullptr )
            return AbilitySpecHandle{};

        unique_ptr<AbilitySpec> pSpec = make_unique<AbilitySpec>();
        pSpec->_handle                = AbilitySpecHandle{ _handleIDAllocator.allocate() };
        pSpec->_pAbility              = std::move( pAbility );
        pSpec->_level                 = level;
        pSpec->_inputID               = inputID;

        Ability*                pRaw   = pSpec->_pAbility.get();
        const AbilitySpecHandle handle = pSpec->_handle;
        pRaw->linkToAbilitySystem( this, handle, level );
        _abilitySpecs.add( std::move( pSpec ) );

        const ScopedListLock lock{ *this };
        pRaw->onGranted();
        // 상태를 복원하는 중에는 발동하지 않는다 — 패시브가 건 이펙트와 실행 중 발동은 상태에 이미 있다(다시 걸면 두 배다).
        if ( pRaw->getDef()._bActivateOnGranted == SW_TRUE && _bRestoringState == SW_FALSE )
            (void)tryActivateAbility( handle ); // 패시브가 조건에 막히면 다음 부여나 발동을 기다린다
        return handle;
    }

    AbilitySpecHandle AbilitySystemComponent::giveAbilityByID( const hashed_string& abilityID, int32 level, int32 inputID )
    {
        const AbilityCatalog* pCatalog = findCatalog();
        if ( pCatalog == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.GiveAbilityByIDNoAbilityCatalog", "giveAbilityByID '%#': no AbilityCatalog", abilityID.c_str() );
            return AbilitySpecHandle{};
        }
        const AbilityClassRegistry* pClasses = findClassRegistry();
        if ( pClasses == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.GiveAbilityByIDNoClassRegistry", "giveAbilityByID '%#': no AbilityClassRegistry", abilityID.c_str() );
            return AbilitySpecHandle{};
        }
        return giveAbility( pClasses->createAbility( *pCatalog, abilityID ), level, inputID );
    }

    bool AbilitySystemComponent::clearAbility( AbilitySpecHandle handle )
    {
        const ScopedListLock lock{ *this };
        AbilitySpec*         pSpec = findAbilitySpecMutable( handle );
        if ( pSpec == nullptr )
            return false;
        const hashed_string abilityID = pSpec->_pAbility->getDef()._id;
        retireAbilitySpec( *pSpec );
        // 같은 어빌리티가 더 없으면 그것이 자기에게 건 끝없는 이펙트(패시브)를 뗀다 — 남으면 뗄 주인이 없다.
        if ( abilityID.empty() == false && findAbilitySpecHandle( abilityID ).isValid() == false )
        {
            (void)removeActiveEffectsIf( AbilityEffectLogKind::RemovedExplicitly, [&abilityID]( const ActiveGameplayEffect& activeEffect )
            { return activeEffect._spec._context._sourceAbility == abilityID && activeEffect._spec._pDef->_durationPolicy == EffectDurationPolicy::Infinite; } );
        }
        return true;
    }

    bool AbilitySystemComponent::isEffectGrantedSpec( AbilitySpecHandle handle ) const
    {
        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            if ( pActiveEffect->_bPendingRemove == SW_FALSE && VectorUtil::contains( pActiveEffect->_listGrantedAbilityHandle, handle ) )
                return true;
        }
        return false;
    }

    AbilitySystemComponent::AbilitySpec* AbilitySystemComponent::findOwnSpec( const hashed_string& abilityID ) const
    {
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            const bool bOwn = pSpec->_bPendingRemove == SW_FALSE && pSpec->_pAbility->getDef()._id == abilityID && isEffectGrantedSpec( pSpec->_handle ) == false;
            if ( bOwn )
                return pSpec.get();
        }
        return nullptr;
    }

    AbilitySpecHandle AbilitySystemComponent::learnAbility( const hashed_string& abilityID, int32 level )
    {
        const ScopedListLock lock{ *this };
        if ( const AbilitySpec* const pOwned = findOwnSpec( abilityID ) )
        {
            const AbilitySpecHandle handle = pOwned->_handle;
            (void)setAbilityLevel( handle, level );
            return handle;
        }
        const AbilitySpecHandle handle = giveAbilityByID( abilityID, level );
        AbilitySpec* const      pSpec  = findAbilitySpecMutable( handle );
        if ( pSpec != nullptr )
            pSpec->_bLearned = SW_TRUE;
        return handle;
    }

    bool AbilitySystemComponent::removeLearnedAbility( const hashed_string& abilityID )
    {
        const AbilitySpec* const pOwned = findOwnSpec( abilityID );
        return pOwned != nullptr && pOwned->_bLearned == SW_TRUE && clearAbility( pOwned->_handle );
    }

    bool AbilitySystemComponent::setAbilityLevel( AbilitySpecHandle handle, int32 level )
    {
        const ScopedListLock lock{ *this };
        AbilitySpec* const   pSpec = findAbilitySpecMutable( handle );
        if ( pSpec == nullptr || level < 1 )
            return false;
        if ( pSpec->_level == level )
            return true;
        pSpec->_level = level;
        pSpec->_pAbility->linkToAbilitySystem( this, handle, level );
        const hashed_string abilityID = pSpec->_pAbility->getDef()._id;
        if ( abilityID.empty() || _bRestoringState == SW_TRUE )
            return true; // 복원 중인 이펙트는 세이브의 레벨 그대로다
        const size_t effectCount = _activeEffects.size();
        for ( size_t effectIndex = 0; effectIndex < effectCount && effectIndex < _activeEffects.size(); ++effectIndex )
        {
            const ActiveGameplayEffect& activeEffect = *_activeEffects[effectIndex];
            if ( activeEffect._bPendingRemove == SW_FALSE && activeEffect._spec._context._sourceAbility == abilityID )
                (void)setActiveEffectLevel( activeEffect._handle, level );
        }
        return true;
    }

    int32 AbilitySystemComponent::findAbilityLevel( const hashed_string& abilityID ) const
    {
        const AbilitySpec* const pSpec = findAbilitySpec( findAbilitySpecHandle( abilityID ) );
        return pSpec != nullptr ? pSpec->_level : 0;
    }

    bool AbilitySystemComponent::setActiveEffectLevel( ActiveEffectHandle handle, int32 level )
    {
        const ScopedListLock        lock{ *this };
        ActiveGameplayEffect* const pActiveEffect = findActiveEffectMutable( handle );
        if ( pActiveEffect == nullptr || level < 1 )
            return false;
        if ( pActiveEffect->_spec._level == level )
            return true;
        pActiveEffect->_spec._level = level;

        // 계산해 둔 목록은 정의 순서이고 계산하지 못한 칸만 빠졌다 — 같은 차례로 짚어 레벨에서 나오는 크기만 고친다.
        size_t cursor = 0;
        for ( const AbilityEffectModifier& modifier : pActiveEffect->_spec._pDef->_listModifier )
        {
            if ( cursor >= pActiveEffect->_listEvaluatedModifier.size() )
                break;
            EvaluatedModifier& evaluated = pActiveEffect->_listEvaluatedModifier[cursor];
            if ( evaluated._attribute != modifier._attribute || evaluated._op != modifier._op )
                continue;
            ++cursor;
            if ( modifier._magnitudeSource == EffectMagnitudeSource::ScalableFloat )
                evaluated._magnitude = modifier._scalableMagnitude.compute( level );
        }
        for ( const AbilitySpecHandle& granted : pActiveEffect->_listGrantedAbilityHandle )
        {
            (void)setAbilityLevel( granted, level );
        }
        computeModifiedAttributes( *pActiveEffect );
        _effectAppliedMulticast.broadcast( *pActiveEffect );
        return true;
    }

    void AbilitySystemComponent::clearAllAbilities()
    {
        const ScopedListLock lock{ *this };
        const size_t         specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            retireAbilitySpec( *_abilitySpecs[specIndex] );
        }
    }

    AbilityActivationResult AbilitySystemComponent::tryActivateAbility( AbilitySpecHandle handle, const AbilityEventData* pTriggerEvent )
    {
        const ScopedListLock          lock{ *this };
        const AbilityActivationResult result = canActivateAbility( handle, pTriggerEvent );
        if ( result != AbilityActivationResult::Activated )
            return result;

        AbilitySpec* pSpec    = findAbilitySpecMutable( handle );
        Ability*     pAbility = pSpec->_pAbility.get(); // canActivateAbility 가 스펙과 인스턴스를 이미 확인했다
        if ( pAbility->isActive() )
            pAbility->cancelAbility(); // 다시 발동하기: 실행 중인 발동을 끝내고 새로 시작한다
        // 취소 알림이 스펙을 제거했을 수 있다.
        if ( pSpec->_bPendingRemove == SW_TRUE )
            return AbilityActivationResult::InvalidSpec;
        pAbility->beginActivation( pTriggerEvent );
        return AbilityActivationResult::Activated;
    }

    AbilityActivationResult AbilitySystemComponent::canActivateAbility( AbilitySpecHandle handle, const AbilityEventData* pTriggerEvent ) const
    {
        const AbilitySpec* pSpec = findAbilitySpec( handle );
        if ( pSpec == nullptr || pSpec->_pAbility == nullptr )
            return AbilityActivationResult::InvalidSpec;

        const Ability&    ability = *pSpec->_pAbility;
        const AbilityDef& config  = ability.getDef();
        if ( ability.isActive() && config._bRetriggerInstancedAbility == SW_FALSE )
            return AbilityActivationResult::AlreadyActive;
        if ( isAbilityBlocked( config._abilityTags ) )
            return AbilityActivationResult::BlockedByTag;
        if ( _ownedTagCounts.hasAllMatchingTags( config._activationRequiredTags ) == false )
            return AbilityActivationResult::MissingRequiredTag;
        if ( _ownedTagCounts.hasAnyMatchingTags( config._activationBlockedTags ) )
            return AbilityActivationResult::BlockedByTag;
        if ( ability.isOnCooldown() )
            return AbilityActivationResult::OnCooldown;
        if ( ability.canAffordCost() == false )
            return AbilityActivationResult::CannotAffordCost;
        if ( ability.canActivateAbility( pTriggerEvent ) == false )
            return AbilityActivationResult::RejectedByAbility;
        return AbilityActivationResult::Activated;
    }

    bool AbilitySystemComponent::tryActivateAbilitiesByTag( const TagContainer& tags )
    {
        const ScopedListLock      lock{ *this };
        vector<AbilitySpecHandle> listCandidate;
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            const bool bMatches = pSpec->_bPendingRemove == SW_FALSE &&
                                  pSpec->_pAbility->getDef()._abilityTags.hasAnyTag( tags );
            if ( bMatches )
                listCandidate.push_back( pSpec->_handle );
        }

        bool bAnyActivated = false;
        for ( const AbilitySpecHandle& handle : listCandidate )
        {
            if ( tryActivateAbility( handle ) == AbilityActivationResult::Activated )
                bAnyActivated = true;
        }
        return bAnyActivated;
    }

    AbilitySpecHandle AbilitySystemComponent::findAbilitySpecHandle( const hashed_string& abilityID ) const
    {
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            if ( pSpec->_bPendingRemove == SW_FALSE && pSpec->_pAbility->getDef()._id == abilityID )
                return pSpec->_handle;
        }
        return AbilitySpecHandle{};
    }

    AbilitySpecHandle AbilitySystemComponent::findAbilitySpecHandleByInput( int32 inputID ) const
    {
        if ( inputID == AbilitySpecHandle::kNoInputID )
            return AbilitySpecHandle{};
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            if ( pSpec->_bPendingRemove == SW_FALSE && pSpec->_inputID == inputID )
                return pSpec->_handle;
        }
        return AbilitySpecHandle{};
    }

    Ability* AbilitySystemComponent::findAbility( AbilitySpecHandle handle ) const
    {
        const AbilitySpec* pSpec = findAbilitySpec( handle );
        return pSpec != nullptr ? pSpec->_pAbility.get() : nullptr;
    }

    bool AbilitySystemComponent::isAbilityActive( AbilitySpecHandle handle ) const
    {
        const Ability* pAbility = findAbility( handle );
        return pAbility != nullptr && pAbility->isActive();
    }

    void AbilitySystemComponent::cancelAbility( AbilitySpecHandle handle )
    {
        const ScopedListLock lock{ *this };
        Ability*             pAbility = findAbility( handle );
        if ( pAbility != nullptr )
            pAbility->cancelAbility();
    }

    void AbilitySystemComponent::cancelAbilitiesWithTags( const TagContainer& tags, const Ability* pIgnore )
    {
        if ( tags.getTagCount() == 0 )
            return;

        const ScopedListLock lock{ *this };
        const size_t         specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            AbilitySpec& spec     = *_abilitySpecs[specIndex];
            Ability*     pAbility = spec._pAbility.get();
            const bool   bSkip    = spec._bPendingRemove == SW_TRUE || pAbility == pIgnore || pAbility->isActive() == false;
            if ( bSkip )
                continue;
            if ( pAbility->getDef()._abilityTags.hasAnyTag( tags ) )
                pAbility->cancelAbility();
        }
    }

    void AbilitySystemComponent::cancelAllAbilities()
    {
        const ScopedListLock lock{ *this };
        const size_t         specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_FALSE && spec._pAbility->isActive() )
                spec._pAbility->cancelAbility();
        }
    }

    uint32 AbilitySystemComponent::getAbilityCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _abilitySpecs, []( const unique_ptr<AbilitySpec>& pSpec )
        { return pSpec->_bPendingRemove == SW_FALSE; } ) );
    }

    void AbilitySystemComponent::getAbilitySpecHandles( vector<AbilitySpecHandle>& outListHandle ) const
    {
        outListHandle.clear();
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            if ( pSpec->_bPendingRemove == SW_FALSE )
                outListHandle.push_back( pSpec->_handle );
        }
    }

    void AbilitySystemComponent::abilityInputPressed( int32 inputID )
    {
        if ( inputID == AbilitySpecHandle::kNoInputID )
            return;

        const ScopedListLock lock{ *this };
        const size_t         specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_TRUE || spec._inputID != inputID )
                continue;
            Ability*   pAbility   = spec._pAbility.get();
            const bool bWasActive = pAbility->isActive();
            pAbility->setInputPressed( true );
            if ( bWasActive == false )
                (void)tryActivateAbility( spec._handle ); // 쿨다운이나 비용으로 막히면 그대로 둔다(UI 가 `canActivateAbility` 로 표시한다)
        }
    }

    void AbilitySystemComponent::abilityInputReleased( int32 inputID )
    {
        if ( inputID == AbilitySpecHandle::kNoInputID )
            return;

        const ScopedListLock lock{ *this };
        const size_t         specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_FALSE && spec._inputID == inputID )
                spec._pAbility->setInputPressed( false );
        }
    }

    Subscription AbilitySystemComponent::registerAbilityActivated( const AbilityActivatedDelegate& delegate )
    {
        return _abilityActivatedMulticast.add( delegate );
    }

    Subscription AbilitySystemComponent::registerAbilityEnded( const AbilityEndedDelegate& delegate )
    {
        return _abilityEndedMulticast.add( delegate );
    }

    // ------------------------------------------------------------------------------
    // 6) 게임플레이 이벤트와 큐
    // ------------------------------------------------------------------------------
    int32 AbilitySystemComponent::handleGameplayEvent( TagID eventTag, const AbilityEventData& payload )
    {
        if ( eventTag.isValid() == false )
            return 0;

        const ScopedListLock lock{ *this };
        AbilityEventData     eventData = payload;
        eventData._eventTag            = eventTag;

        // 1) 트리거: 이벤트 태그가 트리거 태그와 같거나 그 하위이면 발동한다("Event.Hit.Fire" 는 "Event.Hit" 트리거를 발동시킨다).
        int32        triggeredCount = 0;
        const size_t specCount      = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            const AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_TRUE )
                continue;
            const bool bTriggers = spec._pAbility->getDef()._triggerEventTags.hasTagOrAncestor( eventTag );
            if ( bTriggers && tryActivateAbility( spec._handle, &eventData ) == AbilityActivationResult::Activated )
                ++triggeredCount;
        }

        // 2) 구독자: 같은 태그와 그 조상 태그마다 호출한다("Event.Hit.Fire", "Event.Hit", "Event" 순).
        for ( TagID tag = eventTag; tag.isValid(); tag = TagRegistry::getParent( tag ) )
        {
            const auto mapIter = _mapGameplayEventMulticast.find( tag );
            if ( mapIter != _mapGameplayEventMulticast.end() && mapIter->second != nullptr )
                mapIter->second->broadcast( eventData );
        }
        return triggeredCount;
    }

    void AbilitySystemComponent::sendGameplayEventToTarget( AbilitySystemComponent* pTarget, TagID eventTag, const AbilityEventData& payload )
    {
        if ( pTarget == nullptr || eventTag.isValid() == false )
            return;
        if ( pTarget->canMutateNow() )
        {
            (void)pTarget->handleGameplayEvent( eventTag, payload ); // 발동 수는 보내는 쪽이 쓰지 않는다
            return;
        }

        // 틱 중이라 쓰기 가능한 매니저를 꺼내지 않는다. const 매니저의 명령 버퍼로 걸면 얼어 있는 동안이라 틱 뒤에 돈다.
        const GameObjectManager*                       pManager = pTarget->findManager();
        const TComponentHandle<AbilitySystemComponent> targetHandle{ pTarget };
        if ( pManager == nullptr )
            return;
        /** @brief 틱 뒤에 넘길 사건 태그와 자료 사본입니다 — 대상 핸들과 따로 캡처하면 델리게이트 인라인 버퍼(40 B)를 넘어 공유 상태 하나로 붙잡는다. */
        struct DeferredEvent
        {
            TagID            _eventTag;
            AbilityEventData _payload;
        };
        const shared_ptr<const DeferredEvent> pEvent = sw::make_shared<const DeferredEvent>( DeferredEvent{ eventTag, payload } );
        pManager->executeOrDeferPostTickOnScene( [targetHandle, pEvent]( GameObjectManager& sceneManager )
        {
            AbilitySystemComponent* pResolved = sceneManager.resolveComponent( targetHandle );
            if ( pResolved != nullptr )
                (void)pResolved->handleGameplayEvent( pEvent->_eventTag, pEvent->_payload );
        } );
    }

    Subscription AbilitySystemComponent::registerGameplayEvent( TagID eventTag, const AbilityEventDelegate& delegate )
    {
        if ( eventTag.isValid() == false )
            return Subscription{}; // 빈 구독 — `isActive` 가 false 다
        // 멀티캐스트는 힙에 두어 맵이 다시 해시해도 구독이 가리키는 주소가 그대로다.
        unique_ptr<MulticastDelegate<void( const AbilityEventData& )>>& pMulticast = _mapGameplayEventMulticast[eventTag];
        if ( pMulticast == nullptr )
            pMulticast = make_unique<MulticastDelegate<void( const AbilityEventData& )>>();
        return pMulticast->add( delegate );
    }

    Subscription AbilitySystemComponent::registerGameplayCue( const AbilityPresentationDelegate& delegate )
    {
        return _gameplayCueMulticast.add( delegate );
    }

    void AbilitySystemComponent::setHealthAttributes( const hashed_string& health, const hashed_string& maxHealth )
    {
        _healthAttribute    = health;
        _maxHealthAttribute = maxHealth;
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
    }

    HealthReading AbilitySystemComponent::getHealthReading() const
    {
        // 체력과 최대 체력이 둘 다 있어야 읽은 것이다 — 없는 최대 체력을 0 으로 보지 않는다.
        HealthReading           reading;
        const optional<float32> health    = getAttributeValue( _healthAttribute );
        const optional<float32> maxHealth = getAttributeValue( _maxHealthAttribute );
        if ( health.has_value() == false || maxHealth.has_value() == false )
        {
            reading._bHasHealth = SW_FALSE;
            return reading;
        }
        reading._health    = *health;
        reading._maxHealth = *maxHealth;
        reading._bDead     = reading._health <= 0.0f ? SW_TRUE : SW_FALSE;
        return reading;
    }

    // ------------------------------------------------------------------------------
    // 10) 내부: 어빌리티
    // ------------------------------------------------------------------------------
    AbilitySystemComponent::AbilitySpec* AbilitySystemComponent::findAbilitySpecMutable( AbilitySpecHandle handle )
    {
        return const_cast<AbilitySpec*>( findAbilitySpec( handle ) );
    }

    const AbilitySystemComponent::AbilitySpec* AbilitySystemComponent::findAbilitySpec( AbilitySpecHandle handle ) const
    {
        if ( handle.isValid() == false )
            return nullptr;
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            if ( pSpec->_handle == handle && pSpec->_bPendingRemove == SW_FALSE )
                return pSpec.get();
        }
        return nullptr;
    }

    void AbilitySystemComponent::handleAbilityActivated( Ability& ability )
    {
        const AbilityDef& config = ability.getDef();
        _ownedTagCounts.updateCounts( config._activationOwnedTags, TagCountContainer::kGrantDelta );
        _blockedAbilityTagCounts.updateCounts( config._blockAbilitiesWithTags, TagCountContainer::kGrantDelta );
        if ( ability.isRestoringActivation() == false )
            cancelAbilitiesWithTags( config._cancelAbilitiesWithTags, &ability ); // 다시 세우는 발동들은 기록에서 함께 살아 있던 것이다 — 스펙 순서로 서로 끄지 않는다
        refreshTickEnabled();
        _abilityActivatedMulticast.broadcast( ability );
    }

    void AbilitySystemComponent::handleAbilityEnded( Ability& ability, bool bWasCancelled )
    {
        // 발동할 때 붙인 것을 그대로 뗀다. 실행 중에는 설정을 바꾸지 않는다는 `Ability::getConfig` 의 약속에 의존한다.
        const AbilityDef& config = ability.getDef();
        _ownedTagCounts.updateCounts( config._activationOwnedTags, TagCountContainer::kRevokeDelta );
        _blockedAbilityTagCounts.updateCounts( config._blockAbilitiesWithTags, TagCountContainer::kRevokeDelta );
        refreshTickEnabled();
        _abilityEndedMulticast.broadcast( ability, bWasCancelled );
    }

    void AbilitySystemComponent::updateActiveAbilities( GameSeconds frameTime )
    {
        const size_t specCount = _abilitySpecs.size();
        for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
        {
            AbilitySpec& spec = *_abilitySpecs[specIndex];
            if ( spec._bPendingRemove == SW_FALSE && spec._pAbility->isActive() )
                spec._pAbility->updateAbility( frameTime );
        }
    }

    void AbilitySystemComponent::retireAbilitySpec( AbilitySpec& spec )
    {
        if ( spec._bPendingRemove == SW_TRUE )
            return;
        Ability* pAbility = spec._pAbility.get();
        if ( pAbility->isActive() )
            pAbility->cancelAbility();
        pAbility->onRemoved();
        spec._bPendingRemove = SW_TRUE;
        _bHasPendingRemoval  = SW_TRUE;
    }

} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 지속 이펙트의 집계 결과입니다(언리얼의 `FAggregatorModChannel` 에 해당). */
        struct AttributeAggregation
        {
            float32 _additive{ 0.0f };
            float32 _multiplyBonus{ 0.0f };
            float32 _divideBonus{ 0.0f };
            float32 _overrideValue{ 0.0f };
            bool    _bHasOverride{ false };

            /** @brief 변경 하나를 스택 @p stackScale 만큼 집계에 반영합니다. */
            void accumulate( const EvaluatedModifier& modifier, float32 stackScale )
            {
                switch ( modifier._op )
                {
                    case AttributeModOp::Add:
                    {
                        _additive += modifier._magnitude * stackScale;
                        break;
                    }
                    case AttributeModOp::Multiply:
                    {
                        _multiplyBonus += ( modifier._magnitude - 1.0f ) * stackScale;
                        break;
                    }
                    case AttributeModOp::Divide:
                    {
                        if ( modifier._magnitude != 0.0f )
                            _divideBonus += ( modifier._magnitude - 1.0f ) * stackScale;
                        break;
                    }
                    case AttributeModOp::Override:
                    {
                        _overrideValue = modifier._magnitude;
                        _bHasOverride  = true;
                        break;
                    }
                }
            }

            /** @brief base 에 집계를 적용한 값입니다(언리얼의 `FAggregatorModChannel::EvaluateWithBase` 에 해당). */
            float32 evaluate( float32 baseValue ) const
            {
                if ( _bHasOverride )
                    return _overrideValue;
                float32       value       = ( baseValue + _additive ) * ( 1.0f + _multiplyBonus );
                const float32 denominator = 1.0f + _divideBonus;
                if ( MathUtil::abs( denominator ) > EvaluatedModifier::kMinDenominator )
                    value /= denominator;
                return value;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) 어트리뷰트
    // ------------------------------------------------------------------------------
    AttributeSet* AbilitySystemComponent::addAttributeSet( unique_ptr<AttributeSet> pAttributeSet )
    {
        if ( pAttributeSet != nullptr && pAttributeSet->getUndefinedAttributes().empty() == false )
        {
            SW_LOG_ERROR_ID( "AbilitySystemComponent.AttributeValueMissing", "addAttributeSet: %# attributes have no value in the data (first '%#') - the attribute set is not added",
                             static_cast<uint32>( pAttributeSet->getUndefinedAttributes().size() ), pAttributeSet->getUndefinedAttributes().front().c_str() );
            return nullptr;
        }
        if ( pAttributeSet == nullptr )
            return nullptr;

        for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
        {
            if ( findAttributeSetFor( name ) != nullptr )
                SW_LOG_WARNING_ID( "AbilitySystemComponent.AddAttributeSetAttributeAlreadyExists", "addAttributeSet: attribute '%#' already exists in another set - the earlier set wins", name.c_str() );
        }

        AttributeSet* pRaw = pAttributeSet.get();
        pRaw->setOwningAbilitySystem( this );
        _listAttributeSet.push_back( std::move( pAttributeSet ) );

        // 먼저 걸린 지속 이펙트가 이 세트의 어트리뷰트를 바꾸고 있었을 수 있으므로, current 를 지금 다시 집계한다.
        for ( const hashed_string& name : pRaw->getAttributeNames() )
        {
            computeAttribute( name );
        }
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
        return pRaw;
    }

    AttributeSet* AbilitySystemComponent::findAttributeSetFor( const hashed_string& name ) const
    {
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            if ( pAttributeSet->hasAttribute( name ) )
                return pAttributeSet.get();
        }
        return nullptr;
    }

    bool AbilitySystemComponent::hasAttribute( const hashed_string& name ) const
    {
        return findAttributeSetFor( name ) != nullptr;
    }

    optional<float32> AbilitySystemComponent::getAttributeValue( const hashed_string& name ) const
    {
        const AttributeData* pData = findAttributeData( name );
        if ( pData == nullptr )
            return nullopt;
        return pData->_currentValue;
    }

    optional<float32> AbilitySystemComponent::getAttributeBaseValue( const hashed_string& name ) const
    {
        const AttributeData* pData = findAttributeData( name );
        if ( pData == nullptr )
            return nullopt;
        return pData->_baseValue;
    }

    bool AbilitySystemComponent::setAttributeBaseValue( const hashed_string& name, float32 value )
    {
        AttributeSet*  pAttributeSet = nullptr;
        AttributeData* pData         = findAttributeDataMutable( name, &pAttributeSet );
        if ( pData == nullptr )
            return false;
        if ( MathUtil::isFinite( value ) == false )
        {
            SW_LOG_ERROR_ID( "AbilitySystemComponent.AttributeValueNotFinite", "어트리뷰트 '%#' 에 유한하지 않은 값 %# 을 쓰려 했다 - 거절한다", name.c_str(), value );
            return false;
        }

        float32 newBase = value;
        pAttributeSet->preAttributeBaseChange( name, newBase );
        guardHealthBaseChange( name, pData->_baseValue, newBase );
        pData->_baseValue = newBase;
        computeAttribute( name );
        return true;
    }

    bool AbilitySystemComponent::applyFatalDamage( bool bIgnoreInvulnerable )
    {
        AttributeSet*  pAttributeSet = nullptr;
        AttributeData* pData         = _healthAttribute.empty() ? nullptr : findAttributeDataMutable( _healthAttribute, &pAttributeSet );
        if ( pData == nullptr || pData->_baseValue <= 0.0f )
            return false;
        if ( isInvulnerable() && bIgnoreInvulnerable == false )
        {
            ++_blockedHealthDecreaseCount;
            return false;
        }
        // 무적을 넘는 즉사는 `guardHealthBaseChange` 를 지나지 않는다 — base 를 직접 쓰는 길은 이것 하나다.
        float32 newBase = 0.0f;
        pAttributeSet->preAttributeBaseChange( _healthAttribute, newBase );
        pData->_baseValue = newBase;
        computeAttribute( _healthAttribute );
        pAttributeSet->postFatalDamage();
        return true;
    }

    TagID AbilitySystemComponent::getInvulnerableTag()
    {
        static constexpr HashedNameLiteral kName{ "State.Invulnerable" };
        return TagRegistry::requireNative( kName );
    }

    void AbilitySystemComponent::guardHealthBaseChange( const hashed_string& name, float32 oldBase, float32& inoutNewBase )
    {
        const bool bHealthGoesDown = name == _healthAttribute && inoutNewBase < oldBase;
        if ( bHealthGoesDown && isInvulnerable() )
        {
            inoutNewBase = oldBase;
            ++_blockedHealthDecreaseCount;
        }
    }

    Subscription AbilitySystemComponent::registerAttributeChanged( const hashed_string& name, const AttributeChangedDelegate& delegate )
    {
        if ( name.empty() )
            return _anyAttributeChangedMulticast.add( delegate );

        // 멀티캐스트는 힙에 두어 맵이 다시 해시해도 구독이 가리키는 주소가 그대로다.
        unique_ptr<MulticastDelegate<void( const AttributeChangeData& )>>& pMulticast = _mapAttributeChangedMulticast[name];
        if ( pMulticast == nullptr )
            pMulticast = make_unique<MulticastDelegate<void( const AttributeChangeData& )>>();
        return pMulticast->add( delegate );
    }

    // ------------------------------------------------------------------------------
    // 8) 내부: 어트리뷰트
    // ------------------------------------------------------------------------------
    void AbilitySystemComponent::computeAttribute( const hashed_string& name )
    {
        if ( _bRestoringState == SW_TRUE )
            return; // 상태 적용 끝에 모든 어트리뷰트를 한 번에 집계 · 클램프한다(`applySaveState`) — 하나씩 하면 체력이 옛 최대 체력으로 잘린다
        AttributeSet*  pAttributeSet = nullptr;
        AttributeData* pData         = findAttributeDataMutable( name, &pAttributeSet );
        if ( pData == nullptr )
            return;

        float32 newValue = computeAggregatedValue( name, pData->_baseValue );
        pAttributeSet->preAttributeChange( name, newValue );
        const float32 oldValue = pData->_currentValue;
        if ( oldValue == newValue )
            return;
        pData->_currentValue = newValue;
        notifyAttributeChanged( *pAttributeSet, name, oldValue, newValue );
    }

    float32 AbilitySystemComponent::computeAggregatedValue( const hashed_string& name, float32 baseValue ) const
    {
        AttributeAggregation aggregation;
        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            const bool bContributes = pActiveEffect->_bPendingRemove == SW_FALSE && pActiveEffect->_bInhibited == SW_FALSE;
            if ( bContributes == false )
                continue;
            const float32 stackScale = static_cast<float32>( pActiveEffect->_stackCount );
            for ( const EvaluatedModifier& modifier : pActiveEffect->_listEvaluatedModifier )
            {
                if ( modifier._attribute == name )
                    aggregation.accumulate( modifier, stackScale );
            }
        }

        return aggregation.evaluate( baseValue );
    }

    const AttributeData* AbilitySystemComponent::findAttributeData( const hashed_string& name ) const
    {
        const AttributeSet* pAttributeSet = findAttributeSetFor( name );
        return pAttributeSet != nullptr ? pAttributeSet->findAttribute( name ) : nullptr;
    }

    AttributeData* AbilitySystemComponent::findAttributeDataMutable( const hashed_string& name, AttributeSet** ppOutSet )
    {
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            AttributeData* pData = pAttributeSet->findAttributeMutable( name );
            if ( pData == nullptr )
                continue;
            if ( ppOutSet != nullptr )
                *ppOutSet = pAttributeSet.get();
            return pData;
        }
        return nullptr;
    }

    void AbilitySystemComponent::notifyAttributeChanged( AttributeSet& attributeSet, const hashed_string& name, float32 oldValue, float32 newValue )
    {
        attributeSet.postAttributeChange( name, oldValue, newValue );

        AttributeChangeData changeData;
        changeData._pAbilitySystem = this;
        changeData._attribute      = name;
        changeData._oldValue       = oldValue;
        changeData._newValue       = newValue;

        const auto mapIter = _mapAttributeChangedMulticast.find( name );
        if ( mapIter != _mapAttributeChangedMulticast.end() && mapIter->second != nullptr )
            mapIter->second->broadcast( changeData );
        _anyAttributeChangedMulticast.broadcast( changeData );

        const bool bHealth = name == _healthAttribute;
        if ( bHealth || name == _maxHealthAttribute )
            IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false );
        // 쓰러졌다 — 래그돌 · 절단에 치명 사건을 낸다(`CharacterRayHit::deliverFatalHit`). 맞힌 자리는 즉시 이펙트의 컨텍스트가 실은 것이고, 없으면(주기 피해 · 코드가 깎음) 바디 없는 신호다.
        // 이 길은 틱 안(주기 이펙트 · 자기 틱의 어빌리티)에서도 온다. 받는 쪽(절단)이 씬을 바꾸고 때린 쪽은 쓰기 가능한 포인터라, 사건은 const 매니저의
        // 명령 버퍼로 건다(틱 밖이면 바로, 틱 중이면 틱 뒤). 언리얼 Mass 의 `Defer()` 자리다.
        const bool               bDied    = bHealth && oldValue > 0.0f && newValue <= 0.0f;
        const GameObject&        owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( bDied && pManager != nullptr )
        {
            const bool bHasHit = _pExecutingContext != nullptr && _pExecutingContext->_bHasHit == SW_TRUE;
            // 맞음 정보 사본은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
            const shared_ptr<const HitInfo> pHit       = sw::make_shared<const HitInfo>( bHasHit ? _pExecutingContext->_hit : HitInfo{} );
            const GameObjectHandle          instigator = bHasHit ? _pExecutingContext->_instigator : GameObjectHandle{};
            const GameObjectHandle          target     = owner.getHandle();
            pManager->executeOrDeferPostTickOnScene( [pHit, instigator, target]( GameObjectManager& sceneManager )
            {
                const GameObject* const pTarget = sceneManager.resolveGameObject( target );
                if ( pTarget == nullptr )
                    return;
                HitInfo fatalHit      = *pHit;
                fatalHit._pInstigator = sceneManager.resolveGameObject( instigator );
                CharacterRayHit::deliverFatalHit( *pTarget, fatalHit );
            } );
        }
        else if ( bDied )
        {
            CharacterRayHit::deliverFatalHit( owner, HitInfo{} ); // 씬 없는 오브젝트 — 미룰 큐가 없다
        }
        const bool bDamageTaken = bHealth && newValue < oldValue && _bShowDamageNumbers && _bRestoringState == SW_FALSE; // 불러온 체력은 맞은 것이 아니다
        if ( bDamageTaken )
            spawnDamageNumber( oldValue - newValue );
    }

} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 맞음마다 쓰는 이름을 한 번에 intern 해 두는 표입니다(`hashed_string` 은 intern 표 번호라 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
        struct HitEffectNames
        {
            hashed_string _damage{ "Damage" };
            hashed_string _hitDamageID{ "HitDamage" };

            static const HitEffectNames& get()
            {
                static const HitEffectNames s_names{};
                return s_names;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // 4) 게임플레이 이펙트
    // ------------------------------------------------------------------------------
    AbilityEffectContext AbilitySystemComponent::makeEffectContext() const
    {
        AbilityEffectContext context;
        const GameObject&    owner = getOwner();
        context._instigator        = owner.getHandle();
        context._effectCauser      = owner.getHandle();
        return context;
    }

    void AbilitySystemComponent::receiveHit( const HitInfo& hit )
    {
        // 체력이 없는 주인은 맞아도 깎일 것이 없다(벽을 맞힌 것과 같다).
        if ( getHealthReading()._bHasHealth == SW_FALSE )
            return;
        const float32 damage = hit._damage * hit._damageMultiplier;
        if ( damage <= 0.0f )
            return;
        // 맞음마다 즉시 이펙트 정의를 만든다 — 상태 없는 값이라 카탈로그 없이 어느 주인에게나 같고, 맞음은 프레임마다 몇 번뿐이다. 이름은 한 번만 만든다.
        const HitEffectNames&       names      = HitEffectNames::get();
        shared_ptr<DamageExecution> pExecution = make_shared<DamageExecution>();
        pExecution->setParameters( names._damage, 0.0f, 0.0f );
        shared_ptr<AbilityEffectDef> pDef = make_shared<AbilityEffectDef>();
        pDef->_id                         = names._hitDamageID;
        pDef->_listExecution.push_back( std::move( pExecution ) );

        AbilityEffectSpec spec;
        spec._pDef                  = std::move( pDef );
        spec._context._instigator   = hit._pInstigator != nullptr ? hit._pInstigator->getHandle() : GameObjectHandle{};
        spec._context._effectCauser = spec._context._instigator;
        spec._context._sourceName   = hit._kind;
        spec.setSetByCallerMagnitude( names._damage, damage );
        spec.setHit( hit ); // 이 맞음으로 쓰러지면 치명 신호가 맞은 바디 · 방향을 쓴다(`notifyAttributeChanged`)
        (void)applyGameplayEffectSpecToTarget( spec, this );
    }

    AbilityEffectSpec AbilitySystemComponent::makeOutgoingSpec( const shared_ptr<const AbilityEffectDef>& pDef, int32 level ) const
    {
        AbilityEffectSpec spec;
        if ( pDef == nullptr )
            return spec;

        spec._pDef    = pDef;
        spec._level   = level;
        spec._context = makeEffectContext();
        // 쏜 쪽 어트리뷰트를 지금 저장해 둔다. 투사체가 나는 동안 쏜 쪽이 사라져도 공식은 이 값을 쓴다.
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                const AttributeData* pData = pAttributeSet->findAttribute( name );
                if ( pData != nullptr )
                    spec._mapSourceAttribute.try_emplace( name, pData->_currentValue );
            }
        }
        return spec;
    }

    AbilityEffectSpec AbilitySystemComponent::makeOutgoingSpecByID( const hashed_string& effectID, int32 level ) const
    {
        const AbilityCatalog* pCatalog = findCatalog();
        if ( pCatalog == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.MakeOutgoingSpecByIDNoAbilityCatalog", "makeOutgoingSpecByID '%#': no AbilityCatalog", effectID.c_str() );
            return AbilityEffectSpec{};
        }
        shared_ptr<const AbilityEffectDef> pDef = pCatalog->findEffect( effectID );
        if ( pDef == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.MakeOutgoingSpecByIDNoEffectCatalog", "makeOutgoingSpecByID: no effect '%#' in the catalog", effectID.c_str() );
            return AbilityEffectSpec{};
        }
        return makeOutgoingSpec( pDef, level );
    }

    ActiveEffectHandle AbilitySystemComponent::applyGameplayEffectSpecToSelf( const AbilityEffectSpec& spec )
    {
        if ( spec.isValid() == false )
            return ActiveEffectHandle{};
        const AbilityEffectLogKind rejection = findApplicationRejection( spec );
        if ( rejection != AbilityEffectLogKind::Applied )
        {
            recordEffectLog( spec, rejection );
            return ActiveEffectHandle{};
        }

        const ScopedListLock    lock{ *this };
        const AbilityEffectDef& def = *spec._pDef;
        if ( def._removeEffectsWithTags.getTagCount() > 0 )
            (void)removeActiveEffectsWithTags( def._removeEffectsWithTags ); // 지울 이펙트가 없어도 된다

        recordEffectLog( spec, AbilityEffectLogKind::Applied );
        if ( def._durationPolicy == EffectDurationPolicy::Instant )
        {
            executeSpec( spec, 1 );
            return ActiveEffectHandle{ _handleIDAllocator.allocate() };
        }
        return applyDurationSpec( spec );
    }

    ActiveEffectHandle AbilitySystemComponent::applyGameplayEffectSpecToTarget( const AbilityEffectSpec& spec, const AbilitySystemComponent* pTarget )
    {
        if ( pTarget == nullptr || spec.isValid() == false )
            return ActiveEffectHandle{};
        if ( pTarget->canMutateNow() )
            return const_cast<AbilitySystemComponent*>( pTarget )->applyGameplayEffectSpecToSelf( spec ); // 틱 밖이거나 대상이 지금 틱하는 자신이다 — 쓸 수 있는 때다

        // 다른 워커가 대상을 틱하고 있을 수 있으므로 틱 직후 게임 스레드에서 건다. 그 사이 대상이 사라질 수 있어서 핸들로 다시 찾는다.
        // 읽기 매니저의 명령 버퍼로 넘긴다 — 틱 중에 쓰기 매니저를 꺼내지 않는다(`GameObject::getMutableManager` 단언).
        const GameObjectManager* pManager = pTarget->findManager();
        if ( pManager == nullptr )
            return ActiveEffectHandle{};
        const TComponentHandle<AbilitySystemComponent> targetHandle{ pTarget };
        // 스펙 사본은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다(아래 대상 판도 같다).
        pManager->executeOrDeferPostTickOnScene( [targetHandle, pSpec = sw::make_shared<const AbilityEffectSpec>( spec )]( GameObjectManager& sceneManager )
        {
            AbilitySystemComponent* pResolved = sceneManager.resolveComponent( targetHandle );
            if ( pResolved != nullptr )
                (void)pResolved->applyGameplayEffectSpecToSelf( *pSpec ); // 미룬 적용은 핸들을 돌려줄 곳이 없다
        } );
        return ActiveEffectHandle{};
    }

    void AbilitySystemComponent::applyGameplayEffectSpecToTarget( const AbilityEffectSpec& spec, GameObjectHandle target )
    {
        const GameObjectManager* pManager      = findManager();
        const bool               bValidRequest = target.isValid() && spec.isValid();
        if ( pManager == nullptr || bValidRequest == false )
            return;
        pManager->executeOrDeferPostTickOnScene( [target, pSpec = sw::make_shared<const AbilityEffectSpec>( spec )]( GameObjectManager& sceneManager )
        {
            GameObject*             pTargetObject = sceneManager.resolveGameObject( target );
            AbilitySystemComponent* pResolved     = pTargetObject != nullptr ? pTargetObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pResolved != nullptr )
                (void)pResolved->applyGameplayEffectSpecToSelf( *pSpec );
            else
                SW_LOG_TRACE_ID( "AbilitySystemComponent.EffectTargetMissing", "effect target %# has no AbilitySystemComponent (gone or a plain object) - not applied", target.objectID() );
        } );
    }

    ActiveEffectHandle AbilitySystemComponent::applyGameplayEffectToSelf( const hashed_string& effectID, int32 level )
    {
        const AbilityEffectSpec spec = makeOutgoingSpecByID( effectID, level );
        if ( spec.isValid() == false )
            return ActiveEffectHandle{};
        return applyGameplayEffectSpecToSelf( spec );
    }

    ActiveEffectHandle AbilitySystemComponent::findActiveEffectByID( const hashed_string& effectID ) const
    {
        for ( const unique_ptr<ActiveGameplayEffect>& pActive : _activeEffects )
        {
            const bool bMatch = pActive != nullptr && pActive->_bPendingRemove == SW_FALSE && pActive->_spec.isValid() && pActive->_spec._pDef->_id == effectID;
            if ( bMatch )
                return pActive->_handle;
        }
        return ActiveEffectHandle{};
    }

    bool AbilitySystemComponent::removeActiveEffect( ActiveEffectHandle handle, int32 stacksToRemove )
    {
        const ScopedListLock  lock{ *this };
        ActiveGameplayEffect* pActiveEffect = findActiveEffectMutable( handle );
        if ( pActiveEffect == nullptr )
            return false;

        if ( stacksToRemove > 0 && pActiveEffect->_stackCount > stacksToRemove )
        {
            pActiveEffect->_stackCount -= stacksToRemove;
            computeModifiedAttributes( *pActiveEffect );
            return true;
        }
        removeActiveEffectInternal( *pActiveEffect, AbilityEffectLogKind::RemovedExplicitly );
        return true;
    }

    ActiveEffectHandle AbilitySystemComponent::findActiveEffectFromSource( const hashed_string& effectID, const hashed_string& sourceName ) const
    {
        // 목록은 적용 순서다(복원도 그 순서로 다시 건다). 뒤에서 찾아 같은 출처의 옛 이펙트보다 방금 발동이 건 것을 고른다.
        for ( size_t effectIndex = _activeEffects.size(); effectIndex > 0; --effectIndex )
        {
            const ActiveGameplayEffect& activeEffect = *_activeEffects[effectIndex - 1];
            const bool                  bSame        = activeEffect._bPendingRemove == SW_FALSE && activeEffect._spec._context._sourceName == sourceName && activeEffect._spec._pDef->_id == effectID;
            if ( bSame )
                return activeEffect._handle;
        }
        return ActiveEffectHandle{};
    }

    int32 AbilitySystemComponent::removeActiveEffectsFromSource( const hashed_string& sourceName )
    {
        if ( sourceName.empty() )
            return 0;
        return removeActiveEffectsIf( AbilityEffectLogKind::RemovedExplicitly, [&sourceName]( const ActiveGameplayEffect& activeEffect )
        { return activeEffect._spec._context._sourceName == sourceName; } );
    }

    int32 AbilitySystemComponent::removeActiveEffectsWithTags( const TagContainer& tags )
    {
        if ( tags.getTagCount() == 0 )
            return 0;
        return removeActiveEffectsIf( AbilityEffectLogKind::RemovedByTag, [&tags]( const ActiveGameplayEffect& activeEffect )
        { return activeEffect._spec._pDef->_assetTags.hasAnyTag( tags ) || activeEffect._grantedTags.hasAnyTag( tags ); } );
    }

    const ActiveGameplayEffect* AbilitySystemComponent::findActiveEffect( ActiveEffectHandle handle ) const
    {
        if ( handle.isValid() == false )
            return nullptr;
        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            if ( pActiveEffect->_handle == handle && pActiveEffect->_bPendingRemove == SW_FALSE )
                return pActiveEffect.get();
        }
        return nullptr;
    }

    uint32 AbilitySystemComponent::getActiveEffectCount() const
    {
        return static_cast<uint32>(
            ContainerUtil::countIf( _activeEffects, []( const unique_ptr<ActiveGameplayEffect>& pActiveEffect )
        { return pActiveEffect->_bPendingRemove == SW_FALSE; } ) );
    }

    float32 AbilitySystemComponent::getActiveEffectRemainingTime( ActiveEffectHandle handle ) const
    {
        const ActiveGameplayEffect* pActiveEffect = findActiveEffect( handle );
        if ( pActiveEffect == nullptr || pActiveEffect->_spec._pDef->_durationPolicy != EffectDurationPolicy::HasDuration )
            return 0.0f;
        return pActiveEffect->_remaining.getRemaining();
    }

    int32 AbilitySystemComponent::getActiveEffectStackCount( ActiveEffectHandle handle ) const
    {
        const ActiveGameplayEffect* pActiveEffect = findActiveEffect( handle );
        return pActiveEffect != nullptr ? pActiveEffect->_stackCount : 0;
    }

    float32 AbilitySystemComponent::findLongestRemainingTimeWithGrantedTags( const TagContainer& tags ) const
    {
        float32 longestTime = 0.0f;
        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            const bool bTimed = pActiveEffect->_bPendingRemove == SW_FALSE && pActiveEffect->_spec._pDef->_durationPolicy == EffectDurationPolicy::HasDuration;
            if ( bTimed && pActiveEffect->_grantedTags.hasAnyTag( tags ) )
                longestTime = MathUtil::max( longestTime, pActiveEffect->_remaining.getRemaining() );
        }
        return longestTime;
    }

    bool AbilitySystemComponent::canApplyAttributeModifiers( const AbilityEffectSpec& spec ) const
    {
        if ( spec.isValid() == false )
            return false;
        for ( const AbilityEffectModifier& modifier : spec._pDef->_listModifier )
        {
            if ( modifier._op != AttributeModOp::Add )
                continue;
            const optional<float32> current = getAttributeValue( modifier._attribute );
            if ( current.has_value() == false )
                return false;
            float32 magnitude = 0.0f;
            if ( computeModifierMagnitude( modifier, spec, magnitude ) == false )
                return false;
            // 같은 어트리뷰트의 변경은 합으로 본다. 하나씩 보면 각각 통과한 뒤 합쳐서 음수가 된다.
            float32 total = magnitude;
            for ( const AbilityEffectModifier& earlier : spec._pDef->_listModifier )
            {
                if ( &earlier == &modifier )
                    break;
                float32    earlierMagnitude = 0.0f;
                const bool bSameCost        = earlier._op == AttributeModOp::Add && earlier._attribute == modifier._attribute;
                if ( bSameCost && computeModifierMagnitude( earlier, spec, earlierMagnitude ) )
                    total += earlierMagnitude;
            }
            if ( *current + total < 0.0f )
                return false;
        }
        return true;
    }

    Subscription AbilitySystemComponent::registerEffectApplied( const EffectDelegate& delegate )
    {
        return _effectAppliedMulticast.add( delegate );
    }

    Subscription AbilitySystemComponent::registerEffectRemoved( const EffectDelegate& delegate )
    {
        return _effectRemovedMulticast.add( delegate );
    }

    // ------------------------------------------------------------------------------
    // 7) 내부: 이펙트
    // ------------------------------------------------------------------------------
    AbilityEffectLogKind AbilitySystemComponent::findApplicationRejection( const AbilityEffectSpec& spec ) const
    {
        const AbilityEffectDef& def = *spec._pDef;
        if ( _ownedTagCounts.hasAllMatchingTags( def._applicationRequiredTags ) == false )
            return AbilityEffectLogKind::RejectedMissingTag;
        if ( _ownedTagCounts.hasAnyMatchingTags( def._applicationBlockedTags ) )
            return AbilityEffectLogKind::RejectedBlockedTag;
        return AbilityEffectLogKind::Applied;
    }

    void AbilitySystemComponent::recordEffectLog( const AbilityEffectSpec& spec, AbilityEffectLogKind kind )
    {
        AbilityEffectLogEntry entry;
        entry._effectID   = spec._pDef != nullptr ? spec._pDef->_id : hashed_string{};
        entry._sourceName = spec._context._sourceName;
        entry._time       = _time;
        entry._kind       = kind;
        _listEffectLog.push( std::move( entry ) );
    }

    void AbilitySystemComponent::collectEffectLog( vector<AbilityEffectLogEntry>& outListEntry ) const
    {
        outListEntry.clear();
        for ( const AbilityEffectLogEntry& entry : _listEffectLog )
        {
            outListEntry.push_back( entry );
        }
    }

    bool AbilitySystemComponent::computeModifierMagnitude( const AbilityEffectModifier& modifier, const AbilityEffectSpec& spec, float32& outMagnitude ) const
    {
        switch ( modifier._magnitudeSource )
        {
            case EffectMagnitudeSource::ScalableFloat:
            {
                outMagnitude = modifier._scalableMagnitude.compute( spec._level );
                return true;
            }
            case EffectMagnitudeSource::AttributeBased:
            {
                float32 attributeValue = 0.0f;
                if ( modifier._bFromSource == SW_TRUE )
                {
                    if ( spec.findSourceAttribute( modifier._backingAttribute, attributeValue ) == false )
                        return false;
                }
                else
                {
                    const optional<float32> backing = getAttributeValue( modifier._backingAttribute );
                    if ( backing.has_value() == false )
                        return false;
                    attributeValue = *backing;
                }
                outMagnitude = ( attributeValue + modifier._preMultiplyAdditive ) * modifier._coefficient + modifier._postMultiplyAdditive;
                return true;
            }
            case EffectMagnitudeSource::SetByCaller:
            {
                const auto mapIter = spec._mapSetByCaller.find( modifier._setByCallerName );
                if ( mapIter == spec._mapSetByCaller.end() )
                {
                    // 0 으로 채우지 않는다 — Add 에서는 영향 없음이지만 Multiply · Override 의 0 은 어트리뷰트를 0 으로 만든다(이동 속도 · 최대 체력).
                    SW_LOG_ERROR_ID( "AbilitySystemComponent.EffectSetByCallerNotSet", "이펙트 '%#': SetByCaller '%#' 를 넣지 않았다 - 이 모디파이어는 빠진다", spec._pDef->_id.c_str(), modifier._setByCallerName.c_str() );
                    return false;
                }
                outMagnitude = mapIter->second;
                return true;
            }
        }
        return false;
    }

    void AbilitySystemComponent::evaluateDefModifiers( const AbilityEffectSpec& spec, vector<EvaluatedModifier>& outListModifier ) const
    {
        for ( const AbilityEffectModifier& modifier : spec._pDef->_listModifier )
        {
            EvaluatedModifier evaluated;
            evaluated._attribute = modifier._attribute;
            evaluated._op        = modifier._op;
            if ( computeModifierMagnitude( modifier, spec, evaluated._magnitude ) )
                outListModifier.push_back( evaluated );
        }
    }

    void AbilitySystemComponent::evaluateExecutionModifiers( const AbilityEffectSpec& spec, int32 stackCount, vector<EvaluatedModifier>& outListModifier ) const
    {
        evaluateDefModifiers( spec, outListModifier );
        AbilityEffectExecutionParams params;
        params._pSpec      = &spec;
        params._pTarget    = this;
        params._stackCount = stackCount;
        for ( const shared_ptr<const IGameplayEffectExecution>& pExecution : spec._pDef->_listExecution )
        {
            if ( pExecution != nullptr )
                pExecution->execute( params, outListModifier );
        }
    }

    void AbilitySystemComponent::executeSpec( const AbilityEffectSpec& spec, int32 stackCount )
    {
        // 지역으로 옮겨 쓰고 끝에 돌려놓는다: 훅 안에서 이펙트를 다시 걸면 멤버가 비어 있어 안쪽이 새 목록을 쓰므로 재진입에도 서로 덮지 않는다.
        vector<EvaluatedModifier> listModifier = std::move( _listModifierScratch );
        listModifier.clear();
        evaluateExecutionModifiers( spec, stackCount, listModifier );

        const float32 stackScale     = static_cast<float32>( MathUtil::max( 1, stackCount ) );
        float32       totalMagnitude = 0.0f;
        const uint32  blockedBefore  = _blockedHealthDecreaseCount;
        // 이 이펙트로 체력이 0 에 닿으면 맞힌 자리로 치명 신호를 낸다(`notifyAttributeChanged`). 이펙트 안에서 다른 이펙트를 걸면 그 컨텍스트로 바뀌었다가 돌아온다.
        const AbilityEffectContext* pOuterContext = _pExecutingContext;
        _pExecutingContext                        = &spec._context;
        for ( const EvaluatedModifier& modifier : listModifier )
        {
            applyModifierToBase( modifier, stackScale, spec );
            if ( modifier._op == AttributeModOp::Add )
                totalMagnitude += modifier._magnitude * stackScale;
        }
        _pExecutingContext   = pOuterContext;
        _listModifierScratch = std::move( listModifier );
        // 결정: 무적이 체력 내림을 막은 피격은 맞은 것이 아니므로 즉시 큐(피격 섬광 · 소리)를 내지 않는다 — 언리얼 Lyra 의 `Gameplay.DamageImmunity` 가 이펙트를 막아 큐도 안 나가는 것과 같은 결과다.
        if ( _blockedHealthDecreaseCount != blockedBefore )
            return;
        dispatchCues( spec, AbilityPresentationPhase::Executed, totalMagnitude );
    }

    void AbilitySystemComponent::applyModifierToBase( const EvaluatedModifier& modifier, float32 stackScale, const AbilityEffectSpec& spec )
    {
        AttributeSet*  pAttributeSet = nullptr;
        AttributeData* pData         = findAttributeDataMutable( modifier._attribute, &pAttributeSet );
        if ( pData == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilitySystemComponent.EffectModifiesWhichObject", "Effect '%#' modifies '%#' which this object does not have - skipped", spec._pDef->_id.c_str(), modifier._attribute.c_str() );
            return;
        }

        const float32 oldBase = pData->_baseValue;
        float32       newBase = modifier.applyToBase( oldBase, stackScale );
        if ( MathUtil::isFinite( newBase ) == false )
        {
            // NaN 은 어느 비교에도 거짓이라 클램프 훅 · 죽음 판정을 지나 체력에 남는다 — 쓰지 않는다.
            SW_LOG_ERROR_ID( "AbilitySystemComponent.EffectValueNotFinite", "이펙트 '%#' 가 '%#' 에 유한하지 않은 값(크기 %#)을 쓰려 했다 - 건너뛴다", spec._pDef->_id.c_str(), modifier._attribute.c_str(), modifier._magnitude );
            return;
        }
        pAttributeSet->preAttributeBaseChange( modifier._attribute, newBase );
        guardHealthBaseChange( modifier._attribute, oldBase, newBase );
        pData->_baseValue = newBase;
        computeAttribute( modifier._attribute );

        // 훅이 다른 어트리뷰트(체력)를 바꿔도 세트 목록은 건드리지 않으므로, 세트 포인터를 그대로 써도 된다.
        AttributeModCallbackData callbackData;
        callbackData._pSpec     = &spec;
        callbackData._pTarget   = this;
        callbackData._attribute = modifier._attribute;
        callbackData._magnitude = modifier._op == AttributeModOp::Add ? modifier._magnitude * stackScale : modifier._magnitude;
        callbackData._deltaBase = newBase - oldBase;
        callbackData._op        = modifier._op;
        pAttributeSet->postGameplayEffectExecute( callbackData );
    }

    ActiveEffectHandle AbilitySystemComponent::applyDurationSpec( const AbilityEffectSpec& spec )
    {
        const AbilityEffectDef& def = *spec._pDef;

        // 스택: 대상에 하나만 두고 스택 수를 올린다.
        if ( def._stackingPolicy == EffectStackingPolicy::AggregateByTarget )
        {
            ActiveGameplayEffect* pExisting = findStackableEffect( def );
            if ( pExisting != nullptr )
            {
                // 더 높은 레벨로 다시 걸면 걸린 것이 그 레벨이 된다(낮은 레벨은 내리지 않는다).
                if ( spec._level > pExisting->_spec._level )
                    (void)setActiveEffectLevel( pExisting->_handle, spec._level );
                if ( pExisting->_stackCount < def._stackLimit )
                {
                    ++pExisting->_stackCount;
                    computeModifiedAttributes( *pExisting );
                }
                if ( def._bRefreshDurationOnStack == SW_TRUE )
                {
                    pExisting->_duration = spec.computeDuration();
                    pExisting->_remaining.start( pExisting->_duration );
                }
                dispatchCues( pExisting->_spec, AbilityPresentationPhase::Added, static_cast<float32>( pExisting->_stackCount ) );
                _effectAppliedMulticast.broadcast( *pExisting );
                return pExisting->_handle;
            }
        }

        unique_ptr<ActiveGameplayEffect> pNewEffect = make_unique<ActiveGameplayEffect>();
        pNewEffect->_handle                         = ActiveEffectHandle{ _handleIDAllocator.allocate() };
        pNewEffect->_spec                           = spec;
        if ( spec._context._instigator != getOwner().getHandle() )
            pNewEffect->_spec._context._sourceAbility = hashed_string{}; // 남이 건 것의 레벨은 내 어빌리티를 따라가지 않는다
        pNewEffect->_duration = spec.computeDuration();
        pNewEffect->_remaining.start( pNewEffect->_duration );
        pNewEffect->_periodTimer = def._period.toSecondsFloat32(); // 남은 시간 누적기라 float 로 둔다
        pNewEffect->_startTime   = _time;
        pNewEffect->_stackCount  = 1;
        pNewEffect->assignGrantedTags();

        // 주기 이펙트의 모디파이어는 주기마다 base 에 쓴다(도트 대미지). 걸려 있는 동안 current 에는 반영하지 않는다(언리얼과 같음).
        if ( def.isPeriodic() == false )
            evaluateDefModifiers( spec, pNewEffect->_listEvaluatedModifier );

        // 걸린 동안의 태그 조건을 지금 못 맞추면 멈춘 채로 건다 — 태그가 생기면 `refreshOngoingTagRequirements` 가 붙인다.
        pNewEffect->_bInhibited = _ownedTagCounts.hasAllMatchingTags( def._ongoingRequiredTags ) ? SW_FALSE : SW_TRUE;

        ActiveGameplayEffect* pActiveEffect = pNewEffect.get();
        _activeEffects.add( std::move( pNewEffect ) );
        refreshTickEnabled();

        if ( pActiveEffect->_bInhibited == SW_FALSE )
            addActiveEffectGrants( *pActiveEffect );
        dispatchCues( pActiveEffect->_spec, AbilityPresentationPhase::Added, 1.0f );
        _effectAppliedMulticast.broadcast( *pActiveEffect );

        const bool bExecuteNow = def.isPeriodic() && def._bExecutePeriodicOnApplication == SW_TRUE && pActiveEffect->_bPendingRemove == SW_FALSE &&
                                 pActiveEffect->_bInhibited == SW_FALSE;
        if ( bExecuteNow )
            executeSpec( pActiveEffect->_spec, pActiveEffect->_stackCount );
        return pActiveEffect->_handle;
    }

    void AbilitySystemComponent::removeActiveEffectInternal( ActiveGameplayEffect& activeEffect, AbilityEffectLogKind cause )
    {
        if ( activeEffect._bPendingRemove == SW_TRUE )
            return;
        recordEffectLog( activeEffect._spec, cause );
        activeEffect._bPendingRemove = SW_TRUE;
        _bHasPendingRemoval          = SW_TRUE;

        // 멈춘 이펙트는 이미 뗐다.
        if ( activeEffect._bInhibited == SW_FALSE )
            removeActiveEffectGrants( activeEffect );
        dispatchCues( activeEffect._spec, AbilityPresentationPhase::Removed, 0.0f );
        refreshTickEnabled();
        _effectRemovedMulticast.broadcast( activeEffect );
    }

    void AbilitySystemComponent::addActiveEffectGrants( ActiveGameplayEffect& activeEffect )
    {
        _ownedTagCounts.updateCounts( activeEffect._grantedTags, TagCountContainer::kGrantDelta );
        for ( const hashed_string& abilityID : activeEffect._spec._pDef->_listGrantedAbility )
        {
            const AbilitySpecHandle handle = giveAbilityByID( abilityID, activeEffect._spec._level );
            if ( handle.isValid() )
                activeEffect._listGrantedAbilityHandle.push_back( handle );
        }
        computeModifiedAttributes( activeEffect );
    }

    void AbilitySystemComponent::removeActiveEffectGrants( ActiveGameplayEffect& activeEffect )
    {
        _ownedTagCounts.updateCounts( activeEffect._grantedTags, TagCountContainer::kRevokeDelta );
        for ( const AbilitySpecHandle& handle : activeEffect._listGrantedAbilityHandle )
        {
            (void)clearAbility( handle ); // 게임이 먼저 거뒀으면 없다 — 거둔 것이 뜻이다
        }
        activeEffect._listGrantedAbilityHandle.clear();
        computeModifiedAttributes( activeEffect );
    }

    void AbilitySystemComponent::computeModifiedAttributes( const ActiveGameplayEffect& activeEffect )
    {
        for ( const EvaluatedModifier& modifier : activeEffect._listEvaluatedModifier )
        {
            computeAttribute( modifier._attribute );
        }
    }

    ActiveGameplayEffect* AbilitySystemComponent::findActiveEffectMutable( ActiveEffectHandle handle )
    {
        return const_cast<ActiveGameplayEffect*>( findActiveEffect( handle ) );
    }

    ActiveGameplayEffect* AbilitySystemComponent::findStackableEffect( const AbilityEffectDef& def )
    {
        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            if ( pActiveEffect->_bPendingRemove == SW_TRUE )
                continue;
            // 같은 정의 객체이거나 같은 id 이면 같은 이펙트로 본다. 카탈로그를 다시 읽어 정의 객체가 바뀌어도 같은 이펙트로 쌓인다.
            const AbilityEffectDef& activeDef = *pActiveEffect->_spec._pDef;
            const bool              bSameDef  = &activeDef == &def || ( def._id.empty() == false && activeDef._id == def._id );
            if ( bSameDef )
                return pActiveEffect.get();
        }
        return nullptr;
    }

    void AbilitySystemComponent::updateActiveEffects( float32 deltaTime )
    {
        const size_t effectCount = _activeEffects.size();
        for ( size_t effectIndex = 0; effectIndex < effectCount && effectIndex < _activeEffects.size(); ++effectIndex )
        {
            // 원소가 `unique_ptr` 이고 잠금 중에는 지우지 않으므로, 콜백이 목록을 늘려도 이 포인터는 유효하다.
            ActiveGameplayEffect* pActiveEffect = _activeEffects[effectIndex].get();
            if ( pActiveEffect->_bPendingRemove == SW_TRUE )
                continue;

            const AbilityEffectDef& def       = *pActiveEffect->_spec._pDef;
            const bool              bPeriodic = def.isPeriodic();
            const bool              bTimed    = def._durationPolicy == EffectDurationPolicy::HasDuration;
            if ( bPeriodic == false && bTimed == false )
                continue;

            // 남은 시간을 다음 사건(주기 실행이나 만료)까지 잘라서 쓴다. 한 프레임이 주기 여러 개를 넘어도 순서대로 실행하고, 만료된 뒤의 주기는 실행하지 않는다.
            float32 timeLeft = deltaTime;
            while ( timeLeft > 0.0f && pActiveEffect->_bPendingRemove == SW_FALSE )
            {
                float32 step = timeLeft;
                if ( bPeriodic )
                    step = MathUtil::min( step, MathUtil::max( 0.0f, pActiveEffect->_periodTimer ) );
                if ( bTimed )
                    step = MathUtil::min( step, pActiveEffect->_remaining.getRemaining() );
                timeLeft -= step;

                if ( bPeriodic )
                {
                    pActiveEffect->_periodTimer -= step;
                    if ( pActiveEffect->_periodTimer <= MathUtil::kLooseEpsilon )
                    {
                        pActiveEffect->_periodTimer += def._period.toSecondsFloat32();
                        // 멈춘 이펙트는 주기를 세되 실행하지 않는다(언리얼 Inhibition 과 같다).
                        if ( pActiveEffect->_bInhibited == SW_FALSE )
                            executeSpec( pActiveEffect->_spec, pActiveEffect->_stackCount );
                    }
                }
                if ( bTimed && pActiveEffect->_bPendingRemove == SW_FALSE )
                {
                    (void)pActiveEffect->_remaining.update( GameSeconds{ step } );
                    if ( pActiveEffect->_remaining.getRemaining() > MathUtil::kLooseEpsilon ) // 다음 사건까지 잘라 흘리므로 float 오차로 남은 찌꺼기는 끝난 것으로 본다
                        continue;

                    const bool bRemoveSingleStack = def._stackExpirationPolicy == EffectStackExpirationPolicy::RemoveSingleStackAndRefreshDuration &&
                                                    pActiveEffect->_stackCount > 1 && pActiveEffect->_duration.toSecondsFloat32() > MathUtil::kLooseEpsilon;
                    if ( bRemoveSingleStack )
                    {
                        --pActiveEffect->_stackCount;
                        pActiveEffect->_remaining.start( pActiveEffect->_duration );
                        computeModifiedAttributes( *pActiveEffect );
                    }
                    else
                    {
                        removeActiveEffectInternal( *pActiveEffect, AbilityEffectLogKind::RemovedExpired );
                    }
                }
            }
        }
    }

    void AbilitySystemComponent::dispatchCues( const AbilityEffectSpec& spec, AbilityPresentationPhase phase, float32 magnitude )
    {
        const TagContainer& cueTags = spec._pDef->_cueTags;
        if ( cueTags.getTagCount() == 0 )
            return;

        const GameObject& owner = getOwner();
        for ( const TagID& cueTag : cueTags.getTags() )
        {
            AbilityPresentationEvent cueEvent;
            cueEvent._cueTag     = cueTag;
            cueEvent._target     = owner.getHandle();
            cueEvent._instigator = spec._context._instigator;
            cueEvent._magnitude  = magnitude;
            cueEvent._phase      = phase;
            _gameplayCueMulticast.broadcast( cueEvent );
            playCueDef( cueTag, phase );
        }
    }

    void AbilitySystemComponent::playCueDef( TagID cueTag, AbilityPresentationPhase phase ) const
    {
        // 연출은 클라이언트 전용 창구가 낸다 — 전용 서버는 창구가 없어 큐를 내기만 하고 그리지 · 소리 내지 않는다.
        IAbilityCueSink* const pCueSink = game::findSubsystem<IAbilityCueSink>();
        if ( pCueSink == nullptr )
            return;
        // 결정: 큐 태그 → 연출은 데이터(카탈로그의 `<AbilityPresentation>`)가 정한다. 큐를 내는 길은 이 함수 하나라 즉시 · 주기 · 걸림 · 해제가 모두 같은 표를 본다.
        const AbilityCatalog*         pCatalog = findCatalog();
        const AbilityPresentationDef* pCueDef  = pCatalog != nullptr ? pCatalog->findCue( cueTag ) : nullptr;
        const bool                    bShows   = pCueDef != nullptr && ( phase != AbilityPresentationPhase::Removed || pCueDef->_bOnRemoved == SW_TRUE );
        if ( bShows == false )
            return;
        const GameObject&        owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        // 자리는 지금 읽는다(자기 오브젝트라 이 워커가 읽어도 된다). 스폰 · 소리는 창구가 게임 스레드의 틱 뒤에 한다.
        const SceneComponent* pRoot    = owner.getPrimarySceneComponent();
        const float3          position = ( pRoot != nullptr ? pRoot->getWorldPosition() : float3{} ) + pCueDef->_offset;
        pCueSink->presentCue( *pManager, *pCueDef, position );
    }
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 어트리뷰트를 바꾸는 이펙트 · 어빌리티 세트를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 빠뜨린 게임만 불러오기로 회복된다). */
        const StatefulComponentRegistrar<AbilitySystemComponent> s_abilitySystemComponentStateRegistration{ "AbilitySystemComponent" };

        struct AbilityComponentSaveInternal
        {
            /** @brief 상태를 적용하기 전의 current 하나입니다 — 적용 뒤 바뀐 것만 알린다. */
            struct PreviousValue
            {
                AttributeSet* _pSet{ nullptr };
                hashed_string _attribute{};
                float32       _value{ 0.0f };
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    void AbilitySystemComponent::serializeState( StateIO& io )
    {
        AbilitySaveState state;
        if ( io.isWriting() && captureSaveState( state ) == false )
        {
            io.fail(); // 발동 바이트를 못 쓴 상태를 일부만 싣지 않는다
            return;
        }
        io.value( state );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        if ( applySaveState( state ) == false )
            io.fail();
    }

    bool AbilitySystemComponent::captureSaveState( AbilitySaveState& outState ) const
    {
        outState._time = _time;
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                const AttributeData* pData = pAttributeSet->findAttribute( name );
                if ( pData != nullptr )
                    outState._listBaseValue.push_back( SavedAttributeValue{ name, pData->_baseValue } );
            }
        }

        // 이펙트 밖 몫 — 가진 개수에서 다시 걸 때 붙는 몫을 뺀다.
        TagCountContainer looseTagCounts;
        for ( const TagID& tag : _ownedTagCounts.getTags().getTags() )
        {
            looseTagCounts.updateCount( tag, _ownedTagCounts.getCount( tag ) );
        }

        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            const ActiveGameplayEffect& activeEffect = *pActiveEffect;
            if ( activeEffect._bPendingRemove == SW_TRUE )
                continue;
            if ( activeEffect._bInhibited == SW_FALSE )
                looseTagCounts.updateCounts( activeEffect._grantedTags, TagCountContainer::kRevokeDelta ); // 다시 걸 때 붙는다
            const AbilityEffectSpec& spec = activeEffect._spec;
            if ( spec._context._bTransientOwner == SW_TRUE )
                continue;
            if ( spec._pDef->_id.empty() )
            {
                // 카탈로그 밖(코드)에서 만든 정의는 다른 실행에서 다시 찾을 길이 없다 — 이펙트는 카탈로그 id 로만 싣는다.
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectWithoutID", "Ability state of '%#': an active effect has no catalog id and is not saved", getOwnerName().c_str() );
                continue;
            }
            SavedAbilityEffect saved;
            saved._spec          = SavedAbilityEffectSpec::capture( spec );
            saved._stackCount    = activeEffect._stackCount;
            saved._duration      = activeEffect._duration;
            saved._remainingTime = activeEffect._remaining._remaining;
            saved._periodTimer   = activeEffect._periodTimer;
            saved._startTime     = activeEffect._startTime;
            saved._listModifier  = activeEffect._listEvaluatedModifier;
            saved._sourceAbility = spec._context._sourceAbility;
            outState._listEffect.push_back( std::move( saved ) );
        }

        // 실행 중 어빌리티는 진행과 함께 싣고, 그 발동이 붙인 태그는 이펙트 밖 몫에서 뺀다 — 다시 세운 발동이 붙인다.
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            if ( pSpec->_bPendingRemove == SW_TRUE || pSpec->_pAbility->isActive() == false )
                continue;
            Ability& ability = *pSpec->_pAbility;
            looseTagCounts.updateCounts( ability.getDef()._activationOwnedTags, TagCountContainer::kRevokeDelta );
            if ( ability.getDef()._id.empty() )
            {
                // 다시 세울 때 부여된 어빌리티를 id 로 찾는다 — 카탈로그 밖(코드)에서 id 없이 준 어빌리티는 싣지 못한다.
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAbilityWithoutID", "Ability state of '%#': a running ability has no id and is not saved", getOwnerName().c_str() );
                continue;
            }
            SavedActiveAbility saved;
            saved._abilityID     = ability.getDef()._id;
            saved._bInputPressed = ability.isInputPressed() ? SW_TRUE : SW_FALSE;
            if ( ability.captureActivation( saved._activationBytes ) == false )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.ActivationNotCaptured", "Ability state of '%#': the running ability '%#' could not write its activation, so the state is not saved", getOwnerName().c_str(), ability.getDef()._id.c_str() );
                return false;
            }
            outState._listActiveAbility.push_back( std::move( saved ) );
        }
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            const hashed_string& abilityID = pSpec->_pAbility->getDef()._id;
            const bool           bSaved    = pSpec->_bPendingRemove == SW_FALSE && abilityID.empty() == false && isEffectGrantedSpec( pSpec->_handle ) == false;
            if ( bSaved )
                outState._listAbility.push_back( SavedGrantedAbility{ abilityID, pSpec->_level, pSpec->_bLearned } );
        }
        for ( const TagID& tag : looseTagCounts.getTags().getTags() )
        {
            outState._listLooseTag.push_back( SavedAbilityTag{ tag, looseTagCounts.getCount( tag ) } );
        }
        return true;
    }

    bool AbilitySystemComponent::applySaveState( const AbilitySaveState& state )
    {
        const hashed_string ownerName = getOwnerName();

        // 1) 맞추기 — 아무것도 바꾸기 전에 끝낸다. 세이브의 값을 받을 자리가 없으면 조용히 건너뛰지 않고 통째로 거절한다.
        for ( const SavedAttributeValue& saved : state._listBaseValue )
        {
            if ( findAttributeSetFor( saved._attribute ) == nullptr )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAttributeMissing", "Ability state of '%#': the save has attribute '%#' but no attribute set here defines it - refused", ownerName.c_str(), saved._attribute.c_str() );
                return false;
            }
        }
        const AbilityCatalog* pCatalog = findCatalog();
        if ( state._listEffect.empty() == false && pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectsNoCatalog", "Ability state of '%#': the save has active effects but there is no AbilityCatalog - refused", ownerName.c_str() );
            return false;
        }
        vector<shared_ptr<const AbilityEffectDef>> listDef;
        listDef.reserve( state._listEffect.size() );
        for ( const SavedAbilityEffect& saved : state._listEffect )
        {
            shared_ptr<const AbilityEffectDef> pDef = pCatalog->findEffect( saved._spec._effectID );
            if ( pDef == nullptr || pDef->_durationPolicy == EffectDurationPolicy::Instant )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectUnknown", "Ability state of '%#': saved effect '%#' is not a duration or infinite effect in the catalog - refused", ownerName.c_str(), saved._spec._effectID.c_str() );
                return false;
            }
            // 주기 타이머는 갱신 루프가 다음 실행까지 자르는 값이다. 주기보다 크면 실행이 늦어지고, 음수면(칸 하한이 막는다) 한 틱에 주기를 끝없이 돈다.
            const float32 period        = pDef->_period.toSecondsFloat32();
            const bool    bPeriodBroken = pDef->isPeriodic() && saved._periodTimer > period + MathUtil::kLooseEpsilon;
            if ( bPeriodBroken || saved._remainingTime > saved._duration.toSecondsFloat32() + MathUtil::kLooseEpsilon )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectTimerOutOfRange", "Ability state of '%#': saved effect '%#' has period timer %# (period %#) or remaining %# (duration %#) out of range - refused",
                                 ownerName.c_str(), saved._spec._effectID.c_str(), saved._periodTimer, period, saved._remainingTime, saved._duration.toSecondsFloat32() );
                return false;
            }
            // 스택 수는 모디파이어 · 주기 실행에 곱해진다. 쌓지 않는 이펙트는 1, 쌓는 이펙트는 상한까지이고 대상에 하나뿐이다(다시 걸 때 앞의 것만 찾는다).
            const bool  bAggregate   = pDef->_stackingPolicy == EffectStackingPolicy::AggregateByTarget;
            const int32 maxStack     = bAggregate ? pDef->_stackLimit : 1;
            const bool  bSecondStack = bAggregate && VectorUtil::contains( listDef, pDef );
            if ( saved._stackCount > maxStack || bSecondStack )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectStackOutOfRange", "'%#' 의 어빌리티 상태: 이펙트 '%#' 의 스택 %# 가 상한 %# 를 넘거나 쌓는 이펙트가 둘 실렸다 - 거절한다", ownerName.c_str(), saved._spec._effectID.c_str(),
                                 saved._stackCount, maxStack );
                return false;
            }
            listDef.push_back( std::move( pDef ) );
        }
        // 배운 어빌리티 가운데 여기 없는 것은 바꾸기 전에 만들어 둔다.
        vector<unique_ptr<Ability>>        listLearnedAbility;
        vector<const SavedGrantedAbility*> listLearnedSaved;
        for ( const SavedGrantedAbility& saved : state._listAbility )
        {
            if ( saved._bLearned == SW_FALSE || findOwnSpec( saved._abilityID ) != nullptr )
                continue;
            const AbilityClassRegistry* const pClasses = findClassRegistry();
            unique_ptr<Ability>               pAbility = pCatalog != nullptr && pClasses != nullptr ? pClasses->createAbility( *pCatalog, saved._abilityID ) : nullptr;
            if ( pAbility == nullptr )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedLearnedAbilityUnknown", "Ability state of '%#': learned ability '%#' cannot be created - refused", ownerName.c_str(), saved._abilityID.c_str() );
                return false;
            }
            listLearnedAbility.push_back( std::move( pAbility ) );
            listLearnedSaved.push_back( &saved );
        }
        for ( const SavedActiveAbility& saved : state._listActiveAbility )
        {
            bool bGranted = findOwnSpec( saved._abilityID ) != nullptr;
            for ( const SavedGrantedAbility* const pLearned : listLearnedSaved )
            {
                bGranted = bGranted || pLearned->_abilityID == saved._abilityID;
            }
            for ( const shared_ptr<const AbilityEffectDef>& pDef : listDef )
            {
                bGranted = bGranted || VectorUtil::contains( pDef->_listGrantedAbility, saved._abilityID );
            }
            if ( bGranted == false )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAbilityNotGranted", "Ability state of '%#': running ability '%#' is not granted here - refused", ownerName.c_str(), saved._abilityID.c_str() );
                return false;
            }
        }
        // 태그는 상태 읽기가 이미 표와 대조했다(`StateIO::declaredName` — 표에 없는 이름은 상태째 거절).
        const vector<SavedAbilityTag>& listTarget = state._listLooseTag;

        // 2) 쓰기 — 실행 중 어빌리티를 끝내고(그 태그가 빠진다), 지금 이펙트를 뗀 뒤 태그 · base · 이펙트를 훅 없이 쓴다.
        cancelAllAbilities();
        vector<AbilityComponentSaveInternal::PreviousValue> listPrevious;
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                const AttributeData* pData = pAttributeSet->findAttribute( name );
                if ( pData != nullptr )
                    listPrevious.push_back( AbilityComponentSaveInternal::PreviousValue{ pAttributeSet.get(), name, pData->_currentValue } );
            }
        }

        _bRestoringState = SW_TRUE;
        {
            const ScopedListLock lock{ *this };
            // 해제 큐 · 알림을 낸다 — 버프 아이콘 · 걸린 동안의 연출이 지금 상태를 따라가야 한다.
            (void)removeActiveEffectsIf( AbilityEffectLogKind::RemovedExplicitly, []( const ActiveGameplayEffect& )
            { return true; } );

            // 배운 어빌리티를 세이브에 맞춘다: 없는 것은 거두고, 모자란 것은 주고, 레벨은 세이브의 것으로 둔다(이펙트를 걷은 뒤라 남은 스펙은 모두 자기 것이다).
            const size_t specCount = _abilitySpecs.size();
            for ( size_t specIndex = 0; specIndex < specCount && specIndex < _abilitySpecs.size(); ++specIndex )
            {
                const AbilitySpec&               spec   = *_abilitySpecs[specIndex];
                const SavedGrantedAbility* const pSaved = VectorUtil::findBy<&SavedGrantedAbility::_abilityID>( state._listAbility, spec._pAbility->getDef()._id );
                const bool                       bKept  = pSaved != nullptr && pSaved->_bLearned == SW_TRUE;
                const bool                       bHeld  = spec._bPendingRemove == SW_FALSE && spec._bLearned == SW_TRUE;
                if ( bHeld && bKept == false )
                    (void)clearAbility( spec._handle );
            }
            for ( size_t learnedIndex = 0; learnedIndex < listLearnedAbility.size(); ++learnedIndex )
            {
                const AbilitySpecHandle handle = giveAbility( std::move( listLearnedAbility[learnedIndex] ), listLearnedSaved[learnedIndex]->_level );
                if ( AbilitySpec* const pSpec = findAbilitySpecMutable( handle ) )
                    pSpec->_bLearned = SW_TRUE;
            }
            for ( const SavedGrantedAbility& saved : state._listAbility )
            {
                if ( const AbilitySpec* const pSpec = findOwnSpec( saved._abilityID ) )
                    (void)setAbilityLevel( pSpec->_handle, saved._level );
            }

            // 이제 가진 태그는 이펙트 밖 몫뿐이다 — 세이브의 개수로 맞춘다(세트의 태그도 세이브에 들어 있어 두 번 붙지 않는다).
            _ownedTagCounts.removeIf( [&listTarget]( TagID tag )
            { return VectorUtil::containsBy<&SavedAbilityTag::_tag>( listTarget, tag ) == false; } );
            for ( const SavedAbilityTag& target : listTarget )
            {
                const int32 delta = target._count - _ownedTagCounts.getCount( target._tag );
                if ( delta != 0 )
                    _ownedTagCounts.updateCount( target._tag, delta );
            }

            for ( const SavedAttributeValue& saved : state._listBaseValue )
            {
                findAttributeDataMutable( saved._attribute, nullptr )->_baseValue = saved._value; // 1) 에서 있음을 봤다
            }
            _time = state._time;

            for ( size_t savedIndex = 0; savedIndex < state._listEffect.size(); ++savedIndex )
            {
                const SavedAbilityEffect&        saved      = state._listEffect[savedIndex];
                const AbilityEffectDef&          def        = *listDef[savedIndex];
                unique_ptr<ActiveGameplayEffect> pNewEffect = make_unique<ActiveGameplayEffect>();
                pNewEffect->_handle                         = ActiveEffectHandle{ _handleIDAllocator.allocate() };
                pNewEffect->_spec                           = saved._spec.makeSpec( listDef[savedIndex] );
                pNewEffect->_spec._context._sourceAbility   = saved._sourceAbility;
                pNewEffect->assignGrantedTags();
                pNewEffect->_listEvaluatedModifier.insert( pNewEffect->_listEvaluatedModifier.end(), saved._listModifier.begin(), saved._listModifier.end() );
                pNewEffect->_duration             = saved._duration;
                pNewEffect->_remaining._remaining = saved._remainingTime; // 초를 Duration 으로 돌리면 ns 반올림이 생겨 저장 → 읽기 → 저장 바이트가 달라진다(상태 코덱과 같이 칸을 그대로 옮긴다)
                pNewEffect->_periodTimer          = saved._periodTimer;
                pNewEffect->_startTime            = saved._startTime;
                pNewEffect->_stackCount           = saved._stackCount;
                // 걸린 동안의 조건이 있는 이펙트는 멈춘 채 넣고 아래 `refreshOngoingTagRequirements` 가 모든 태그가 선 뒤에 붙인다.
                pNewEffect->_bInhibited = def._ongoingRequiredTags.getTagCount() > 0 ? SW_TRUE : SW_FALSE;

                ActiveGameplayEffect* pActiveEffect = pNewEffect.get();
                _activeEffects.add( std::move( pNewEffect ) );
                refreshTickEnabled();
                if ( pActiveEffect->_bInhibited == SW_FALSE )
                    addActiveEffectGrants( *pActiveEffect );
                dispatchCues( pActiveEffect->_spec, AbilityPresentationPhase::Added, static_cast<float32>( pActiveEffect->_stackCount ) );
                _effectAppliedMulticast.broadcast( *pActiveEffect );
            }
            refreshOngoingTagRequirements();

            // 실행 중이던 어빌리티를 같은 단계로 다시 세운다. 이펙트 · 태그가 다 선 뒤라 발동이 보는 상태가 기록과 같다.
            for ( const SavedActiveAbility& saved : state._listActiveAbility )
            {
                Ability* pAbility = findAbility( findAbilitySpecHandle( saved._abilityID ) ); // 1) 에서 있음을 봤다
                // 바꾸기를 시작한 뒤라 통째로 거절하지 못한다. 못 이은 어빌리티만 끝낸 채 두고 알린다(다음 틱이 기록과 갈릴 수 있다).
                const bool bResumed = pAbility->resumeActivation( saved._bInputPressed == SW_TRUE, saved._activationBytes );
                if ( bResumed == false )
                    SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAbilityNotResumed", "Ability state of '%#': running ability '%#' did not resume at its saved stage - ended", ownerName.c_str(), saved._abilityID.c_str() );
            }
        }

        // 3) 한 번에 집계 · 클램프 — 먼저 모든 current 를 훅 없이 세운 뒤(체력 클램프가 읽는 최대 체력이 버프 · 레벨 업을 반영한다) base 와 current 를 훅으로 자른다.
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                AttributeData* pData = pAttributeSet->findAttributeMutable( name );
                pData->_currentValue = computeAggregatedValue( name, pData->_baseValue );
            }
        }
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                AttributeData* pData   = pAttributeSet->findAttributeMutable( name );
                float32        newBase = pData->_baseValue;
                pAttributeSet->preAttributeBaseChange( name, newBase );
                pData->_baseValue = newBase;
                float32 newValue  = computeAggregatedValue( name, newBase );
                pAttributeSet->preAttributeChange( name, newValue );
                pData->_currentValue = newValue;
            }
        }
        // 알림은 값이 다 선 뒤에 낸다. 훅이 다시 쓰는 값(최대 체력이 줄어 체력을 다시 씀)은 이미 맞아 집계를 미뤄도 잃는 것이 없다.
        for ( const AbilityComponentSaveInternal::PreviousValue& previous : listPrevious )
        {
            const AttributeData* pData = previous._pSet->findAttribute( previous._attribute );
            if ( pData->_currentValue != previous._value )
                notifyAttributeChanged( *previous._pSet, previous._attribute, previous._value, pData->_currentValue );
        }
        _bRestoringState = SW_FALSE;

        refreshOngoingTagRequirements();
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
        return true;
    }
} // namespace sw
