#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/Jolt/JoltPhysicsScene.h"
#include "Engine/World/Physics/Jolt/JoltUtil.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Vehicle/MotorcycleController.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

namespace sw
{
    namespace
    {
        /**
         * @class JoltBeltVehicleController
         * @brief 컨베이어(면 속도) 위의 바퀴 차입니다. @p TController(바퀴 차 · 이륜차 제어기)를 벨트가 멈춰 보이는 좌표계에서 돌립니다.
         * @details 바퀴는 접촉 쌍이 아니라 `VehicleConstraint` 의 쓸기 판정으로 땅을 찾아 접촉 설정의 면 속도(`ContactSettings`)가 닿지 않는다. 제어기의 세 단계
         *          (`PreCollide` · `PostCollide` · `SolveLongitudinalAndLateralConstraints`) 앞에서 차체 속도에서 벨트 속도를 빼고 뒤에서 더하면, 미끄럼 · 바퀴 회전 ·
         *          마찰 구속이 모두 벨트 기준이 된다(갈릴레이 변환).
         */
        template <typename TController>
        class JoltBeltVehicleController final : public TController
        {
        public:
            template <typename TSettings>
            JoltBeltVehicleController( const TSettings& settings, JPH::VehicleConstraint& constraint, const JoltSurfaceVelocityMap& mapSurfaceVelocity )
                : TController{ settings, constraint }
                , _mapSurfaceVelocity{ mapSurfaceVelocity }
                , _beltVelocity{ JPH::Vec3::sZero() }
            {
            }

        protected:
            void PreCollide( float deltaTime, JPH::PhysicsSystem& system ) override
            {
                shiftChassis( -_beltVelocity );
                TController::PreCollide( deltaTime, system );
                shiftChassis( _beltVelocity );
            }

            void PostCollide( float deltaTime, JPH::PhysicsSystem& system ) override
            {
                _beltVelocity = computeBeltVelocity( system );
                shiftChassis( -_beltVelocity );
                TController::PostCollide( deltaTime, system );
                shiftChassis( _beltVelocity );
                holdIdleWheels( deltaTime );
            }

            bool SolveLongitudinalAndLateralConstraints( float deltaTime ) override
            {
                shiftChassis( -_beltVelocity );
                const bool bImpulse = TController::SolveLongitudinalAndLateralConstraints( deltaTime );
                shiftChassis( _beltVelocity );
                return bImpulse;
            }

        private:
            /** @brief 바퀴가 닿은 것들의 면 속도 평균입니다(벨트 밖 바퀴는 0 으로 센다). */
            JPH::Vec3 computeBeltVelocity( const JPH::PhysicsSystem& system ) const
            {
                if ( _mapSurfaceVelocity.empty() )
                    return JPH::Vec3::sZero();
                JPH::Vec3 sum          = JPH::Vec3::sZero();
                uint32    contactCount = 0;
                for ( const JPH::Wheel* pWheel : this->mConstraint.GetWheels() )
                {
                    if ( pWheel->HasContact() == false )
                        continue;
                    ++contactCount;
                    const JPH::Body* pGround = system.GetBodyLockInterfaceNoLock().TryGetBody( pWheel->GetContactBodyID() );
                    if ( pGround == nullptr )
                        continue;
                    const auto found = _mapSurfaceVelocity.find( pGround->GetUserData() );
                    if ( found != _mapSurfaceVelocity.end() )
                        sum += JoltUtil::toJolt( found->second );
                }
                // shortcut: 차 하나에 좌표계 하나다. 바퀴가 속도가 다른 벨트에 걸치면 평균으로 끌린다 — 바퀴마다 달라야 하면 마찰 구속의 bias 로 옮긴다.
                return contactCount > 0 ? sum / static_cast<float>( contactCount ) : JPH::Vec3::sZero();
            }

            /** @brief 벨트 위에서 운전 입력이 없으면 바퀴를 잠가 둡니다(언리얼 Chaos `IdleBrakeInput`). 풀어 두면 바퀴만 헛돌고 차는 제자리에 남는다. */
            void holdIdleWheels( float deltaTime )
            {
                const bool bIdle = this->mForwardInput == 0.0f && this->mBrakeInput == 0.0f && this->mHandBrakeInput == 0.0f;
                if ( bIdle == false || _beltVelocity.IsNearZero() )
                    return;
                for ( JPH::Wheel* pBase : this->mConstraint.GetWheels() )
                {
                    if ( pBase->HasContact() == false )
                        continue;
                    JPH::WheelWV* pWheel  = static_cast<JPH::WheelWV*>( pBase );
                    pWheel->mBrakeImpulse = pWheel->GetSettings()->mMaxBrakeTorque * deltaTime / pWheel->GetSettings()->mRadius;
                    pWheel->SetAngularVelocity( 0.0f );
                }
            }

            void shiftChassis( JPH::Vec3Arg velocity )
            {
                if ( velocity.IsNearZero() == false )
                    this->mConstraint.GetVehicleBody()->GetMotionProperties()->AddLinearVelocityStep( velocity );
            }

        private:
            const JoltSurfaceVelocityMap& _mapSurfaceVelocity;
            JPH::Vec3                     _beltVelocity; ///< 마지막 바퀴 판정에서 찾은 면 속도
        };

        /**
         * @class JoltBeltVehicleSettings
         * @brief @p TSettings 의 제어기를 `JoltBeltVehicleController` 로 바꿔 짓는 설정입니다.
         */
        template <typename TSettings, typename TController>
        class JoltBeltVehicleSettings final : public TSettings
        {
        public:
            explicit JoltBeltVehicleSettings( const JoltSurfaceVelocityMap& mapSurfaceVelocity )
                : _mapSurfaceVelocity{ mapSurfaceVelocity }
            {
            }

            JPH::VehicleController* ConstructController( JPH::VehicleConstraint& constraint ) const override
            {
                return JoltUtil::createObject<JoltBeltVehicleController<TController>>( static_cast<const TSettings&>( *this ), constraint, _mapSurfaceVelocity );
            }

        private:
            const JoltSurfaceVelocityMap& _mapSurfaceVelocity;
        };

        struct JoltVehicleManagerInternal
        {
            /** @brief 바퀴 충돌 원기둥의 볼록 반지름 비율입니다(Jolt 권장값). */
            static constexpr float32 kCylinderConvexRadiusFraction = 0.1f;
            /** @brief 이륜차 기울임 감쇠의 상한(1/초)입니다. 감쇠 / 구름 관성이 이 값이면 60Hz 스텝 한 번에 각속도의 절반을 줄인다. */
            static constexpr float32 kMaxLeanDampingRate = 30.0f;
        };
    } // namespace

    PhysicsVehicleHandle JoltPhysicsScene::VehicleManager::create( PhysicsBodyHandle chassis, const JPH::BodyID& chassisBodyID, JPH::ObjectLayer testerLayer, const PhysicsWheeledVehicleDesc& desc )
    {
        JPH::VehicleConstraintSettings settings;
        settings.mUp                = JPH::Vec3::sAxisY();
        settings.mForward           = JPH::Vec3::sAxisZ();
        settings.mMaxPitchRollAngle = desc._maxPitchRollAngle;
        settings.mWheels.reserve( desc._listWheel.size() );
        for ( const PhysicsWheeledVehicleDesc::WheelDesc& wheel : desc._listWheel )
        {
            JPH::WheelSettingsWV* pWheel         = JoltUtil::createObject<JPH::WheelSettingsWV>(); // Jolt 참조 카운트 객체다. Ref 가 해제한다.
            pWheel->mPosition                    = JoltUtil::toJolt( wheel._position );
            pWheel->mSuspensionDirection         = JPH::Vec3( 0.0f, -1.0f, 0.0f );
            pWheel->mSteeringAxis                = JPH::Vec3::sAxisY();
            pWheel->mWheelUp                     = JPH::Vec3::sAxisY();
            pWheel->mWheelForward                = JPH::Vec3::sAxisZ();
            pWheel->mRadius                      = wheel._radius;
            pWheel->mWidth                       = wheel._width;
            pWheel->mSuspensionMinLength         = wheel._suspensionMinLength;
            pWheel->mSuspensionMaxLength         = wheel._suspensionMaxLength;
            pWheel->mSuspensionSpring.mFrequency = wheel._suspensionFrequency;
            pWheel->mSuspensionSpring.mDamping   = wheel._suspensionDamping;
            pWheel->mMaxSteerAngle               = wheel._maxSteerAngle;
            pWheel->mMaxBrakeTorque              = wheel._maxBrakeTorque;
            pWheel->mMaxHandBrakeTorque          = wheel._maxHandBrakeTorque;
            settings.mWheels.push_back( pWheel );
        }
        JPH::WheeledVehicleControllerSettings* pController = nullptr;
        JPH::MotorcycleControllerSettings*     pLean       = nullptr;
        if ( desc._maxLeanAngle > 0.0f )
        {
            auto* pMotorcycle          = JoltUtil::createObject<JoltBeltVehicleSettings<JPH::MotorcycleControllerSettings, JPH::MotorcycleController>>( _mapSurfaceVelocity );
            pMotorcycle->mMaxLeanAngle = desc._maxLeanAngle;
            pController                = pMotorcycle;
            pLean                      = pMotorcycle;
        }
        else
        {
            pController = JoltUtil::createObject<JoltBeltVehicleSettings<JPH::WheeledVehicleControllerSettings, JPH::WheeledVehicleController>>( _mapSurfaceVelocity );
        }
        pController->mEngine.mMaxTorque                = desc._engineMaxTorque;
        pController->mEngine.mMinRPM                   = desc._engineMinRpm;
        pController->mEngine.mMaxRPM                   = desc._engineMaxRpm;
        JPH::VehicleTransmissionSettings& transmission = pController->mTransmission;
        transmission.mSwitchTime                       = desc._gearSwitchTime;
        transmission.mGearRatios.clear();
        for ( const float32 ratio : desc._listGearRatio )
        {
            transmission.mGearRatios.push_back( ratio );
        }
        transmission.mReverseGearRatios.clear();
        for ( const float32 ratio : desc._listReverseGearRatio )
        {
            transmission.mReverseGearRatios.push_back( ratio );
        }
        pController->mDifferentials.resize( desc._listDrivenAxle.size() / 2 );
        for ( size_t axleIndex = 0; axleIndex < pController->mDifferentials.size(); ++axleIndex )
        {
            pController->mDifferentials[axleIndex].mLeftWheel  = desc._listDrivenAxle[axleIndex * 2];
            pController->mDifferentials[axleIndex].mRightWheel = desc._listDrivenAxle[axleIndex * 2 + 1];
        }
        // 구동 토크는 차축마다 고르게.
        for ( JPH::VehicleDifferentialSettings& differential : pController->mDifferentials )
        {
            differential.mDifferentialRatio = desc._finalDriveRatio;
            differential.mEngineTorqueRatio = 1.0f / static_cast<float32>( pController->mDifferentials.size() );
        }
        if ( pController->mDifferentials.empty() )
        {
            // 구동 차축이 없는 차(트레일러). Jolt 제어기는 디퍼렌셜 하나를 전제하므로 두고, 수동 변속을 중립에 묶어 엔진을 바퀴에서 뗀다.
            pController->mDifferentials.resize( 1 );
            pController->mDifferentials[0].mLeftWheel  = 0;
            pController->mDifferentials[0].mRightWheel = kPhysicsNoWheel;
            transmission.mMode                         = JPH::ETransmissionMode::Manual;
        }
        settings.mController = pController;

        Record record;
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), chassisBodyID );
            if ( lock.Succeeded() == false )
                return PhysicsVehicleHandle{};
            // Jolt 기울임 제어는 속도 반복마다 "감쇠 × dt / 구름 관성" 을 되먹여, 1 을 넘으면 반복이 발산해 차체가 튕겨 나간다. 기본 감쇠는 무게 중심을
            // 낮춘(평행축만큼 관성이 큰) 차체에 맞춘 값이라 상자 차체에서는 관성에 맞춰 줄인다.
            if ( pLean != nullptr )
            {
                const float32 inverseRollInertia = lock.GetBody().GetMotionProperties()->GetLocalSpaceInverseInertia().GetAxisZ().GetZ();
                if ( inverseRollInertia > 0.0f )
                    pLean->mLeanSpringDamping = MathUtil::min( pLean->mLeanSpringDamping, JoltVehicleManagerInternal::kMaxLeanDampingRate / inverseRollInertia );
            }
            record._pConstraint = JoltUtil::createObject<JPH::VehicleConstraint>( lock.GetBody(), settings );
        }
        record._pTester = JoltUtil::createObject<JPH::VehicleCollisionTesterCastCylinder>( testerLayer, JoltVehicleManagerInternal::kCylinderConvexRadiusFraction );
        record._pConstraint->SetVehicleCollisionTester( record._pTester );
        record._chassis       = chassis;
        record._chassisBodyID = chassisBodyID;
        _system.AddConstraint( record._pConstraint );
        _system.AddStepListener( record._pConstraint );
        return PhysicsVehicleHandle::fromSlot( _vehicles.insert( std::move( record ) ) );
    }

    void JoltPhysicsScene::VehicleManager::remove( Record& record )
    {
        if ( record._pConstraint == nullptr )
            return;
        _system.RemoveStepListener( record._pConstraint );
        _system.RemoveConstraint( record._pConstraint );
        record._pConstraint = nullptr;
    }

    PhysicsBodyHandle JoltPhysicsScene::VehicleManager::destroy( PhysicsVehicleHandle vehicle )
    {
        Record record;
        if ( _vehicles.take( vehicle.getSlot(), record ) == false )
            return PhysicsBodyHandle{};
        remove( record );
        return record._chassis;
    }

    bool JoltPhysicsScene::VehicleManager::isValid( PhysicsVehicleHandle vehicle ) const
    {
        return _vehicles.find( vehicle.getSlot() ) != nullptr;
    }

    PhysicsBodyHandle JoltPhysicsScene::VehicleManager::setInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake )
    {
        Record* pRecord = _vehicles.find( vehicle.getSlot() );
        if ( pRecord == nullptr || pRecord->_pConstraint == nullptr )
            return PhysicsBodyHandle{};
        JPH::WheeledVehicleController* pController = static_cast<JPH::WheeledVehicleController*>( pRecord->_pConstraint->GetController() );
        // 엔진은 요 0 에서 앞 +Z, 오른쪽 +X(왼손)다. Jolt 의 오른쪽 조향(+1)은 오른손 좌표의 오른쪽(위 +Y, 앞 +Z 에서 -X)이라 부호를 바꿔서 넘긴다.
        pController->SetDriverInput( MathUtil::clamp( forward, -1.0f, 1.0f ), -MathUtil::clamp( right, -1.0f, 1.0f ), MathUtil::clamp( brake, 0.0f, 1.0f ),
                                     MathUtil::clamp( handBrake, 0.0f, 1.0f ) );
        const bool bHasInput = forward != 0.0f || right != 0.0f || brake != 0.0f || handBrake != 0.0f;
        return bHasInput ? pRecord->_chassis : PhysicsBodyHandle{};
    }

    bool JoltPhysicsScene::VehicleManager::tryGetState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const
    {
        outState              = PhysicsVehicleState{};
        const Record* pRecord = _vehicles.find( vehicle.getSlot() );
        if ( pRecord == nullptr || pRecord->_pConstraint == nullptr )
            return false;
        {
            JPH::BodyLockRead lock( _system.GetBodyLockInterface(), pRecord->_chassisBodyID );
            if ( lock.Succeeded() == false )
                return false;
            const JPH::Body& body    = lock.GetBody();
            const JPH::Vec3  forward = body.GetRotation() * JPH::Vec3::sAxisZ();
            outState._forwardSpeed   = body.GetLinearVelocity().Dot( forward );
        }
        const JPH::WheeledVehicleController* pController = static_cast<const JPH::WheeledVehicleController*>( pRecord->_pConstraint->GetController() );
        outState._engineRpm                              = pController->GetEngine().GetCurrentRPM();
        outState._gear                                   = pController->GetTransmission().GetCurrentGear();
        outState._throttleInput                          = pController->GetForwardInput();
        outState._steerInput                             = pController->GetRightInput();
        outState._brakeInput                             = pController->GetBrakeInput();
        const JPH::Array<JPH::Wheel*>& listWheel         = pRecord->_pConstraint->GetWheels();
        for ( uint32 wheelIndex = 0; wheelIndex < listWheel.size(); ++wheelIndex )
        {
            outState._groundedWheelCount += listWheel[wheelIndex]->HasContact() ? 1u : 0u;
            if ( wheelIndex >= kPhysicsMaxWheelPoseCount )
                continue;
            // 바퀴 로컬 변환은 차체 기준이다. 바퀴 축은 X(바퀴 오른쪽), 위는 Y 로 만들었다(`create` 의 `mWheelUp` · `mWheelForward`).
            const JPH::Mat44 wheelTransform              = pRecord->_pConstraint->GetWheelLocalTransform( wheelIndex, JPH::Vec3::sAxisX(), JPH::Vec3::sAxisY() );
            outState._arrWheelPose[wheelIndex]._position = JoltUtil::toEngine( wheelTransform.GetTranslation() );
            outState._arrWheelPose[wheelIndex]._rotation = JoltUtil::toEngine( wheelTransform.GetQuaternion() );
            outState._wheelCount                         = wheelIndex + 1;
        }
        return true;
    }

    void JoltPhysicsScene::VehicleManager::destroyAttachedTo( const unordered_set<uint64>& uniqueBody )
    {
        vector<PhysicsVehicleHandle> listPendingDestroy;
        _vehicles.forEachHandle( [&]( SlotHandle slot, const Record& record )
        {
            if ( uniqueBody.count( record._chassis.getPacked() ) != 0 )
                listPendingDestroy.push_back( PhysicsVehicleHandle::fromSlot( slot ) );
        } );
        for ( const PhysicsVehicleHandle& vehicle : listPendingDestroy )
        {
            (void)destroy( vehicle ); // 차체도 지워지므로 깨우지 않는다
        }
    }

    void JoltPhysicsScene::VehicleManager::clear()
    {
        _vehicles.forEach( [this]( Record& record )
        { remove( record ); } );
        _vehicles.clear();
    }
} // namespace sw
