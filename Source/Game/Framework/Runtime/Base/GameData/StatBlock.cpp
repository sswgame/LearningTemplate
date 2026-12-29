#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    float32& StatBlock::getOrCreateValue( const hashed_string& name )
    {
        if ( StatValue* const pValue = VectorUtil::findBy<&StatValue::_name>( _listValue, name ) )
            return pValue->_value;
        return _listValue.emplace_back( StatValue{ name, 0.0f } )._value;
    }

    void StatBlock::setValue( const hashed_string& name, float32 value )
    {
        getOrCreateValue( name ) = value;
    }

    void StatBlock::addValue( const hashed_string& name, float32 value )
    {
        getOrCreateValue( name ) += value;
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
        if ( const StatValue* const pValue = VectorUtil::findBy<&StatValue::_name>( _listValue, name ) )
            return pValue->_value;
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

    bool StatBlock::readAttributes( const XMLNode& node, ValidationContext& context )
    {
        const auto [stats, bRead] = XMLFields::readProperties<StatBlock>( node, context );
        merge( stats );
        return bRead;
    }

    bool StatBlock::validateNames( vector_reference<const utf8* const> listName, const utf8* pOwnerName, ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const StatValue& value : _listValue )
        {
            bool bKnown = false;
            for ( const utf8* pName : listName )
            {
                bKnown = bKnown || value._name == hashed_string( pName );
            }
            if ( bKnown )
                continue;
            context.addError( "StatBlock.UnknownName", "'%#' has a stat '%#' that nothing reads", pOwnerName, value._name.c_str() );
            bValid = false;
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

    void RankStatBlock::addStats( int32 rank, StatBlock& outStats ) const
    {
        if ( rank <= 0 )
            return;
        outStats.merge( _base );
        outStats.merge( _perRank, static_cast<float32>( rank - 1 ) );
    }

    bool RankStatBlock::readChildren( const XMLNode& node, ValidationContext& context )
    {
        const XMLNode baseNode  = node.findChild( "Stats" );
        const XMLNode rankNode  = node.findChild( "PerRank" );
        const bool    bBaseRead = baseNode.isValid() == false || _base.readAttributes( baseNode, context );
        const bool    bRankRead = rankNode.isValid() == false || _perRank.readAttributes( rankNode, context );
        return bBaseRead && bRankRead;
    }

    bool RankStatBlock::validateNames( vector_reference<const utf8* const> listName, const utf8* pOwnerName, ValidationContext& context ) const
    {
        const bool bBaseKnown = _base.validateNames( listName, pOwnerName, context );
        const bool bRankKnown = _perRank.validateNames( listName, pOwnerName, context );
        return bBaseKnown && bRankKnown;
    }

} // namespace sw
