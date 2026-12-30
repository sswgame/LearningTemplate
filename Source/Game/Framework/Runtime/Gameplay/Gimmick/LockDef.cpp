#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/LockDef.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool LockDef::isConditionMet( const GameFlags& flags ) const
    {
        return flags.evaluate( _condition );
    }

    bool LockDef::load( const XMLNode& node, ValidationContext& context )
    {
        PropertyWrittenSet written;
        auto [lock, bRead] = XMLFields::readProperties<LockDef>( node, context, written );
        *this              = std::move( lock );
        // 깨진 번호(`bRead` 거짓)는 칸 읽기가 이미 알렸다.
        const bool bCodeBlank = bRead && _listDigit.empty() && written.isWritten( *this, _listDigit );
        if ( bCodeBlank )
            context.addError( "Lock.EmptyCode", "lock '%#' has %#=\"\" - write the digits or drop the attribute", _id.c_str(), XMLFields::getFieldAttributeName( *this, _listDigit ).c_str() );
        return compileCondition( context ) && bRead && bCodeBlank == false;
    }

    bool LockDef::compileCondition( const ValidationContext& context )
    {
        return ConditionExpr::compile( _requires, context.getSourceLabel(), _condition, GameFlags::makeNameResolver() );
    }
} // namespace sw
