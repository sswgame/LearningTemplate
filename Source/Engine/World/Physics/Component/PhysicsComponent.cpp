#include "pch.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepTickList.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    PhysicsComponent::PhysicsComponent( GameObject& owner, PhysicsComponentPhase phase )
        : SceneComponent{ owner }
        , _pScenePhysics{ nullptr }
        , _phaseListIndex{ constant::InvalidIndex::kUint32 }
        , _floorMissingIndex{ constant::InvalidIndex::kUint32 }
        , _syncedTransformVersion{ 0 }
        , _syncedLocalPosition{}
        , _syncedLocalRotation{}
        , _shapeScale{ 1.0f, 1.0f, 1.0f }
        , _phase{ phase }
        , _bRebuildPending{ SW_FALSE }
        , _bStreamingHeld{ SW_FALSE }
        , _bSyncedParented{ SW_FALSE }
        , _bBodyCreated{ SW_FALSE }
        , _bTeleportPending{ false }
        , _spatialEntry{}
    {
    }

    void PhysicsComponent::addToPhaseList( const OwnerKey<ScenePhysicsSubsystem>& /*key*/, vector<PhysicsComponent*>& inoutList )
    {
        SW_ASSERT( _phaseListIndex == constant::InvalidIndex::kUint32 ); // `onRegister` 와 `onUnregister` 는 짝으로 한 번씩 불린다
        _phaseListIndex = static_cast<uint32>( inoutList.size() );
        inoutList.push_back( this );
    }

    bool PhysicsComponent::removeFromPhaseList( const OwnerKey<ScenePhysicsSubsystem>& /*key*/, vector<PhysicsComponent*>& inoutList )
    {
        if ( _phaseListIndex == constant::InvalidIndex::kUint32 )
            return false;
        SW_ASSERT( inoutList[_phaseListIndex] == this );
        VectorUtil::removeAtSwapTracked( inoutList, *this, &PhysicsComponent::_phaseListIndex, constant::InvalidIndex::kUint32 );
        return true;
    }

    void PhysicsComponent::addToFloorMissingList( const OwnerKey<ScenePhysicsSubsystem>& /*key*/, vector<PhysicsComponent*>& inoutList )
    {
        SW_ASSERT( _floorMissingIndex == constant::InvalidIndex::kUint32 );
        _floorMissingIndex = static_cast<uint32>( inoutList.size() );
        inoutList.push_back( this );
    }

    void PhysicsComponent::removeFromFloorMissingList( const OwnerKey<ScenePhysicsSubsystem>& /*key*/, vector<PhysicsComponent*>& inoutList )
    {
        if ( _floorMissingIndex == constant::InvalidIndex::kUint32 )
            return;
        SW_ASSERT( inoutList[_floorMissingIndex] == this );
        VectorUtil::removeAtSwapTracked( inoutList, *this, &PhysicsComponent::_floorMissingIndex, constant::InvalidIndex::kUint32 );
    }

    PhysicsTransformChange PhysicsComponent::consumeTransformChange()
    {
        if ( getWorldTransformVersion() == _syncedTransformVersion )
            return PhysicsTransformChange{};
        const bool             bWhole = _syncedTransformVersion == 0 || _bSyncedParented || getParent() != nullptr; // 처음이거나 부모 아래
        PhysicsTransformChange change = bWhole ? PhysicsTransformChange::makeAll() : PhysicsTransformChange{};
        if ( bWhole == false )
        {
            const float3 position  = getLocalPosition();
            const float3 rotation  = getLocalRotation();
            change._bAny           = SW_TRUE;
            change._bPlanePosition = position._x != _syncedLocalPosition._x || position._y != _syncedLocalPosition._y ? SW_TRUE : SW_FALSE;
            change._bDepth         = position._z != _syncedLocalPosition._z ? SW_TRUE : SW_FALSE;
            change._bTilt          = rotation._x != _syncedLocalRotation._x || rotation._y != _syncedLocalRotation._y ? SW_TRUE : SW_FALSE;
            change._bPlaneAngle    = rotation._z != _syncedLocalRotation._z ? SW_TRUE : SW_FALSE;
        }
        markTransformSynced();
        return change;
    }

    bool PhysicsComponent::absorbWorldOriginShift( const float3& delta )
    {
        const bool bNotComparable   = _syncedTransformVersion == 0 || _bSyncedParented || getParent() != nullptr;
        const bool bPositionDiffers = bNotComparable || getLocalPosition() != _syncedLocalPosition + delta;
        if ( bPositionDiffers || getLocalRotation() != _syncedLocalRotation )
            return false;
        markTransformSynced();
        (void)consumeTeleport();
        return true;
    }

    void PhysicsComponent::markTransformSynced()
    {
        _syncedTransformVersion = getWorldTransformVersion();
        _syncedLocalPosition    = getLocalPosition();
        _syncedLocalRotation    = getLocalRotation();
        _bSyncedParented        = getParent() != nullptr;
    }

    void PhysicsComponent::markBodyCreated()
    {
        const GameObject& owner    = getOwner();
        const bool        bNoScene = _pScenePhysics == nullptr;
        if ( _bBodyCreated || bNoScene )
            return;
        _bBodyCreated = true;
        _pScenePhysics->markObjectSpawned( OwnerKey<PhysicsComponent>{}, owner.getObjectID() );
    }

    const SpatialGridLayerDesc& PhysicsComponent::getCharacterSpatialLayer()
    {
        static const SpatialGridLayerDesc kLayer{ "PhysicsCharacter3D", WorldPlane::XZ, 1 };
        return kLayer;
    }

    const SpatialGridLayerDesc& PhysicsComponent::getBodySpatialLayer()
    {
        static const SpatialGridLayerDesc kLayer{ "PhysicsBody3D", WorldPlane::XZ, 1 };
        return kLayer;
    }

    void PhysicsComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pScenePhysics = &manager.getSubsystem<sw::ScenePhysicsSubsystem>();
        _pScenePhysics->registerComponent( *this );
        _bBodyCreated = false;
        // 3D 캐릭터 · 강체는 지역 같은 공간 질의의 후보다 — 씬을 훑지 않게 등록 동안 공간 색인에 올린다(점, 반 크기 0).
        const SpatialGridLayerDesc* pLayer = TypeCastUtil::castTo<CharacterControllerComponent>( this ) != nullptr ? &getCharacterSpatialLayer()
                                           : TypeCastUtil::castTo<RigidBodyComponent>( this ) != nullptr           ? &getBodySpatialLayer()
                                                                                                                   : nullptr;
        if ( pLayer != nullptr )
            _spatialEntry = manager.getSubsystem<SceneSpatialGridSubsystem>().add( *pLayer, *this, *this, 0.0f );
    }

    void PhysicsComponent::onUnregister( GameObjectManager& manager )
    {
        if ( _pScenePhysics != nullptr )
        {
            releasePhysics( *_pScenePhysics );
            _pScenePhysics->unregisterComponent( *this );
        }
        (void)manager.getFixedStepTickList().remove( *this );
        _pScenePhysics = nullptr;
        manager.getSubsystem<SceneSpatialGridSubsystem>().remove( _spatialEntry );
        SceneComponent::onUnregister( manager );
    }

    void PhysicsComponent::onEndPlay()
    {
        if ( _pScenePhysics != nullptr )
            releasePhysics( *_pScenePhysics );
        SceneComponent::onEndPlay();
    }

    void PhysicsComponent::onTeleported( TeleportType type )
    {
        SceneComponent::onTeleported( type );
        _bTeleportPending.store( true, std::memory_order_release );
        if ( type == TeleportType::ResetPhysics )
            resetMotion();
    }

    void PhysicsComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        _bRebuildPending = true;
    }

    bool PhysicsComponent::isShapeScaleStale( const float3& worldScale ) const
    {
        const float3 delta{ worldScale._x - _shapeScale._x, worldScale._y - _shapeScale._y, worldScale._z - _shapeScale._z };
        // 배율에 비례한 허용치다. 회전한 월드 행렬을 풀면 축 길이가 몇 ulp 흔들려, 절대 `kEpsilon` 으로는 배율 큰 회전 바디를 프레임마다 다시 짓는다.
        const float3 limit{ MathUtil::kLooseEpsilon * MathUtil::max( 1.0f, MathUtil::abs( _shapeScale._x ) ),
                            MathUtil::kLooseEpsilon * MathUtil::max( 1.0f, MathUtil::abs( _shapeScale._y ) ),
                            MathUtil::kLooseEpsilon * MathUtil::max( 1.0f, MathUtil::abs( _shapeScale._z ) ) };
        return MathUtil::abs( delta._x ) > limit._x || MathUtil::abs( delta._y ) > limit._y || MathUtil::abs( delta._z ) > limit._z;
    }

    void PhysicsComponent::registerFixedStepFunction( GameObjectManager& manager, FixedStepGroup group, FixedStepBatchFunction pFunction )
    {
        // 차례는 단계 버킷 안의 등록 차례다(바디 → 관절 → 캐릭터) — 컴포넌트마다 `onRegister` 에서 넣으므로 예전 단계 목록과 같은 차례다.
        if ( manager.getFixedStepTickList().addFunction( *this, group, getFixedStepPhase(), pFunction ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsComponent.FixedStepTwice", "Physics component registered fixed step group %# twice - the later method is ignored",
                             static_cast<uint32>( group ) );
        }
    }

    TickPhase PhysicsComponent::getFixedStepPhase() const
    {
        switch ( _phase )
        {
            case PhysicsComponentPhase::Body:
                return TickPhase::Early;
            case PhysicsComponentPhase::Joint:
                return TickPhase::Normal; // 관절은 바디가 있어야 만든다
            case PhysicsComponentPhase::Character:
                return TickPhase::Late;
            case PhysicsComponentPhase::Count:
                break;
        }
        FatalFormat::reportFatalError( "PhysicsComponent: unknown physics phase %#", static_cast<uint32>( _phase ) );
        return TickPhase::Early;
    }

    bool PhysicsComponent::isSimulated() const
    {
        return hasBegunPlay() && isActiveInHierarchy() && isPendingDestroy() == false && _bStreamingHeld == false;
    }

    bool PhysicsComponent::readWorldPose( const SceneComponent& component, float3& outPosition, quaternion& outRotation, float3& outScale )
    {
        float3     position{};
        quaternion rotation{};
        float3     scale{};
        // 행렬 축 길이로 지은 셰이프는 회전한 채 다시 지으면(키 복원) 처음 지은 바디와 크기 · 관성이 ulp 만큼 달라 다음 스텝부터 갈린다.
        if ( component.decomposeWorldMatrix( position, rotation, scale ) == false )
        {
            const hashed_string name = component.getOwnerName();
            SW_LOG_ERROR_ONCE_FOR_ID( "PhysicsComponent.ZeroWorldScale", string_view( name.c_str(), name.size() ),
                                      "'%#' has a zero world scale axis (%#, %#, %#) - physics skips it until the scale is non-zero", name.c_str(), scale._x, scale._y,
                                      scale._z );
            return false;
        }
        outPosition = position;
        outRotation = rotation.normalized();
        outScale    = scale;
        return true;
    }

    void PhysicsComponent::writeWorldPose( SceneComponent& component, const float3& position, const quaternion& rotation, const float3& scale )
    {
#if defined( SW_DO_CHECKS )
        // 시뮬레이션이 낸 NaN(벌어진 구속 · 0 질량)을 트랜스폼 탓으로 보지 않게 물리 이름으로 먼저 알린다(언리얼 `DiagnosticCheckNaN`).
        const bool bFinitePose = position.isFinite() && rotation.isFinite() && scale.isFinite();
        if ( bFinitePose == false )
        {
            const hashed_string name = component.getOwnerName();
            SW_LOG_ERROR_ONCE_FOR_ID( "PhysicsComponent.NonFiniteBodyPose", name.view(),
                                      "Physics wrote a non-finite pose to '%#' (position %#, %#, %#; rotation %#, %#, %#, %#) - check the body's mass, constraints and applied forces",
                                      name.c_str(), position._x, position._y, position._z, rotation._x, rotation._y, rotation._z, rotation._w );
        }
#endif
        // 부모가 없으면 월드가 곧 로컬이다 — 행렬을 만들어 다시 분해하지 않는다(동적 바디 대부분이 루트에 있다).
        if ( component.getParent() == nullptr )
        {
            component.setLocalPosition( position );
            component.setLocalRotation( rotation.getEulerAngles() );
            component.setLocalScale( scale );
            return;
        }
        component.setWorldTransform( float4x4::makeTrs( position, rotation, scale ) );
    }

    float32 PhysicsComponent::getAngle2D( const quaternion& rotation )
    {
        return 2.0f * MathUtil::atan2( rotation._z, rotation._w );
    }

    quaternion PhysicsComponent::makeRotation2D( float32 angle )
    {
        return quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, angle );
    }

    PhysicsShapeScale PhysicsComponent::computeShapeScale3D( const float3& scale )
    {
        const float3      absScale{ MathUtil::abs( scale._x ), MathUtil::abs( scale._y ), MathUtil::abs( scale._z ) };
        PhysicsShapeScale result{};
        result._halfExtents   = absScale;
        result._radius        = MathUtil::max( absScale._x, absScale._z );
        result._sphereRadius  = MathUtil::max( result._radius, absScale._y );
        result._capsuleRadius = result._radius;
        result._halfHeight    = absScale._y;
        return result;
    }

    PhysicsShapeScale PhysicsComponent::computeShapeScale2D( const float3& scale )
    {
        const float32     absX = MathUtil::abs( scale._x );
        const float32     absY = MathUtil::abs( scale._y );
        PhysicsShapeScale result{};
        result._halfExtents   = float3{ absX, absY, 1.0f };
        result._radius        = MathUtil::max( absX, absY );
        result._sphereRadius  = result._radius;
        result._capsuleRadius = absX;
        result._halfHeight    = absY;
        return result;
    }

    PhysicsShapeDesc3D PhysicsComponent::makeScaledShape( const PhysicsShapeDesc3D& shape, const float3& scale )
    {
        const PhysicsShapeScale shapeScale = computeShapeScale3D( scale );
        PhysicsShapeDesc3D      scaled     = shape;
        scaled._halfExtents                = float3::multiply( shape._halfExtents, shapeScale._halfExtents );
        scaled._radius                     = shape._radius * ( shape.hasUniformRadius() ? shapeScale._sphereRadius : shapeScale._radius );
        scaled._halfHeight                 = shape._halfHeight * shapeScale._halfHeight;
        scaled._localPosition              = float3::multiply( shape._localPosition, scale );
        for ( float3& point : scaled._listPoint )
        {
            point = float3::multiply( point, scale );
        }
        return scaled;
    }

    PhysicsShapeDesc2D PhysicsComponent::makeScaledShape( const PhysicsShapeDesc2D& shape, const float3& scale )
    {
        const PhysicsShapeScale shapeScale = computeShapeScale2D( scale );
        PhysicsShapeDesc2D      scaled     = shape;
        scaled._halfExtents                = float2{ shape._halfExtents._x * shapeScale._halfExtents._x, shape._halfExtents._y * shapeScale._halfExtents._y };
        scaled._radius                     = shape._radius * ( shape._type == PhysicsShapeType2D::Capsule ? shapeScale._capsuleRadius : shapeScale._radius );
        scaled._halfHeight                 = shape._halfHeight * shapeScale._halfHeight;
        scaled._localPosition              = float2{ shape._localPosition._x * scale._x, shape._localPosition._y * scale._y };
        for ( float2& point : scaled._listPoint )
        {
            point = float2{ point._x * scale._x, point._y * scale._y };
        }
        return scaled;
    }
} // namespace sw
