#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Event/GameEventUtil.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/DamageAppliedEvent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

namespace sw
{
    namespace
    {
        struct CombatAttributeSetInternal
        {
            /** @brief 이 세트가 등록한 어트리뷰트입니다. 세트가 늘 가지는 이름만 부르므로 없을 수 없다(없으면 단언). */
            static const AttributeData& requireOwnAttribute( const AttributeSet& set, const hashed_string& name )
            {
                return ::sw::internal::requireNonNull( set.findAttribute( name ), SW_FUNCTION_SIGNATURE );
            }
        };

        /** @brief 어트리뷰트 이름 전부를 한 번에 intern 해 두는 표입니다(초기화 가드는 `get` 하나). */
        struct CombatAttributeNames
        {
            hashed_string _setClassName{ "Combat" };
            hashed_string _health{ "Health" };
            hashed_string _maxHealth{ "MaxHealth" };
            hashed_string _mana{ "Mana" };
            hashed_string _maxMana{ "MaxMana" };
            hashed_string _attackPower{ "AttackPower" };
            hashed_string _armor{ "Armor" };
            hashed_string _moveSpeed{ "MoveSpeed" };
            hashed_string _incomingDamage{ "IncomingDamage" };
            hashed_string _incomingHealing{ "IncomingHealing" };

            static const CombatAttributeNames& get()
            {
                static const CombatAttributeNames s_names{};
                return s_names;
            }
        };
    } // namespace

    const hashed_string& CombatAttributes::attributeSetClassName()
    {
        return CombatAttributeNames::get()._setClassName;
    }
    const hashed_string& CombatAttributes::health()
    {
        return CombatAttributeNames::get()._health;
    }
    const hashed_string& CombatAttributes::maxHealth()
    {
        return CombatAttributeNames::get()._maxHealth;
    }
    const hashed_string& CombatAttributes::mana()
    {
        return CombatAttributeNames::get()._mana;
    }
    const hashed_string& CombatAttributes::maxMana()
    {
        return CombatAttributeNames::get()._maxMana;
    }
    const hashed_string& CombatAttributes::attackPower()
    {
        return CombatAttributeNames::get()._attackPower;
    }
    const hashed_string& CombatAttributes::armor()
    {
        return CombatAttributeNames::get()._armor;
    }
    const hashed_string& CombatAttributes::moveSpeed()
    {
        return CombatAttributeNames::get()._moveSpeed;
    }
    const hashed_string& CombatAttributes::incomingDamage()
    {
        return CombatAttributeNames::get()._incomingDamage;
    }
    const hashed_string& CombatAttributes::incomingHealing()
    {
        return CombatAttributeNames::get()._incomingHealing;
    }

    CombatAttributeSet::CombatAttributeSet()
        : _bApplyingDamage{ 0 }
    {
        requireAttribute( CombatAttributes::health() );
        requireAttribute( CombatAttributes::maxHealth() );
        requireAttribute( CombatAttributes::mana() );
        requireAttribute( CombatAttributes::maxMana() );
        requireAttribute( CombatAttributes::attackPower() );
        requireAttribute( CombatAttributes::armor() );
        requireAttribute( CombatAttributes::moveSpeed() );
        defineAttribute( CombatAttributes::incomingDamage(), 0.0f );
        defineAttribute( CombatAttributes::incomingHealing(), 0.0f );
    }

    TagID CombatAttributeSet::getDeathEventTag()
    {
        static constexpr HashedNameLiteral kName{ "Event.Death" };
        return TagRegistry::requireNative( kName );
    }

    TagID CombatAttributeSet::getHitEventTag()
    {
        static constexpr HashedNameLiteral kName{ "Event.Hit" };
        return TagRegistry::requireNative( kName );
    }

    void CombatAttributeSet::preAttributeChange( const hashed_string& name, float32& inoutNewValue )
    {
        AttributeSet::preAttributeChange( name, inoutNewValue );
        clampCombatValue( name, inoutNewValue );
    }

    void CombatAttributeSet::preAttributeBaseChange( const hashed_string& name, float32& inoutNewBase )
    {
        AttributeSet::preAttributeBaseChange( name, inoutNewBase );
        clampCombatValue( name, inoutNewBase );
    }

    void CombatAttributeSet::postAttributeChange( const hashed_string& name, float32 oldValue, float32 newValue )
    {
        AttributeSet::postAttributeChange( name, oldValue, newValue );

        // 쓰러짐은 체력의 전이 한 곳에서 낸다 — 어느 길로 0 이 되든 래그돌 신호(`AbilitySystemComponent`)와 사망 처리가 함께 난다.
        const bool bOutOfHealth = name == CombatAttributes::health() && oldValue > 0.0f && newValue <= 0.0f && _bApplyingDamage == 0;
        if ( bOutOfHealth && getOwningAbilitySystem() != nullptr )
            handleOutOfHealth( getOwningAbilitySystem()->getExecutingInstigator() );

        // 최대치가 줄면(버프가 해제되면) 현재치도 따라서 줄인다. 최대치가 늘 때는 그대로 둔다. 최대 체력 버프로 체력이 차오르지 않는다(언리얼 Lyra 와 같음).
        AbilitySystemComponent* pAbilitySystem = getOwningAbilitySystem();
        if ( pAbilitySystem == nullptr || newValue >= oldValue )
            return;

        hashed_string currentName{};
        if ( name == CombatAttributes::maxHealth() )
            currentName = CombatAttributes::health();
        else if ( name == CombatAttributes::maxMana() )
            currentName = CombatAttributes::mana();
        if ( currentName.empty() )
            return;

        // base 를 그대로 다시 쓴다 - 훅이 새 최대치로 자르고 current 도 다시 집계한다. base 가 최대치 안이어도 지속 이펙트로 오른 current 는 넘어 있을 수 있어 조건을 두지 않는다.
        (void)pAbilitySystem->setAttributeBaseValue( currentName, CombatAttributeSetInternal::requireOwnAttribute( *this, currentName )._baseValue ); // 이 세트가 가진 어트리뷰트이므로 실패하지 않는다
    }

    void CombatAttributeSet::postGameplayEffectExecute( const AttributeModCallbackData& data )
    {
        AttributeSet::postGameplayEffectExecute( data );

        if ( data._attribute == CombatAttributes::incomingDamage() )
            applyIncomingDamage( data );
        else if ( data._attribute == CombatAttributes::incomingHealing() )
            applyIncomingHealing( data );
    }

    void CombatAttributeSet::postFatalDamage()
    {
        AttributeSet::postFatalDamage();
        handleOutOfHealth( GameObjectHandle{} ); // 체력이 이미 0 이어서 전이가 없던 즉사도 쓰러뜨린다(두 번째 부름은 태그가 막는다)
    }

    void CombatAttributeSet::clampCombatValue( const hashed_string& name, float32& inoutValue ) const
    {
        const AbilitySystemComponent* pAbilitySystem = getOwningAbilitySystem();
        if ( name == CombatAttributes::health() )
        {
            const float32 maxValue = pAbilitySystem != nullptr ? CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::maxHealth() )._currentValue : inoutValue;
            inoutValue             = MathUtil::clamp( inoutValue, 0.0f, MathUtil::max( 0.0f, maxValue ) );
        }
        else if ( name == CombatAttributes::mana() )
        {
            const float32 maxValue = pAbilitySystem != nullptr ? CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::maxMana() )._currentValue : inoutValue;
            inoutValue             = MathUtil::clamp( inoutValue, 0.0f, MathUtil::max( 0.0f, maxValue ) );
        }
        else
        {
            const bool bNonNegative = name == CombatAttributes::maxHealth() || name == CombatAttributes::maxMana() || name == CombatAttributes::moveSpeed();
            if ( bNonNegative )
                inoutValue = MathUtil::max( 0.0f, inoutValue );
        }
    }

    void CombatAttributeSet::applyIncomingDamage( const AttributeModCallbackData& data )
    {
        AbilitySystemComponent* pAbilitySystem = getOwningAbilitySystem();
        if ( pAbilitySystem == nullptr )
            return;

        // 메타 어트리뷰트는 받자마자 비운다. 다음 피해가 이 값 위에 쌓이지 않게 하기 위해서다.
        const float32 damage = CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::incomingDamage() )._baseValue;
        (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::incomingDamage(), 0.0f );
        if ( damage <= 0.0f || pAbilitySystem->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ) )
            return;

        const float32 oldHealth = CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::health() )._baseValue;
        _bApplyingDamage        = 1;
        (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::health(), oldHealth - damage );
        _bApplyingDamage        = 0;
        const float32 newHealth = CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::health() )._baseValue;

        GameObject* pOwner = pAbilitySystem->getOwner();
        if ( oldHealth > newHealth )
        {
            AbilityEventData hitEvent;
            hitEvent._eventTag   = getHitEventTag();
            hitEvent._instigator = data._pSpec != nullptr ? data._pSpec->_context._instigator : GameObjectHandle{};
            hitEvent._target     = pOwner != nullptr ? pOwner->getHandle() : GameObjectHandle{};
            hitEvent._magnitude  = oldHealth - newHealth;
            (void)pAbilitySystem->handleGameplayEvent( hitEvent._eventTag, hitEvent ); // 피격 반응이 없어도 된다
            // "game" 채널의 피해 알림(언리얼 `OnTakeAnyDamage`) — 피해가 체력에 닿는 곳이 여기 하나다(무기 · 근접 · 장치 · 어빌리티).
            DamageAppliedEvent applied;
            applied._instigator  = hitEvent._instigator;
            applied._target      = hitEvent._target;
            applied._amount      = MathUtil::roundToIntClamped<int32>( damage ); // 피해는 데이터 크기 × 레벨 × 스택이라 int32 를 넘을 수 있다
            applied._remainingHP = MathUtil::roundToIntClamped<int32>( newHealth );
            applied._bKilled     = newHealth <= 0.0f ? SW_TRUE : SW_FALSE;
            GameEventUtil::send( applied );
        }

        if ( newHealth <= 0.0f )
            handleOutOfHealth( data._pSpec != nullptr ? data._pSpec->_context._instigator : GameObjectHandle{} );
    }

    void CombatAttributeSet::applyIncomingHealing( const AttributeModCallbackData& data )
    {
        (void)data;
        AbilitySystemComponent* pAbilitySystem = getOwningAbilitySystem();
        if ( pAbilitySystem == nullptr )
            return;

        const float32 healing = CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::incomingHealing() )._baseValue;
        (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::incomingHealing(), 0.0f );
        if ( healing <= 0.0f || pAbilitySystem->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ) )
            return;

        const float32 health = CombatAttributeSetInternal::requireOwnAttribute( *this, CombatAttributes::health() )._baseValue;
        (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::health(), health + healing ); // 최대치는 훅이 자른다
    }

    void CombatAttributeSet::handleOutOfHealth( GameObjectHandle instigator )
    {
        AbilitySystemComponent* pAbilitySystem = getOwningAbilitySystem();
        if ( pAbilitySystem == nullptr || pAbilitySystem->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ) )
            return;

        // 순서는 다음과 같다. 태그를 먼저 붙이고(이후 발동과 피해가 막힌다), 어빌리티를 취소하고, 컴포넌트 안의 반응(이벤트)을 처리한 뒤, 바깥(채널)에 알린다.
        pAbilitySystem->getOwnedTagCounts().updateCount( TargetFilter::getDeadTag(), 1 );
        pAbilitySystem->cancelAllAbilities();

        GameObject*      pOwner = pAbilitySystem->getOwner();
        GameObjectHandle target = pOwner != nullptr ? pOwner->getHandle() : GameObjectHandle{};

        AbilityEventData deathEvent;
        deathEvent._eventTag   = getDeathEventTag();
        deathEvent._instigator = instigator;
        deathEvent._target     = target;
        (void)pAbilitySystem->handleGameplayEvent( deathEvent._eventTag, deathEvent ); // 죽음 반응 어빌리티가 없어도 된다

        AbilityOwnerDiedEvent diedEvent;
        diedEvent._target     = target;
        diedEvent._instigator = instigator;
        GameEventUtil::send( diedEvent );
    }
} // namespace sw
