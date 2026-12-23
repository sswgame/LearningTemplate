#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"

#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/Movement/IMovementConstraintSource.h"

namespace sw
{
    TagID MovementConstraint::getMoveBlockedTag()
    {
        static constexpr HashedNameLiteral kName{ "State.MoveBlocked" };
        return TagRegistry::requireNative( kName );
    }

    TagID MovementConstraint::getJumpBlockedTag()
    {
        static constexpr HashedNameLiteral kName{ "State.JumpBlocked" };
        return TagRegistry::requireNative( kName );
    }

    TagID MovementConstraint::getSprintBlockedTag()
    {
        static constexpr HashedNameLiteral kName{ "State.SprintBlocked" };
        return TagRegistry::requireNative( kName );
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
