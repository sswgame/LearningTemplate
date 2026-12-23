#include "pch.h"

#include "Engine/World/Environment/Water/BuoyancyComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BuoyancyInternal
        {
            /** @brief 폰툰 하나의 저항 충격량 상한(질량 / 폰툰 수에 대한 비)입니다. 병진은 1 이면 되지만 모서리 폰툰의 회전(관성 ≈ m·a²/3)이 먼저 뒤집혀 1/4 로 둔다. */
            static constexpr float32 kDragMassFraction = 0.25f;
        };
    } // namespace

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
    BuoyancyComponent::BuoyancyComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Joint }
        , _submergedPontoonCount{ 0 }
        , _rigidBody{}
    {
    }

    void BuoyancyComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        const RigidBodyComponent* pRigid = getOwner().getComponent<RigidBodyComponent>();
        _rigidBody                       = pRigid != nullptr ? TComponentHandle<RigidBodyComponent>{ pRigid } : TComponentHandle<RigidBodyComponent>{};
        if ( pRigid == nullptr )
            SW_LOG_ERROR_ID( "Buoyancy.RigidBodyMissing", "Buoyancy on '%#' needs a RigidBodyComponent on the same object - add it before this component", getOwnerName().c_str() );
        registerFixedStep<&BuoyancyComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
    }

    void BuoyancyComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics        = context.getPhysics();
        const float32          fixedDeltaTime = context.getFixedDeltaTime().count();
        _submergedPontoonCount                = 0;
        if ( isSimulated() == false )
            return;
        IPhysicsScene3D*          pScene   = physics.findScene3D();
        const GameObjectManager*  pManager = findManager();
        const RigidBodyComponent* pRigid   = pManager != nullptr ? pManager->resolveComponent( _rigidBody ) : nullptr;
        PhysicsBodyHandle         body{};
        float3                    bodyPosition{};
        quaternion                bodyRotation{};
        const bool                bHasBody = pScene != nullptr && pRigid != nullptr;
        if ( bHasBody == false || pRigid->tryGetDynamicBodyPose( *pScene, body, bodyPosition, bodyRotation ) == false )
            return;
        const PhysicsSettings* pSettings        = physics.findSettings();
        const float3           gravity          = pSettings != nullptr ? pSettings->_gravity : PhysicsSubsystem::getConfiguredGravity();
        const float32          gravityMagnitude = gravity.getLength();
        if ( gravityMagnitude <= 0.0f )
            return;
        const float3 up              = gravity * ( -1.0f / gravityMagnitude );
        const float3 linearVelocity  = pScene->getLinearVelocity( body );
        const float3 angularVelocity = pScene->getAngularVelocity( body );
        // 저항 충격량 상한(kg)이다. 넘으면 속도가 뒤집혀 걸음마다 커진다(`BuoyancyInternal::kDragMassFraction`).
        const float32 dragLimit = _listPontoon.empty() ? 0.0f : BuoyancyInternal::kDragMassFraction * pScene->getBodyMass( body ) / static_cast<float32>( _listPontoon.size() );

        for ( const BuoyancyPontoon& pontoon : _listPontoon )
        {
            const float3 offset = float3::transform( pontoon._localPosition, bodyRotation );
            const float3 center = bodyPosition + offset;
            float32      surfaceHeight{ 0.0f };
            float3       flowVelocity{};
            if ( WaterBodyComponent::findSurfaceAt( *pManager, center._x, center._z, surfaceHeight, flowVelocity ) == nullptr )
                continue;
            const float32 fraction = pontoon.computeSubmergedFraction( surfaceHeight - center._y );
            if ( fraction <= 0.0f )
                continue;
            ++_submergedPontoonCount;
            const float32 buoyantForce  = pontoon.computeBuoyantForce( fraction, _waterDensity, gravityMagnitude );
            const float3  pointVelocity = linearVelocity + angularVelocity.cross( offset ) - flowVelocity;
            const float32 dragRate      = MathUtil::min( _linearDrag * fraction * fixedDeltaTime, dragLimit );
            pScene->addImpulseAtPoint( body, up * ( buoyantForce * fixedDeltaTime ) - pointVelocity * dragRate, center );
        }
    }

    void BuoyancyComponent::releasePhysics( ScenePhysicsSubsystem& /*physics*/ )
    {
        _submergedPontoonCount = 0;
    }
} // namespace sw
