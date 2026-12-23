#include "pch.h"

#include "Engine/World/Physics/Component/CharacterControllerBaseComponent.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    CharacterControllerBaseComponent::CharacterControllerBaseComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Character }
        , _maxSlopeAngle{ Radians::fromRadians( MathUtil::kHalfPi * 0.5f ) }
        , _character{}
    {
    }

    void CharacterControllerBaseComponent::setMaxSlopeAngle( float32 angle )
    {
        _maxSlopeAngle = Radians::fromRadians( angle );
        requestRebuild();
    }
} // namespace sw
