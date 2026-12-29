#include "pch.h"

#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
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

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneMoveQueue.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Component/RigidBodyBaseComponent.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    namespace
    {
        /**
         * @class ScenePhysicsEventsSubsystem
         * @brief 물리 접촉 이벤트를 `FlushPostPhysics` 단계(물리가 쓴 트랜스폼을 펼친 뒤)에서 나눠 주는 씬 서브시스템입니다(`ScenePhysicsSubsystem::deliverFrameEvents`).
         * @details 물리 단계 안의 동기 가상 호출을 시뮬레이션 밖 한 자리로 뺀다 — 처리는 이번 프레임의 펼친 자리를 보고, 그 뒤 PostPhysics 틱이 처리 결과를 본다.
         */
        class ScenePhysicsEventsSubsystem final : public ISceneSubsystem
        {
        public:
            static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();
            SW_SUBSYSTEM_NAME( "ScenePhysicsEventsSubsystem", MemoryTag::Physics );
            static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
            /** @brief 물리 서비스(`ScenePhysicsSubsystem`)가 먼저 선다. */
            span<const utf8* const> getSubsystemDependencies() const override;

            explicit ScenePhysicsEventsSubsystem( GameObjectManager& manager );
            /** @brief 마지막 물리 프레임의 이벤트를 나눠 줍니다. */
            void update( GameSeconds deltaTime ) override;
            /** @brief 들고 있는 것이 없다 — 남은 이벤트는 `ScenePhysicsSubsystem` 가 든다. */
            void onSceneCleared() override {}

        private:
            GameObjectManager& _manager;
        };

        struct ScenePhysicsSubsystemInternal
        {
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

            /** @brief @p component 의 몸(@p inoutListShape, 제자리에서 줄인다)을 아래로 @p distance 쓸어 받쳐 줄 충돌(위를 보는 면)이 닿으면 true 입니다. */
            [[nodiscard]] static bool hasFloorBelow( const PhysicsComponent& component, vector<PhysicsShapeDesc3D>& inoutListShape, const float3& position, const quaternion& rotation,
                                                     const IPhysicsScene3D& scene, PhysicsLayerMask layerMask, float32 distance, vector<PhysicsCastHit3D>& inoutListHit )
            {
                PhysicsQueryFilter filter{ layerMask };
                filter._ignoreUserData = component.getOwnerObjectID(); // 제 몸(바디 · 히트 박스)은 바닥이 아니다
                for ( PhysicsShapeDesc3D& shape : inoutListShape )
                {
                    shrinkForFloorSweep( shape );
                    inoutListHit.clear();
                    // 처음 닿는 것 하나가 아니라 바디마다 본다 — 옆 벽에 먼저 닿아도 그 아래 바닥을 찾는다.
                    (void)scene.shapeCastAll( shape, position, rotation, float3{ 0.0f, -1.0f, 0.0f }, distance + kFloorSweepSkin, filter, inoutListHit );
                    for ( const PhysicsCastHit3D& hit : inoutListHit )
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

            /** @brief 시계 @p clock 의 오브젝트에 물리 컴포넌트가 있는가입니다. */
            static bool hasComponentOnClock( span<const vector<PhysicsComponent*>> arrListComponent, uint16 clock )
            {
                for ( const vector<PhysicsComponent*>& listComponent : arrListComponent )
                {
                    for ( const PhysicsComponent* pComponent : listComponent )
                    {
                        if ( pComponent->getOwner().getTimeClock() == clock )
                            return true;
                    }
                }
                return false;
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
        };

        /** @brief 일부만 흐르는 걸음에서 지금 스텝에 시간이 흐르는 바디를 고르는 거름입니다. */
        class ClockStepFilter final : public IPhysicsStepFilter
        {
        public:
            ClockStepFilter( const GameObjectManager& manager, const PhysicsStepClock& stepClock, uint32 stepIndex )
                : _manager{ manager }
                , _stepClock{ stepClock }
                , _stepIndex{ stepIndex }
            {
            }

            bool isStepped( uint64 userData ) const override
            {
                const GameObject* const pObject = _manager.findGameObjectByID( userData );
                const uint16            clock   = pObject != nullptr ? pObject->getTimeClock() : SceneTimeClocks::kWorldClock;
                for ( const PhysicsStepClock::StepGroup& group : _stepClock.getGroups() )
                {
                    if ( _stepClock.makeClockGroup( group ).contains( clock ) )
                        return _stepIndex < group._stepCount;
                }
                return false;
            }

        private:
            const GameObjectManager& _manager;
            const PhysicsStepClock&  _stepClock;
            uint32                   _stepIndex;
        };

        /** @brief 리플레이 키의 물리 몫입니다(`ScenePhysicsSubsystem::writeSimulationState`). 3D 씬 바이트는 백엔드가 쓴 그대로 싣습니다. */
        struct PhysicsSimulationState
        {
            PhysicsStepClock::SavedTime _clock;
            vector<uint8>               _bytes3D;
            vector<uint8>               _componentSteps;  ///< 컴포넌트 스텝 상태(`PhysicsComponentStates` 의 바이트, `PhysicsComponent::serializeStepState`)
            vector<uint8>               _componentInputs; ///< 컴포넌트 입력 상태(같은 형식, `PhysicsComponent::serializeInputState`)

            SW_DECLARE_STATE_IO();
        };

        void PhysicsSimulationState::serializeState( StateIO& io )
        {
            io.value( _clock._accumulator );
            io.value( _clock._stepCount );
            io.list( _clock._listClock );
            io.list( _clock._listClockAccumulator );
            io.value( _bytes3D );
            io.value( _componentSteps );
            io.value( _componentInputs );
            io.end();
        }

        /**
         * @brief 리플레이 키에 싣는 물리 컴포넌트들의 상태 한 갈래입니다(스텝 상태나 입력 상태, `ScenePhysicsSubsystem::writeComponentStates`).
         * @details 컴포넌트는 (주인 오브젝트 id, 주인 안의 지역 id `ComponentStableKey::getLocalID`)로 짝짓는다 — 스냅숏 복원 뒤에도 같은 열쇠다.
         *          같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 등록 차례 대신 그 열쇠 차례로 적는다.
         */
        struct PhysicsComponentStates
        {
            struct Entry
            {
                uint64        _objectID{ 0 };
                uint64        _componentID{ 0 };
                vector<uint8> _bytes;
            };
            vector<Entry> _listEntry;

            SW_DECLARE_STATE_IO();
        };

        void PhysicsComponentStates::serializeState( StateIO& io )
        {
            io.list( _listEntry, []( StateIO& entryIO, Entry& entry )
            {
                entryIO.value( entry._objectID );
                entryIO.value( entry._componentID );
                entryIO.value( entry._bytes );
            } );
            io.end();
        }
    } // namespace

    SW_SCENE_SUBSYSTEM( ScenePhysicsSubsystem, Physics, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Transform }, SceneDataTypeSet{}, SceneDataTypeSet{ SceneDataType::Structure } ) )
    // 나눠 줄 이벤트는 `ScenePhysicsSubsystem` 가 든다 — 이 서브시스템은 들고 있는 것이 없다.
    SW_SCENE_SUBSYSTEM( ScenePhysicsEventsSubsystem, FlushPostPhysics, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Structure, SceneDataType::Transform, SceneDataType::AnimatorState, SceneDataType::Navigation }, SceneDataTypeSet{}, SceneDataTypeSet{} ) )

    struct ScenePhysicsSubsystem::FloorTracking
    {
        SceneMoveListener         _moves;         ///< 바닥을 물을 바디 · 캐릭터의 움직임(스트리밍하는 동안만 듣는다)
        vector<SceneComponent*>   _listMoved{};   ///< 이번 프레임에 움직인 것(재사용)
        vector<PhysicsComponent*> _listMissing{}; ///< 바닥 없는 자리에 있는 것 — 컴포넌트가 자기 자리(`_floorMissingIndex`)를 든다
        uint64                    _serial{ 0 };   ///< 마지막으로 본 바닥 번호(`SceneStreamingSubsystem::getFloorSerial`)
        DevCounter                _checkCount;    ///< `getFloorCheckCount`

        explicit FloorTracking( GameObjectManager& manager )
            : _moves{ manager }
        {
        }
    };

    PhysicsStepClock::PhysicsStepClock()
        : _timer{}
        , _stepCount{ 0 }
        , _stepSerial{ 0 }
        , _worldStepSerial{ 0 }
        , _listClockTimer{}
        , _listStepGroup{}
        , _listFastClock{}
    {
    }

    void PhysicsStepClock::configure( float32 fixedStep, float32 maxFrameTime )
    {
        _timer.configure( fixedStep, maxFrameTime );
    }

    void PhysicsStepClock::reset()
    {
        _timer.reset();
        _listClockTimer.clear();
    }

    PhysicsStepClock::SavedTime PhysicsStepClock::save() const
    {
        SavedTime saved;
        saved._accumulator = _timer.getAccumulator();
        saved._stepCount   = _stepCount;
        for ( const ClockStepTimer& clockTimer : _listClockTimer )
        {
            saved._listClock.push_back( clockTimer._clock );
            saved._listClockAccumulator.push_back( clockTimer._timer.getAccumulator() );
        }
        return saved;
    }

    bool PhysicsStepClock::restore( const SavedTime& saved )
    {
        FixedStepTimer timer = _timer;
        if ( saved._listClock.size() != saved._listClockAccumulator.size() || timer.restoreAccumulator( saved._accumulator ) == false )
            return false;
        vector<ClockStepTimer> listClockTimer;
        for ( size_t index = 0; index < saved._listClock.size(); ++index )
        {
            listClockTimer.push_back( ClockStepTimer{ timer, saved._stepCount, saved._listClock[index] } );
            if ( listClockTimer.back()._timer.restoreAccumulator( saved._listClockAccumulator[index] ) == false )
                return false;
        }
        _timer           = timer;
        _stepCount       = saved._stepCount;
        _stepSerial      = saved._stepCount;
        _worldStepSerial = saved._stepCount;
        _listClockTimer  = std::move( listClockTimer );
        return true;
    }

    uint64 PhysicsStepClock::getLastStepSerial( uint16 clock ) const
    {
        for ( const ClockStepTimer& clockTimer : _listClockTimer )
        {
            if ( clockTimer._clock == clock )
                return clockTimer._lastStepSerial;
        }
        return _worldStepSerial; // 세계보다 빠르지 않은 시계는 모두 세계 묶음이다
    }

    void PhysicsStepClock::prepareGroups( const SceneTimeClocks& clocks, GameSeconds frameTime, span<const vector<PhysicsComponent*>> arrListComponent )
    {
        clocks.collectFasterClocks( _listFastClock );
        VectorUtil::removeIf( _listFastClock, [arrListComponent]( uint16 clock )
        { return ScenePhysicsSubsystemInternal::hasComponentOnClock( arrListComponent, clock ) == false; } );
        VectorUtil::removeIf( _listClockTimer, [this]( const ClockStepTimer& clockTimer )
        { return VectorUtil::contains( _listFastClock, clockTimer._clock ) == false; } );
        // 새로 빨라진 시계는 세계 누적기를 이어받는다 — 1 배속으로 돌던 바디의 스텝 차례가 그대로다.
        for ( const uint16 clock : _listFastClock )
        {
            bool bFound = false;
            for ( const ClockStepTimer& clockTimer : _listClockTimer )
            {
                if ( clockTimer._clock == clock )
                    bFound = true;
            }
            if ( bFound == false )
                _listClockTimer.push_back( ClockStepTimer{ _timer, _worldStepSerial, clock } );
        }

        _listStepGroup.clear();
        // 세계 바디는 세계 걸음에만 돈다. 빠른 시계에 물리가 없으면 그 추가 걸음에는 아무 묶음도 돌지 않는다.
        const bool bWorldRunning = clocks.isSteppedOut( SceneTimeClocks::kWorldClock ) == false;
        _listStepGroup.push_back( StepGroup{ &_timer, &_worldStepSerial, frameTime.count(), 0, SceneTimeClocks::kWorldClock, bWorldRunning } );
        for ( ClockStepTimer& clockTimer : _listClockTimer )
        {
            _listStepGroup.push_back( StepGroup{ &clockTimer._timer, &clockTimer._lastStepSerial, clocks.computeStepDelta( clockTimer._clock, frameTime ).count(), 0,
                                                 clockTimer._clock, clocks.isSteppedOut( clockTimer._clock ) == false } );
        }
    }

    uint32 PhysicsStepClock::consumeFrameTime()
    {
        uint32 maxStepCount = 0;
        for ( StepGroup& group : _listStepGroup )
        {
            if ( group._bRunning )
                group._stepCount = static_cast<uint32>( group._pTimer->consume( GameSeconds{ group._deltaTime } ).getCount() );
            maxStepCount = MathUtil::max( maxStepCount, group._stepCount );
        }
        return maxStepCount;
    }

    bool PhysicsStepClock::isPartialStep( uint32 stepIndex ) const
    {
        for ( const StepGroup& group : _listStepGroup )
        {
            if ( group._stepCount <= stepIndex )
                return true;
        }
        return false;
    }

    void PhysicsStepClock::finishStep( const StepGroup& group )
    {
        *group._pLastStepSerial = _stepSerial;
        if ( group._clock == SceneTimeClocks::kWorldClock )
            ++_stepCount;
    }

    FixedStepClockGroup PhysicsStepClock::makeClockGroup( const StepGroup& group ) const
    {
        return FixedStepClockGroup{
            span<const uint16>{ _listFastClock.data(), _listFastClock.size() },
            *group._pLastStepSerial, group._clock
        };
    }

    FixedStepContext PhysicsStepClock::makeContext( ScenePhysicsSubsystem& physics, const StepGroup& group, float32 fixedStep, uint32 stepIndex, float32 alpha ) const
    {
        return FixedStepContext{ physics, makeClockGroup( group ), group._deltaTime, fixedStep, stepIndex, group._stepCount, alpha };
    }

    bool PhysicsStepClock::isPairSteppedOut( const GameObjectManager& manager, uint64 objectA, uint64 objectB ) const
    {
        const SceneTimeClocks& clocks = manager.getTimeClocks();
        if ( _listFastClock.empty() && clocks.isSteppedOut( SceneTimeClocks::kWorldClock ) == false )
            return false;
        const GameObject* const pObjectA = manager.findGameObjectByID( objectA );
        const GameObject* const pObjectB = manager.findGameObjectByID( objectB );
        const bool              bOutA    = pObjectA == nullptr || clocks.isSteppedOut( pObjectA->getTimeClock() );
        const bool              bOutB    = pObjectB == nullptr || clocks.isSteppedOut( pObjectB->getTimeClock() );
        return bOutA && bOutB;
    }

    struct PhysicsContactEvents::ContactLog
    {
        static constexpr uint32                       kCapacity = 32; ///< 넘으면 오래된 것이 밀린다
        RingBuffer<PhysicsContactLogEntry, kCapacity> _listEntry{};
    };

    PhysicsContactEvents::PhysicsContactEvents()
        : _listFrameEvent3D{}
        , _listFrameEvent2D{}
        , _listStepEventEnd3D{}
        , _listStepEventEnd2D{}
        , _listSweptOverlap2D{}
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
        , _lastStayListenerID{ 0 }
        , _bPending{ SW_FALSE }
    {
    }

    PhysicsContactEvents::~PhysicsContactEvents() = default;

    void PhysicsContactEvents::clear()
    {
        _listFrameEvent3D.clear();
        _listFrameEvent2D.clear();
        _listSweptOverlap2D.clear();
        _overlapTracker.clear(); // 씬과 함께 모든 겹침이 사라진다 — 이탈 없이 잊는다(받을 오브젝트도 함께 내려간다)
        _listSpawnedObject.clear();
        _bPending = SW_FALSE;
    }

    void PhysicsContactEvents::beginFrame()
    {
        _listFrameEvent3D.clear();
        _listFrameEvent2D.clear();
        _listStepEventEnd3D.clear();
        _listStepEventEnd2D.clear();
        _listSweptOverlap2D.clear();
    }

    void PhysicsContactEvents::appendStep( const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D )
    {
        if ( pScene3D != nullptr )
        {
            const vector<PhysicsContactEvent3D>& listEvent = pScene3D->getContactEvents();
            _listFrameEvent3D.insert( _listFrameEvent3D.end(), listEvent.begin(), listEvent.end() );
        }
        if ( pScene2D != nullptr )
        {
            const vector<PhysicsContactEvent2D>& listEvent = pScene2D->getContactEvents();
            _listFrameEvent2D.insert( _listFrameEvent2D.end(), listEvent.begin(), listEvent.end() );
        }
        _listStepEventEnd3D.push_back( _listFrameEvent3D.size() );
        _listStepEventEnd2D.push_back( _listFrameEvent2D.size() );
    }

    optional<uint64> PhysicsContactEvents::addStayListener( Component& component, const ContactStayListener& listener )
    {
        const GameObject& owner = component.getOwner();
        if ( owner.getObjectID() == 0 )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.StayListenerWithoutObject", "A contact stay listener has no owner object - it would never receive Stay" );
            return nullopt;
        }
        if ( listener._pOnCollisionStay == nullptr && listener._pOnOverlapStay == nullptr )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.StayListenerWithoutFunction", "'%#': a contact stay listener has neither a collision nor an overlap function", owner.getName().c_str() );
            return nullopt;
        }
        vector<StayListenerEntry>& listListener = _mapStayListener[owner.getObjectID()];
        for ( const StayListenerEntry& entry : listListener )
        {
            if ( entry._pComponent == &component )
            {
                SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.StayListenerTwice", "'%#': the same component added a contact stay listener twice", owner.getName().c_str() );
                return nullopt;
            }
        }
        const uint64 listenerID = ++_lastStayListenerID;
        listListener.push_back( StayListenerEntry{ &component, listener, listenerID } );
        _mapStayListenerObject[listenerID] = owner.getObjectID();
        return listenerID;
    }

    uint64 PhysicsContactEvents::removeStayListener( uint64 listenerID )
    {
        const auto objectIter = _mapStayListenerObject.find( listenerID );
        SW_ASSERT( objectIter != _mapStayListenerObject.end() ); // 구독이 살아 있는 동안 등록도 있다
        auto iter = _mapStayListener.find( objectIter->second );
        _mapStayListenerObject.erase( objectIter );
        SW_ASSERT( iter != _mapStayListener.end() );
        vector<StayListenerEntry>& listListener = iter->second;
        for ( size_t index = 0; index < listListener.size(); ++index )
        {
            if ( listListener[index]._listenerID != listenerID )
                continue;
            VectorUtil::removeAt( listListener, index );
            break;
        }
        const uint64 objectID = iter->first;
        if ( listListener.empty() )
            _mapStayListener.erase( objectID );
        return objectID;
    }

    bool PhysicsContactEvents::hasStayListener( uint64 objectID ) const
    {
        return ContainerUtil::contains( _mapStayListener, objectID );
    }

    void PhysicsContactEvents::delaySpawned( const IPhysicsStepFilter& filter )
    {
        for ( SpawnedObject& spawned : _listSpawnedObject )
        {
            if ( filter.isStepped( spawned._objectID ) == false )
                ++spawned._stepSerial;
        }
    }

    void PhysicsContactEvents::deliver( GameObjectManager& manager, const PhysicsStepClock& clock )
    {
        _bPending = SW_FALSE;
        {
            // 유지 사본(`_listStayTarget`)이 듣는 컴포넌트 날 포인터를 든다 — 처리가 지운 컴포넌트는 파괴 단계까지 삭제 대기로 남는다.
            const ScopedStructuralFreeze freeze = manager.freezeComponentDestroy();
            dispatch( manager, clock, freeze );
        }
        // 첫 스텝을 지난 오브젝트의 나타남 표시는 이 나눠 주기로 끝났다 — 스텝이 없던 프레임(높은 프레임률)은 표시를 그대로 둔다.
        VectorUtil::removeIf( _listSpawnedObject, [lastStepSerial = clock.getStepSerial()]( const SpawnedObject& spawned )
        { return spawned._stepSerial < lastStepSerial; } );
    }

    void PhysicsContactEvents::dispatch( GameObjectManager& manager, const PhysicsStepClock& clock, const ScopedStructuralFreeze& /*freeze*/ )
    {
        const uint64 stepSerial = clock.getStepSerial();
        const bool   bNoEvent   = _listFrameEvent3D.empty() && _listFrameEvent2D.empty() && _listSweptOverlap2D.empty();
        const bool   bWantStay  = _mapStayListener.empty() == false; // 겹침 유지는 이벤트가 없는 프레임에도 안에 있는 쌍마다 난다
        if ( bNoEvent && bWantStay == false )
            return;
        // 처리가 바디를 만들거나 지워도(다음 프레임의 이벤트가 된다) 이 프레임의 목록은 그대로 돈다 — 베껴 둔다.
        // 멤버에 베껴 용량을 재사용한다(접촉이 있는 프레임마다 지난다). 이 함수는 `deliver` 에서만 불려 다시 들어오지 않는다.
        _listDispatchEvent3D                             = _listFrameEvent3D;
        _listDispatchEvent2D                             = _listFrameEvent2D;
        _listDispatchSwept                               = _listSweptOverlap2D;
        const vector<PhysicsContactEvent3D>& listEvent3D = _listDispatchEvent3D;
        const vector<PhysicsContactEvent2D>& listEvent2D = _listDispatchEvent2D;
        const vector<SweptOverlap2D>&        listSwept   = _listDispatchSwept;
        // 접촉 기록 — 시작 · 끝만 고정 용량 고리에(진단, 유지는 스텝마다 쏟아져 뺀다).
        const auto recordLog = [this, stepSerial]( uint64 objectA, uint64 objectB, const float3& point, const float3& normal, float32 impulse, PhysicsContactPhase phase, bool bOverlap, bool bIs2D )
        {
            if ( phase == PhysicsContactPhase::Stay )
                return;
            _pContactLog->_listEntry.push(
                PhysicsContactLogEntry{ stepSerial, objectA, objectB, point, normal, impulse, phase, static_cast<uint8>( bOverlap ? SW_TRUE : SW_FALSE ), static_cast<uint8>( bIs2D ? SW_TRUE : SW_FALSE ) } );
        };
        // 겹침은 바디 쌍으로 나누지 않는다 — 추적기가 오브젝트 쌍으로 세어 아래에서 한 번에 낸다(트리거 계약: 몸이 여럿이어도 한 번, 이탈 먼저).
        const auto recordOverlap = [this]( uint64 objectA, uint64 objectB, PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bTriggerA, bool bTriggerB, bool bIs2D,
                                           float32 hitFraction, PhysicsContactPhase phase, uint64 step )
        { _overlapTracker.record( PhysicsOverlapEvent{ objectA, objectB, bodyA, bodyB, hitFraction, phase, bTriggerA, bTriggerB, bIs2D, step } ); };
        // 알림이 온 스텝 — 쌓은 차례가 스텝 차례라 경계 목록으로 가른다.
        const uint64 firstStep = stepSerial + 1u - static_cast<uint64>( _listStepEventEnd3D.size() );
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
                const float3 point  = float3::fromPlanar( event._point ); // 2D 는 Z 0
                const float3 normal = float3::fromPlanar( event._normal );
                recordLog( event._userDataA, event._userDataB, point, normal, event._impulse, event._phase, event.isOverlap(), bIs2D );
                const bool bTriggerA = event._bTriggerA == SW_TRUE;
                const bool bTriggerB = event._bTriggerB == SW_TRUE;
                if ( event.isOverlap() )
                {
                    // 자기 몸과 자기 트리거의 겹침은 세지 않는다 — 받는 쪽이 하나라 "상대가 트리거인가" 가 바디 핸들 차례로 정해지고, 몸을 다시 지으면(껐다 켬) 같은 겹침의 뜻이 뒤집힌다
                    // (2D 무너지는 발판이 돌아온 뒤 자기 몸을 올라선 것으로 셌다). 유니티가 한 강체의 콜라이더끼리 트리거 사건을 내지 않는 것과 같다.
                    if ( event._userDataA != event._userDataB )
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
                if ( swept._selfUserData == swept._otherUserData )
                    continue; // 자기 쌍은 세지 않는다(위 `dispatchContacts` 와 같다)
                recordOverlap( swept._selfUserData, swept._otherUserData, swept._selfBody, swept._otherBody, swept._bSelfTrigger, swept._bOtherTrigger, true, swept._hitFraction, phase, sweptStep );
            }
        }
        dispatchContacts( listEvent2D, _listStepEventEnd2D, true );

        // 겹침 진입 · 이탈(이탈 먼저) → 유지. 처리가 오브젝트를 지우거나 만들어도 결과 목록은 멤버 사본이라 흔들리지 않는다(새 겹침은 다음 프레임 알림이 된다).
        _overlapTracker.flushEvents( _listOverlapTransition, _listOverlapStay, bWantStay );
        const auto deliverOverlap = [this, &manager, stepSerial]( const PhysicsOverlapEvent& event )
        {
            const float3 zero{};
            // 진입이 상대 첫 바디의 첫 스텝에서 왔으면 "안에서 생김" 이다(`markObjectSpawned`) — 받는 쪽이 프레임 수 창 없이 나타남을 가린다.
            const bool bBegin = event._phase == PhysicsContactPhase::Begin;
            deliverEvent( manager, event._objectA, event._objectB, event._bodyA, event._bodyB, zero, zero, hashed_string{}, 0.0f, event._phase, event._bTriggerA,
                          event._bTriggerB, true, event._bIs2D, event._hitFraction, bBegin && isSpawnedInStep( event._objectB, event._step, stepSerial ) );
            deliverEvent( manager, event._objectB, event._objectA, event._bodyB, event._bodyA, zero, zero, hashed_string{}, 0.0f, event._phase, event._bTriggerB,
                          event._bTriggerA, true, event._bIs2D, event._hitFraction, bBegin && isSpawnedInStep( event._objectA, event._step, stepSerial ) );
        };
        for ( const PhysicsOverlapEvent& event : _listOverlapTransition )
        {
            deliverOverlap( event );
        }
        for ( const PhysicsOverlapEvent& event : _listOverlapStay )
        {
            // 유지는 씬 걸음마다 낸다 — 두 오브젝트 모두 이 걸음에 돌지 않으면 내지 않는다.
            if ( clock.isPairSteppedOut( manager, event._objectA, event._objectB ) == false )
                deliverOverlap( event );
        }
    }

    void PhysicsContactEvents::markSpawned( uint64 objectID, uint64 stepSerial )
    {
        _listSpawnedObject.push_back( SpawnedObject{ objectID, stepSerial } );
    }

    bool PhysicsContactEvents::isSpawnedInStep( uint64 objectID, uint64 step, uint64 lastStepSerial ) const
    {
        for ( const SpawnedObject& spawned : _listSpawnedObject )
        {
            const bool bStepMatches = spawned._stepSerial + 1u == step && step <= lastStepSerial;
            if ( spawned._objectID == objectID && bStepMatches )
                return true;
        }
        return false;
    }

    void PhysicsContactEvents::collectLog( vector<PhysicsContactLogEntry>& outListEntry ) const
    {
        outListEntry.clear();
        for ( const PhysicsContactLogEntry& entry : _pContactLog->_listEntry )
        {
            outListEntry.push_back( entry );
        }
    }

    void PhysicsContactEvents::deliverEvent( GameObjectManager& manager, uint64 selfUserData, uint64 otherUserData, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody,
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
            OverlapInfo overlap          = ScenePhysicsSubsystemInternal::makeOverlapInfo( pOther, selfBody, otherBody, bSelfTrigger, bOtherTrigger );
            overlap._hitFraction         = hitFraction;
            overlap._bOtherSpawnedInside = bOtherSpawnedInside ? SW_TRUE : SW_FALSE;
            GameObjectEvents::broadcastOverlap( *pSelf, bBegin, overlap );
            return;
        }
        const CollisionInfo collision = ScenePhysicsSubsystemInternal::makeCollisionInfo( pOther, selfBody, otherBody, point, normal, otherSurface, impulse, bIs2D );
        GameObjectEvents::broadcast( *pSelf, bBegin ? &GameObjectEvents::_collisionBegin : &GameObjectEvents::_collisionEnd, collision );
    }

    void PhysicsContactEvents::deliverStay( uint64 selfUserData, GameObject* pOther, PhysicsBodyHandle selfBody, PhysicsBodyHandle otherBody, const float3& point,
                                            const float3& normal, const hashed_string& otherSurface, float32 impulse, bool bSelfTrigger, bool bOtherTrigger, bool bOverlap, bool bIs2D )
    {
        // 유지는 올린 듣는 쪽만 받는다 — 쌍의 다른 쪽이 들어서 나온 유지면 이 쪽은 없다(감사 S-1).
        auto iter = _mapStayListener.find( selfUserData );
        if ( iter == _mapStayListener.end() )
            return;
        _listStayTarget               = iter->second; // 처리가 듣는 쪽을 올리고 내릴 수 있다
        const OverlapInfo   overlap   = ScenePhysicsSubsystemInternal::makeOverlapInfo( pOther, selfBody, otherBody, bSelfTrigger, bOtherTrigger );
        const CollisionInfo collision = ScenePhysicsSubsystemInternal::makeCollisionInfo( pOther, selfBody, otherBody, point, normal, otherSurface, impulse, bIs2D );
        for ( const StayListenerEntry& entry : _listStayTarget )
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

    ScenePhysicsSubsystem::ScenePhysicsSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _pPhysicsSystem{ ISubsystemLocator::findSubsystemFrom<PhysicsSubsystem>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) }
        , _listCollider2D{}
        , _listMovedCollider2D{}
        , _listCastScratch3D{}
        , _listFloorShape{}
        , _sweepScratch2D{}
        , _pScene3D{}
        , _pScene2D{}
        , _arrListComponent{}
        , _listBodyPoseSlot3D{}
        , _listBodyPoseSlot2D{}
        , _poseRead3D{}
        , _poseRead2D{}
        , _listPoseWrite{}
        , _listCharacterMove3D{}
        , _listTransformWrite{}
        , _contacts{}
        , _stepClock{}
        , _pendingSimulationState3D{}
        , _pendingComponentSteps{}
        , _mapPendingObjectID{}
        , _pFloor{ make_unique<FloorTracking>( manager ) }
        , _openReadScopeCount{ 0 }
        , _debrisBudget{}
        , _fixedStepOverride{}
        , _bConfigured{ SW_FALSE }
        , _bStreamingHolds{ SW_FALSE }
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
        const bool                     bStreaming = streaming.hasStreamingCells();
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
                    _listFloorShape.clear();
                    pComponent->collectStreamingFloorShapes( bodyScale, _listFloorShape );
                    bSupported = ScenePhysicsSubsystemInternal::hasFloorBelow( *pComponent, _listFloorShape, bodyPosition, bodyRotation, *pQuery, getGroundQueryLayerMask(),
                                                                               pSettings->_streamingFloorProbeDistance, _listCastScratch3D );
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
        VectorUtil::removeAtSwapTracked( _pFloor->_listMissing, component, &PhysicsComponent::_floorMissingIndex, PhysicsComponent::kNotRegistered );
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
            _pScene3D->applyWorldOffset( delta );
        if ( _pScene2D != nullptr )
            _pScene2D->applyWorldOffset( float2{ delta._x, delta._y } );
    }

    void ScenePhysicsSubsystem::onSceneCleared()
    {
        // 남은 컴포넌트가 들고 있는 핸들은 씬과 함께 무효가 된다 — 먼저 놓게 한다.
        for ( const vector<PhysicsComponent*>& listComponent : _arrListComponent )
        {
            for ( PhysicsComponent* pComponent : listComponent )
            {
                pComponent->releasePhysics( *this );
            }
        }
        _pScene3D.reset();
        _pScene2D.reset();
        _listBodyPoseSlot3D.clear();
        _listBodyPoseSlot2D.clear();
        _contacts.clear();
        _listMovedCollider2D.clear();
        _listPoseWrite.clear();
        _listCharacterMove3D.clear();
        _stepClock.reset();
        _pendingSimulationState3D.clear(); // 맡긴 상태는 비우기 전의 바디 것이다
        _pendingComponentSteps.clear();
        _mapPendingObjectID.clear();
    }

    void ScenePhysicsSubsystem::serializeComponentState( PhysicsComponent& component, bool bInputState, StateIO& io )
    {
        if ( bInputState )
            component.serializeInputState( io );
        else
            component.serializeStepState( io );
    }

    bool ScenePhysicsSubsystem::writeComponentStates( bool bInputState, vector<uint8>& outBytes ) const
    {
        PhysicsComponentStates states;
        Archive                archive; // 컴포넌트마다 새로 만들지 않고 하나에 이어 쓴 뒤 그 컴포넌트가 쓴 구간만 떼어 낸다(정적 바디가 대부분인 씬)
        for ( const vector<PhysicsComponent*>& listComponent : _arrListComponent )
        {
            for ( PhysicsComponent* pComponent : listComponent )
            {
                const uint64 begin = archive.getSize();
                {
                    StateIO io( archive );
                    serializeComponentState( *pComponent, bInputState, io );
                }
                if ( archive.isOk() == false )
                    return false;
                if ( archive.getSize() == begin )
                    continue; // 실을 것이 없다(정적 · 잠든 바디, 관절)
                states._listEntry.push_back( PhysicsComponentStates::Entry{ pComponent->getOwner().getObjectID(), ComponentStableKey::getLocalID( pComponent ),
                                                                            vector<uint8>( archive.getData() + begin, archive.getData() + archive.getSize() ) } );
            }
        }
        VectorUtil::sort( states._listEntry, []( const PhysicsComponentStates::Entry& lhs, const PhysicsComponentStates::Entry& rhs )
        { return lhs._objectID != rhs._objectID ? lhs._objectID < rhs._objectID : lhs._componentID < rhs._componentID; } );
        return StateIO::writeBytes( states, outBytes );
    }

    bool ScenePhysicsSubsystem::restoreComponentStates( bool bInputState, span<const uint8> bytes, const unordered_map<uint64, uint64>& mapObjectID, bool bReport )
    {
        PhysicsComponentStates states;
        if ( StateIO::readBytes( bytes.data(), bytes.size(), states ) == false )
            return false;
        // 지금 컴포넌트를 주인 id 로 묶는다. 키의 주인 id 는 복원 표로 옮긴 뒤 짝짓는다(`AnimationSubsystem::restoreSimulationState` 와 같은 길).
        unordered_map<uint64, vector<PhysicsComponent*>> mapOwnerComponent;
        for ( const vector<PhysicsComponent*>& listComponent : _arrListComponent )
        {
            for ( PhysicsComponent* pComponent : listComponent )
            {
                mapOwnerComponent[pComponent->getOwner().getObjectID()].push_back( pComponent );
            }
        }
        for ( const PhysicsComponentStates::Entry& entry : states._listEntry )
        {
            const auto mappedIt = mapObjectID.find( entry._objectID );
            if ( mappedIt == mapObjectID.end() )
                continue; // 스냅숏이 싣지 않는 오브젝트(일시 오브젝트)라 다시 서지 않았다
            PhysicsComponent* pFound  = nullptr;
            const auto        ownerIt = mapOwnerComponent.find( mappedIt->second );
            if ( ownerIt != mapOwnerComponent.end() )
            {
                for ( PhysicsComponent* pComponent : ownerIt->second )
                {
                    if ( ComponentStableKey::getLocalID( pComponent ) == entry._componentID )
                        pFound = pComponent;
                }
            }
            bool bRestored = false;
            if ( pFound != nullptr )
            {
                Archive archive( entry._bytes.data(), entry._bytes.size() );
                {
                    StateIO io( archive );
                    serializeComponentState( *pFound, bInputState, io );
                }
                bRestored = archive.isOk() && archive.getRemainingBytes() == 0;
            }
            if ( bReport && bRestored == false )
            {
                SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.ComponentStateNotRestored",
                                 "리플레이 키의 물리 컴포넌트 %# 상태(오브젝트 %#, 컴포넌트 %#)를 입히지 못했다 - 그 컴포넌트가 없거나 백엔드 객체가 서지 않았거나 바이트가 맞지 않는다. 재생이 기록과 갈린다",
                                 bInputState ? "입력" : "스텝", mappedIt->second, entry._componentID );
            }
        }
        return true;
    }

    bool ScenePhysicsSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        PhysicsSimulationState state;
        if ( _pScene3D != nullptr && _pScene3D->saveSimulationState( state._bytes3D ) == false )
            return false;
        const bool bComponentsWritten = writeComponentStates( false, state._componentSteps ) && writeComponentStates( true, state._componentInputs );
        if ( bComponentsWritten == false )
            return false;
        state._clock = _stepClock.save();
        return StateIO::writeBytes( state, outBytes );
    }

    bool ScenePhysicsSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        PhysicsSimulationState state;
        Archive                arch( bytes.data(), bytes.size() );
        bool                   bRead = state.readState( arch ) && _stepClock.restore( state._clock );
        // 컴포넌트의 스텝 상태는 여기서 한 번 입힌다 — 첫 물리 프레임 앞의 틱과 상태 해시가 마지막 걸음의 결과(캐릭터 속도)를 읽는다. 바디가 다시 선 뒤 한 번 더 입힌다(`applyPendingSimulationState`).
        // 입력 상태는 여기서만 입힌다 — 이 뒤의 틱이 쌓는 입력을 덮지 않는다.
        bRead = bRead && restoreComponentStates( false, span<const uint8>{ state._componentSteps.data(), state._componentSteps.size() }, context._mapObjectID, false );
        bRead = bRead && restoreComponentStates( true, span<const uint8>{ state._componentInputs.data(), state._componentInputs.size() }, context._mapObjectID, true );
        if ( bRead == false )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.SimulationStateUnread", "The physics state of the replay key could not be read - the physics is not restored" );
            return false;
        }
        _pendingSimulationState3D = std::move( state._bytes3D );
        _pendingComponentSteps    = std::move( state._componentSteps );
        _mapPendingObjectID       = context._mapObjectID;
        return true;
    }

    void ScenePhysicsSubsystem::applyPendingSimulationState()
    {
        if ( _pendingSimulationState3D.empty() && _pendingComponentSteps.empty() )
            return;
        vector<uint8> bytes;
        bytes.swap( _pendingSimulationState3D );
        vector<uint8> componentSteps;
        componentSteps.swap( _pendingComponentSteps );
        unordered_map<uint64, uint64> mapObjectID = std::move( _mapPendingObjectID );
        _mapPendingObjectID.clear();
        if ( bytes.empty() == false )
        {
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
        // 컴포넌트는 백엔드 객체를 다시 지을 때 스텝 자세를 트랜스폼(두 스텝 사이를 그린 값)에서 잡았다 — 키의 것으로 되돌린다. 바이트는 `restoreSimulationState` 가 이미 읽어 봤다.
        (void)restoreComponentStates( false, span<const uint8>{ componentSteps.data(), componentSteps.size() }, mapObjectID, true );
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
        VectorUtil::removeAtSwapTracked( _listCollider2D, *pCollider, &BoxCollider2DComponent::_colliderIndex, BoxCollider2DComponent::kNotRegistered );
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
        const PhysicsSubsystem* pSystem = findInitializedPhysicsSystem();
        if ( pSystem == nullptr )
        {
            SW_LOG_ERROR_ID( "ScenePhysicsSubsystem.TraceWithoutSettings", "Trace channel '%#' asked for but the scene has no physics settings", traceChannel.c_str() );
            return nullopt;
        }
        return pSystem->findTraceLayerMask( traceChannel ).transform( []( PhysicsLayerMask layers )
        { return PhysicsQueryFilter{ layers }; } );
    }

    PhysicsLayerMask ScenePhysicsSubsystem::getGroundQueryLayerMask() const
    {
        const PhysicsSubsystem* pSystem = findInitializedPhysicsSystem();
        return pSystem != nullptr ? pSystem->getGroundQueryLayerMask() : PhysicsLayerMask::makeEmpty();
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
        const EngineConfig& engineConfig = engine::EngineScopeUtil::getSubsystem<EngineConfig>();
        const uint32        subStepCount = pSettings->_subStepCount;
        const float32       fixedStep    = _fixedStepOverride > Duration::zero() ? _fixedStepOverride.toSecondsFloat32() : engineConfig._fixedDeltaTime;
        // 쌓인 시간은 그대로 두고 스텝과 프레임당 상한(스텝 수 × 스텝 길이)만 바꾼다.
        const float32 subStep = fixedStep / static_cast<float32>( subStepCount );
        _stepClock.configure( subStep, subStep * static_cast<float32>( engineConfig._maxFixedStepPerFrame * subStepCount ) );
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
                ScenePhysicsSubsystemInternal::applyStayListeners( *_pScene3D, _contacts.getStayListeners() );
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
                ScenePhysicsSubsystemInternal::applyStayListeners( *_pScene2D, _contacts.getStayListeners() );
        }
        return _pScene2D.get();
    }

    Subscription ScenePhysicsSubsystem::registerContactStayListener( Component& component, const ContactStayListener& listener )
    {
        const uint64           objectID   = component.getOwner().getObjectID();
        const bool             bFirst     = _contacts.hasStayListener( objectID ) == false;
        const optional<uint64> listenerID = _contacts.addStayListener( component, listener );
        if ( listenerID.has_value() == false )
            return Subscription{};
        if ( bFirst )
            applyContactStayListener( objectID, true );
        return _stayListenerSubscriptions->issue( *listenerID );
    }

    void ScenePhysicsSubsystem::releaseContactStayListener( uint64 listenerID )
    {
        const uint64 objectID = _contacts.removeStayListener( listenerID );
        if ( _contacts.hasStayListener( objectID ) == false )
            applyContactStayListener( objectID, false );
    }

    void ScenePhysicsSubsystem::applyContactStayListener( uint64 objectID, bool bListen )
    {
        // 씬은 처음 쓸 때 만든다 — 없으면 만들 때 `PhysicsContactEvents::getStayListeners` 를 다시 건다(`getScene3D` · `getScene2D`).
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
        VectorUtil::removeAtSwapTracked( listComponent, *pComponent, &PhysicsComponent::_physicsIndex, PhysicsComponent::kNotRegistered );
        removeFloorMissing( *pComponent );
        _pFloor->_moves.untrack( pComponent->getTransformSlot(), pComponent );
    }

    void ScenePhysicsSubsystem::registerBodyOwner( const RigidBodyMotion<PhysicsDimension3D>& owner )
    {
        ScenePhysicsSubsystemInternal::registerOwner( _listBodyPoseSlot3D, owner );
    }

    void ScenePhysicsSubsystem::registerBodyOwner( const RigidBodyMotion<PhysicsDimension2D>& owner )
    {
        ScenePhysicsSubsystemInternal::registerOwner( _listBodyPoseSlot2D, owner );
    }

    void ScenePhysicsSubsystem::unregisterBodyOwner( const RigidBodyMotion<PhysicsDimension3D>& owner )
    {
        ScenePhysicsSubsystemInternal::unregisterOwner( _listBodyPoseSlot3D, owner );
    }

    void ScenePhysicsSubsystem::unregisterBodyOwner( const RigidBodyMotion<PhysicsDimension2D>& owner )
    {
        ScenePhysicsSubsystemInternal::unregisterOwner( _listBodyPoseSlot2D, owner );
    }

    template <typename TDimension>
    void ScenePhysicsSubsystem::readMovedBodies( const vector<uint32>& listPoseSlot, const IPhysicsScene<TDimension>& scene, PoseReadBuffer<TDimension>& buffer )
    {
        using Pool = PhysicsPoseStorageSubsystem::Pool<TDimension>;
        using Page = PhysicsBodyPage<TDimension>;
        Pool& pool = engine::EngineScopeUtil::getSubsystem<PhysicsPoseStorageSubsystem>().getPool<TDimension>();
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
        job._stepCount = _stepClock.getStepSerial();
        EngineThreadAccess::parallelFor( count, ParallelSchedule::byCost(), job, span<PhysicsBodyState<TDimension>>( buffer._listState ) );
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
        SW_PROFILE_SCOPE( "GT.Physics.moveCharacters" ); // 부하 시나리오 `load/character_move` 가 워커 수별로 잰다(감사 S-8)
        if ( _pScene3D != nullptr )
            _pScene3D->moveCharacters( _listCharacterMove3D, fixedDeltaTime );
        _listCharacterMove3D.clear();
    }

    void ScenePhysicsSubsystem::applyPoseWrites( const ScopedStructuralFreeze& /*freeze*/ )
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
            write.setValue( SceneTransformPage::LocalValueBit::Position, poseWrite._position );
            write.setValue( SceneTransformPage::LocalValueBit::Rotation, poseWrite._rotation.getEulerAngles() );
            write.setValue( SceneTransformPage::LocalValueBit::Scale, poseWrite._scale );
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
        for ( const vector<PhysicsComponent*>& listComponent : _arrListComponent )
        {
            count += static_cast<uint32>( listComponent.size() );
        }
        return count;
    }

    ScopedPhysicsRead::ScopedPhysicsRead( ScenePhysicsSubsystem& owner, const IPhysicsScene3D* pQuery3D, const IPhysicsScene2D* pQuery2D )
        : _pOwner{ &owner }
        , _pQuery3D{ pQuery3D }
        , _pQuery2D{ pQuery2D }
    {
    }

    ScopedPhysicsRead::ScopedPhysicsRead( ScopedPhysicsRead&& other ) noexcept
        : _pOwner{ other._pOwner }
        , _pQuery3D{ other._pQuery3D }
        , _pQuery2D{ other._pQuery2D }
    {
        other._pOwner   = nullptr;
        other._pQuery3D = nullptr;
        other._pQuery2D = nullptr;
    }

    ScopedPhysicsRead::~ScopedPhysicsRead()
    {
        SW_ASSERT( _pOwner == nullptr ); // 워커를 기다린 뒤 `ScenePhysicsSubsystem::closeReadScope` 로 닫는다 — 버리면 스텝이 영영 막힌다
    }

    ScopedPhysicsRead ScenePhysicsSubsystem::openReadScope()
    {
        ++_openReadScopeCount;
        return ScopedPhysicsRead{ *this, _pScene3D.get(), _pScene2D.get() };
    }

    WorkerIdleKey<ScenePhysicsSubsystem> ScenePhysicsSubsystem::closeReadScope( ScopedPhysicsRead scope )
    {
        const bool bOwned = scope._pOwner == this && _openReadScopeCount > 0;
        SW_ASSERT( bOwned ); // 다른 씬의 표이거나 이미 닫았다
        if ( bOwned )
            --_openReadScopeCount;
        scope._pOwner   = nullptr;
        scope._pQuery3D = nullptr;
        scope._pQuery2D = nullptr;
        return WorkerIdleKey<ScenePhysicsSubsystem>{};
    }

    WorkerIdleKey<ScenePhysicsSubsystem> ScenePhysicsSubsystem::makeWriteFence() const
    {
        SW_ASSERT( _openReadScopeCount == 0 ); // 워커가 질의 창으로 읽는 동안 스텝을 돌리려 했다 — 구간을 먼저 닫는다
        return WorkerIdleKey<ScenePhysicsSubsystem>{};
    }

    void ScenePhysicsSubsystem::stepWorlds( const WorkerIdleKey<ScenePhysicsSubsystem>& /*fence*/, float32 fixedStep )
    {
        if ( _pScene3D != nullptr )
            _pScene3D->step( fixedStep );
        if ( _pScene2D != nullptr )
            _pScene2D->step( fixedStep );
        _contacts.appendStep( _pScene3D.get(), _pScene2D.get() );
    }

    void ScenePhysicsSubsystem::step( GameSeconds frameTime )
    {
        _contacts.beginFrame();
        // 물리 컴포넌트도 바디도 없는 씬은 아무것도 하지 않는다(시간도 쌓지 않는다 — 처음 바디가 생긴 프레임이 따라잡느라 여러 스텝을 돌지 않게).
        const bool bHasJobs = getComponentCount() != 0 || _pScene3D != nullptr || _pScene2D != nullptr;
        if ( bHasJobs == false )
            return;
        configureOnce();

        // 고정 스텝 훅은 틱 시스템의 고정 스텝 그룹이 부른다(`SceneTickScheduler::tickFixedStepGroup` — 컴포넌트가 onRegister 에서 등록한 메서드만 메서드별 일괄 함수, 차례는 단계 바디 → 관절 → 캐릭터).
        // 그룹 구간과 자세 쓰기 줄(`_listPoseWrite`)이 컴포넌트 날 포인터를 들고 있으므로 프레임 전체를 콜백 동결로 감싼다. 훅이 지운 컴포넌트는 파괴 단계에서 해체된다.
        const ScopedStructuralFreeze freeze = _manager.freezeComponentDestroy();
        // 세계보다 빠른 객체 시계는 고정 스텝을 따로 센다 — 그 오브젝트만 추가 걸음을 받고 나머지 바디는 그동안 선다(`IPhysicsScene::beginPartialStep`).
        _stepClock.prepareGroups( _manager.getTimeClocks(), frameTime, span<const vector<PhysicsComponent*>>{ _arrListComponent, static_cast<size_t>( PhysicsComponentPhase::Count ) } );
        for ( const PhysicsStepClock::StepGroup& group : _stepClock.getGroups() )
        {
            if ( group._bRunning )
                (void)_manager.tickFixedStepGroup( FixedStepGroup::FrameBegin, _stepClock.makeContext( *this, group, 0.0f, 0, 0.0f ), freeze );
        }
        // 키로 되돌린 상태는 바디를 다시 지은(FrameBegin) 뒤, 첫 스텝 앞에 얹는다 — 차례가 바뀌면 바디가 없거나 한 스텝을 상태 없이 돈다.
        applyPendingSimulationState();
        sweepContinuousColliders2D();

        const float32 fixedStep    = _stepClock.getTimer().getStep().count();
        const uint32  subStepCount = _stepClock.consumeFrameTime();
        for ( uint32 stepIndex = 0; stepIndex < subStepCount; ++stepIndex )
        {
            const ClockStepFilter filter{ _manager, _stepClock, stepIndex };
            const bool            bPartial = _stepClock.isPartialStep( stepIndex );
            // 바디에 힘 · 충격을 거는 훅보다 먼저 세운다 — 흐르는 오브젝트가 선 바디에 건 것은 끝에 버려진다.
            if ( bPartial && _pScene3D != nullptr )
                _pScene3D->beginPartialStep( filter );
            if ( bPartial && _pScene2D != nullptr )
                _pScene2D->beginPartialStep( filter );
            for ( const PhysicsStepClock::StepGroup& group : _stepClock.getGroups() )
            {
                if ( stepIndex < group._stepCount )
                    (void)_manager.tickFixedStepGroup( FixedStepGroup::PreStep, _stepClock.makeContext( *this, group, fixedStep, stepIndex, 0.0f ), freeze );
            }
            flushCharacterMoves( fixedStep ); // 캐릭터는 바디 · 관절이 이번 스텝 목표를 정한 뒤, 월드 스텝 앞에 움직인다(예전 차례 그대로)
            _stepClock.beginStep();
            stepWorlds( makeWriteFence(), fixedStep );
            // 자세는 이 스텝에 깨어 있던 바디의 주인만 읽는다 — 정적 · 잠든 바디마다 백엔드 세 번(자세 · 두 속도)을 부르지 않는다.
            if ( _pScene3D != nullptr )
                readMovedBodies( _listBodyPoseSlot3D, *_pScene3D, _poseRead3D );
            if ( _pScene2D != nullptr )
                readMovedBodies( _listBodyPoseSlot2D, *_pScene2D, _poseRead2D );
            for ( const PhysicsStepClock::StepGroup& group : _stepClock.getGroups() )
            {
                if ( stepIndex >= group._stepCount )
                    continue;
                _stepClock.finishStep( group );
                (void)_manager.tickFixedStepGroup( FixedStepGroup::PostStep, _stepClock.makeContext( *this, group, fixedStep, stepIndex, 0.0f ), freeze );
            }
            if ( bPartial == false )
                continue;
            if ( _pScene3D != nullptr )
                _pScene3D->endPartialStep();
            if ( _pScene2D != nullptr )
                _pScene2D->endPartialStep();
            _contacts.delaySpawned( filter );
        }

        // 파편 예산은 씬 전체에서 한 번 고른다 — 프레임 끝 훅에서 주인마다 자기 몫만 지운다(먼저 틱한 오브젝트가 값을 치르지 않는다, 감사 S-11).
        const PhysicsSettings* pSettings = findSettings();
        if ( pSettings != nullptr )
            _debrisBudget.planRemovals( pSettings->_maxDebrisBodyCount );
        for ( const PhysicsStepClock::StepGroup& group : _stepClock.getGroups() )
        {
            if ( group._bRunning )
                (void)_manager.tickFixedStepGroup( FixedStepGroup::FrameEnd, _stepClock.makeContext( *this, group, fixedStep, 0, group._pTimer->getAlpha() ), freeze );
        }
        applyPoseWrites( freeze );
        // 이벤트는 여기서 나눠 주지 않는다 — `FlushPostPhysics` 단계의 `ScenePhysicsEventsSubsystem` 가 부른다(파일 머리말).
        _contacts.markPending();
    }

    void ScenePhysicsSubsystem::deliverFrameEvents()
    {
        if ( _contacts.hasPending() == false )
            return;
        _contacts.deliver( _manager, _stepClock );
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

    void ScenePhysicsEventsSubsystem::update( GameSeconds /*deltaTime*/ )
    {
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
        // 움직인 콜라이더의 바디는 오름차순으로 한 번만 모은다 — 쓸기마다 움직인 목록을 선형으로 찾지 않는다(연속 콜라이더 수 × 움직인 수).
        vector<uint64>& listMovedBody = _sweepScratch2D._listMovedBody;
        listMovedBody.clear();
        for ( const BoxCollider2DComponent* pCollider : _listMovedCollider2D )
        {
            listMovedBody.push_back( pCollider->_body.getPacked() );
        }
        VectorUtil::sort( listMovedBody );
        // 쓸기는 겹침을 목록에 더할 뿐 콜라이더를 더하거나 빼지 않는다 — 움직인 목록을 그대로 돈다.
        for ( BoxCollider2DComponent* pCollider : _listMovedCollider2D )
        {
            if ( pCollider->isContinuous() )
                pCollider->sweepPassedBodies( *this, _listMovedCollider2D );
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
