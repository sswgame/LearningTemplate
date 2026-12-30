#include "pch.h"

#include "Engine/World/Physics/Component/JointBaseComponent.h"

namespace sw
{
    JointBaseComponent::JointBaseComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Joint }
        , _bLimitsEnabled{ SW_FALSE }
        , _bCollideConnectedBodies{ SW_FALSE }
        , _bConnectToWorld{ SW_FALSE }
        , _bJointRejected{ SW_FALSE }
        , _joint{}
        , _jointBodyA{}
        , _jointBodyB{}
    {
    }

    void JointBaseComponent::setJointType( PhysicsJointType type )
    {
        _jointType = type;
        requestRebuild();
    }

    void JointBaseComponent::setLimits( bool bEnabled, float32 minLimit, float32 maxLimit )
    {
        _bLimitsEnabled = bEnabled;
        _minLimit       = minLimit;
        _maxLimit       = maxLimit;
        requestRebuild();
    }

    void JointBaseComponent::setConnectToWorld( bool bConnectToWorld )
    {
        _bConnectToWorld = bConnectToWorld;
        requestRebuild();
    }
} // namespace sw
