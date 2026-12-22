#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/LockDef.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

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
        bool bValid        = ConditionExpr::compile( _requires, context.getSourceLabel(), _condition, GameFlags::makeNameResolver() ) && bRead; // 람다가 잡으므로 구조적 바인딩이 아닌 변수다(C++17)
        _listDigit.clear();
        if ( node.hasAttribute( "code" ) == false )
            return bValid;
        StringUtil::forEachToken( node.getAttributeText( "code" ), XMLReadUtil::kListSeparators, [&]( string_view token )
        {
            int32 digit = 0;
            if ( StringUtil::parseInt( token, digit ) )
            {
                _listDigit.push_back( digit );
            }
            else
            {
                context.addError( "Lock.BadDigit", "lock '%#' has a bad digit '%#' in code", _id.c_str(), token );
                bValid = false;
            }
        } );
        // code 를 적었는데 비었으면 다이얼이 아닌 잠금으로 읽혀 아무 번호 없이 열린다.
        if ( _listDigit.empty() )
        {
            context.addError( "Lock.EmptyCode", "lock '%#' has code=\"\" - write the digits or drop the attribute", _id.c_str() );
            bValid = false;
        }
        return bValid;
    }
} // namespace sw
