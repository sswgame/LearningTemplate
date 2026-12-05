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

    uint32 StatBlock::addAttributes( const XMLNode& node, const utf8* pSkipName )
    {
        uint32 loadedCount = 0;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute; attribute = attribute.getNext() )
        {
            const string_view name( attribute.getName() );
            bool              bSkip = false;
            if ( pSkipName != nullptr )
            {
                StringUtil::forEachToken( string_view( pSkipName ), ",", [&]( string_view token )
                {
                    bSkip = bSkip || StringUtil::equals( token, name, TextCase::IgnoreCase );
                } );
            }
            float32 statValue = 0.0f;
            if ( bSkip || StringUtil::parseFloat( string_view( attribute.getValue() ), statValue ) == false )
                continue; // 숫자가 아닌 속성(이름 · 태그)은 능력치가 아니다
            addValue( hashed_string( attribute.getName() ), statValue );
            ++loadedCount;
        }
        return loadedCount;
    }

    void StatBlock::serializeState( StateIO& io )
    {
        io.reflected( *this );
        for ( const StatValue& value : _listValue )
        {
            io.check( value._name.empty() == false );
        }
    }

} // namespace sw
