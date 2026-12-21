#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Presentation/IDamageNumberSink.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/TypeInfo.h"

/**
 * @file AbilitySystemComponent.cpp
 * @brief 어빌리티 컴포넌트의 수명 · 시간 진행 · 태그 차단 · 모듈 언로드를 구현합니다.
 * @details 책임마다 파일이 나뉜다(언리얼 GAS 가 `FGameplayAbilitySpecContainer` · `FActiveGameplayEffectsContainer` · `UAttributeSet` 을 가르는 나눔).
 *          어빌리티 스펙 컨테이너는 `AbilitySystemComponentAbilities.cpp`, 어트리뷰트는 `AbilitySystemComponentAttributes.cpp`, 게임플레이 이펙트는 `AbilitySystemComponentEffects.cpp`,
 *          상태 저장 · 복원은 `AbilitySystemComponentSave.cpp` 다.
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

    AbilitySystemComponent::AbilitySystemComponent()
        : _listAttributeSet{}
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
        IHealthSource::notifyHealthChanged( _healthSourcePort, getOwner(), true );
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
        _time = 0.0f;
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
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || pManager->isStructuralMutationFrozen() == false )
            return true;
        return StructuralChangeBuffer::getTickingObject() == pOwner;
    }

    void AbilitySystemComponent::spawnDamageNumber( float32 amount )
    {
        GameObject*              pOwner   = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;

        // 위치는 지금 읽는다. 자기 오브젝트이므로 이 워커가 읽어도 된다. 숫자는 창구(`IDamageNumberSink`)가 낸다 — 틱 중이면 틱 직후에 만들고, 전용 서버는 창구가 없다.
        const SceneComponent* pRoot         = pOwner->getPrimarySceneComponent();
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
        VectorUtil::removeIf( _listAttributeSet, [&isOfModule]( const auto& pSet )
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

    void AbilitySystemComponent::HitReceiverPort::receiveHit( const HitInfo& hit )
    {
        getPortOwner<AbilitySystemComponent>( *this, offsetof( AbilitySystemComponent, _hitReceiverPort ) ).receiveHit( hit );
    }

    HealthReading AbilitySystemComponent::HealthSourcePort::getHealthReading() const
    {
        return getPortOwner<const AbilitySystemComponent>( *this, offsetof( AbilitySystemComponent, _healthSourcePort ) ).getHealthReading();
    }

    MovementConstraint AbilitySystemComponent::MovementConstraintPort::readMovementConstraint() const
    {
        const AbilitySystemComponent& owner = getPortOwner<const AbilitySystemComponent>( *this, offsetof( AbilitySystemComponent, _movementConstraintPort ) );
        const TagCountContainer&      tags  = owner.getOwnedTagCounts();
        MovementConstraint            constraint;
        constraint._bMoveBlocked      = tags.hasMatchingTag( MovementConstraint::getMoveBlockedTag() ) ? SW_TRUE : SW_FALSE;
        constraint._bJumpBlocked      = ( constraint._bMoveBlocked == SW_TRUE || tags.hasMatchingTag( MovementConstraint::getJumpBlockedTag() ) ) ? SW_TRUE : SW_FALSE;
        const optional<float32> scale = owner.getAttributeValue( MovementConstraint::getSpeedScaleAttribute() );
        if ( scale.has_value() )
            constraint._speedScale = MathUtil::max( *scale, 0.0f );
        return constraint;
    }
} // namespace sw
