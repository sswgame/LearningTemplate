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
        bool bValid        = ConditionExpr::compile( _requires, context.getSourceLabel(), _condition, GameFlags::makeNameResolver() ) && bRead; // 람다가 잡으므로 구조적 바인딩이 아닌 변수다(C++17)
        // code 를 적었는데 비었으면 다이얼이 아닌 잠금으로 읽혀 아무 번호 없이 열린다. 깨진 번호(`bRead` 거짓)는 칸 읽기가 이미 알렸다.
        const bool bCodeBlank = _digitList.empty() && written.isWritten( *this, _digitList );
        if ( bRead && bCodeBlank )
        {
            const string code = XMLFields::getFieldAttributeName( *this, _digitList );
            context.addError( "Lock.EmptyCode", "lock '%#' has %#=\"\" - write the digits or drop the attribute", _id.c_str(), code.c_str() );
            bValid = false;
        }
        return bValid;
    }
} // namespace sw
