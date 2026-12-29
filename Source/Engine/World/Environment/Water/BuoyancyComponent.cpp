#include "pch.h"

#include "Engine/World/Environment/Water/BuoyancyComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BuoyancyComponentInternal
        {
            static constexpr float32 kCapRadiusScale    = 3.0f; ///< 구 관의 부피 πh²(3r − h) / 3 을 구의 부피 4πr³ / 3 으로 나눈 비 h²(3r − h) / (4r³)
            static constexpr float32 kSphereVolumeScale = 4.0f;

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
        return height * height * ( BuoyancyComponentInternal::kCapRadiusScale * radius - height ) / ( BuoyancyComponentInternal::kSphereVolumeScale * radius * radius * radius );
    }

    float32 BuoyancyPontoon::computeBuoyantForce( float32 submergedFraction, float32 waterDensity, float32 gravityMagnitude ) const
    {
        const float32 radius       = _radius;
        const float32 sphereVolume = PhysicsShapeDesc3D::VolumeSamples::kSphereVolumeFactor * radius * radius * radius;
        return waterDensity * gravityMagnitude * sphereVolume * submergedFraction;
    }

    uint32 BuoyancyPontoon::makeShapePontoons( const PhysicsShapeDesc3D& shape, BuoyancyPontoon ( &outArrPontoon )[PhysicsShapeDesc3D::VolumeSamples::kMaxCount] )
    {
        const PhysicsShapeDesc3D::VolumeSamples samples = shape.makeVolumeSamples();
        if ( samples._volume <= 0.0f || samples._count == 0 )
            return 0;
        const float32  radius     = MathUtil::pow( samples._volume / ( PhysicsShapeDesc3D::VolumeSamples::kSphereVolumeFactor * static_cast<float32>( samples._count ) ), 1.0f / 3 );
        const float4x4 shapeLocal = float4x4::makeTrs( shape._localPosition, shape._localRotation, float3{ 1, 1, 1 } );
        for ( uint32 index = 0; index < samples._count; ++index )
        {
            outArrPontoon[index]._localPosition = float3::transform( samples._arrOffset[index], shapeLocal );
            outArrPontoon[index]._radius        = radius;
        }
        return samples._count;
    }

    bool WaterForceStep::initialize( const ScenePhysicsSubsystem& physics, float32 gravityFactor, size_t pontoonCount )
    {
        const PhysicsSettings* pSettings = physics.findSettings();
        const float3           gravity   = pSettings != nullptr ? pSettings->_gravity : PhysicsSubsystem::getConfiguredGravity();
        const float32          length    = gravity.getLength();
        if ( length <= 0.0f || pontoonCount == 0 )
            return false;
        _up               = gravity * ( -1.0f / length );
        _gravityMagnitude = length * gravityFactor;
        // 저항 충격량 상한(kg)이다. 넘으면 속도가 뒤집혀 걸음마다 커진다(`BuoyancyComponentInternal::kDragMassFraction`).
        _dragLimit = BuoyancyComponentInternal::kDragMassFraction * _pScene->getBodyMass( _body ) / static_cast<float32>( pontoonCount );
        return true;
    }

    uint32 WaterForceStep::applyPontoons( const BuoyancyPontoon* pPontoon, size_t count, float32 waterDensity, float32 linearDrag, const float32* pFlood ) const
    {
        const float3 linearVelocity  = _pScene->getLinearVelocity( _body );
        const float3 angularVelocity = _pScene->getAngularVelocity( _body );
        uint32       submergedCount  = 0;
        for ( size_t index = 0; index < count; ++index )
        {
            const BuoyancyPontoon& pontoon = pPontoon[index];
            const float3           offset  = float3::transform( pontoon._localPosition, _bodyRotation );
            const float3           center  = _bodyPosition + offset;
            float32                surfaceHeight{ 0.0f };
            float3                 flowVelocity{};
            if ( WaterBodyComponent::findSurfaceAt( *_pManager, center, surfaceHeight, flowVelocity ) == nullptr )
                continue;
            const float32 fraction = pontoon.computeSubmergedFraction( surfaceHeight - center._y );
            if ( fraction <= 0.0f )
                continue;
            ++submergedCount;
            const float32 lost          = pFlood != nullptr ? pFlood[index] : 0.0f;
            const float32 buoyantForce  = pontoon.computeBuoyantForce( fraction, waterDensity, _gravityMagnitude ) * ( 1.0f - lost );
            const float3  pointVelocity = linearVelocity + angularVelocity.cross( offset ) - flowVelocity;
            const float32 dragRate      = MathUtil::min( linearDrag * fraction * _fixedDeltaTime, _dragLimit );
            _pScene->addImpulseAtPoint( _body, _up * ( buoyantForce * _fixedDeltaTime ) - pointVelocity * dragRate, center );
        }
        return submergedCount;
    }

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
        WaterForceStep step{ pScene, pManager, body, bodyPosition, bodyRotation };
        step._fixedDeltaTime = fixedDeltaTime;
        if ( step.initialize( physics, 1.0f, _listPontoon.size() ) == false )
            return;
        const float32* pFlood  = _listFlood.size() == _listPontoon.size() ? _listFlood.data() : nullptr;
        _submergedPontoonCount = step.applyPontoons( _listPontoon.data(), _listPontoon.size(), _waterDensity, _linearDrag, pFlood );
    }

    void BuoyancyComponent::setPontoonFlood( uint32 index, float32 ratio )
    {
        if ( index >= _listPontoon.size() )
            return;
        _listFlood.resize( _listPontoon.size(), 0.0f );
        _listFlood[index] = MathUtil::saturate( ratio );
    }

    void BuoyancyComponent::releasePhysics( ScenePhysicsSubsystem& /*physics*/ )
    {
        _submergedPontoonCount = 0;
    }
} // namespace sw
