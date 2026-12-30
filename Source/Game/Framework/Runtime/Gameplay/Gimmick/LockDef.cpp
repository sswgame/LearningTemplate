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
        auto [lock, bRead] = XMLFields::readProperties<LockDef>( node, context );
        *this              = std::move( lock );
        return compileCondition( context ) && bRead;
    }

    bool LockDef::compileCondition( const ValidationContext& context )
    {
        return ConditionExpr::compile( _requires, context.getSourceLabel(), _condition, GameFlags::makeNameResolver() );
    }
} // namespace sw
