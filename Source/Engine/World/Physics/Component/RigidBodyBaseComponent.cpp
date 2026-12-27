#include "pch.h"

#include "Engine/World/Physics/Component/RigidBodyBaseComponent.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 3D · 2D 몸통이 갈리는 자리입니다. 바디 자세 형식(벡터 · 회전)으로 오버로드하고, 형식이 같은 자리는 `kPlanar` 로 가른다. */
        struct RigidBodyBaseComponentInternal
        {
            template <typename TDimension>
            static constexpr bool kPlanar = std::is_same_v<TDimension, PhysicsDimension2D>;

            /** @brief 바깥이 바꾼 몫 중 바디 자리의 것입니다. 2D 는 평면 몫만 본다(깊이(Z)만 바꾸는 정렬은 바디를 옮기지 않는다). */
            template <typename TDimension>
            static bool hasPositionChange( const PhysicsTransformChange& change )
            {
                if constexpr ( kPlanar<TDimension> )
                    return change.hasPlanePosition();
                else
                    return change.hasPosition();
            }

            /** @brief 바깥이 바꾼 몫 중 바디 회전의 것입니다. 2D 는 Z 둘레 각만 본다(뒤집기(Y 회전)는 바디를 돌리지 않는다). */
            template <typename TDimension>
            static bool hasRotationChange( const PhysicsTransformChange& change )
            {
                if constexpr ( kPlanar<TDimension> )
                    return change.hasPlaneAngle();
                else
                    return change.hasRotation();
            }

            static void toBodyPose( const float3& worldPosition, const quaternion& worldRotation, float3& outPosition, quaternion& outRotation )
            {
                outPosition = worldPosition;
                outRotation = worldRotation;
            }

            static void toBodyPose( const float3& worldPosition, const quaternion& worldRotation, float2& outPosition, float32& outAngle )
            {
                outPosition = float2{ worldPosition._x, worldPosition._y };
                outAngle    = PhysicsComponent::getAngle2D( worldRotation );
            }

            /** @brief 월드 원점 이동량을 바디 자리 형식으로 돌립니다(2D 는 평면 몫). */
            static void toBodyVector( const float3& delta, float3& outShift ) { outShift = delta; }
            static void toBodyVector( const float3& delta, float2& outShift ) { outShift = float2{ delta._x, delta._y }; }

            /** @brief 바디 자리를 월드 자리로 돌립니다. 2D 는 Z 가 트랜스폼의 것이다(변경 번호가 같으면 지난번에 읽은 값 그대로). */
            static float3 toWorldPosition( const float3& position, const float3& /*cached*/ )
            {
                return position;
            }

            static float3 toWorldPosition( const float2& position, const float3& cached ) { return float3{ position._x, position._y, cached._z }; }

            /** @brief 바디 회전을 월드 회전으로 돌립니다. 2D 는 지금 월드 회전에서 Z 축 둘레 각만 바꾼다(다른 축 회전은 2D 물리가 모른다). */
            static quaternion toWorldRotation( const quaternion& rotation, const quaternion& /*cached*/ )
            {
                return rotation;
            }

            static quaternion toWorldRotation( float32 angle, const quaternion& cached )
            {
                const float32    currentAngle = PhysicsComponent::getAngle2D( cached );
                const quaternion delta        = PhysicsComponent::makeRotation2D( angle - currentAngle );
                return delta * cached;
            }

            static quaternion interpolateRotation( const quaternion& from, const quaternion& to, float32 weight ) { return quaternion::slerp( from, to, weight ); }
            static float32    interpolateRotation( float32 from, float32 to, float32 weight ) { return MathUtil::lerpAngle( from, to, weight ); }

            static bool isAngularAtRest( const float3& angular ) { return angular.getLengthSquared() == 0.0f; }
            static bool isAngularAtRest( float32 angular ) { return angular == 0.0f; }
            static bool hasTorque( const float3& torque ) { return torque.getLengthSquared() > 0.0f; }
            static bool hasTorque( float32 torque ) { return torque != 0.0f; }

            /** @brief 바디 회전 칸입니다. 성분 넷을 그대로 싣는다(`Archive` 가 바이트 그대로 받는 형식에 쿼터니언이 없다). 스텝 상태를 싣는 차원(3D)의 것만 있다. */
            static void serializeRotation( StateIO& io, quaternion& inoutRotation )
            {
                io.value( inoutRotation._x );
                io.value( inoutRotation._y );
                io.value( inoutRotation._z );
                io.value( inoutRotation._w );
            }
        };
    } // namespace

    template <typename TDimension>
    RigidBodyMotion<TDimension>::RigidBodyMotion( RigidBodyBaseComponent& owner )
        : _worldRotation{}
        , _kinematicStartRotation{}
        , _kinematicTargetRotation{}
        , _owner{ owner }
        , _pPosePage{ nullptr }
        , _worldPosition{}
        , _worldScale{ 1.0f, 1.0f, 1.0f }
        , _kinematicStartPosition{}
        , _kinematicTargetPosition{}
        , _heldLinearVelocity{}
        , _heldAngularVelocity{}
        , _timeScale{ 1.0f }
        , _poseSlot{ PhysicsPoseStorageSubsystem::kInvalidSlot }
        , _appliedBodyType{ PhysicsBodyType::Dynamic }
        , _bRestPoseWritten{ SW_FALSE }
        , _bSurfaceMoving{ SW_FALSE }
    {
        _poseSlot = engine::getSubsystem<PhysicsPoseStorageSubsystem>().getPool<TDimension>().allocateSlot( &owner, _pPosePage );
    }

    template <typename TDimension>
    RigidBodyMotion<TDimension>::~RigidBodyMotion()
    {
        engine::getSubsystem<PhysicsPoseStorageSubsystem>().getPool<TDimension>().freeSlot( _poseSlot );
    }

    template <typename TDimension>
    PhysicsBodyHandle RigidBodyMotion<TDimension>::getBodyHandle() const
    {
        return _pPosePage->_arrBody[getPoseIndex()];
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Scene* RigidBodyMotion<TDimension>::findScene() const
    {
        const ScenePhysicsSubsystem* pPhysics = _owner.findScenePhysics();
        return pPhysics != nullptr ? pPhysics->findScene<TDimension>() : nullptr;
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Vector RigidBodyMotion<TDimension>::getLinearVelocity() const
    {
        return _pPosePage->_arrLinearVelocity[getPoseIndex()];
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Angular RigidBodyMotion<TDimension>::getAngularVelocity() const
    {
        return _pPosePage->_arrAngularVelocity[getPoseIndex()];
    }

    template <typename TDimension>
    float32 RigidBodyMotion<TDimension>::getBodyMass() const
    {
        const Scene* pScene = findScene();
        return pScene != nullptr ? pScene->getBodyMass( getBodyHandle() ) : 0.0f;
    }

    template <typename TDimension>
    bool RigidBodyMotion<TDimension>::isSleeping() const
    {
        const Scene* pScene = findScene();
        return pScene != nullptr && pScene->isBodySleeping( getBodyHandle() );
    }

    template <typename TDimension>
    SpinLock& RigidBodyMotion<TDimension>::getCommandLock() const
    {
        return _pPosePage->_arrCommandLock[getPoseIndex()];
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::addForce( const Vector& force )
    {
        if ( _owner.getOwner().isSteppedOut() )
            return; // 힘 · 토크 · 표면 속도는 물리 프레임마다 쌓는 값이다 — 배속 걸음이 곱하지 않는다
        _pPosePage->editCommand( getPoseIndex(), [&force]( PhysicsBodyCommand<TDimension>& command )
        { command._force += force; } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::addImpulse( const Vector& impulse )
    {
        _pPosePage->editCommand( getPoseIndex(), [&impulse]( PhysicsBodyCommand<TDimension>& command )
        { command._impulse += impulse; } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::addTorque( const Angular& torque )
    {
        if ( _owner.getOwner().isSteppedOut() )
            return;
        _pPosePage->editCommand( getPoseIndex(), [&torque]( PhysicsBodyCommand<TDimension>& command )
        { command._torque += torque; } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::setLinearVelocity( const Vector& velocity )
    {
        _pPosePage->editCommand( getPoseIndex(), [&velocity]( PhysicsBodyCommand<TDimension>& command )
        {
            command._linearVelocity     = velocity;
            command._bSetLinearVelocity = true;
        } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::setAngularVelocity( const Angular& velocity )
    {
        _pPosePage->editCommand( getPoseIndex(), [&velocity]( PhysicsBodyCommand<TDimension>& command )
        {
            command._angularVelocity     = velocity;
            command._bSetAngularVelocity = true;
        } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::wake()
    {
        _pPosePage->editCommand( getPoseIndex(), []( PhysicsBodyCommand<TDimension>& command )
        { command._bWake = true; } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::addSurfaceVelocity( const Vector& velocity )
    {
        if ( _owner.getOwner().isSteppedOut() )
            return;
        _pPosePage->editCommand( getPoseIndex(), [&velocity]( PhysicsBodyCommand<TDimension>& command )
        { command._surfaceVelocity += velocity; } );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::resetMotion()
    {
        if ( _owner._bodyType != PhysicsBodyType::Dynamic )
            return;
        setLinearVelocity( Vector{} );
        setAngularVelocity( Angular{} );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::serializeState( StateIO& io, const StateFormatDesc& format )
    {
        Vector     linear      = getLocalLinearVelocity(); // 싣는 값은 오브젝트 시간의 속도다 — 읽은 뒤의 배속이 다시 곱해진다
        Angular    angular     = getLocalAngularVelocity();
        const bool bAtRest     = linear.getLengthSquared() == 0.0f && RigidBodyBaseComponentInternal::isAngularAtRest( angular );
        const bool bNoVelocity = _owner._bodyType != PhysicsBodyType::Dynamic || bAtRest;
        if ( io.isWriting() && bNoVelocity )
            return; // 멈춘 바디는 실을 것이 없다 — 큰 씬의 정적 바디마다 칸을 쓰지 않는다
        io.header( format );
        io.value( linear );
        io.value( angular );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() == false )
            return;
        setLinearVelocity( linear );
        setAngularVelocity( angular );
        // 바디가 서기 전에 다시 떠도 같은 값이게 지금 값 칸에도 둔다.
        _pPosePage->_arrLinearVelocity[getPoseIndex()]  = linear;
        _pPosePage->_arrAngularVelocity[getPoseIndex()] = angular;
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::hashCombineState( Hasher& inoutBuilder ) const
    {
        // 속도는 동적 바디만 상태다. 키네마틱 속도는 트랜스폼의 자세 열에서 백엔드가 낸 결과라 백엔드 부동소수 잡음(회전판 각속도의 아랫자리)만 실어
        // 키 복원 뒤 재생이 갈렸다. 키네마틱이 정말 다르게 움직이면 그 위의 동적 바디 해시가 잡는다(직렬화 `serializeState` 도 동적 바디 속도만 싣는다).
        if ( _owner._bodyType != PhysicsBodyType::Dynamic )
            return;
        inoutBuilder.add( getLinearVelocity() );
        inoutBuilder.add( getAngularVelocity() );
    }

    template <typename TDimension>
    PhysicsBodyDesc<TDimension> RigidBodyMotion<TDimension>::makeBodyDesc( span<const ShapeDesc> listShape, const uint8 layer, const Vector& position, const Rotation& rotation,
                                                                           const float3& scale ) const
    {
        PhysicsBodyDesc<TDimension> desc;
        desc._listShape.reserve( listShape.size() );
        for ( const ShapeDesc& shape : listShape )
        {
            desc._listShape.push_back( PhysicsComponent::makeScaledShape( shape, scale ) );
        }
        desc._position         = position;
        desc._rotation         = rotation;
        desc._userData         = _owner.getOwner().getObjectID();
        desc._material         = _owner._material;
        desc._mass             = _owner._mass;
        desc._linearDamping    = _owner._linearDamping;
        desc._angularDamping   = _owner._angularDamping;
        desc._gravityFactor    = _owner._gravityFactor;
        desc._type             = _owner._bodyType;
        desc._layer            = layer;
        desc._bTrigger         = _owner._bTrigger;
        desc._bContinuous      = _owner._bContinuous;
        desc._bLockRotation    = _owner._bLockRotation;
        desc._bAllowTypeChange = true; // 컴포넌트는 플레이 중에 종류를 바꿀 수 있다(문이 부서져 떨어진다)
        return desc;
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Scene* RigidBodyMotion<TDimension>::beginFrame( ScenePhysicsSubsystem& physics, span<const ShapeDesc> listShape )
    {
        if ( _owner.isSimulated() == false )
        {
            releaseBody( physics );
            return nullptr;
        }
        Scene* pScene = physics.getScene<TDimension>();
        if ( pScene == nullptr )
            return nullptr;
        if ( _owner.consumeRebuild() )
            releaseBody( physics );

        // 트랜스폼의 바깥 변화(코드 · 부모가 옮김)는 칸의 변경 번호로 안다 — 같으면 월드 행렬을 풀지 않는다(정적 · 잠든 바디 대부분).
        PhysicsTransformChange       change = _owner.consumeTransformChange();
        PhysicsBodyPage<TDimension>& page   = *_pPosePage;
        const uint32                 index  = getPoseIndex();
        PhysicsBodyHandle            body   = page._arrBody[index];
        Vector                       position{};
        Rotation                     rotation{};
        // 바디는 이 컴포넌트만 지운다(씬을 내릴 때는 `ScenePhysicsSubsystem::onSceneCleared` 가 먼저 놓게 한다) — 프레임마다 백엔드에 묻지 않고 Debug 에서만 확인한다.
        SW_ASSERT( body.isValid() == false || pScene->isBodyValid( body ) );
        if ( body.isValid() == false )
        {
            if ( readWorldPose( position, rotation ) == false )
                return nullptr; // 배율 0 — 바디를 만들지 않는다(`readWorldPose` 가 알렸다). 배율이 돌아오면 이 길로 만든다
            createBody( physics, *pScene, listShape, position, rotation );
            (void)_owner.consumeTeleport();
            return page._arrBody[index].isValid() ? pScene : nullptr;
        }

        if ( _appliedBodyType != _owner._bodyType )
        {
            pScene->setBodyType( body, _owner._bodyType );
            _appliedBodyType = _owner._bodyType;
        }

        const bool bTeleported = _owner.consumeTeleport();
        if ( bTeleported )
            change = PhysicsTransformChange::makeAll();
        const bool bMoved = change.hasChanged();
        if ( bMoved && readWorldPose( position, rotation ) == false )
        {
            releaseBody( physics ); // 배율 0 — 셰이프를 지을 수 없어 시뮬레이션에서 뺀다. 배율이 돌아오면 다시 만든다
            return nullptr;
        }
        if ( _owner.isShapeScaleStale( _worldScale ) )
        {
            body = applyScaledShape( physics, *pScene, listShape );
            if ( body.isValid() == false )
                return nullptr;
        }
        const bool bPositionChanged = RigidBodyBaseComponentInternal::hasPositionChange<TDimension>( change );
        const bool bRotationChanged = RigidBodyBaseComponentInternal::hasRotationChange<TDimension>( change );
        if ( _owner._bodyType == PhysicsBodyType::Kinematic && bTeleported == false )
        {
            // 목표는 트랜스폼이다 — 옮겨지지 않았으면 지난 목표가 곧 트랜스폼이다.
            _kinematicStartPosition = page._arrCurrentPosition[index];
            _kinematicStartRotation = page._arrCurrentRotation[index];
            if ( bMoved )
            {
                _kinematicTargetPosition = position;
                _kinematicTargetRotation = rotation;
            }
        }
        else if ( bPositionChanged || bRotationChanged )
        {
            // 바깥이 쓰지 않은 몫은 시뮬레이션의 것이다 — 트랜스폼의 것은 두 스텝 사이를 그린 값이라 그것으로 옮기면 바디가 뒤로 간다. 보간도 쓴 몫만 끊는다.
            if ( bPositionChanged == false )
                position = page._arrCurrentPosition[index];
            if ( bRotationChanged == false )
                rotation = page._arrCurrentRotation[index];
            pScene->setBodyTransform( body, position, rotation );
            if ( bPositionChanged )
                page.resetPosition( index, position );
            if ( bRotationChanged )
                page.resetRotation( index, rotation );
            resetKinematic( position, rotation );
        }
        return pScene;
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::applyPendingCommand( Scene& scene, const bool bKeepAwake )
    {
        const uint32            index = getPoseIndex();
        const PhysicsBodyHandle body  = _pPosePage->_arrBody[index];
        applyTimeScale( scene, body );
        if ( _timeScale == 0.0f )
            return; // 멈춘 동안 명령은 칸에 쌓인다
        PhysicsBodyCommand<TDimension> command;
        _pPosePage->editCommand( index, [&command]( PhysicsBodyCommand<TDimension>& pending )
        {
            command                      = pending;
            pending._impulse             = Vector{};
            pending._bSetLinearVelocity  = false;
            pending._bSetAngularVelocity = false;
            pending._bWake               = false;
        } );
        const bool bSurfaceMoving = command._surfaceVelocity.getLengthSquared() > 0.0f;
        if ( bSurfaceMoving || _bSurfaceMoving )
            scene.setBodySurfaceVelocity( body, command._surfaceVelocity * _timeScale ); // 흐르는 동안은 프레임마다 준다 — 셰이프를 다시 짓거나 돌려도 따라간다
        _bSurfaceMoving = bSurfaceMoving ? SW_TRUE : SW_FALSE;
        if ( command._bSetLinearVelocity )
            scene.setLinearVelocity( body, command._linearVelocity * _timeScale );
        if ( command._bSetAngularVelocity )
            scene.setAngularVelocity( body, command._angularVelocity * _timeScale );
        if ( command._impulse.getLengthSquared() > 0.0f )
            scene.addImpulse( body, command._impulse * _timeScale );
        if ( command._bWake || bKeepAwake )
            scene.wakeBody( body ); // 잠든 바디는 힘을 받지 않는다
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Scene* RigidBodyMotion<TDimension>::stepKinematic( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem&  physics = context.getPhysics();
        Scene*                  pScene  = physics.findScene<TDimension>();
        const uint32            index   = getPoseIndex();
        const PhysicsBodyHandle body    = _pPosePage->_arrBody[index];
        if ( pScene == nullptr || body.isValid() == false )
            return nullptr;
        if ( _owner._bodyType == PhysicsBodyType::Kinematic )
        {
            // 서 있는 키네마틱 바디(목표가 지금 자리이고 지난 스텝에 잠들어 있었다)는 스텝마다 백엔드를 부르지 않는다. 지난 스텝에 깨어 있었으면
            // 남은 속도를 0 으로 돌리려고 한 번 더 부른다.
            const bool bResting = _kinematicStartPosition == _kinematicTargetPosition && _kinematicStartRotation == _kinematicTargetRotation &&
                                  _pPosePage->_arrMovedStep[index] != context.getClockGroup()._lastStepSerial;
            if ( bResting )
                return nullptr;
            // 프레임의 새 자세까지를 스텝 수로 나눠 간다 — 스텝마다 같은 목표로 가면 첫 스텝에 다 가고 나머지는 서 있다.
            const float32  fraction = static_cast<float32>( context.getStepIndex() + 1 ) / static_cast<float32>( context.getStepCount() );
            const Vector   target   = Vector::lerp( _kinematicStartPosition, _kinematicTargetPosition, fraction );
            const Rotation rotation = RigidBodyBaseComponentInternal::interpolateRotation( _kinematicStartRotation, _kinematicTargetRotation, fraction );
            pScene->moveKinematic( body, target, rotation, context.getFixedDeltaTime().count() );
            return nullptr;
        }
        const bool bPushed = _owner._bodyType == PhysicsBodyType::Dynamic && _timeScale > 0.0f;
        return bPushed ? pScene : nullptr;
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::pushDynamic( Scene& scene, const Vector* pExtraForce )
    {
        const uint32            index = getPoseIndex();
        const PhysicsBodyHandle body  = _pPosePage->_arrBody[index];
        Vector                  force{};
        Angular                 torque{};
        {
            ScopedLock<SpinLock> lock{ _pPosePage->_arrCommandLock[index] };
            force  = _pPosePage->_arrCommand[index]._force;
            torque = _pPosePage->_arrCommand[index]._torque;
        }
        if ( pExtraForce != nullptr )
            force = force + *pExtraForce;
        if ( _timeScale != 1.0f )
        {
            // 시간을 s 배로 흐르게 하면 가속은 s² 배다. 백엔드 중력은 1 배로 들어가므로 모자란 몫을 힘으로 보탠다(감쇠는 배속하지 않는다).
            // shortcut: 감쇠 · 마찰 · 접촉 해소는 세계 시간이다. 슬로 안의 적재물이 눈에 띄게 다르면 물리 씬을 나눈다.
            const float32 squared = _timeScale * _timeScale;
            force                 = force * squared + scene.getGravity() * ( getBodyMass() * _owner._gravityFactor * ( squared - 1.0f ) );
            torque                = torque * squared;
        }
        if ( force.getLengthSquared() > 0.0f )
            scene.addForce( body, force );
        if ( RigidBodyBaseComponentInternal::hasTorque( torque ) )
            scene.addTorque( body, torque );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::applyTimeScale( Scene& scene, const PhysicsBodyHandle body )
    {
        // 언리얼 CustomTimeDilation 은 시뮬레이션 바디를 늦추지 않는다(포럼 보고). 객체 정지 · 감속이 강체에도 보이게 속도 · 힘에 배율을 건다.
        // 키네마틱 · 정적 바디는 트랜스폼이 운동이라 틱 델타가 이미 배속을 건다.
        const float32 scale = _owner._bodyType == PhysicsBodyType::Dynamic ? _owner.getOwner().computePhysicsTimeScale() : 1.0f;
        if ( scale == _timeScale )
            return;
        const Vector  linear  = getLocalLinearVelocity();
        const Angular angular = getLocalAngularVelocity();
        if ( scale == 0.0f )
        {
            _heldLinearVelocity  = linear;
            _heldAngularVelocity = angular;
            scene.setLinearVelocity( body, Vector{} );
            scene.setAngularVelocity( body, Angular{} );
            scene.setBodyType( body, PhysicsBodyType::Kinematic ); // 멈춘 것은 밀리지 않는다
        }
        else
        {
            if ( _timeScale == 0.0f )
                scene.setBodyType( body, _owner._bodyType );
            scene.setLinearVelocity( body, linear * scale );
            scene.setAngularVelocity( body, angular * scale );
        }
        _timeScale = scale;
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Vector RigidBodyMotion<TDimension>::getLocalLinearVelocity() const
    {
        return _timeScale == 0.0f ? _heldLinearVelocity : getLinearVelocity() * ( 1.0f / _timeScale );
    }

    template <typename TDimension>
    typename RigidBodyMotion<TDimension>::Angular RigidBodyMotion<TDimension>::getLocalAngularVelocity() const
    {
        return _timeScale == 0.0f ? _heldAngularVelocity : getAngularVelocity() * ( 1.0f / _timeScale );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::endFrame( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem&       physics = context.getPhysics();
        PhysicsBodyPage<TDimension>& page    = *_pPosePage;
        const uint32                 index   = getPoseIndex();
        // 힘 · 토크 · 면 속도는 한 프레임짜리다.
        page.editCommand( index, []( PhysicsBodyCommand<TDimension>& command )
        {
            command._force           = Vector{};
            command._torque          = Angular{};
            command._surfaceVelocity = Vector{};
        } );
        if ( page._arrBody[index].isValid() == false || _owner._bodyType != PhysicsBodyType::Dynamic )
            return;
        // 마지막 스텝에 잠들어 있었으면(움직인 바디 목록에 없었다) 보간할 사이가 없다. 그 자세를 한 번 쓴 뒤로는 깰 때까지 트랜스폼을 건드리지 않는다.
        const bool bMovedLastStep = page._arrMovedStep[index] == context.getClockGroup()._lastStepSerial;
        if ( bMovedLastStep == false )
        {
            page.holdPose( index );
            if ( _bRestPoseWritten )
                return;
        }
        // 멈춘 자세는 보간하지 않는다 — 같은 두 자세의 보간도 반올림이 알파를 따라가, 키 복원 뒤 다시 쓴 멈춘 자세가 아랫자리에서 갈려 리플레이가 깨졌다.
        const float32    weight        = _owner._bInterpolate && bMovedLastStep ? context.getAlpha() : 1.0f;
        const Vector     position      = Vector::lerp( page._arrPreviousPosition[index], page._arrCurrentPosition[index], weight );
        const Rotation   rotation      = RigidBodyBaseComponentInternal::interpolateRotation( page._arrPreviousRotation[index], page._arrCurrentRotation[index], weight );
        const float3     worldPosition = RigidBodyBaseComponentInternal::toWorldPosition( position, _worldPosition );
        const quaternion worldRotation = RigidBodyBaseComponentInternal::toWorldRotation( rotation, _worldRotation );
        _bRestPoseWritten              = bMovedLastStep == false;
        // 모아 한 번에 쓴다 — 적용 · 변경 번호 맞추기는 `ScenePhysicsSubsystem::queuePoseWrite` 가 한다.
        physics.queuePoseWrite( _owner, worldPosition, worldRotation, _worldScale );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::applyWorldOffset( const float3& delta )
    {
        const uint32                 index = getPoseIndex();
        PhysicsBodyPage<TDimension>& page  = *_pPosePage;
        if ( page._arrBody[index].isValid() == false || _owner.absorbWorldOriginShift( delta ) == false )
            return;
        Vector shift{};
        RigidBodyBaseComponentInternal::toBodyVector( delta, shift );
        page._arrPreviousPosition[index] += shift;
        page._arrCurrentPosition[index] += shift;
        _kinematicStartPosition += shift;
        _kinematicTargetPosition += shift;
        // 변경 번호를 맞춰 트랜스폼을 다시 읽지 않으므로 읽어 둔 자리도 옮긴다. 2D 는 이 Z 로 자세를 쓴다.
        _worldPosition += delta;
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::restoreFromBody( const Scene& scene )
    {
        const uint32            index = getPoseIndex();
        const PhysicsBodyHandle body  = _pPosePage->_arrBody[index];
        if ( body.isValid() == false )
            return;
        Vector   position{};
        Rotation rotation{};
        if ( scene.getBodyTransform( body, position, rotation ) == false )
            return;
        // 강체 칸은 바디를 지은 자리(파생이면 주인이 세운 자리)를 든다. 키의 자세 · 속도로 맞추지 않으면 첫 스텝의 보간 · 잠든 바디의 자세 쓰기가 그 자리에서 출발한다.
        _pPosePage->resetPose( index, position, rotation );
        _pPosePage->_arrLinearVelocity[index]  = scene.getLinearVelocity( body );
        _pPosePage->_arrAngularVelocity[index] = scene.getAngularVelocity( body );
        _bRestPoseWritten                      = false;
        if ( _owner._bodyType != PhysicsBodyType::Kinematic )
            return;
        _kinematicStartPosition = position;
        _kinematicStartRotation = rotation;
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::serializeStepState( [[maybe_unused]] StateIO& io )
    {
        // 씬이 시뮬레이션 상태를 뜨지 못하는 차원(2D)은 바디가 트랜스폼에서 다시 선다 — 스텝 자세만 되돌리면 바디와 어긋나 싣지 않는다.
        if constexpr ( TDimension::kSupportsSimulationState )
        {
            PhysicsBodyPage<TDimension>&       page     = *_pPosePage;
            const uint32                       index    = getPoseIndex();
            const ScenePhysicsSubsystem* const pPhysics = _owner.findScenePhysics();
            const bool                         bNoBody  = pPhysics == nullptr || page._arrBody[index].isValid() == false || _owner._bodyType == PhysicsBodyType::Static;
            if ( bNoBody )
                return;
            // 깨어 있음은 스텝 번호 비교다(`endFrame` · `stepKinematic`). 되돌리면 번호가 새로 매겨지므로 견준 답을 싣는다.
            const uint64 lastStepSerial   = pPhysics->getLastStepSerial( _owner.getOwner().getTimeClock() );
            uint8        bMovedLastStep   = page._arrMovedStep[index] == lastStepSerial ? SW_TRUE : SW_FALSE;
            uint8        bRestPoseWritten = _bRestPoseWritten ? SW_TRUE : SW_FALSE;
            // 잠들어 멈춘 자세를 이미 쓴 동적 바디와 서 있는 키네마틱은 `restoreFromBody` 가 세운 그대로다 — 큰 씬의 잠든 바디마다 칸을 쓰지 않는다.
            const bool bAtRest = bMovedLastStep == SW_FALSE && ( bRestPoseWritten == SW_TRUE || _owner._bodyType != PhysicsBodyType::Dynamic );
            if ( io.isWriting() && bAtRest )
                return;
            Vector   previousPosition = page._arrPreviousPosition[index];
            Rotation previousRotation = page._arrPreviousRotation[index];
            Vector   currentPosition  = page._arrCurrentPosition[index];
            Rotation currentRotation  = page._arrCurrentRotation[index];
            io.value( bMovedLastStep );
            io.value( bRestPoseWritten );
            io.value( previousPosition );
            RigidBodyBaseComponentInternal::serializeRotation( io, previousRotation );
            io.value( currentPosition );
            RigidBodyBaseComponentInternal::serializeRotation( io, currentRotation );
            const bool bFlagsInRange = bMovedLastStep <= SW_TRUE && bRestPoseWritten <= SW_TRUE;
            if ( io.isWriting() || io.validate( bFlagsInRange ) == false )
                return;
            // 트랜스폼은 두 스텝 사이를 그린 값이고 `restoreFromBody` 는 두 자세를 마지막 스텝의 것 하나로 둔다 — 스텝이 없는 프레임의 `endFrame` 이 기록과 같은 두 끝을 보간하게 한다.
            page._arrPreviousPosition[index] = previousPosition;
            page._arrPreviousRotation[index] = previousRotation;
            page._arrCurrentPosition[index]  = currentPosition;
            page._arrCurrentRotation[index]  = currentRotation;
            if ( bMovedLastStep == SW_TRUE )
                page._arrMovedStep[index] = lastStepSerial;
            _bRestPoseWritten = bRestPoseWritten == SW_TRUE;
        }
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::releaseBody( ScenePhysicsSubsystem& physics )
    {
        PhysicsBodyHandle& body = _pPosePage->_arrBody[getPoseIndex()];
        if ( body.isValid() == false )
            return;
        physics.unregisterBodyOwner( *this );
        Scene* pScene = physics.findScene<TDimension>();
        if ( pScene != nullptr )
            pScene->destroyBody( body );
        body = PhysicsBodyHandle{};
    }

    template <typename TDimension>
    uint32 RigidBodyMotion<TDimension>::getPoseIndex() const
    {
        return _poseSlot & PhysicsBodyPage<TDimension>::kSlotMask;
    }

    template <typename TDimension>
    bool RigidBodyMotion<TDimension>::readWorldPose( Vector& outPosition, Rotation& outRotation )
    {
        if ( PhysicsComponent::readWorldPose( _owner, _worldPosition, _worldRotation, _worldScale ) == false )
            return false;
        RigidBodyBaseComponentInternal::toBodyPose( _worldPosition, _worldRotation, outPosition, outRotation );
        return true;
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::createBody( ScenePhysicsSubsystem& physics, Scene& scene, span<const ShapeDesc> listShape, const Vector& position, const Rotation& rotation )
    {
        const optional<uint8> layer = physics.resolveLayer( _owner._layer );
        if ( layer.has_value() == false )
            return; // 바디 없이 남는다 — 다음 물리 프레임이 다시 본다(`resolveLayer` 가 알렸다)
        const uint32 index          = getPoseIndex();
        _pPosePage->_arrBody[index] = scene.createBody( makeBodyDesc( listShape, *layer, position, rotation, _worldScale ) );
        if ( _pPosePage->_arrBody[index].isValid() )
            _owner.markBodyCreated();
        _pPosePage->resetPose( index, position, rotation );
        _appliedBodyType = _owner._bodyType;
        _timeScale       = 1.0f; // 새 바디에는 아직 배속이 들지 않았다 — 다음 `applyPendingCommand` 가 옮긴다
        resetKinematic( position, rotation );
        _bRestPoseWritten = false;
        _bSurfaceMoving   = false; // 새 바디에는 면 속도가 없다
        _owner.markShapeScale( _worldScale );
        physics.registerBodyOwner( *this );
    }

    template <typename TDimension>
    void RigidBodyMotion<TDimension>::resetKinematic( const Vector& position, const Rotation& rotation )
    {
        _kinematicStartPosition  = position;
        _kinematicStartRotation  = rotation;
        _kinematicTargetPosition = position;
        _kinematicTargetRotation = rotation;
    }

    template <typename TDimension>
    PhysicsBodyHandle RigidBodyMotion<TDimension>::applyScaledShape( ScenePhysicsSubsystem& physics, Scene& scene, span<const ShapeDesc> listShape )
    {
        // 셰이프는 지을 때 배율을 굽는다 — 바디를 다시 지으면 핸들이 바뀌어 닿아 있던 쌍마다 끝 → 시작이 나므로 셰이프만 간다(감사 S-4).
        const PhysicsBodyHandle body = _pPosePage->_arrBody[getPoseIndex()];
        vector<ShapeDesc>       listScaled;
        listScaled.reserve( listShape.size() );
        for ( const ShapeDesc& shape : listShape )
        {
            listScaled.push_back( PhysicsComponent::makeScaledShape( shape, _worldScale ) );
        }
        if ( scene.setBodyShape( body, span<const ShapeDesc>{ listScaled.data(), listScaled.size() }, _owner._material, _owner._mass ) == false )
        {
            releaseBody( physics );
            return PhysicsBodyHandle{};
        }
        _owner.markShapeScale( _worldScale );
        return body;
    }

    template class SW_API RigidBodyMotion<PhysicsDimension3D>;
    template class SW_API RigidBodyMotion<PhysicsDimension2D>;

    RigidBodyBaseComponent::RigidBodyBaseComponent( GameObject& owner, const float32 defaultDamping )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _linearDamping{ defaultDamping }
        , _angularDamping{ defaultDamping }
        , _bTrigger{ SW_FALSE }
        , _bContinuous{ SW_FALSE }
        , _bLockRotation{ SW_FALSE }
        , _bInterpolate{ SW_TRUE }
        , _bNotifyContactStay{ SW_FALSE }
    {
    }

    void RigidBodyBaseComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        applyContactStayListener();
    }

    void RigidBodyBaseComponent::onUnregister( GameObjectManager& manager )
    {
        _contactStaySubscription.reset();
        PhysicsComponent::onUnregister( manager );
    }

    void RigidBodyBaseComponent::onPropertyChanged( PropertyName propertyName )
    {
        PhysicsComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( RigidBodyBaseComponent, _bNotifyContactStay ) )
            applyContactStayListener();
    }

    void RigidBodyBaseComponent::applyContactStayListener()
    {
        _contactStaySubscription.reset();
        ScenePhysicsSubsystem* pPhysics = findScenePhysics();
        if ( pPhysics == nullptr || _bNotifyContactStay == SW_FALSE )
            return;
        // 유지 사건을 켜는 몫만 한다. 끌림 · 구름은 표면 반응 시스템이 같은 프레임 사건 목록에서 모든 몸을 한 차례로 판정한다(몸마다 부르지 않는다).
        ContactStayListener listener;
        listener._pOnCollisionStay = []( Component& /*self*/, const CollisionInfo& /*collision*/ ) {};
        _contactStaySubscription   = pPhysics->registerContactStayListener( *this, listener );
    }

    void RigidBodyBaseComponent::setLayer( const hashed_string& layer )
    {
        _layer = layer;
        requestRebuild();
    }

    void RigidBodyBaseComponent::setMaterial( const hashed_string& material )
    {
        _material = material;
        requestRebuild();
    }

    void RigidBodyBaseComponent::setMass( const float32 mass )
    {
        _mass = mass;
        requestRebuild();
    }

    void RigidBodyBaseComponent::setTrigger( const bool bTrigger )
    {
        _bTrigger = bTrigger;
        requestRebuild();
    }

    void RigidBodyBaseComponent::setContinuous( const bool bContinuous )
    {
        _bContinuous = bContinuous;
        requestRebuild();
    }

    void RigidBodyBaseComponent::setGravityFactor( const float32 factor )
    {
        _gravityFactor = factor;
        requestRebuild();
    }
} // namespace sw
