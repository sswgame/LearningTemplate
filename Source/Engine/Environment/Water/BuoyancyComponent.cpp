#include "pch.h"

#include "Engine/Environment/Water/BuoyancyComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Environment/Water/WaterBodyComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/PhysicsSubsystem.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    float32 BuoyancyPontoon::computeSubmergedFraction( float32 surfaceAboveCenter ) const
    {
        const float32 radius = _radius;
        if ( radius <= 0.0f )
            return 0.0f;
        const float32 height = MathUtil::clamp( surfaceAboveCenter + radius, 0.0f, 2.0f * radius );
        return height * height * ( 3.0f * radius - height ) / ( 4.0f * radius * radius * radius );
    }

    float32 BuoyancyPontoon::computeBuoyantForce( float32 submergedFraction, float32 waterDensity, float32 gravityMagnitude ) const
    {
        const float32 radius       = _radius;
        const float32 sphereVolume = 4.0f / 3.0f * MathUtil::kPi * radius * radius * radius;
        return waterDensity * gravityMagnitude * sphereVolume * submergedFraction;
    }
} // namespace sw

namespace sw
{
    BuoyancyComponent::BuoyancyComponent()
        : PhysicsComponent{ PhysicsComponentPhase::Joint }
        , _submergedPontoonCount{ 0 }
        , _rigidBody{}
    {
    }

    void BuoyancyComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        const RigidBodyComponent* pRigid = getOwner()->getComponent<RigidBodyComponent>();
        _rigidBody                       = pRigid != nullptr ? TComponentHandle<RigidBodyComponent>{ pRigid } : TComponentHandle<RigidBodyComponent>{};
        if ( pRigid == nullptr )
            SW_LOG_ERROR_ID( "Buoyancy.RigidBodyMissing", "Buoyancy on '%#' needs a RigidBodyComponent on the same object - add it before this component", getOwner()->getName().c_str() );
        registerFixedStep<&BuoyancyComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
    }

    void BuoyancyComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics        = context.getPhysics();
        const float32          fixedDeltaTime = context.getFixedDeltaTime().count();
        _submergedPontoonCount                = 0;
        if ( isSimulated() == false )
            return;
        IPhysicsScene3D*          pScene    = physics.findScene3D();
        const GameObjectManager*  pManager  = getOwner()->getManager();
        const RigidBodyComponent* pRigid    = pManager != nullptr ? pManager->resolveComponent( _rigidBody ) : nullptr;
        const bool                bHasInput = pScene != nullptr && pRigid != nullptr && pManager != nullptr;
        if ( bHasInput == false || pRigid->getBodyType() != PhysicsBodyType::Dynamic )
            return;
        const PhysicsBodyHandle body = pRigid->getBodyHandle();
        if ( body.isValid() == false || pScene->isBodyValid( body ) == false )
            return;

        float3     bodyPosition{};
        quaternion bodyRotation{};
        if ( pScene->getBodyTransform( body, bodyPosition, bodyRotation ) == false )
            return;
        const PhysicsSettings* pSettings        = physics.findSettings();
        const float3           gravity          = pSettings != nullptr ? pSettings->_gravity : PhysicsSubsystem::getConfiguredGravity();
        const float32          gravityMagnitude = gravity.getLength();
        if ( gravityMagnitude <= 0.0f )
            return;
        const float3 up              = gravity * ( -1.0f / gravityMagnitude );
        const float3 linearVelocity  = pScene->getLinearVelocity( body );
        const float3 angularVelocity = pScene->getAngularVelocity( body );

        for ( const BuoyancyPontoon& pontoon : _listPontoon )
        {
            const float3        offset = float3::transform( pontoon._localPosition, bodyRotation );
            const float3        center = bodyPosition + offset;
            WaterBodyComponent* pWater = WaterBodyComponent::findWaterAt( *pManager, center._x, center._z );
            float32             surfaceHeight{ 0.0f };
            float3              flowVelocity{};
            // 높이와 흐름을 한 번에 구한다 — 따로 물으면 기준면 찾기(강은 모든 구간)를 폰툰마다 한 번 더 했다.
            if ( pWater == nullptr || pWater->computeSurfaceAndFlow( center._x, center._z, surfaceHeight, flowVelocity ) == false )
                continue;
            const float32 fraction = pontoon.computeSubmergedFraction( surfaceHeight - center._y );
            if ( fraction <= 0.0f )
                continue;
            ++_submergedPontoonCount;
            const float32 buoyantForce  = pontoon.computeBuoyantForce( fraction, _waterDensity, gravityMagnitude );
            const float3  pointVelocity = linearVelocity + angularVelocity.cross( offset ) - flowVelocity;
            const float3  force         = up * buoyantForce - pointVelocity * ( _linearDrag * fraction );
            pScene->addImpulseAtPoint( body, force * fixedDeltaTime, center );
        }
    }

    void BuoyancyComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        (void)physics;
        _submergedPontoonCount = 0;
    }
} // namespace sw
