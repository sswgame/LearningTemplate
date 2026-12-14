#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    StatValue* StatBlock::findMutableValue( const hashed_string& name )
    {
        return VectorUtil::findBy<&StatValue::_name>( _listValue, name );
    }

    void StatBlock::setValue( const hashed_string& name, float32 value )
    {
        StatValue* pValue = findMutableValue( name );
        if ( pValue != nullptr )
            pValue->_value = value;
        else
            _listValue.push_back( StatValue{ name, value } );
    }

    void StatBlock::addValue( const hashed_string& name, float32 value )
    {
        StatValue* pValue = findMutableValue( name );
        if ( pValue != nullptr )
            pValue->_value += value;
        else
            _listValue.push_back( StatValue{ name, value } );
    }

    float32 StatBlock::getValue( const hashed_string& name ) const
    {
        const optional<float32> value = findValue( name );
        return value.has_value() ? *value : 0.0f; // 더하는 묶음이라 없는 이름의 기여는 0 이다(합의 항등원)
    }

    float32 StatBlock::getScale( const hashed_string& name ) const
    {
        const optional<float32> value = findValue( name );
        return value.has_value() ? *value : 1.0f; // 곱하는 묶음이라 없는 이름은 보정이 없다(곱의 항등원)
    }

    optional<float32> StatBlock::findValue( const hashed_string& name ) const
    {
        for ( const StatValue& value : _listValue )
        {
            if ( value._name == name )
                return value._value;
        }
        return nullopt;
    }

    bool StatBlock::hasValue( const hashed_string& name ) const
    {
        return VectorUtil::containsBy<&StatValue::_name>( _listValue, name );
    }

    bool StatBlock::canAfford( const StatBlock& cost ) const
    {
        for ( const StatValue& value : cost.getValues() )
        {
            if ( getValue( value._name ) + MathUtil::kLooseEpsilon < value._value )
                return false;
        }
        return true;
    }

    bool StatBlock::trySpend( const StatBlock& cost )
    {
        if ( canAfford( cost ) == false )
            return false;
        merge( cost, -1.0f );
        return true;
    }

    void StatBlock::merge( const StatBlock& other, float32 scale )
    {
        for ( const StatValue& value : other._listValue )
        {
            addValue( value._name, value._value * scale );
        }
    }

    bool StatBlock::readAttributes( const XMLNode& node, ValidationContext& context, std::initializer_list<string_view> listSkipName )
    {
        bool bValid = true;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute; attribute = attribute.getNext() )
        {
            const string_view name( attribute.getName() );
            bool              bSkip = false;
            for ( const string_view skipName : listSkipName )
            {
                bSkip = bSkip || StringUtil::equals( skipName, name, TextCase::IgnoreCase );
            }
            if ( bSkip )
                continue;
            float32 statValue = 0.0f;
            if ( StringUtil::parseFloat( string_view( attribute.getValue() ), statValue ) == false || MathUtil::isFinite( statValue ) == false )
            {
                context.addError( "StatBlock.AttributeNotNumber", "<%# %#=\"%#\"> is not a finite number", node.getName(), attribute.getName(), attribute.getValue() );
                bValid = false;
                continue;
            }
            addValue( hashed_string( attribute.getName() ), statValue );
        }
        return bValid;
    }

    void StatBlock::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void StatBlock::validateRead( ValidationContext& context ) const
    {
        for ( const StatValue& value : _listValue )
        {
            if ( value._name.empty() )
                context.addError( "stat block holds a value without a name" );
        }
        // 조회 · 더하기는 이름마다 첫 값 하나만 본다 — 겹친 이름이면 비용 { gold:5, gold:5 } 가 하나씩 `canAfford` 를 지나고 `trySpend` 가 10 을 뺀다.
        if ( const StatValue* const pRepeated = VectorUtil::findDuplicateBy<&StatValue::_name>( _listValue ) )
            context.addError( "StatBlock.RepeatedName", "stat block holds the name '%#' twice", pRepeated->_name.c_str() );
    }

} // namespace sw
