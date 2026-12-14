#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/CustomizationValueSet.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    CustomizationValue* CustomizationValueSet::findMutableValue( const hashed_string& parameter )
    {
        return VectorUtil::findBy<&CustomizationValue::_parameter>( _listValue, parameter );
    }

    const CustomizationValue* CustomizationValueSet::findValue( const hashed_string& parameter ) const
    {
        return VectorUtil::findBy<&CustomizationValue::_parameter>( _listValue, parameter );
    }

    void CustomizationValueSet::setValue( const CustomizationValue& value )
    {
        if ( value._parameter.empty() )
            return;
        CustomizationValue* pValue = findMutableValue( value._parameter );
        if ( pValue != nullptr )
            *pValue = value;
        else
            _listValue.push_back( value );
    }

    void CustomizationValueSet::setNumber( const hashed_string& parameter, float32 value )
    {
        CustomizationValue entry;
        entry._parameter = parameter;
        entry._number    = float4( value, 0.0f, 0.0f, 0.0f );
        setValue( entry );
    }

    void CustomizationValueSet::setColor( const hashed_string& parameter, const float4& color )
    {
        CustomizationValue entry;
        entry._parameter = parameter;
        entry._number    = color;
        setValue( entry );
    }

    void CustomizationValueSet::setOption( const hashed_string& parameter, const hashed_string& option )
    {
        CustomizationValue entry;
        entry._parameter = parameter;
        entry._option    = option;
        setValue( entry );
    }

    bool CustomizationValueSet::removeValue( const hashed_string& parameter )
    {
        for ( size_t index = 0; index < _listValue.size(); ++index )
        {
            if ( _listValue[index]._parameter == parameter )
            {
                _listValue.erase( _listValue.begin() + static_cast<ptrdiff_t>( index ) );
                return true;
            }
        }
        return false;
    }

    void CustomizationValueSet::overlay( const CustomizationValueSet& other )
    {
        if ( _listValue.empty() )
            _schemaVersion = other._schemaVersion;
        for ( const CustomizationValue& value : other._listValue )
        {
            setValue( value );
        }
    }

    bool CustomizationValueSet::isEquivalent( const CustomizationValueSet& other ) const
    {
        // 판을 찍지 않은 값은 지금 판의 값이다 — 찍은 값과 판을 견주지 않는다(편집기 되돌리기 · 장비 비교가 판 찍기만으로 달라지지 않게)
        const bool bVersionsMatch = _schemaVersion == other._schemaVersion || _schemaVersion.has_value() == false || other._schemaVersion.has_value() == false;
        if ( _listValue.size() != other._listValue.size() || bVersionsMatch == false )
            return false;
        for ( const CustomizationValue& value : _listValue )
        {
            const CustomizationValue* pOther = other.findValue( value._parameter );
            if ( pOther == nullptr || ( *pOther == value ) == false )
                return false;
        }
        return true;
    }

    void CustomizationValueSet::validateRead( ValidationContext& context ) const
    {
        // 조회 · 바꾸기는 이름마다 첫 값만 본다 — 겹친 이름의 뒤 값은 `setValue` 가 닿지 않은 채 남고 `isEquivalent` 가 방향마다 다른 답을 낸다.
        if ( VectorUtil::containsBy<&CustomizationValue::_parameter>( _listValue, hashed_string{} ) )
            context.addError( "CustomizationValueSet.EmptyParameter", "customization value set holds a value without a parameter name" );
        if ( const CustomizationValue* const pRepeated = VectorUtil::findDuplicateBy<&CustomizationValue::_parameter>( _listValue ) )
            context.addError( "CustomizationValueSet.RepeatedParameter", "customization value set holds the parameter '%#' twice", pRepeated->_parameter.c_str() );
    }
} // namespace sw
