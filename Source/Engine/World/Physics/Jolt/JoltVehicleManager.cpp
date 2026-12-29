#include "pch.h"

#include "Engine/World/Physics/Jolt/JoltVehicleManager.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/Jolt/JoltUtil.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

namespace sw
{
    namespace
    {
        struct JoltVehicleManagerInternal
        {
            /** @brief 바퀴 충돌 원기둥의 볼록 반지름 비율입니다(Jolt 권장값). */
            static constexpr float32 kCylinderConvexRadiusFraction = 0.1f;
            /** @brief 이륜차 기울임 감쇠의 상한(1/초)입니다. 감쇠 / 구름 관성이 이 값이면 60Hz 스텝 한 번에 각속도의 절반을 줄인다. */
            static constexpr float32 kMaxLeanDampingRate = 30.0f;
        };
    } // namespace

    PhysicsVehicleHandle JoltVehicleManager::create( PhysicsBodyHandle chassis, const JPH::BodyID& chassisBodyID, JPH::ObjectLayer testerLayer, const PhysicsWheeledVehicleDesc& desc )
    {
        JPH::VehicleConstraintSettings settings;
        settings.mUp                = JPH::Vec3::sAxisY();
        settings.mForward           = JPH::Vec3::sAxisZ();
        settings.mMaxPitchRollAngle = desc._maxPitchRollAngle;
        settings.mWheels.reserve( desc._listWheel.size() );
        for ( const PhysicsWheelDesc& wheel : desc._listWheel )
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

    void JoltVehicleManager::remove( Record& record )
    {
        if ( record._pConstraint == nullptr )
            return;
        _system.RemoveStepListener( record._pConstraint );
        _system.RemoveConstraint( record._pConstraint );
        record._pConstraint = nullptr;
    }

    PhysicsBodyHandle JoltVehicleManager::destroy( PhysicsVehicleHandle vehicle )
    {
        Record record;
        if ( _vehicles.take( vehicle.getSlot(), record ) == false )
            return PhysicsBodyHandle{};
        remove( record );
        return record._chassis;
    }

    bool JoltVehicleManager::isValid( PhysicsVehicleHandle vehicle ) const
    {
        return _vehicles.find( vehicle.getSlot() ) != nullptr;
    }

    PhysicsBodyHandle JoltVehicleManager::setInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake )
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

    bool JoltVehicleManager::tryGetState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const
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

    void JoltVehicleManager::destroyAttachedTo( const unordered_set<uint64>& uniqueBody )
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

    void JoltVehicleManager::clear()
    {
        _vehicles.forEach( [this]( Record& record )
        { remove( record ); } );
        _vehicles.clear();
    }
} // namespace sw
