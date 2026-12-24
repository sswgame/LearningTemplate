#include "pch.h"

#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Core/Concurrency/SpinLock.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct RigidBodyComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "RBST" };
            /** @brief 감쇠 기본값입니다(Jolt `BodyCreationSettings` 의 기본 감쇠). */
            static constexpr float32 kDefaultDamping = 0.05f;
        };
    } // namespace
} // namespace sw

namespace sw
{
    RigidBodySocketPhysics::RigidBodySocketPhysics( RigidBodyComponent& owner )
        : _owner{ owner }
    {
    }

    void RigidBodySocketPhysics::beginPhysics( const float4x4& /*worldTransform*/, const float3& linearVelocity )
    {
        // 부착이 이미 그 자리에 놓았다(월드 자리를 지켜 뗐다) — 바디는 순간이동 없이 동적으로 바뀌고 시작 속도를 받는다.
        _owner.setBodyType( PhysicsBodyType::Dynamic );
        _owner.setLinearVelocity( linearVelocity );
        _owner.wake();
    }

    void RigidBodySocketPhysics::endPhysics()
    {
        _owner.setLinearVelocity( float3{} );
        _owner.setAngularVelocity( float3{} );
        _owner.setBodyType( PhysicsBodyType::Kinematic );
    }

    bool RigidBodySocketPhysics::findBodyWorldTransform( float4x4& outWorldTransform ) const
    {
        if ( _owner.getBodyHandle().isValid() == false )
            return false;
        outWorldTransform = _owner.getWorldMatrix();
        return true;
    }

    RigidBodyComponent::RigidBodyComponent( GameObject& owner )
        : RigidBodyBaseComponent{ owner, RigidBodyComponentInternal::kDefaultDamping }
        , _motion{ *this }
        , _socketPhysics{ *this }
        , _pendingField{}
        , _frameField{}
    {
    }

    void RigidBodyComponent::setShapes( const vector<PhysicsShapeDesc3D>& listShape )
    {
        _listShape = listShape;
        requestRebuild();
    }

    void RigidBodyComponent::setShape( const PhysicsShapeDesc3D& shape )
    {
        _listShape.assign( 1, shape );
        requestRebuild();
    }

    void RigidBodyComponent::applyPhysicsField( const PhysicsFieldSample& sample )
    {
        if ( getOwner().isSteppedOut() )
            return; // 가속 · 흐름은 합이다(`PhysicsFieldSample::combine`)
        // 필드도 명령과 같은 칸 잠금 아래다(`_pendingField` 설명).
        ScopedLock<SpinLock> lock{ _motion.getCommandLock() };
        _pendingField.combine( sample );
    }

    float32 RigidBodyComponent::computeRelativeDensity( const ScenePhysicsSubsystem& physics ) const
    {
        // 부르는 곳(`computeFieldForce`)은 3D 씬과 살아 있는 바디가 있을 때만 온다. 씬은 물리 설정으로 서고, 바디는 재질 이름을 풀지 못하면
        // 만들어지지 않는다(`PhysicsSettings::resolveMaterial` 이 오류를 남긴다). 그래서 설정 · 재질이 없으면 앞에서 이미 멈췄어야 한다.
        const PhysicsSettings* pSettings = physics.findSettings();
        SW_ASSERT( pSettings != nullptr && "RigidBodyComponent: 3D 씬이 있는데 물리 설정이 없다" );
        const PhysicsMaterialDef* pMaterial = pSettings->resolveMaterial( getMaterial(), hashed_string{} );
        SW_ASSERT( pMaterial != nullptr && "RigidBodyComponent: 바디는 섰는데 재질을 물리 설정에서 찾지 못했다" );
        return pMaterial->_density / PhysicsMaterialDef::kWaterDensity;
    }

    void RigidBodyComponent::serializeState( StateIO& io )
    {
        _motion.serializeState( io, RigidBodyComponentInternal::kStateFormat );
    }

    void RigidBodyComponent::foldStateHash( Hasher& inoutBuilder ) const
    {
        RigidBodyBaseComponent::foldStateHash( inoutBuilder );
        _motion.foldStateHash( inoutBuilder );
    }

    bool RigidBodyComponent::computeStreamingBounds( AABB& outBox ) const
    {
        const float4x4 world  = getWorldMatrix();
        AABB           bounds = AABB::empty();
        for ( const PhysicsShapeDesc3D& shape : _listShape )
        {
            float3 halfExtents{};
            switch ( shape._type )
            {
                case PhysicsShapeType3D::Box:
                {
                    halfExtents = shape._halfExtents;
                    break;
                }
                case PhysicsShapeType3D::Sphere:
                {
                    halfExtents = float3{ shape._radius, shape._radius, shape._radius };
                    break;
                }
                case PhysicsShapeType3D::Capsule:
                {
                    halfExtents = float3{ shape._radius, shape._halfHeight + shape._radius, shape._radius };
                    break;
                }
                case PhysicsShapeType3D::ConvexHull:
                case PhysicsShapeType3D::TriangleMesh:
                {
                    break; // 점으로 잰다
                }
            }
            const float4x4 shapeWorld = float4x4::makeTrs( shape._localPosition, shape._localRotation, float3{ 1.0f, 1.0f, 1.0f } ) * world;
            for ( const float3& point : shape._listPoint )
            {
                const float3 worldPoint = float3::transform( point, shapeWorld );
                bounds                  = bounds.unionWith( AABB{ worldPoint, worldPoint } );
            }
            if ( halfExtents._x > 0.0f )
            {
                bounds = bounds.unionWith( AABB{
                    float3{ -halfExtents._x, -halfExtents._y, -halfExtents._z },
                    halfExtents
                }
                                               .transformedBy( shapeWorld ) );
            }
        }
        if ( bounds.isValid() == false )
            return false;
        outBox = bounds;
        return true;
    }

    void RigidBodyComponent::collectStreamingFloorShapes( const float3& scale, vector<PhysicsShapeDesc3D>& outListShape ) const
    {
        for ( const PhysicsShapeDesc3D& shape : _listShape )
        {
            if ( shape._type != PhysicsShapeType3D::TriangleMesh )
                outListShape.push_back( PhysicsComponent::makeScaledShape( shape, scale ) );
        }
    }

    void RigidBodyComponent::appendStaticBodies3D( const ScenePhysicsSubsystem& physics, vector<PhysicsBodyDesc3D>& outListBody ) const
    {
        const bool bStaticBlocker = getBodyType() == PhysicsBodyType::Static && isTrigger() == false && _listShape.empty() == false;
        if ( bStaticBlocker == false )
            return;
        float3     position{};
        quaternion rotation{};
        float3     scale{};
        if ( PhysicsComponent::readWorldPose( *this, position, rotation, scale ) == false )
            return; // 배율 0 — 셰이프를 지을 수 없다(`readWorldPose` 가 알렸다)
        const optional<uint8> layer = physics.resolveLayer( getLayer() );
        if ( layer.has_value() == false )
            return; // 프로필 이름이 없거나 틀렸다(`resolveLayer` 가 알렸다)
        outListBody.push_back( _motion.makeBodyDesc( span<const PhysicsShapeDesc3D>{ _listShape.data(), _listShape.size() }, *layer, position, rotation, scale ) );
    }

    void RigidBodyComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( &traveler != &getOwner() || getBodyType() != PhysicsBodyType::Dynamic )
            return;
        _motion.setLinearVelocity( link.mapDirection( _motion.getLinearVelocity() ) );
        _motion.setAngularVelocity( link.mapDirection( _motion.getAngularVelocity() ) );
    }

    void RigidBodyComponent::onRegister( GameObjectManager& manager )
    {
        RigidBodyBaseComponent::onRegister( manager );
        registerFixedStep<&RigidBodyComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&RigidBodyComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        registerFixedStep<&RigidBodyComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
    }

    void RigidBodyComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        IPhysicsScene3D* pScene = _motion.beginFrame( context.getPhysics(), span<const PhysicsShapeDesc3D>{ _listShape.data(), _listShape.size() } );
        if ( pScene == nullptr )
            return;
        {
            ScopedLock<SpinLock> lock{ _motion.getCommandLock() };
            _frameField   = _pendingField; // 이번 게임 프레임의 필드 — 스텝이 없는 프레임이 끼어도 두 번 쌓이지 않는다
            _pendingField = PhysicsFieldSample{};
        }
        // 바람 · 방사형 충격(지역 필드는 위 `applyPhysicsField` 로 이미 받았다).
        const GameObjectManager* const pManager = findManager();
        if ( pManager != nullptr && getBodyType() == PhysicsBodyType::Dynamic )
            _frameField.combine( pManager->getSubsystem<ForceFieldSubsystem>().computeBodySample( getWorldPosition() ) );
        // 필드 안의 동적 바디는 깨어 있어야 뜨고 흐른다.
        const bool bInField = getBodyType() == PhysicsBodyType::Dynamic && _frameField.hasEffect();
        _motion.applyPendingCommand( *pScene, bInField );
    }

    void RigidBodyComponent::onSimulationStateRestored( ScenePhysicsSubsystem& physics )
    {
        const IPhysicsScene3D* pScene = physics.findScene3D();
        if ( pScene != nullptr )
            _motion.restoreFromBody( *pScene );
    }

    bool RigidBodyComponent::tryGetDynamicBodyPose( const IPhysicsScene3D& scene, PhysicsBodyHandle& outBody, float3& outPosition, quaternion& outRotation ) const
    {
        outBody              = getBodyHandle();
        const bool bLiveBody = outBody.isValid() && scene.isBodyValid( outBody );
        if ( getBodyType() != PhysicsBodyType::Dynamic || bLiveBody == false )
            return false;
        return scene.getBodyTransform( outBody, outPosition, outRotation );
    }

    void RigidBodyComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        IPhysicsScene3D* pScene = _motion.stepKinematic( context );
        if ( pScene == nullptr )
            return;
        if ( _frameField.hasEffect() == false )
        {
            _motion.pushDynamic( *pScene, nullptr );
            return;
        }
        const float3 fieldForce = computeFieldForce( context.getPhysics(), *pScene, context.getFixedDeltaTime().count() );
        _motion.pushDynamic( *pScene, &fieldForce );
    }

    float3 RigidBodyComponent::computeFieldForce( const ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene, float32 fixedDeltaTime ) const
    {
        const PhysicsFieldSample& field         = _frameField;
        const float3              gravity       = scene.getGravity();
        const float32             gravityLength = gravity.getLength();
        const float3              up            = gravityLength > 0.0f ? gravity * ( -1.0f / gravityLength ) : float3{ 0.0f, 1.0f, 0.0f };
        // 백엔드가 이미 중력 × `_gravityFactor` 를 준다 — 필드 배율의 차이만 더한다. 부력은 잠긴 비율 × 유체 밀도 ÷ 바디 밀도만큼 위로 민다.
        float3       acceleration = gravity * ( getGravityFactor() * ( field._gravityScale - 1.0f ) ) + field._acceleration;
        const bool   bOwnUp       = field._gravityUp.getLengthSquared() > MathUtil::kEpsilon;
        const float3 fieldUp      = bOwnUp ? field._gravityUp.normalize() : up;
        if ( bOwnUp ) // 백엔드가 준 장면 중력을 지우고 지역의 방향으로 당긴다
            acceleration = field._acceleration - ( gravity + fieldUp * ( gravityLength * field._gravityScale ) ) * getGravityFactor();
        acceleration = acceleration + fieldUp * field.computeBuoyancy( gravityLength, computeRelativeDensity( physics ) );
        // 저항은 흐름과의 속도 차를 줄인다. 한 스텝에 차이를 넘겨 줄이지 않게 1/dt 로 자른다(진동하지 않는다).
        if ( field._drag > 0.0f && fixedDeltaTime > 0.0f )
            acceleration = acceleration + ( field._flowVelocity - scene.getLinearVelocity( getBodyHandle() ) ) * MathUtil::min( field._drag, 1.0f / fixedDeltaTime );
        return acceleration * scene.getBodyMass( getBodyHandle() );
    }
} // namespace sw

namespace sw
{
    SW_COMPONENT_STATE_CODEC( RigidBodyComponent )
} // namespace sw
