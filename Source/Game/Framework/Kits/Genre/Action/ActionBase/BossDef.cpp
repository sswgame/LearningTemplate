#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/BossDef.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool BossDef::readBody( const XMLNode& node, ValidationContext& context )
    {
        const XMLNode healthNode = node.findChild( "Health" );
        const XMLNode strikeNode = node.findChild( "Strike" );
        const bool    bComplete  = healthNode && strikeNode;
        if ( bComplete == false )
        {
            context.addError( "Boss.WithoutBody", "<%# id=\"%#\"> needs <Health> and <Strike>", node.getName(), _id.c_str() );
            return false;
        }
        const bool bHealth = XMLFields::overlayProperties( healthNode, _health, context );
        const bool bStrike = _strike.load( strikeNode, context );
        return bHealth && bStrike;
    }

    float2 BossDef::turnFacing( const float2& facing, const float2& wanted, float32 deltaTime ) const
    {
        const float2 turned = facing + ( wanted - facing ) * MathUtil::min( 1.0f, _turnRate * deltaTime );
        return turned.normalizedOr( wanted, MathUtil::kLooseEpsilon );
    }
} // namespace sw
