#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"

#include "Core/Container/vector.h"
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
        // 원천은 여럿일 수 있다(어빌리티 · 욕구). 배율은 곱하고 차단은 하나라도 막으면 막는다.
        small_vector<IMovementConstraintSource*, 2> listSource;
        owner.findInterfaces<IMovementConstraintSource>( listSource );
        MovementConstraint result{};
        for ( const IMovementConstraintSource* pSource : listSource )
        {
            const MovementConstraint constraint = pSource->readMovementConstraint();
            result._speedScale *= constraint._speedScale;
            result._bMoveBlocked |= constraint._bMoveBlocked;
            result._bJumpBlocked |= constraint._bJumpBlocked;
            result._bSprintBlocked |= constraint._bSprintBlocked;
        }
        return result;
    }
} // namespace sw
