/**
 * @file JoltBeltVehicleController.h
 * @brief 컨베이어(면 속도) 위의 바퀴 차입니다. Jolt 의 바퀴 제어기를 "벨트가 멈춰 보이는 좌표계" 에서 돌립니다.
 * @details 바퀴는 접촉 쌍이 아니라 `VehicleConstraint` 의 쓸기 판정으로 땅을 찾아 접촉 설정의 면 속도(`ContactSettings`)가 닿지 않는다. 제어기의 세 단계
 *          (`PreCollide` · `PostCollide` · `SolveLongitudinalAndLateralConstraints`) 앞에서 차체 속도에서 벨트 속도를 빼고 뒤에서 더하면, 미끄럼 · 바퀴 회전 ·
 *          마찰 구속이 모두 벨트 기준이 된다(갈릴레이 변환). Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/Math.h"

#include "Engine/World/Physics/Jolt/JoltUtil.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/MotorcycleController.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

namespace sw
{
    /** @brief 바디 핸들(`PhysicsBodyHandle::packed`) → 면 속도 표입니다(씬의 것). 스텝 사이에만 쓰이고 스텝 중에는 잡 스레드가 읽기만 합니다. */
    using JoltSurfaceVelocityMap = unordered_map<uint64, float3>;

    /**
     * @class JoltBeltVehicleController
     * @brief @p TController(바퀴 차 · 이륜차 제어기)를 벨트 좌표계에서 돌립니다. 파일 머리말 참고.
     */
    template <typename TController>
    class JoltBeltVehicleController final : public TController
    {
    public:
        template <typename TSettings>
        JoltBeltVehicleController( const TSettings& settings, JPH::VehicleConstraint& constraint, const JoltSurfaceVelocityMap& surfaceVelocityMap )
            : TController{ settings, constraint }
            , _surfaceVelocityMap{ surfaceVelocityMap }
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
            if ( _surfaceVelocityMap.empty() )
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
                const auto found = _surfaceVelocityMap.find( pGround->GetUserData() );
                if ( found != _surfaceVelocityMap.end() )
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
        const JoltSurfaceVelocityMap& _surfaceVelocityMap;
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
        explicit JoltBeltVehicleSettings( const JoltSurfaceVelocityMap& surfaceVelocityMap )
            : _surfaceVelocityMap{ surfaceVelocityMap }
        {
        }

        JPH::VehicleController* ConstructController( JPH::VehicleConstraint& constraint ) const override
        {
            return JoltUtil::createObject<JoltBeltVehicleController<TController>>( static_cast<const TSettings&>( *this ), constraint, _surfaceVelocityMap );
        }

    private:
        const JoltSurfaceVelocityMap& _surfaceVelocityMap;
    };
} // namespace sw
