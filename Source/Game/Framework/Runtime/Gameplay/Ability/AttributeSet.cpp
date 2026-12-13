#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AttributeSet.h"

#include "Core/Math/MathUtil.h"

#include <algorithm>

namespace sw
{
    const TypeInfo* AttributeSet::getTypeInfo() const
    {
        return StaticType();
    }

    AttributeSet::AttributeSet()
        : _mapAttribute{}
        , _mapRange{}
        , _listAttributeName{}
        , _listUndefinedName{}
        , _pOwningAbilitySystem{ nullptr }
    {
    }

    void AttributeSet::defineAttribute( const hashed_string& name, float32 baseValue )
    {
        if ( name.empty() )
            return;

        const auto mapIter = _mapAttribute.find( name );
        if ( mapIter == _mapAttribute.end() )
            _listAttributeName.push_back( name );

        AttributeData& attribute = _mapAttribute[name];
        attribute._baseValue     = baseValue;
        attribute._currentValue  = baseValue;
        const auto undefinedIter = std::find( _listUndefinedName.begin(), _listUndefinedName.end(), name );
        if ( undefinedIter != _listUndefinedName.end() )
            _listUndefinedName.erase( undefinedIter );
    }

    void AttributeSet::requireAttribute( const hashed_string& name )
    {
        defineAttribute( name, 0.0f );
        _listUndefinedName.push_back( name );
    }

    void AttributeSet::setAttributeRange( const hashed_string& name, float32 minValue, float32 maxValue )
    {
        if ( name.empty() )
            return;
        SW_ASSERT( minValue <= maxValue ); // 뒤바뀌거나 NaN 인 범위는 호출 쪽 잘못이다. 데이터의 범위는 카탈로그가 먼저 거절한다(AbilitySetAttributeRangeInverted)
        _mapRange.insert_or_assign( name, AttributeRange{ minValue, maxValue } );
    }

    bool AttributeSet::hasAttribute( const hashed_string& name ) const
    {
        return _mapAttribute.find( name ) != _mapAttribute.end();
    }

    const AttributeData* AttributeSet::findAttribute( const hashed_string& name ) const
    {
        const auto mapIter = _mapAttribute.find( name );
        return mapIter != _mapAttribute.end() ? &mapIter->second : nullptr;
    }

    void AttributeSet::preAttributeChange( const hashed_string& name, float32& inoutNewValue )
    {
        clampToRange( name, inoutNewValue );
    }

    void AttributeSet::preAttributeBaseChange( const hashed_string& name, float32& inoutNewBase )
    {
        clampToRange( name, inoutNewBase );
    }

    void AttributeSet::postAttributeChange( const hashed_string& name, float32 oldValue, float32 newValue )
    {
        (void)name;
        (void)oldValue;
        (void)newValue;
    }

    void AttributeSet::postGameplayEffectExecute( const AttributeModCallbackData& data )
    {
        (void)data;
    }

    void AttributeSet::postFatalDamage()
    {
    }

    AttributeData* AttributeSet::findAttributeMutable( const hashed_string& name )
    {
        const auto mapIter = _mapAttribute.find( name );
        return mapIter != _mapAttribute.end() ? &mapIter->second : nullptr;
    }

    void AttributeSet::clampToRange( const hashed_string& name, float32& inoutValue ) const
    {
        const auto mapIter = _mapRange.find( name );
        if ( mapIter == _mapRange.end() )
            return;
        inoutValue = MathUtil::clamp( inoutValue, mapIter->second._minValue, mapIter->second._maxValue );
    }
} // namespace sw
