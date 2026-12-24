#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/RopeLineComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/JointComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

namespace sw
{
    RopeLineComponent::RopeLineComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void RopeLineComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( RopeLineComponent& line, GameObjectManager& )
        { line.place(); } );
    }

    float4x4 RopeLineComponent::makeLineTransform( const float3& from, const float3& to, float32 thickness )
    {
        const float3  offset = to - from;
        const float32 length = offset.getLength();
        const float32 yaw    = OrientationUtil::computeYaw( offset );
        const float32 pitch  = length > MathUtil::kEpsilon ? -MathUtil::asin( MathUtil::clamp( offset._y / length, -1.0f, 1.0f ) ) : 0.0f;
        return float4x4::makeScale( float3{ thickness, thickness, length } ) * float4x4::makeRotationX( pitch ) * float4x4::makeRotationY( yaw ) *
               float4x4::makeTranslation( from + offset * 0.5f );
    }

    void RopeLineComponent::place()
    {
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        float3     from{};
        float3     to{};
        const bool bRope = tryFindEnds( from, to );
        _length          = bRope ? float3::getDistance( from, to ) : 0.0f;
        pMesh->setVisible( bRope );
        if ( bRope )
            pMesh->setWorldTransform( makeLineTransform( from, to, _thickness ) );
    }

    bool RopeLineComponent::tryFindEnds( float3& outFrom, float3& outTo ) const
    {
        const GameObject* pParent = getOwner().getParent();
        if ( pParent == nullptr )
            return false;
        const JointComponent* pJoint = pParent->getComponent<JointComponent>();
        if ( pJoint != nullptr )
        {
            const RigidBodyComponent* pLoad = pJoint->findPulleyLoad( _loadIndex );
            if ( pLoad == nullptr || pJoint->tryComputePulleyWheelPoint( _loadIndex, outFrom ) == false )
                return false;
            outTo = pLoad->getWorldPosition();
            return true;
        }
        const CharacterMovementComponent* pMovement = pParent->getComponent<CharacterMovementComponent>();
        const SceneComponent*             pBody     = pParent->getPrimarySceneComponent();
        if ( pMovement == nullptr || pBody == nullptr )
            return false;
        const CharacterTraversalState& state    = pMovement->getTraversalState();
        const bool                     bOnARope = state._mode == TraversalMode::Swing || state._mode == TraversalMode::Zip;
        if ( bOnARope == false )
            return false;
        const TraversalContacts contacts = pMovement->getTraversalTuning().computeContacts( state, pBody->getWorldPosition(), pMovement->getFacingYaw() );
        outFrom                          = ( contacts._leftHand + contacts._rightHand ) * 0.5f;
        outTo                            = state._anchor;
        return true;
    }
} // namespace sw
