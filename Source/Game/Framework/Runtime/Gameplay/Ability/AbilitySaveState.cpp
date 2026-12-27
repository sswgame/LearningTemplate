#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySaveState.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void SavedAttributeValue::collectSorted( const unordered_map<hashed_string, float32>& valueMap, vector<SavedAttributeValue>& outValues )
    {
        outValues.clear();
        for ( const auto& [name, value] : valueMap )
        {
            outValues.push_back( SavedAttributeValue{ name, value } );
        }
        VectorUtil::sort( outValues, []( const SavedAttributeValue& lhs, const SavedAttributeValue& rhs )
        { return lhs._attribute.view() < rhs._attribute.view(); } );
    }

    SavedAbilityEffectSpec SavedAbilityEffectSpec::capture( const AbilityEffectSpec& spec )
    {
        SavedAbilityEffectSpec saved;
        saved._effectID   = spec._pDef != nullptr ? spec._pDef->_id : hashed_string{};
        saved._sourceName = spec._context._sourceName;
        saved._level      = spec._level;
        SavedAttributeValue::collectSorted( spec._setByCallerMap, saved._setByCallers );
        SavedAttributeValue::collectSorted( spec._sourceAttributeMap, saved._sourceAttributes );
        saved._dynamicGrantedTagList = spec._dynamicGrantedTags.getTags();
        return saved;
    }

    AbilityEffectSpec SavedAbilityEffectSpec::makeSpec( shared_ptr<const AbilityEffectDef> pDef ) const
    {
        AbilityEffectSpec spec;
        spec._pDef                = std::move( pDef );
        spec._level               = _level;
        spec._context._sourceName = _sourceName;
        for ( const SavedAttributeValue& value : _setByCallers )
        {
            spec._setByCallerMap.insert_or_assign( value._attribute, value._value );
        }
        for ( const SavedAttributeValue& value : _sourceAttributes )
        {
            spec._sourceAttributeMap.insert_or_assign( value._attribute, value._value );
        }
        for ( const TagID tag : _dynamicGrantedTagList )
        {
            spec._dynamicGrantedTags.addTag( tag ); // 표에 없는 이름은 상태 읽기(`StateIO::declaredName`)가 이미 거절했다
        }
        return spec;
    }

    bool SavedAbilityEffectSpec::hasNamedValues() const
    {
        const auto isNamed = []( const SavedAttributeValue& value )
        { return value._attribute.empty() == false; };
        return VectorUtil::allOf( _setByCallers, isNamed ) && VectorUtil::allOf( _sourceAttributes, isNamed );
    }

    void AbilitySaveState::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this ); // 실수의 유한은 아카이브가, 개수 하한은 칸의 `PROPERTY( Min )` 이, 빈 이름은 읽기 검사가 본다
    }

    void AbilitySaveState::validateRead( ValidationContext& context ) const
    {
        // 이름 칸은 범위로 적을 수 없다 — 빈 이름을 거절한다
        bool bNamed = VectorUtil::allOf( _baseValues, []( const SavedAttributeValue& value )
        { return value._attribute.empty() == false; } );
        for ( const SavedAbilityEffect& effect : _effectList )
        {
            bNamed = bNamed && effect._spec._effectID.empty() == false && effect._spec.hasNamedValues();
            for ( const EvaluatedModifier& modifier : effect._modifiers )
            {
                bNamed = bNamed && modifier._attribute.empty() == false;
            }
        }
        for ( const SavedAbilityTag& tag : _looseTagList )
        {
            bNamed = bNamed && tag._tag.empty() == false;
        }
        for ( const SavedActiveAbility& active : _activeAbilities )
        {
            bNamed = bNamed && active._abilityID.empty() == false;
        }
        for ( const SavedGrantedAbility& ability : _abilityList )
        {
            bNamed = bNamed && ability._abilityID.empty() == false;
        }
        if ( bNamed == false )
            context.addError( "ability save state holds an attribute, effect, tag or ability without a name" );
    }
} // namespace sw
