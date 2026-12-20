#include "pch.h"

#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Core/Base/PassKey.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneMoveDispatch.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/Physics/Collision/PhysicsCastHit.h"
#include "Engine/Physics/Component/BoxCollider2DComponent.h"
#include "Engine/Physics/Component/PhysicsComponent.h"
#include "Engine/Physics/Component/RigidBodyBaseComponent.h"
#include "Engine/Physics/IPhysicsDebugRenderer.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsSettings.h"
#include "Engine/Physics/PhysicsSubsystem.h"
#include "Engine/Physics/Scene/PhysicsPoseStorageSubsystem.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Scene/SceneStreamingSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct ScenePhysicsInternal
        {
            static constexpr uint32 kPhaseCount = static_cast<uint32>( PhysicsComponentPhase::Count );

            /**
             * @brief 바닥 스윕의 몸을 줄이는 두께(m)입니다(언리얼 바닥 스윕의 캡슐 반지름 줄임).
             * @details 옆 벽에 닿거나 바닥에 살짝 파고든(접촉 여유) 몸이 시작부터 겹쳐, 받쳐 주지 않는 벽을 바닥으로 보거나 바닥을 놓치지 않게 한다.
             */
            static constexpr float32 kFloorSweepSkin = 0.03f;
            /** @brief 줄인 몸이 원래의 이 비율 아래로는 작아지지 않습니다(작은 파편). */
            static constexpr float32 kFloorSweepMinRatio = 0.5f;
            /** @brief 닿은 면의 법선이 위로 이만큼(cos)은 향해야 받쳐 주는 것으로 봅니다 — 벽(수평 법선)은 받쳐 주지 않는다. */
            static constexpr float32 kFloorSupportMinNormalY = 0.15f;

            /** @brief 몸 모양 @p inoutShape 를 축마다 `kFloorSweepSkin` 만큼 줄입니다(자리는 그대로). */
            static void shrinkForFloorSweep( PhysicsShapeDesc3D& inoutShape )
            {
                const auto shrink = []( float32 extent )
                { return MathUtil::max( extent - kFloorSweepSkin, extent * kFloorSweepMinRatio ); };
                inoutShape._halfExtents = float3{ shrink( inoutShape._halfExtents._x ), shrink( inoutShape._halfExtents._y ), shrink( inoutShape._halfExtents._z ) };
                inoutShape._radius      = shrink( inoutShape._radius );
                if ( inoutShape._listPoint.empty() )
                    return;
                float3 center{};
                for ( const float3& point : inoutShape._listPoint )
                {
                    center = center + point;
                }
                center        = center * ( 1.0f / static_cast<float32>( inoutShape._listPoint.size() ) );
                float32 reach = 0.0f;
                for ( const float3& point : inoutShape._listPoint )
                {
                    reach = MathUtil::max( reach, float3::getDistance( point, center ) );
                }
                const float32 ratio = reach > 0.0f ? shrink( reach ) / reach : 1.0f;
                for ( float3& point : inoutShape._listPoint )
                {
                    point = center + ( point - center ) * ratio;
                }
            }

            /** @brief @p component 의 몸(@p listShape)을 아래로 @p distance 쓸어 받쳐 줄 충돌(위를 보는 면)이 닿으면 true 입니다. */
            [[nodiscard]] static bool hasFloorBelow( const PhysicsComponent& component, const vector<PhysicsShapeDesc3D>& listShape, const float3& position, const quaternion& rotation,
                                                     const IPhysicsScene3D& scene, uint32 layerMask, float32 distance )
            {
                PhysicsQueryFilter filter{};
                filter._ignoreUserData = component.getOwner() != nullptr ? component.getOwner()->getObjectID() : 0; // 제 몸(바디 · 히트 박스)은 바닥이 아니다
                filter._layerMask      = layerMask;
                vector<PhysicsCastHit3D> listHit;
                for ( PhysicsShapeDesc3D shape : listShape )
                {
                    shrinkForFloorSweep( shape );
                    listHit.clear();
                    // 처음 닿는 것 하나가 아니라 바디마다 본다 — 옆 벽에 먼저 닿아도 그 아래 바닥을 찾는다.
                    (void)scene.shapeCastAll( shape, position, rotation, float3{ 0.0f, -1.0f, 0.0f }, distance + kFloorSweepSkin, filter, listHit );
                    for ( const PhysicsCastHit3D& hit : listHit )
                    {
                        if ( hit._normal._y >= kFloorSupportMinNormalY )
                            return true;
                    }
                }
                return false;
            }

            /** @brief @p owner 의 바디 칸에 그 강체 칸 번호를 적습니다(바디가 없으면 아무것도 하지 않는다). */
            template <typename TOwner>
            static void registerOwner( vector<uint32>& listPoseSlot, const TOwner& owner )
            {
                const PhysicsBodyHandle body = owner.getBodyHandle();
                if ( body.isValid() == false )
                    return;
                const uint32 index = body.getSlot().index();
                if ( index >= listPoseSlot.size() )
                    listPoseSlot.resize( static_cast<size_t>( index ) + 1, PhysicsPoseStorageSubsystem::kInvalidSlot );
                listPoseSlot[index] = owner.getPoseSlot();
            }

            /** @brief @p owner 가 자기 바디 칸의 주인이면 지웁니다. */
            template <typename TOwner>
            static void unregisterOwner( vector<uint32>& listPoseSlot, const TOwner& owner )
            {
                const uint32 index = owner.getBodyHandle().getSlot().index();
                if ( index < listPoseSlot.size() && listPoseSlot[index] == owner.getPoseSlot() )
                    listPoseSlot[index] = PhysicsPoseStorageSubsystem::kInvalidSlot;
            }

            /**
             * @brief 제 자리 번호(@p indexMember)를 든 @p item 을 @p list 에서 빼고 끝 원소를 그 자리로 옮깁니다(순서 없음). @p item 의 번호는 @p notRegistered 가 된다.
             * @details 부르는 쪽이 @p item 이 그 자리에 있음을 확인한 뒤 부른다.
             */
            template <typename T>
            static void removeIndexed( vector<T*>& list, T& item, uint32 T::* indexMember, uint32 notRegistered )
            {
                const uint32 index   = item.*indexMember;
                T* const     pMoved  = list.back();
                list[index]          = pMoved;
                pMoved->*indexMember = index;
                list.pop_back();
                item.*indexMember = notRegistered;
            }

            /** @brief 씬보다 먼저 올린 유지 듣는 쪽(@p mapStayListener 의 오브젝트)을 막 만든 @p scene 에 겁니다. */
            template <typename TScene, typename TMap>
            static void applyStayListeners( TScene& scene, const TMap& mapStayListener )
            {
                for ( const auto& [objectID, listListener] : mapStayListener )
                {
                    scene.setContactStayListener( objectID, true );
                }
            }

            /** @brief 받는 쪽 기준의 겹침 정보입니다(진입 · 이탈의 닿은 비율 · 안에서 생김은 부르는 쪽이 채운다). */
            static OverlapInfo makeOverlapInfo( GameObject* pOther, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody, bool bSelfTrigger, bool bOtherTrigger )
            {
                OverlapInfo overlap;
                overlap._pOther        = pOther;
                overlap._selfBody      = selfBody;
                overlap._otherBody     = otherBody;
                overlap._bSelfTrigger  = bSelfTrigger ? SW_TRUE : SW_FALSE;
                overlap._bOtherTrigger = bOtherTrigger ? SW_TRUE : SW_FALSE;
                return overlap;
            }

            /** @brief 받는 쪽 기준의 충돌 정보입니다. */
            static CollisionInfo makeCollisionInfo( GameObject* pOther, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody, const float3& point, const float3& normal,
                                                    const hashed_string& otherSurface, float32 impulse, bool bIs2D )
            {
                CollisionInfo collision;
                collision._pOther       = pOther;
                collision._selfBody     = selfBody;
                collision._otherBody    = otherBody;
                collision._point        = point;
                collision._normal       = normal;
                collision._otherSurface = otherSurface;
                collision._impulse      = impulse;
                collision._bIs2D        = bIs2D;
                return collision;
            }

            /** @brief 접촉 이벤트의 점 · 법선을 3D 로 넓힙니다(2D 는 Z 0). */
            static float3 toFloat3( const float3& value ) { return value; }
            static float3 toFloat3( const float2& value ) { return float3{ value._x, value._y, 0.0f }; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_SCENE_SUBSYSTEM( ScenePhysicsSubsystem, Physics, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::Transform }, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure } ) )
    // 나눠 줄 이벤트는 `ScenePhysicsSubsystem` 가 든다 — 이 서브시스템은 들고 있는 것이 없다.
    SW_SCENE_SUBSYSTEM( ScenePhysicsEventsSubsystem, FlushPostPhysics, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform, SceneDataKind::AnimatorState, SceneDataKind::Navigation }, SceneDataKindSet{}, SceneDataKindSet{} ) )

    struct ScenePhysicsSubsystem::FloorTracking
    {
        SceneMoveConsumer         _moves;         ///< 바닥을 물을 바디 · 캐릭터의 움직임(스트리밍하는 동안만 듣는다)
        vector<SceneComponent*>   _listMoved{};   ///< 이번 프레임에 움직인 것(재사용)
        vector<PhysicsComponent*> _listMissing{}; ///< 바닥 없는 자리에 있는 것 — 컴포넌트가 자기 자리(`_floorMissingIndex`)를 든다
        uint64                    _serial{ 0 };   ///< 마지막으로 본 바닥 번호(`SceneStreamingSubsystem::getFloorSerial`)
        DevCounter                _checkCount;    ///< `getFloorCheckCount`

        explicit FloorTracking( GameObjectManager& manager )
            : _moves{ manager }
        {
        }
    };

    struct ScenePhysicsSubsystem::ContactLog
    {
        RingBuffer<PhysicsContactLogEntry, kContactLogCapacity> _listEntry{};
    };

    ScenePhysicsSubsystem::ScenePhysicsSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _pPhysicsSystem{ findSubsystemFrom<PhysicsSubsystem>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) }
        , _listCollider2D{}
        , _listMovedCollider2D{}
        , _listSweptOverlap2D{}
        , _pScene3D{}
        , _pScene2D{}
        , _stepTimer{}
        , _arrListComponent{}
        , _listBodyPoseSlot3D{}
        , _listBodyPoseSlot2D{}
        , _listFrameEvent3D{}
        , _listFrameEvent2D{}
        , _listStepEventEnd3D{}
        , _listStepEventEnd2D{}
        , _poseRead3D{}
        , _poseRead2D{}
        , _listPoseWrite{}
        , _listCharacterMove3D{}
        , _listTransformWrite{}
        , _listDispatchEvent3D{}
        , _listDispatchEvent2D{}
        , _listDispatchSwept{}
        , _overlapTracker{}
        , _listSpawnedObject{}
        , _listOverlapTransition{}
        , _listOverlapStay{}
        , _mapStayListener{}
        , _mapStayListenerObject{}
        , _listStayTarget{}
        , _pContactLog{ make_unique<ContactLog>() }
        , _stepCount{ 0 }
        , _pendingSimulationState3D{}
        , _mapPendingObjectID{}
        , _pFloor{ make_unique<FloorTracking>( manager ) }
        , _openReadScopeCount{ 0 }
        , _debrisBudget{}
        , _fixedStepOverride{}
        , _bConfigured{ SW_FALSE }
        , _bFrameEventsPending{ SW_FALSE }
        , _bStreamingHolds{ SW_FALSE }
        , _lastStayListenerID{ 0 }
        , _stayListenerSubscriptions{ make_unique<SubscriptionList<>>( SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &ScenePhysicsSubsystem::releaseContactStayListener, this ) ) }
    {
    }

    ScenePhysicsSubsystem::~ScenePhysicsSubsystem()
    {
        onSceneCleared();
    }

    void ScenePhysicsSubsystem::update( GameSeconds deltaTime )
    {
        // 틱만 도는 미리보기 씬은 물리를 끈다(`ScenePreviewPolicy::_bPhysics`).
        if ( _manager.isPhysicsStepEnabled() == false )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics" );
        updateStreamingHolds();
        step( deltaTime );
    }

    void ScenePhysicsSubsystem::updateStreamingHolds()
    {
        const SceneStreamingSubsystem& streaming  = _manager.getSubsystem<SceneStreamingSubsystem>();
        const bool                     bStreaming = streaming.isStreaming();
        FloorTracking&                 floor      = *_pFloor;
        if ( bStreaming == false )
        {
            if ( _bStreamingHolds == SW_FALSE )
                return;
            // 스트리밍이 끝났다 — 쥔 것을 모두 푼다.
            _bStreamingHolds = SW_FALSE;
            trackFloorMoves( false );
            while ( floor._listMissing.empty() == false )
            {
                removeFloorMissing( *floor._listMissing.back() );
            }
            return;
        }
        // 1. 자리마다의 답을 맞춘다 — 움직인 것만, 셀이 오르내렸으면 모두(처음 듣기 시작한 것은 움직인 것에 든다).
        const uint64 floorSerial = streaming.getFloorSerial();
        const bool   bAll        = _bStreamingHolds == SW_TRUE && floorSerial != floor._serial;
        if ( _bStreamingHolds == SW_FALSE )
            trackFloorMoves( true );
        _bStreamingHolds = SW_TRUE;
        floor._serial    = floorSerial;
        floor._moves.takeMoved( floor._listMoved );
        if ( bAll )
        {
            for ( const PhysicsComponentPhase phase : { PhysicsComponentPhase::Body, PhysicsComponentPhase::Character } )
            {
                for ( PhysicsComponent* pComponent : _arrListComponent[static_cast<uint32>( phase )] )
                {
                    refreshFloorMissing( *pComponent, streaming );
                }
            }
        }
        else
        {
            for ( SceneComponent* pComponent : floor._listMoved )
            {
                refreshFloorMissing( static_cast<PhysicsComponent&>( *pComponent ), streaming ); // 듣는 것은 물리 컴포넌트뿐이다
            }
        }
        if ( floor._listMissing.empty() )
            return;
        // 2. 바닥 없는 자리의 것만 받침을 본다.
        // 바닥 셀이 내려간 후보만 몸 모양을 아래로 쓴다(비탈 · 가장자리에 걸친 큰 바디도 자기 몸으로 본다) — 받쳐 줄 충돌(늘 올라 있는 지형 · 정적 바디)이 몸 아래 가까이 있으면 쥐지 않는다(순간이동으로 남겨진 캐릭터가 땅 위에서 서지 않게).
        // 설정이나 3D 씬이 없으면 받쳐 줄 것을 알 수 없다 — 쥔다(떨어지는 것보다 안전하다).
        const PhysicsSettings* const pSettings = findSettings();
        const IPhysicsScene3D* const pQuery    = findScene3D();
        vector<PhysicsShapeDesc3D>   listShape;
        for ( PhysicsComponent* pComponent : floor._listMissing )
        {
            const bool bCandidate = pComponent->needsStreamingFloor(); // 강체의 종류는 실행 중에 바뀐다 — 목록은 자리만 본다
            bool       bSupported = false;
            const bool bCanProbe  = pSettings != nullptr && pQuery != nullptr;
            if ( bCandidate && bCanProbe )
            {
                float3     bodyPosition{};
                quaternion bodyRotation{};
                float3     bodyScale{};
                if ( PhysicsComponent::readWorldPose( *pComponent, bodyPosition, bodyRotation, bodyScale ) )
                {
                    listShape.clear();
                    pComponent->collectStreamingFloorShapes( bodyScale, listShape );
                    bSupported = ScenePhysicsInternal::hasFloorBelow( *pComponent, listShape, bodyPosition, bodyRotation, *pQuery, pSettings->makeGroundQueryLayerMask(),
                                                                      pSettings->_streamingFloorProbeDistance );
                }
            }
            pComponent->_bStreamingHeld = bCandidate && bSupported == false;
        }
    }

    void ScenePhysicsSubsystem::refreshFloorMissing( PhysicsComponent& component, const SceneStreamingSubsystem& streaming )
    {
        _pFloor->_checkCount.add();
        if ( streaming.isFloorMissing( component.getWorldPosition() ) == false )
        {
            removeFloorMissing( component );
            return;
        }
        if ( component._floorMissingIndex != PhysicsComponent::kNotRegistered )
            return;
        component._floorMissingIndex = static_cast<uint32>( _pFloor->_listMissing.size() );
        _pFloor->_listMissing.push_back( &component );
    }

    void ScenePhysicsSubsystem::removeFloorMissing( PhysicsComponent& component )
    {
        component._bStreamingHeld = false;
        if ( component._floorMissingIndex == PhysicsComponent::kNotRegistered )
            return;
        ScenePhysicsInternal::removeIndexed( _pFloor->_listMissing, component, &PhysicsComponent::_floorMissingIndex, PhysicsComponent::kNotRegistered );
    }

    void ScenePhysicsSubsystem::trackFloorMoves( bool bTrack )
    {
        for ( const PhysicsComponentPhase phase : { PhysicsComponentPhase::Body, PhysicsComponentPhase::Character } )
        {
            for ( const PhysicsComponent* pComponent : _arrListComponent[static_cast<uint32>( phase )] )
            {
                if ( bTrack )
                    _pFloor->_moves.track( *pComponent );
                else
                    _pFloor->_moves.untrack( pComponent->getTransformSlot(), pComponent );
            }
        }
    }

    const DevCounter& ScenePhysicsSubsystem::getFloorCheckCount() const
    {
        return _pFloor->_checkCount;
    }

    void ScenePhysicsSubsystem::onWorldOriginShifted( const float3& delta )
    {
        if ( _pScene3D != nullptr )
            _pScene3D->shiftOrigin( delta );
        if ( _pScene2D != nullptr )
            _pScene2D->shiftOrigin( float2{ delta._x, delta._y } );
    }

    void ScenePhysicsSubsystem::onSceneCleared()
    {
        // 남은 컴포넌트가 들고 있는 핸들은 씬과 함께 무효가 된다 — 먼저 놓게 한다.
        for ( uint32 phase = 0; phase < ScenePhysicsInternal::kPhaseCount; ++phase )
        {
            for ( PhysicsComponent* pComponent : _arrListComponent[phase] )
            {
                pComponent->releasePhysics( *this );
            }
        }
        _pScene3D.reset();
        _pScene2D.reset();
        _listBodyPoseSlot3D.clear();
        _listBodyPoseSlot2D.clear();
        _listFrameEvent3D.clear();
        _listFrameEvent2D.clear();
        _listSweptOverlap2D.clear();
        _overlapTracker.clear(); // 씬과 함께 모든 겹침이 사라진다 — 이탈 없이 잊는다(받을 오브젝트도 함께 내려간다)
        _listSpawnedObject.clear();
        _listMovedCollider2D.clear();
        _listPoseWrite.clear();
        _listCharacterMove3D.clear();
        _bFrameEventsPending = SW_FALSE;
        _stepTimer.reset();
        _pendingSimulationState3D.clear(); // 맡긴 상태는 비우기 전의 바디 것이다
        _mapPendingObjectID.clear();
    }

    namespace
    {
        /** @brief 리플레이 키의 물리 몫입니다(`ScenePhysicsSubsystem::writeSimulationState`). 3D 씬 바이트는 백엔드가 쓴 그대로 싣습니다. */
        struct PhysicsSimulationState
        {
            float32       _accumulator{ 0.0f };
            uint64        _stepCount{ 0 };
            vector<uint8> _bytes3D;

            SW_DECLARE_STATE_IO();
        };

        void PhysicsSimulationState::serializeState( StateIO& io )
        {
            io.value( _accumulator );
            io.value( _stepCount );
            io.value( _bytes3D );
            io.end();
        }
    } // namespace

    bool ScenePhysicsSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        PhysicsSimulationState state;
        if ( _pScene3D != nullptr && _pScene3D->saveSimulationState( state._bytes3D ) == false )
            return false;
        state._accumulator = _stepTimer.getAccumulator();
        state._stepCount   = _stepCount;
        StateIO::writeBytes( state, outBytes );
        return outBytes.empty() == false; // 쓰기 아카이브가 오류면 `writeBytes` 가 바이트를 비운다 — 누적기 · 걸음 수를 늘 싣는 값이라 빈 바이트는 쓰기 실패다
    }

    bool ScenePhysicsSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        PhysicsSimulationState state;
        Archive                arch( bytes.data(), bytes.size() );
        if ( state.readState( arch ) == false || _stepTimer.restoreAccumulator( state._accumulator ) == false )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.SimulationStateUnread", "The physics state of the replay key could not be read - the physics is not restored" );
            return false;
        }
        _stepCount                = state._stepCount;
        _pendingSimulationState3D = std::move( state._bytes3D );
        _mapPendingObjectID       = context._mapObjectID;
        return true;
    }

    void ScenePhysicsSubsystem::applyPendingSimulationState()
    {
        if ( _pendingSimulationState3D.empty() )
            return;
        vector<uint8> bytes;
        bytes.swap( _pendingSimulationState3D );
        unordered_map<uint64, uint64> mapObjectID = std::move( _mapPendingObjectID );
        _mapPendingObjectID.clear();
        IPhysicsScene3D* const pScene = getScene3D();
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.SimulationStateNoScene", "The replay key carries a 3D physics state but there is no 3D physics scene to restore it into" );
            return;
        }
        // 바디의 사용자 값은 주인 오브젝트 id 라 씬 스냅숏의 id 표가 곧 사용자 값 표다.
        if ( pScene->restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, mapObjectID ) == false )
            return; // 씬이 까닭을 남겼다. 재생 해시 대조가 갈린 틱에서 멈춘다
        for ( const vector<PhysicsComponent*>& listComponent : _arrListComponent )
        {
            for ( PhysicsComponent* pComponent : listComponent )
            {
                pComponent->onSimulationStateRestored( *this );
            }
        }
    }

    void ScenePhysicsSubsystem::registerCollider2D( BoxCollider2DComponent* pCollider )
    {
        if ( pCollider == nullptr || pCollider->_colliderIndex != BoxCollider2DComponent::kNotRegistered )
            return;
        pCollider->_colliderIndex = static_cast<uint32>( _listCollider2D.size() );
        _listCollider2D.push_back( pCollider );
    }

    void ScenePhysicsSubsystem::unregisterCollider2D( BoxCollider2DComponent* pCollider )
    {
        const bool bNotRegistered = pCollider == nullptr || pCollider->_colliderIndex >= _listCollider2D.size() || _listCollider2D[pCollider->_colliderIndex] != pCollider;
        if ( bNotRegistered )
            return;
        ScenePhysicsInternal::removeIndexed( _listCollider2D, *pCollider, &BoxCollider2DComponent::_colliderIndex, BoxCollider2DComponent::kNotRegistered );
    }

    PhysicsSubsystem* ScenePhysicsSubsystem::findInitializedPhysicsSystem() const
    {
        // 포인터는 생성할 때 받은 것이고, 백엔드가 올라와 있는지는 부를 때마다 본다(물리 단계가 씬보다 늦게 서고 먼저 내려간다).
        if ( _pPhysicsSystem == nullptr || _pPhysicsSystem->isInitialized() == false )
            return nullptr;
        return _pPhysicsSystem;
    }

    const PhysicsSettings* ScenePhysicsSubsystem::findSettings() const
    {
        const PhysicsSubsystem* pSystem = findInitializedPhysicsSystem();
        return pSystem != nullptr ? &pSystem->getSettings() : nullptr;
    }

    optional<uint8> ScenePhysicsSubsystem::resolveLayer( const hashed_string& layerName ) const
    {
        // 바디를 만들 때마다(실패하면 프레임마다) 부르는 자리라 이름마다 한 번만 알린다.
        if ( layerName.empty() )
        {
            SW_LOG_ERROR_ONCE_ID( "ScenePhysicsSubsystem.PhysicsLayerEmpty", "충돌 프로필 이름이 비었다 - 바디를 만들지 않는다(데이터에 프로필 이름을 적는다)" );
            return nullopt;
        }
        const PhysicsSettings* pSettings = findSettings();
        if ( pSettings == nullptr )
        {
            SW_LOG_ERROR_ONCE_FOR_ID( "ScenePhysicsSubsystem.PhysicsLayerWithoutSettings", layerName.view(), "물리 설정이 없어 충돌 프로필 '%#' 을 풀 수 없다 - 바디를 만들지 않는다",
                                      layerName.c_str() );
            return nullopt;
        }
        const optional<uint8> layer = pSettings->findLayerIndex( layerName );
        if ( layer.has_value() == false )
            SW_LOG_ERROR_ONCE_FOR_ID( "ScenePhysicsSubsystem.UnknownPhysicsLayer", layerName.view(), "충돌 프로필 '%#' 이 물리 설정에 없다 - 바디를 만들지 않는다", layerName.c_str() );
        return layer;
    }

    optional<PhysicsQueryFilter> ScenePhysicsSubsystem::makeTraceFilter( const hashed_string& traceChannel ) const
    {
        const PhysicsSettings* pSettings = findSettings();
        if ( pSettings == nullptr )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.TraceWithoutSettings", "Trace channel '%#' asked for but the scene has no physics settings", traceChannel.c_str() );
            return nullopt;
        }
        const optional<uint32> mask = pSettings->makeTraceLayerMask( traceChannel );
        if ( mask.has_value() == false )
            return nullopt;
        PhysicsQueryFilter filter;
        filter._layerMask = *mask;
        return filter;
    }

    void ScenePhysicsSubsystem::configureOnce()
    {
        if ( _bConfigured )
            return;
        const PhysicsSettings* pSettings = findSettings();
        if ( pSettings == nullptr )
            return;
        // 고정 스텝의 출처는 엔진 설정 하나다 — 물리는 그 스텝을 서브스텝 수로 나눈다(상한도 같은 배수).
        // 미리보기 씬 정책이 덮어쓰면 그 스텝이다(`setFixedStepOverride`).
        const EngineConfig& engineConfig = engine::getSubsystem<EngineConfig>();
        const uint32        subStepCount = pSettings->_subStepCount;
        const float32       fixedStep    = _fixedStepOverride > Duration::zero() ? _fixedStepOverride.toSecondsFloat32() : engineConfig._fixedDeltaTime;
        // 쌓인 시간은 그대로 두고 스텝과 프레임당 상한(스텝 수 × 스텝 길이)만 바꾼다.
        const float32 subStep = fixedStep / static_cast<float32>( subStepCount );
        _stepTimer.configure( subStep, subStep * static_cast<float32>( engineConfig._maxFixedStepPerFrame * subStepCount ) );
        _bConfigured = SW_TRUE;
    }

    void ScenePhysicsSubsystem::setFixedStepOverride( Duration step )
    {
        if ( step < Duration::zero() )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.FixedStepOverrideNegative", "Fixed step override %# is negative - the scene keeps its step", step.toSeconds() );
            return;
        }
        _fixedStepOverride = step;
        _bConfigured       = SW_FALSE; // 다음 스텝 전에 누적기를 이 스텝으로 다시 맞춘다
    }

    IPhysicsScene3D* ScenePhysicsSubsystem::getScene3D()
    {
        if ( _pScene3D == nullptr )
        {
            const PhysicsSubsystem* pSystem = findInitializedPhysicsSystem();
            if ( pSystem != nullptr )
                _pScene3D = pSystem->createScene3D();
            if ( _pScene3D != nullptr )
                ScenePhysicsInternal::applyStayListeners( *_pScene3D, _mapStayListener );
        }
        return _pScene3D.get();
    }

    unique_ptr<IPhysicsScene3D> ScenePhysicsSubsystem::createStaticScene3D() const
    {
        const PhysicsSubsystem* pSystem = findInitializedPhysicsSystem();
        if ( pSystem == nullptr )
            return nullptr;
        vector<PhysicsBodyDesc3D> listDesc;
        for ( const vector<PhysicsComponent*>& listComponent : _arrListComponent )
        {
            for ( const PhysicsComponent* pComponent : listComponent )
            {
                if ( pComponent->isActiveInHierarchy() && pComponent->isPendingDestroy() == false )
                    pComponent->appendStaticBodies3D( *this, listDesc );
            }
        }
        unique_ptr<IPhysicsScene3D> pScene = pSystem->createScene3D();
        if ( pScene != nullptr && listDesc.empty() == false )
        {
            vector<PhysicsBodyHandle> listBody;
            pScene->createBodies( listDesc, listBody );
        }
        return pScene;
    }

    IPhysicsScene2D* ScenePhysicsSubsystem::getScene2D()
    {
        if ( _pScene2D == nullptr )
        {
            const PhysicsSubsystem* pSystem = findInitializedPhysicsSystem();
            if ( pSystem != nullptr )
                _pScene2D = pSystem->createScene2D();
            if ( _pScene2D != nullptr )
                ScenePhysicsInternal::applyStayListeners( *_pScene2D, _mapStayListener );
        }
        return _pScene2D.get();
    }

    Subscription ScenePhysicsSubsystem::registerContactStayListener( Component& component, const ContactStayListener& listener )
    {
        const GameObject* pOwner = component.getOwner();
        if ( pOwner == nullptr || pOwner->getObjectID() == 0 )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.StayListenerWithoutObject", "A contact stay listener has no owner object - it would never receive Stay" );
            return Subscription{};
        }
        if ( listener._pOnCollisionStay == nullptr && listener._pOnOverlapStay == nullptr )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.StayListenerWithoutFunction", "'%#': a contact stay listener has neither a collision nor an overlap function", pOwner->getName().c_str() );
            return Subscription{};
        }
        vector<ContactStayListenerEntry>& listListener = _mapStayListener[pOwner->getObjectID()];
        for ( const ContactStayListenerEntry& entry : listListener )
        {
            if ( entry._pComponent == &component )
            {
                SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.StayListenerTwice", "'%#': the same component added a contact stay listener twice", pOwner->getName().c_str() );
                return Subscription{};
            }
        }
        const uint64 listenerID = ++_lastStayListenerID;
        listListener.push_back( ContactStayListenerEntry{ &component, listener, listenerID } );
        _mapStayListenerObject[listenerID] = pOwner->getObjectID();
        if ( listListener.size() == 1 )
            applyContactStayListener( pOwner->getObjectID(), true );
        return _stayListenerSubscriptions->issue( listenerID );
    }

    void ScenePhysicsSubsystem::releaseContactStayListener( uint64 listenerID )
    {
        const auto objectIter = _mapStayListenerObject.find( listenerID );
        SW_ASSERT( objectIter != _mapStayListenerObject.end() ); // 구독이 살아 있는 동안 등록도 있다
        auto iter = _mapStayListener.find( objectIter->second );
        _mapStayListenerObject.erase( objectIter );
        SW_ASSERT( iter != _mapStayListener.end() );
        vector<ContactStayListenerEntry>& listListener = iter->second;
        for ( size_t index = 0; index < listListener.size(); ++index )
        {
            if ( listListener[index]._listenerID != listenerID )
                continue;
            listListener.erase( listListener.begin() + static_cast<std::ptrdiff_t>( index ) );
            break;
        }
        if ( listListener.empty() == false )
            return;
        const uint64 objectID = iter->first;
        applyContactStayListener( objectID, false );
        _mapStayListener.erase( objectID );
    }

    void ScenePhysicsSubsystem::applyContactStayListener( uint64 objectID, bool bListen )
    {
        // 씬은 처음 쓸 때 만든다 — 없으면 만들 때 `_mapStayListener` 를 다시 건다(`getScene3D` · `getScene2D`).
        if ( _pScene3D != nullptr )
            _pScene3D->setContactStayListener( objectID, bListen );
        if ( _pScene2D != nullptr )
            _pScene2D->setContactStayListener( objectID, bListen );
    }

    void ScenePhysicsSubsystem::registerComponent( PhysicsComponent* pComponent )
    {
        if ( pComponent == nullptr || pComponent->_physicsIndex != PhysicsComponent::kNotRegistered )
            return;
        vector<PhysicsComponent*>& listComponent = _arrListComponent[static_cast<uint32>( pComponent->_phase )];
        pComponent->_physicsIndex                = static_cast<uint32>( listComponent.size() );
        listComponent.push_back( pComponent );
        if ( _bStreamingHolds == SW_TRUE && pComponent->_phase != PhysicsComponentPhase::Joint )
            _pFloor->_moves.track( *pComponent );
    }

    void ScenePhysicsSubsystem::unregisterComponent( PhysicsComponent* pComponent )
    {
        if ( pComponent == nullptr )
            return;
        vector<PhysicsComponent*>& listComponent = _arrListComponent[static_cast<uint32>( pComponent->_phase )];
        const uint32               index         = pComponent->_physicsIndex;
        if ( index >= listComponent.size() || listComponent[index] != pComponent )
            return;
        ScenePhysicsInternal::removeIndexed( listComponent, *pComponent, &PhysicsComponent::_physicsIndex, PhysicsComponent::kNotRegistered );
        removeFloorMissing( *pComponent );
        _pFloor->_moves.untrack( pComponent->getTransformSlot(), pComponent );
    }

    void ScenePhysicsSubsystem::registerBodyOwner( const RigidBodyMotion<PhysicsDimension3D>& owner )
    {
        ScenePhysicsInternal::registerOwner( _listBodyPoseSlot3D, owner );
    }

    void ScenePhysicsSubsystem::registerBodyOwner( const RigidBodyMotion<PhysicsDimension2D>& owner )
    {
        ScenePhysicsInternal::registerOwner( _listBodyPoseSlot2D, owner );
    }

    void ScenePhysicsSubsystem::unregisterBodyOwner( const RigidBodyMotion<PhysicsDimension3D>& owner )
    {
        ScenePhysicsInternal::unregisterOwner( _listBodyPoseSlot3D, owner );
    }

    void ScenePhysicsSubsystem::unregisterBodyOwner( const RigidBodyMotion<PhysicsDimension2D>& owner )
    {
        ScenePhysicsInternal::unregisterOwner( _listBodyPoseSlot2D, owner );
    }

    template <typename TDimension>
    void ScenePhysicsSubsystem::readMovedBodies( const vector<uint32>& listPoseSlot, const IPhysicsScene<TDimension>& scene, PoseReadBuffer<TDimension>& buffer )
    {
        using Pool = PhysicsPoseStorageSubsystem::Pool<TDimension>;
        using Page = PhysicsBodyPage<TDimension>;
        Pool& pool = engine::getSubsystem<PhysicsPoseStorageSubsystem>().getPool<TDimension>();
        buffer._listBody.clear();
        buffer._listPoseSlot.clear();
        for ( const PhysicsBodyHandle body : scene.getMovedBodies() )
        {
            const uint32 index    = body.getSlot().index();
            const uint32 poseSlot = index < listPoseSlot.size() ? listPoseSlot[index] : PhysicsPoseStorageSubsystem::kInvalidSlot;
            if ( poseSlot == PhysicsPoseStorageSubsystem::kInvalidSlot )
                continue;
            // 칸 번호가 같아도 세대가 다르면 다른 바디다(파괴 · 래그돌이 만든 주인 없는 바디도 이 목록에 든다).
            const Page* pPage = pool.findPage( poseSlot );
            if ( pPage != nullptr && pPage->_arrBody[poseSlot & Page::kSlotMask] == body )
            {
                buffer._listBody.push_back( body );
                buffer._listPoseSlot.push_back( poseSlot );
            }
        }
        const uint32 count = static_cast<uint32>( buffer._listBody.size() );
        if ( count == 0 )
            return;
        buffer._listState.resize( count );

        // 구간마다 백엔드 한 번(잠그지 않는 일괄 읽기) + 강체 칸 쓰기다 — 워커는 컨테이너를 만지지 않고, 입력은 const 포인터로 읽고, 상태 출력은
        // `parallelFor` 가 건넨 제 구간 조각에만 쓴다. 컴포넌트를 거치지 않는다.
        struct PoseReadJob
        {
            const IPhysicsScene<TDimension>* _pScene{ nullptr };
            const Pool*                      _pPool{ nullptr };
            const PhysicsBodyHandle*         _pBody{ nullptr };
            const uint32*                    _pPoseSlot{ nullptr };
            uint64                           _stepCount{ 0 };

            void operator()( uint32 start, uint32 end, span<PhysicsBodyState<TDimension>> outListState ) const
            {
                _pScene->readBodyStates( span<const PhysicsBodyHandle>{ _pBody + start, static_cast<size_t>( end - start ) }, outListState );
                for ( uint32 index = start; index < end; ++index )
                {
                    const uint32 poseSlot = _pPoseSlot[index];
                    _pPool->findPage( poseSlot )->applySteppedPose( poseSlot & Page::kSlotMask, outListState[index - start], _stepCount );
                }
            }
        };
        PoseReadJob job{};
        job._pScene    = &scene;
        job._pPool     = &pool;
        job._pBody     = buffer._listBody.data();
        job._pPoseSlot = buffer._listPoseSlot.data();
        job._stepCount = _stepCount;
        engine::parallelFor( count, ParallelSchedule::byCost(), job, span<PhysicsBodyState<TDimension>>( buffer._listState ) );
    }

    void ScenePhysicsSubsystem::queuePoseWrite( PhysicsComponent& writer, const float3& position, const quaternion& rotation, const float3& scale )
    {
        // 줄은 날 포인터라 `step` 의 콜백 동결 안(프레임 끝 훅)에서만 올린다 — 그래야 적용 전에 쓰는 쪽이 해체되지 않는다.
        SW_ASSERT( _manager.isComponentDestroyDeferred() );
        _listPoseWrite.push_back( PoseWrite{ &writer, position, rotation, scale } );
    }

    void ScenePhysicsSubsystem::queueCharacterMove( PhysicsCharacterHandle character, const float3& velocity )
    {
        _listCharacterMove3D.push_back( PhysicsCharacterMove3D{ character, velocity } );
    }

    void ScenePhysicsSubsystem::flushCharacterMoves( float32 fixedDeltaTime )
    {
        if ( _listCharacterMove3D.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Physics.moveCharacters" ); // 부하 시나리오 `load/charactermove` 가 워커 수별로 잰다(감사 S-8)
        if ( _pScene3D != nullptr )
            _pScene3D->moveCharacters( _listCharacterMove3D, fixedDeltaTime );
        _listCharacterMove3D.clear();
    }

    void ScenePhysicsSubsystem::applyPoseWrites( const StructuralFreezeScope& /*freeze*/ )
    {
        if ( _listPoseWrite.empty() )
            return;
        // 부모 없는 쓰기(동적 바디 대부분)는 월드가 곧 로컬이다 — 한 번에 적용한다(`writeWorldPose` 의 루트 길과 같은 값: 자리 · 오일러 각 · 배율).
        _listTransformWrite.clear();
        for ( const PoseWrite& poseWrite : _listPoseWrite )
        {
            if ( poseWrite._pWriter->getParent() != nullptr )
                continue;
            SceneTransformWrite write{};
            write._handle = poseWrite._pWriter->getHandle();
            write.setValue( SceneTransformPage::kLocalPosition, poseWrite._position );
            write.setValue( SceneTransformPage::kLocalRotation, poseWrite._rotation.getEulerAngles() );
            write.setValue( SceneTransformPage::kLocalScale, poseWrite._scale );
            _listTransformWrite.push_back( write );
        }
        if ( _listTransformWrite.empty() == false )
            (void)_manager.applyTransformBatch( _listTransformWrite.data(), static_cast<uint32>( _listTransformWrite.size() ) );
        // 펼친 뒤에 부모 있는 쓰기를 푼다(부모 바디의 이번 자리 위) — 변경 번호도 펼친 뒤 읽어야 컴포넌트마다 월드를 따로 합성하지 않는다.
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
        for ( const PoseWrite& poseWrite : _listPoseWrite )
        {
            if ( poseWrite._pWriter->getParent() != nullptr )
                PhysicsComponent::writeWorldPose( *poseWrite._pWriter, poseWrite._position, poseWrite._rotation, poseWrite._scale );
            poseWrite._pWriter->markTransformSynced();
        }
        _listPoseWrite.clear();
    }

    uint32 ScenePhysicsSubsystem::getComponentCount() const
    {
        uint32 count = 0;
        for ( uint32 phase = 0; phase < ScenePhysicsInternal::kPhaseCount; ++phase )
        {
            count += static_cast<uint32>( _arrListComponent[phase].size() );
        }
        return count;
    }

    PhysicsReadScope::PhysicsReadScope( ScenePhysicsSubsystem& owner, const IPhysicsScene3D* pQuery3D, const IPhysicsScene2D* pQuery2D )
        : _pOwner{ &owner }
        , _pQuery3D{ pQuery3D }
        , _pQuery2D{ pQuery2D }
    {
    }

    PhysicsReadScope::PhysicsReadScope( PhysicsReadScope&& other ) noexcept
        : _pOwner{ other._pOwner }
        , _pQuery3D{ other._pQuery3D }
        , _pQuery2D{ other._pQuery2D }
    {
        other._pOwner   = nullptr;
        other._pQuery3D = nullptr;
        other._pQuery2D = nullptr;
    }

    PhysicsReadScope::~PhysicsReadScope()
    {
        SW_ASSERT( _pOwner == nullptr ); // 워커를 기다린 뒤 `ScenePhysicsSubsystem::closeReadScope` 로 닫는다 — 버리면 스텝이 영영 막힌다
    }

    PhysicsReadScope ScenePhysicsSubsystem::openReadScope()
    {
        ++_openReadScopeCount;
        return PhysicsReadScope{ *this, _pScene3D.get(), _pScene2D.get() };
    }

    WorkerReadFence<ScenePhysicsSubsystem> ScenePhysicsSubsystem::closeReadScope( PhysicsReadScope&& scope )
    {
        const bool bOwned = scope._pOwner == this && _openReadScopeCount > 0;
        SW_ASSERT( bOwned ); // 다른 씬의 표이거나 이미 닫았다
        if ( bOwned )
            --_openReadScopeCount;
        scope._pOwner   = nullptr;
        scope._pQuery3D = nullptr;
        scope._pQuery2D = nullptr;
        return WorkerReadFence<ScenePhysicsSubsystem>{};
    }

    WorkerReadFence<ScenePhysicsSubsystem> ScenePhysicsSubsystem::makeWriteFence() const
    {
        SW_ASSERT( _openReadScopeCount == 0 ); // 워커가 질의 창으로 읽는 동안 스텝을 돌리려 했다 — 구간을 먼저 닫는다
        return WorkerReadFence<ScenePhysicsSubsystem>{};
    }

    void ScenePhysicsSubsystem::stepWorlds( const WorkerReadFence<ScenePhysicsSubsystem>& /*fence*/, float32 fixedStep )
    {
        if ( _pScene3D != nullptr )
        {
            _pScene3D->step( fixedStep );
            const vector<PhysicsContactEvent3D>& listEvent = _pScene3D->getContactEvents();
            _listFrameEvent3D.insert( _listFrameEvent3D.end(), listEvent.begin(), listEvent.end() );
        }
        if ( _pScene2D != nullptr )
        {
            _pScene2D->step( fixedStep );
            const vector<PhysicsContactEvent2D>& listEvent = _pScene2D->getContactEvents();
            _listFrameEvent2D.insert( _listFrameEvent2D.end(), listEvent.begin(), listEvent.end() );
        }
        _listStepEventEnd3D.push_back( _listFrameEvent3D.size() );
        _listStepEventEnd2D.push_back( _listFrameEvent2D.size() );
    }

    void ScenePhysicsSubsystem::step( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        _listFrameEvent3D.clear();
        _listFrameEvent2D.clear();
        _listStepEventEnd3D.clear();
        _listStepEventEnd2D.clear();
        _listSweptOverlap2D.clear();
        // 물리 컴포넌트도 바디도 없는 씬은 아무것도 하지 않는다(시간도 쌓지 않는다 — 처음 바디가 생긴 프레임이 따라잡느라 여러 스텝을 돌지 않게).
        const bool bHasJobs = getComponentCount() != 0 || _pScene3D != nullptr || _pScene2D != nullptr;
        if ( bHasJobs == false )
            return;
        configureOnce();

        // 고정 스텝 훅은 틱 시스템의 고정 스텝 그룹이 부른다(`SceneTickScheduler::tickFixedStepGroup` — 컴포넌트가 onRegister 에서 등록한 메서드만 메서드별 일괄 함수, 차례는 단계 바디 → 관절 → 캐릭터).
        // 그룹 구간과 자세 쓰기 줄(`_listPoseWrite`)이 컴포넌트 날 포인터를 들고 있으므로 프레임 전체를 콜백 동결로 감싼다. 훅이 지운 컴포넌트는 파괴 단계에서 해체된다.
        const StructuralFreezeScope freeze = _manager.freezeComponentDestroy();
        (void)_manager.tickFixedStepGroup( FixedStepGroup::FrameBegin, FixedStepContext{ *this, deltaTime, 0.0f, 0, 0, 0.0f }, freeze );
        // 키로 되돌린 상태는 바디를 다시 지은(FrameBegin) 뒤, 첫 스텝 앞에 얹는다 — 차례가 바뀌면 바디가 없거나 한 스텝을 상태 없이 돈다.
        applyPendingSimulationState();
        sweepContinuousColliders2D();

        const uint32  stepCount = static_cast<uint32>( _stepTimer.consume( frameTime ) );
        const float32 fixedStep = _stepTimer.getStep().count();
        for ( uint32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            const FixedStepContext stepContext{ *this, deltaTime, fixedStep, stepIndex, stepCount, 0.0f };
            (void)_manager.tickFixedStepGroup( FixedStepGroup::PreStep, stepContext, freeze );
            flushCharacterMoves( fixedStep ); // 캐릭터는 바디 · 관절이 이번 스텝 목표를 정한 뒤, 월드 스텝 앞에 움직인다(예전 차례 그대로)
            stepWorlds( makeWriteFence(), fixedStep );
            ++_stepCount;
            // 자세는 이 스텝에 깨어 있던 바디의 주인만 읽는다 — 정적 · 잠든 바디마다 백엔드 세 번(자세 · 두 속도)을 부르지 않는다.
            if ( _pScene3D != nullptr )
                readMovedBodies( _listBodyPoseSlot3D, *_pScene3D, _poseRead3D );
            if ( _pScene2D != nullptr )
                readMovedBodies( _listBodyPoseSlot2D, *_pScene2D, _poseRead2D );
            (void)_manager.tickFixedStepGroup( FixedStepGroup::PostStep, stepContext, freeze );
        }

        // 파편 예산은 씬 전체에서 한 번 고른다 — 프레임 끝 훅에서 주인마다 자기 몫만 지운다(먼저 틱한 오브젝트가 값을 치르지 않는다, 감사 S-11).
        const PhysicsSettings* pSettings = findSettings();
        if ( pSettings != nullptr )
            _debrisBudget.planRemovals( pSettings->_maxDebrisBodyCount );
        (void)_manager.tickFixedStepGroup( FixedStepGroup::FrameEnd, FixedStepContext{ *this, deltaTime, fixedStep, 0, stepCount, _stepTimer.getAlpha() }, freeze );
        applyPoseWrites( freeze );
        // 이벤트는 여기서 나눠 주지 않는다 — `FlushPostPhysics` 단계의 `ScenePhysicsEventsSubsystem` 가 부른다(파일 머리말).
        _bFrameEventsPending = SW_TRUE;
    }

    void ScenePhysicsSubsystem::deliverFrameEvents()
    {
        if ( _bFrameEventsPending == SW_FALSE )
            return;
        _bFrameEventsPending = SW_FALSE;
        {
            // 유지 사본(`_listStayTarget`)이 듣는 컴포넌트 날 포인터를 든다 — 처리가 지운 컴포넌트는 파괴 단계까지 삭제 대기로 남는다.
            const StructuralFreezeScope freeze = _manager.freezeComponentDestroy();
            dispatchEvents( _manager, freeze );
        }
        // 첫 스텝을 지난 오브젝트의 나타남 표시는 이 나눠 주기로 끝났다 — 스텝이 없던 프레임(높은 프레임률)은 표시를 그대로 둔다.
        VectorUtil::removeIf( _listSpawnedObject, [this]( const SpawnedObject& spawned )
        { return spawned._stepCount < _stepCount; } );
        // 처리가 옮긴 트랜스폼을 PostPhysics 틱 전에 펼친다 — 병렬 틱은 더티 월드를 합성하지 않는다.
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
    }

    ScenePhysicsEventsSubsystem::ScenePhysicsEventsSubsystem( GameObjectManager& manager )
        : _manager{ manager }
    {
    }

    span<const utf8* const> ScenePhysicsEventsSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { ScenePhysicsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void ScenePhysicsEventsSubsystem::update( GameSeconds deltaTime )
    {
        (void)deltaTime;
        _manager.getSubsystem<ScenePhysicsSubsystem>().deliverFrameEvents();
    }

    void ScenePhysicsSubsystem::sweepContinuousColliders2D()
    {
        _listMovedCollider2D.clear();
        for ( BoxCollider2DComponent* pCollider : _listCollider2D )
        {
            if ( pCollider->hasMovedThisFrame() )
                _listMovedCollider2D.push_back( pCollider );
        }
        // 쓸기는 겹침을 목록에 더할 뿐 콜라이더를 더하거나 빼지 않는다 — 움직인 목록을 그대로 돈다.
        for ( BoxCollider2DComponent* pCollider : _listMovedCollider2D )
        {
            if ( pCollider->isContinuous() )
                pCollider->sweepPassedBodies( *this, _listMovedCollider2D );
        }
    }

    void ScenePhysicsSubsystem::dispatchEvents( GameObjectManager& manager, const StructuralFreezeScope& /*freeze*/ )
    {
        const bool bNoEvent  = _listFrameEvent3D.empty() && _listFrameEvent2D.empty() && _listSweptOverlap2D.empty();
        const bool bWantStay = _mapStayListener.empty() == false; // 겹침 유지는 이벤트가 없는 프레임에도 안에 있는 쌍마다 난다
        if ( bNoEvent && bWantStay == false )
            return;
        // 처리가 바디를 만들거나 지워도(다음 프레임의 이벤트가 된다) 이 프레임의 목록은 그대로 돈다 — 베껴 둔다.
        // 멤버에 베껴 용량을 재사용한다(접촉이 있는 프레임마다 지난다). 이 함수는 `step` 끝에서만 불려 다시 들어오지 않는다.
        _listDispatchEvent3D                             = _listFrameEvent3D;
        _listDispatchEvent2D                             = _listFrameEvent2D;
        _listDispatchSwept                               = _listSweptOverlap2D;
        const vector<PhysicsContactEvent3D>& listEvent3D = _listDispatchEvent3D;
        const vector<PhysicsContactEvent2D>& listEvent2D = _listDispatchEvent2D;
        const vector<SweptOverlap2D>&        listSwept   = _listDispatchSwept;
        // 접촉 기록 — 시작 · 끝만 고정 용량 고리에(진단, 유지는 스텝마다 쏟아져 뺀다).
        const auto recordLog = [this]( uint64 objectA, uint64 objectB, const float3& point, const float3& normal, float32 impulse, PhysicsContactPhase phase, bool bOverlap, bool bIs2D )
        {
            if ( phase == PhysicsContactPhase::Stay )
                return;
            _pContactLog->_listEntry.push(
                PhysicsContactLogEntry{ _stepCount, objectA, objectB, point, normal, impulse, phase, static_cast<uint8>( bOverlap ? SW_TRUE : SW_FALSE ), static_cast<uint8>( bIs2D ? SW_TRUE : SW_FALSE ) } );
        };
        // 겹침은 바디 쌍으로 나누지 않는다 — 추적기가 오브젝트 쌍으로 세어 아래에서 한 번에 낸다(트리거 계약: 몸이 여럿이어도 한 번, 이탈 먼저).
        const auto recordOverlap = [this]( uint64 objectA, uint64 objectB, PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bTriggerA, bool bTriggerB, bool bIs2D,
                                           float32 hitFraction, PhysicsContactPhase phase, uint64 step )
        { _overlapTracker.record( PhysicsOverlapEvent{ objectA, objectB, bodyA, bodyB, hitFraction, phase, bTriggerA, bTriggerB, bIs2D, step } ); };
        // 알림이 온 스텝 — 쌓은 차례가 스텝 차례라 경계 목록으로 가른다.
        const uint64 firstStep = _stepCount + 1u - static_cast<uint64>( _listStepEventEnd3D.size() );
        // 3D · 2D 접촉 이벤트는 같은 길로 간다 — 2D 의 점 · 법선만 Z 0 으로 넓힌다.
        const auto dispatchContacts = [&]( const auto& listEvent, const vector<size_t>& listStepEventEnd, bool bIs2D )
        {
            size_t stepIndex  = 0;
            size_t eventIndex = 0;
            for ( const auto& event : listEvent )
            {
                while ( listStepEventEnd[stepIndex] <= eventIndex )
                {
                    ++stepIndex;
                }
                ++eventIndex;
                const float3 point  = ScenePhysicsInternal::toFloat3( event._point );
                const float3 normal = ScenePhysicsInternal::toFloat3( event._normal );
                recordLog( event._userDataA, event._userDataB, point, normal, event._impulse, event._phase, event.isOverlap(), bIs2D );
                const bool bTriggerA = event._bTriggerA == SW_TRUE;
                const bool bTriggerB = event._bTriggerB == SW_TRUE;
                if ( event.isOverlap() )
                {
                    recordOverlap( event._userDataA, event._userDataB, event._bodyA, event._bodyB, bTriggerA, bTriggerB, bIs2D, 1.0f, event._phase, firstStep + stepIndex );
                    continue;
                }
                deliverEvent( manager, event._userDataA, event._userDataB, event._bodyA, event._bodyB, point, normal, event._surfaceB, event._impulse, event._phase, bTriggerA,
                              bTriggerB, false, bIs2D, 1.0f, false );
                deliverEvent( manager, event._userDataB, event._userDataA, event._bodyB, event._bodyA, point, -normal, event._surfaceA, event._impulse, event._phase, bTriggerB,
                              bTriggerA, false, bIs2D, 1.0f, false );
            }
        };
        dispatchContacts( listEvent3D, _listStepEventEnd3D, false );
        // 쓸고 지나간 겹침이 먼저다 — 이번 프레임 길 위에서 닿았으므로 지금 자리의 겹침(센서 시작)보다 이르다. 지나쳤으므로 시작과 끝을 함께 센다
        // (그 사이 센서가 같은 쌍의 시작을 내면 쌍은 안에 남아 진입만 난다).
        for ( const SweptOverlap2D& swept : listSwept )
        {
            // 길의 시작에서 이미 겹쳤으면 첫 스텝의 겹침이다 — 길 위에서 닿은 것은 걸어 든 것이라 스텝이 없다(나타남이 아니다).
            const uint64 sweptStep = swept._hitFraction <= 0.0f ? firstStep : 0u;
            for ( const PhysicsContactPhase phase : { PhysicsContactPhase::Begin, PhysicsContactPhase::End } )
            {
                recordOverlap( swept._selfUserData, swept._otherUserData, swept._selfBody, swept._otherBody, swept._bSelfTrigger, swept._bOtherTrigger, true, swept._hitFraction, phase, sweptStep );
            }
        }
        dispatchContacts( listEvent2D, _listStepEventEnd2D, true );

        // 겹침 진입 · 이탈(이탈 먼저) → 유지. 처리가 오브젝트를 지우거나 만들어도 결과 목록은 멤버 사본이라 흔들리지 않는다(새 겹침은 다음 프레임 알림이 된다).
        _overlapTracker.flushEvents( _listOverlapTransition, _listOverlapStay, bWantStay );
        const auto deliverOverlap = [this, &manager]( const PhysicsOverlapEvent& event )
        {
            const float3 zero{};
            // 진입이 상대 첫 바디의 첫 스텝에서 왔으면 "안에서 생김" 이다(`markObjectSpawned`) — 받는 쪽이 프레임 수 창 없이 나타남을 가린다.
            const bool bBegin = event._phase == PhysicsContactPhase::Begin;
            deliverEvent( manager, event._objectA, event._objectB, event._bodyA, event._bodyB, zero, zero, hashed_string{}, 0.0f, event._phase, event._bTriggerA,
                          event._bTriggerB, true, event._bIs2D, event._hitFraction, bBegin && isSpawnedInStep( event._objectB, event._step ) );
            if ( event._objectA != event._objectB ) // 자기 몸과 자기 트리거의 겹침은 한 번만 받는다
            {
                deliverEvent( manager, event._objectB, event._objectA, event._bodyB, event._bodyA, zero, zero, hashed_string{}, 0.0f, event._phase, event._bTriggerB,
                              event._bTriggerA, true, event._bIs2D, event._hitFraction, bBegin && isSpawnedInStep( event._objectA, event._step ) );
            }
        };
        for ( const PhysicsOverlapEvent& event : _listOverlapTransition )
        {
            deliverOverlap( event );
        }
        for ( const PhysicsOverlapEvent& event : _listOverlapStay )
        {
            deliverOverlap( event );
        }
    }

    void ScenePhysicsSubsystem::markObjectSpawned( uint64 objectID )
    {
        _listSpawnedObject.push_back( SpawnedObject{ objectID, _stepCount } );
    }

    bool ScenePhysicsSubsystem::isSpawnedInStep( uint64 objectID, uint64 step ) const
    {
        for ( const SpawnedObject& spawned : _listSpawnedObject )
        {
            const bool bStepMatches = spawned._stepCount + 1u == step && step <= _stepCount;
            if ( spawned._objectID == objectID && bStepMatches )
                return true;
        }
        return false;
    }

    void ScenePhysicsSubsystem::collectContactLog( vector<PhysicsContactLogEntry>& outListEntry ) const
    {
        outListEntry.clear();
        for ( const PhysicsContactLogEntry& entry : _pContactLog->_listEntry )
        {
            outListEntry.push_back( entry );
        }
    }

    void ScenePhysicsSubsystem::deliverEvent( GameObjectManager& manager, uint64 selfUserData, uint64 otherUserData, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody,
                                              const float3& point, const float3& normal, const hashed_string& otherSurface, float32 impulse, PhysicsContactPhase phase, bool bSelfTrigger,
                                              bool bOtherTrigger, bool bOverlap, bool bIs2D, float32 hitFraction, bool bOtherSpawnedInside )
    {
        GameObject* pSelf = selfUserData != 0 ? manager.findGameObjectByID( selfUserData ) : nullptr;
        if ( pSelf == nullptr || pSelf->isActiveInHierarchy() == false )
            return;
        GameObject* pOther = otherUserData != 0 ? manager.findGameObjectByID( otherUserData ) : nullptr;
        if ( phase == PhysicsContactPhase::Stay )
        {
            deliverStay( selfUserData, pOther, selfBody, otherBody, point, normal, otherSurface, impulse, bSelfTrigger, bOtherTrigger, bOverlap, bIs2D );
            return;
        }
        // 듣는 컴포넌트만 받는다(`GameObjectEvents` — 구독 · 해지 · 스폰 · 파괴를 처리 안에서 해도 된다). 유지는 위에서 `deliverStay` 로 갔다.
        const bool bBegin = phase == PhysicsContactPhase::Begin;
        if ( bOverlap )
        {
            OverlapInfo overlap          = ScenePhysicsInternal::makeOverlapInfo( pOther, selfBody, otherBody, bSelfTrigger, bOtherTrigger );
            overlap._hitFraction         = hitFraction;
            overlap._bOtherSpawnedInside = bOtherSpawnedInside ? SW_TRUE : SW_FALSE;
            GameObjectEvents::broadcastOverlap( *pSelf, bBegin, overlap );
            return;
        }
        const CollisionInfo collision = ScenePhysicsInternal::makeCollisionInfo( pOther, selfBody, otherBody, point, normal, otherSurface, impulse, bIs2D );
        GameObjectEvents::broadcast( *pSelf, bBegin ? &GameObjectEvents::_collisionBegin : &GameObjectEvents::_collisionEnd, collision );
    }

    void ScenePhysicsSubsystem::deliverStay( uint64 selfUserData, GameObject* pOther, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody, const float3& point,
                                             const float3& normal, const hashed_string& otherSurface, float32 impulse, bool bSelfTrigger, bool bOtherTrigger, bool bOverlap, bool bIs2D )
    {
        // 유지는 올린 듣는 쪽만 받는다 — 쌍의 다른 쪽이 들어서 나온 유지면 이 쪽은 없다(감사 S-1).
        auto iter = _mapStayListener.find( selfUserData );
        if ( iter == _mapStayListener.end() )
            return;
        _listStayTarget               = iter->second; // 처리가 듣는 쪽을 올리고 내릴 수 있다
        const OverlapInfo   overlap   = ScenePhysicsInternal::makeOverlapInfo( pOther, selfBody, otherBody, bSelfTrigger, bOtherTrigger );
        const CollisionInfo collision = ScenePhysicsInternal::makeCollisionInfo( pOther, selfBody, otherBody, point, normal, otherSurface, impulse, bIs2D );
        for ( const ContactStayListenerEntry& entry : _listStayTarget )
        {
            const bool bInactive = entry._pComponent->isPendingDestroy() || entry._pComponent->isActiveSelf() == false;
            if ( bInactive )
                continue;
            if ( bOverlap && entry._listener._pOnOverlapStay != nullptr )
                entry._listener._pOnOverlapStay( *entry._pComponent, overlap );
            else if ( bOverlap == false && entry._listener._pOnCollisionStay != nullptr )
                entry._listener._pOnCollisionStay( *entry._pComponent, collision );
        }
    }

    void ScenePhysicsSubsystem::drawDebug( IPhysicsDebugRenderer& renderer ) const
    {
        if ( _pScene3D != nullptr )
            _pScene3D->drawDebug( renderer );
        if ( _pScene2D != nullptr )
            _pScene2D->drawDebug( renderer );
    }

    void ScenePhysicsSubsystem::applyPreviewPolicy( const ScenePreviewPolicy& policy )
    {
        setFixedStepOverride( policy._fixedStepOverride );
    }
} // namespace sw
