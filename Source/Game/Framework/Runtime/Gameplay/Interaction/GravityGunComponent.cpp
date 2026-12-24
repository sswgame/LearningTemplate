#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/GravityGunComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/GrabberComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    GravityGunComponent::GravityGunComponent( GameObject& owner )
        : Component{ owner }
        , _useIndex{}
        , _stepSeconds{ 0.0f }
    {
    }

    void GravityGunComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _useIndex = PawnComponent::findOwnerButton( *this, _useButton );
    }

    void GravityGunComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr && pPawn->wasButtonTriggered( _useIndex ) )
        {
            context.deferPostTickOnComponent( *this, []( GravityGunComponent& gun )
            { gun.useAimed(); } );
        }
        if ( hasPullTarget() == false )
            return;
        _stepSeconds = context.getDeltaTime().count(); // 틱 뒤 일은 캡처할 수 없다
        context.deferPostTickOnComponent( *this, []( GravityGunComponent& gun )
        { gun.pull( gun._stepSeconds ); } );
    }

    void GravityGunComponent::useAimed()
    {
        if ( const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>() )
            (void)useDirection( OrientationUtil::computeLookDirection( pPawn->getIntent()._controlYaw, pPawn->getIntent()._controlPitch ) );
    }

    bool GravityGunComponent::use( float32 yawDegree, float32 pitchDegree )
    {
        return useDirection( OrientationUtil::computeLookDirection( yawDegree * MathUtil::kDegreeToRadian, pitchDegree * MathUtil::kDegreeToRadian ) );
    }

    bool GravityGunComponent::useDirection( const float3& direction )
    {
        GrabberComponent* const     pGrabber = getOwner().getComponent<GrabberComponent>();
        GameObjectManager* const    pManager = findMutableManager();
        const SceneComponent* const pSelf    = findOwnerScene();
        const bool                  bCannot  = pGrabber == nullptr || pManager == nullptr || pSelf == nullptr;
        if ( bCannot )
            return false;
        if ( pGrabber->isHolding() )
            return pGrabber->throwHeld( direction * _launchSpeed );
        const float3 origin = pSelf->getWorldPosition();
        WorldRayHit  hit;
        if ( ScenePhysicsRaycastQuery{ *pManager }.raycast( origin, origin + direction * _range, getOwnerObjectID(), hit ) == false )
            return false;
        GameObject* const               pTarget = pManager->findGameObjectByID( hit._objectID );
        const RigidBodyComponent* const pBody   = pTarget != nullptr ? pTarget->getComponent<RigidBodyComponent>() : nullptr;
        if ( pBody == nullptr || pBody->getBodyType() != PhysicsBodyType::Dynamic )
            return false;
        _pullTarget = pTarget->getHandle();
        return true;
    }

    void GravityGunComponent::pull( float32 stepSeconds )
    {
        GameObjectManager* const    pManager = findMutableManager();
        const SceneComponent* const pSelf    = findOwnerScene();
        GameObject* const           pTarget  = pManager != nullptr && _pullTarget.isValid() ? pManager->resolveGameObject( _pullTarget ) : nullptr;
        GrabberComponent* const     pGrabber = getOwner().getComponent<GrabberComponent>();
        RigidBodyComponent* const   pBody    = pTarget != nullptr ? pTarget->getComponent<RigidBodyComponent>() : nullptr;
        const bool                  bGone    = pSelf == nullptr || pGrabber == nullptr || pBody == nullptr;
        if ( bGone )
        {
            _pullTarget = GameObjectHandle{};
            return;
        }
        const float3 goal     = pSelf->getWorldPosition();
        const float3 position = pTarget->getPrimarySceneComponent()->getWorldPosition();
        if ( float3::getDistance( position, goal ) <= _catchDistance )
        {
            _pullTarget = GameObjectHandle{};
            (void)pGrabber->grab( *pTarget ); // 남이 쥐고 있으면 그냥 놓친다
            return;
        }
        pBody->setLinearVelocity( computePullVelocity( position, goal, _pullSpeed, stepSeconds ) );
        pBody->wake();
    }

    float3 GravityGunComponent::computePullVelocity( const float3& from, const float3& to, float32 speed, float32 stepSeconds )
    {
        const float3  delta    = to - from;
        const float32 distance = delta.getLength();
        if ( distance <= MathUtil::kEpsilon || stepSeconds <= 0.0f )
            return float3{};
        return delta * ( MathUtil::min( speed, distance / stepSeconds ) / distance );
    }
} // namespace sw
