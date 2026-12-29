#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

namespace sw
{
    namespace
    {
        constexpr float32 kArmorReference = 100.0f; ///< 방어도 100 이 피해를 절반으로 줄인다
    } // namespace

    float32 EvaluatedModifier::applyToBase( float32 baseValue, float32 stackScale ) const
    {
        AttributeAggregation aggregation;
        aggregation.accumulate( *this, stackScale );
        return aggregation.evaluate( baseValue );
    }

    void AttributeAggregation::accumulate( const EvaluatedModifier& modifier, float32 stackScale )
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

    float32 AttributeAggregation::evaluate( float32 baseValue ) const
    {
        if ( _bHasOverride )
            return _overrideValue;
        float32       value       = ( baseValue + _additive ) * ( 1.0f + _multiplyBonus );
        const float32 denominator = 1.0f + _divideBonus;
        if ( MathUtil::abs( denominator ) > EvaluatedModifier::kMinDenominator )
            value /= denominator;
        return value;
    }

    Duration AbilityEffectSpec::computeDuration() const
    {
        if ( _pDef == nullptr || _pDef->_durationPolicy != EffectDurationPolicy::HasDuration )
            return Duration::zero();
        if ( _durationOverride > Duration::zero() )
            return _durationOverride;
        return Duration::fromSeconds( MathUtil::max( 0.0f, _pDef->_duration.compute( _level ) ) ); // 레벨 직선은 float 초다(GAS DurationMagnitude)
    }

    optional<float32> AbilityEffectSpec::getSetByCallerMagnitude( const hashed_string& name ) const
    {
        const auto mapIter = _mapSetByCaller.find( name );
        if ( mapIter == _mapSetByCaller.end() )
            return nullopt;
        return mapIter->second;
    }

    bool AbilityEffectSpec::tryGetSourceAttribute( const hashed_string& name, float32& outValue ) const
    {
        const auto mapIter = _mapSourceAttribute.find( name );
        if ( mapIter == _mapSourceAttribute.end() )
            return false;
        outValue = mapIter->second;
        return true;
    }

    const TypeInfo* IAbilityEffectExecution::getTypeInfo() const
    {
        return StaticType();
    }

    DamageExecution::DamageExecution()
        : _damageName{ kDamageName }
        , _attackPowerCoefficient{ 0.0f }
        , _baseDamage{ 0.0f }
    {
    }

    void DamageExecution::setParameters( const hashed_string& damageName, float32 attackPowerCoefficient, float32 baseDamage )
    {
        _damageName             = damageName;
        _attackPowerCoefficient = attackPowerCoefficient;
        _baseDamage             = baseDamage;
    }

    void DamageExecution::execute( const AbilityEffectExecutionParams& params, vector<EvaluatedModifier>& outListModifier ) const
    {
        if ( params._pSpec == nullptr || params._pTarget == nullptr )
            return;

        const AbilityEffectSpec& spec        = *params._pSpec;
        float32                  attackPower = 0.0f;
        (void)spec.tryGetSourceAttribute( CombatAttributes::attackPower(), attackPower ); // 쏜 쪽에 공격력이 없으면 0 이다

        float32 rawDamage = _baseDamage + attackPower * _attackPowerCoefficient;
        // SetByCaller 항은 부르는 쪽이 값을 넣었을 때만 더한다(공격력 · 기본 피해만으로 때리는 이펙트도 있다).
        const optional<float32> callerDamage = _damageName.empty() ? nullopt : spec.getSetByCallerMagnitude( _damageName );
        if ( callerDamage.has_value() )
            rawDamage += *callerDamage;
        if ( rawDamage <= 0.0f )
            return;

        // 방어 감쇠: 방어 100 이면 피해가 절반이 되고, 0 이면 그대로이다. 음수 방어(약화)로 피해가 커지지 않도록 0 에서 자른다. 곱이 1 을 넘지 않게 하기 위해서다.
        // 방어 어트리뷰트가 없는 대상은 방어가 없다(감쇠하지 않는다).
        const optional<float32> targetArmor     = params._pTarget->getAttributeValue( CombatAttributes::armor() );
        const float32           armor           = targetArmor.has_value() ? MathUtil::max( 0.0f, *targetArmor ) : 0.0f;
        const float32           mitigatedDamage = rawDamage * kArmorReference / ( kArmorReference + armor );

        EvaluatedModifier modifier;
        modifier._attribute = CombatAttributes::incomingDamage();
        modifier._op        = AttributeModOp::Add;
        modifier._magnitude = mitigatedDamage;
        outListModifier.push_back( modifier );
    }

    void ActiveEffect::assignGrantedTags()
    {
        _grantedTags = _spec._pDef->_grantedTags;
        for ( const TagID& tag : _spec._dynamicGrantedTags.getTags() )
        {
            _grantedTags.addTag( tag );
        }
    }
} // namespace sw
