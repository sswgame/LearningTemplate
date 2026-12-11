#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"

#include "Core/String/Name/TagRegistry.h"

#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/Movement/IMovementConstraintSource.h"

namespace sw
{
    TagID MovementConstraint::getMoveBlockedTag()
    {
        return TagRegistry::requireNative( "State.MoveBlocked" );
    }

    TagID MovementConstraint::getJumpBlockedTag()
    {
        return TagRegistry::requireNative( "State.JumpBlocked" );
    }

    const hashed_string& MovementConstraint::getSpeedScaleAttribute()
    {
        static const hashed_string s_name( "MoveSpeedScale" );
        return s_name;
    }

    MovementConstraint MovementConstraint::read( const GameObject& owner )
    {
        const IMovementConstraintSource* const pSource = owner.findInterface<IMovementConstraintSource>();
        return pSource != nullptr ? pSource->readMovementConstraint() : MovementConstraint{};
    }
} // namespace sw
