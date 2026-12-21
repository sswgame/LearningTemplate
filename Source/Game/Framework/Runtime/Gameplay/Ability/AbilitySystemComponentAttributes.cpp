#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Presentation/IDamageNumberSink.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

/**
 * @file AbilitySystemComponentAttributes.cpp
 * @brief 어트리뷰트 세트 · 값 · 다시 계산 · 변경 알림을 구현합니다.
 * @details 파일 나눔은 `AbilitySystemComponent.cpp` 머리말을 본다.
 */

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
        IHealthSource::notifyHealthChanged( _healthSourcePort, getOwner(), true );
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
            IHealthSource::notifyHealthChanged( _healthSourcePort, getOwner(), false );
        // 쓰러졌다 — 래그돌 · 절단에 치명 사건을 낸다(`CharacterRayHit::deliverFatalHit`). 맞힌 자리는 즉시 이펙트의 컨텍스트가 실은 것이고, 없으면(주기 피해 · 코드가 깎음) 바디 없는 신호다.
        // 이 길은 틱 안(주기 이펙트 · 자기 틱의 어빌리티)에서도 온다. 받는 쪽(절단)이 씬을 바꾸고 때린 쪽은 쓰기 가능한 포인터라, 사건은 const 매니저의
        // 명령 버퍼로 건다(틱 밖이면 바로, 틱 중이면 틱 뒤). 언리얼 Mass 의 `Defer()` 자리다.
        const bool               bDied    = bHealth && oldValue > 0.0f && newValue <= 0.0f;
        const GameObject* const  pOwner   = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( bDied && pManager != nullptr )
        {
            const bool bHasHit = _pExecutingContext != nullptr && _pExecutingContext->_bHasHit == SW_TRUE;
            // 맞음 정보 사본은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
            const shared_ptr<const HitInfo> pHit       = sw::make_shared<const HitInfo>( bHasHit ? _pExecutingContext->_hit : HitInfo{} );
            const GameObjectHandle          instigator = bHasHit ? _pExecutingContext->_instigator : GameObjectHandle{};
            const GameObjectHandle          target     = pOwner->getHandle();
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
        else if ( bDied && pOwner != nullptr )
        {
            CharacterRayHit::deliverFatalHit( *pOwner, HitInfo{} ); // 씬 없는 오브젝트 — 미룰 큐가 없다
        }
        const bool bDamageTaken = bHealth && newValue < oldValue && _bShowDamageNumbers && _bRestoringState == SW_FALSE; // 불러온 체력은 맞은 것이 아니다
        if ( bDamageTaken )
            spawnDamageNumber( oldValue - newValue );
    }

} // namespace sw
