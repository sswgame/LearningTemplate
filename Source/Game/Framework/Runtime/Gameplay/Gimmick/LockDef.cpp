#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/LockDef.h"

#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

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
        auto [lock, bValid] = XMLFields::readProperties<LockDef>( node, context, { "code" } );
        *this               = std::move( lock );
        bValid              = ConditionExpr::compile( _requires, context.getSourceLabel(), _condition, ConditionNameResolver::none() ) && bValid; // 자물쇠를 담는 카탈로그에는 플래그 선언이 없다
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
