#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/BossDef.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    float2 BossDef::turnFacing( const float2& facing, const float2& wanted, float32 deltaTime ) const
    {
        const float2 turned = facing + ( wanted - facing ) * MathUtil::min( 1.0f, _turnRate * deltaTime );
        return turned.normalizedOr( wanted, MathUtil::kLooseEpsilon );
    }
} // namespace sw
