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
            static constexpr float32 kSphereVolume     = 4.0f / 3.0f * MathUtil::kPi; ///< 반지름³ 에 곱하는 구 부피 계수
            static constexpr float32 kHalf             = 0.5f;                        ///< 점 상자의 반 크기, 등분한 칸의 중심(반 크기의 절반)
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
        const float32 sphereVolume = BuoyancyComponentInternal::kSphereVolume * radius * radius * radius;
        return waterDensity * gravityMagnitude * sphereVolume * submergedFraction;
    }

    uint32 BuoyancyPontoon::makeShapePontoons( const PhysicsShapeDesc3D& shape, BuoyancyPontoon ( &outArrPontoon )[kMaxShapePontoonCount] )
    {
        float3  halfExtents = shape._halfExtents;
        float32 volume      = 0.0f;
        uint32  count       = 0;
        float3  arrOffset[kMaxShapePontoonCount]{};
        switch ( shape._type )
        {
            case PhysicsShapeType3D::Sphere:
            {
                volume = BuoyancyComponentInternal::kSphereVolume * shape._radius * shape._radius * shape._radius;
                count  = 1;
                break;
            }
            case PhysicsShapeType3D::Capsule:
            {
                const float32 radius = shape._radius;
                volume               = radius * radius * ( MathUtil::kPi * 2 * shape._halfHeight + BuoyancyComponentInternal::kSphereVolume * radius );
                count                = 2;
                arrOffset[0]         = float3{ 0.0f, BuoyancyComponentInternal::kHalf * shape._halfHeight, 0.0f };
                arrOffset[1]         = -arrOffset[0];
                break;
            }
            case PhysicsShapeType3D::ConvexHull:
            {
                // shortcut: 껍질 부피 대신 점 상자의 절반으로 본다. 껍질 뜨기가 어긋나면 백엔드의 질량 속성(부피)을 읽는다.
                float3 low{};
                float3 high{};
                for ( size_t index = 0; index < shape._listPoint.size(); ++index )
                {
                    const float3& point = shape._listPoint[index];
                    low                 = index == 0 ? point : float3{ MathUtil::min( low._x, point._x ), MathUtil::min( low._y, point._y ), MathUtil::min( low._z, point._z ) };
                    high                = index == 0 ? point : float3{ MathUtil::max( high._x, point._x ), MathUtil::max( high._y, point._y ), MathUtil::max( high._z, point._z ) };
                }
                const float3 size = high - low;
                halfExtents       = size * BuoyancyComponentInternal::kHalf;
                volume            = size._x * size._y * size._z / 2; // 점 상자 부피의 절반
                count             = kMaxShapePontoonCount;
                break;
            }
            case PhysicsShapeType3D::Box:
            {
                volume = 2 * halfExtents._x * ( 2 * halfExtents._y ) * ( 2 * halfExtents._z );
                count  = kMaxShapePontoonCount;
                break;
            }
            case PhysicsShapeType3D::TriangleMesh:
            {
                break; // 동적 바디가 쓸 수 없는 모양이다
            }
        }
        if ( volume <= 0.0f || count == 0 )
            return 0;
        if ( count == kMaxShapePontoonCount )
        {
            // 가장 짧은 축을 뺀 두 축의 1/2 자리 넷 — 눕거나 기운 판자가 바로 서는 회전이 생긴다.
            const bool bShortX = halfExtents._x < halfExtents._y && halfExtents._x < halfExtents._z;
            const bool bShortZ = bShortX == false && halfExtents._z < halfExtents._y;
            for ( uint32 index = 0; index < kMaxShapePontoonCount; ++index )
            {
                const float32 signA = ( index & 1u ) != 0 ? BuoyancyComponentInternal::kHalf : -BuoyancyComponentInternal::kHalf;
                const float32 signB = ( index & 2u ) != 0 ? BuoyancyComponentInternal::kHalf : -BuoyancyComponentInternal::kHalf;
                if ( bShortX )
                    arrOffset[index] = float3{ 0.0f, signA * halfExtents._y, signB * halfExtents._z };
                else if ( bShortZ )
                    arrOffset[index] = float3{ signA * halfExtents._x, signB * halfExtents._y, 0.0f };
                else
                    arrOffset[index] = float3{ signA * halfExtents._x, 0.0f, signB * halfExtents._z };
            }
        }
        const float32  radius     = MathUtil::pow( volume / ( BuoyancyComponentInternal::kSphereVolume * static_cast<float32>( count ) ), 1.0f / 3 );
        const float4x4 shapeLocal = float4x4::makeTrs( shape._localPosition, shape._localRotation, float3{ 1, 1, 1 } );
        for ( uint32 index = 0; index < count; ++index )
        {
            outArrPontoon[index]._localPosition = float3::transform( arrOffset[index], shapeLocal );
            outArrPontoon[index]._radius        = radius;
        }
        return count;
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
            if ( WaterBodyComponent::findSurfaceAt( *_pManager, center._x, center._z, surfaceHeight, flowVelocity ) == nullptr )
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
