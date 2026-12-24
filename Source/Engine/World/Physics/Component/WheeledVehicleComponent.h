/**
 * @file WheeledVehicleComponent.h
 * @brief 바퀴 차 — 같은 오브젝트의 동적 강체(차체)에 차축 · 서스펜션 · 엔진 · 변속을 붙입니다(Jolt `VehicleConstraint`). 운전 입력은 틱 어디서든 넣습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/Scene/PhysicsCommandSlot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct VehicleDriverInput;

    /**
     * @struct VehicleAxle
     * @brief 차축 하나입니다(유니티 WheelCollider 배치 · 언리얼 Chaos Vehicle 의 Wheel Setup). 반 폭이 0 이면 가운데 바퀴 하나(이륜차), 아니면 좌우 두 개입니다.
     */
    REFLECT()
    struct SW_API VehicleAxle
    {
        REFLECT_BODY();

        static constexpr float32 kCarAxleOffset = 1.3f;  ///< 기본 승용차의 앞뒤 차축 자리(±, m)
        static constexpr float32 kCarHalfTrack  = 0.85f; ///< 기본 승용차의 반 폭(m)

        PROPERTY( Tooltip = "Forward position of the axle in chassis space (negative: behind)", Units = m )
        float32 _position{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Sideways distance from the center to each wheel; 0 = a single center wheel", Units = m )
        float32 _halfTrack{ kCarHalfTrack };
        PROPERTY( Tooltip = "Wheels turn with the steering input" )
        bool _bSteered{ false };
        PROPERTY( Tooltip = "Engine torque reaches this axle" )
        bool _bDriven{ false };
        PROPERTY( Tooltip = "The hand brake holds this axle" )
        bool _bHandBrake{ false };

        bool operator==( const VehicleAxle& other ) const
        {
            return _position == other._position && _halfTrack == other._halfTrack && _bSteered == other._bSteered && _bDriven == other._bDriven &&
                   _bHandBrake == other._bHandBrake;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class WheeledVehicleComponent
     * @brief 물리 차입니다(언리얼 Chaos Vehicle · 유니티 WheelCollider 의 자리). 바퀴는 차축 목록(`_listAxle`)이 정합니다(차체 기준, 앞 +Z, 붙는 높이
     *        `_wheelMountHeight`). 승용차(차축 2), 트럭 · 버스(3 이상), 이륜차(외바퀴 차축 2 + `_maxLeanAngle`), 트레일러(구동 차축 없음)가 같은 컴포넌트입니다.
     *        트레일러는 이 컴포넌트를 단 동적 강체를 `JointComponent` 로 견인차에 잇고, 관절을 끄면 떨어집니다.
     * @details 차체 바디가 생긴 뒤 첫 물리 프레임에 차를 만들고, 바디가 다시 지어지면 차도 다시 짓습니다. 운전 입력(`setDriverInput`)은 어느 틱에서든
     *          불러도 되고(`PhysicsPoseStorageSubsystem` 의 입력 칸에 잠금 아래 적어 둔다) 물리 프레임 시작에 백엔드로 넘어갑니다. 2D 물리에는 없습니다. 바퀴 메시를 바퀴 자세로 옮기는 쪽은 `getVehicleWheelPose` 를 읽어 직접 옮긴다.
     */
    REFLECT( Category = "Physics", DisplayName = "Wheeled Vehicle", Tooltip = "Wheel axles, suspension, engine and gearbox on this object's dynamic rigid body", Meta = "Icon=Vehicle" )
    class SW_API WheeledVehicleComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 입력 칸(`PhysicsPoseStorageSubsystem` 의 차 입력 저장소)을 받습니다. */
        explicit WheeledVehicleComponent( GameObject& owner );
        /** @brief 입력 칸을 놓습니다. */
        ~WheeledVehicleComponent() override;

        /** @brief 운전 입력을 넣습니다(`VehicleDriverInput` — `PhysicsPoseStorageSubsystem.h`). 다시 부를 때까지 유지합니다. 아무 스레드에서 불러도 됩니다. */
        void setDriverInput( const VehicleDriverInput& driverInput );
        /** @brief 부위 손상이 운전 입력에 먹이는 값을 정합니다(게임 스레드, 틱 밖). */
        void setDriveModifier( const VehicleDriveModifier& modifier ) { _driveModifier = modifier; }
        /** @brief 마지막 물리 프레임의 상태입니다(차가 없으면 0). */
        PhysicsVehicleState getVehicleState() const;
        /** @brief 마지막 물리 프레임에 땅에 닿은 바퀴 수입니다(차가 아직 서지 않았으면 0). */
        FUNCTION( Watch = "Vehicle.GroundedWheels", Tooltip = "Wheels of the physics car on target that touch the ground" )
        uint32 countGroundedWheels() const { return _state._groundedWheelCount; }
        /** @brief 마지막 물리 프레임의 변속 단입니다(0 중립, 음수 후진). */
        FUNCTION( Watch = "Vehicle.Gear", Tooltip = "Gear of the physics car on target (0 neutral, negative reverse)" )
        int32 getGear() const { return _state._gear; }
        /**
         * @brief 바퀴의 차체 기준 자세를 구합니다(번호는 `makeVehicleDesc` 의 순서 — 차축 목록 차례, 차축 안에서는 왼쪽 · 오른쪽). 마지막 물리 프레임의 값입니다.
         * @details 바퀴 메시를 바퀴 자세로 옮기는 쪽(차 모델의 바퀴 자식 오브젝트)이 읽는다. 차가 없거나 번호가 범위 밖이면 false 이고 @p outPose 는 그대로다.
         *          언리얼 Chaos Vehicle 의 `GetWheelState` · 유니티 `WheelCollider.GetWorldPose` 가 같은 자리다.
         */
        [[nodiscard]] bool getVehicleWheelPose( uint32 wheelIndex, RigidTransform& outPose ) const;
        /** @brief 이 컴포넌트의 수치로 만든 바퀴 차 서술자입니다(테스트 · 도구가 본다). */
        PhysicsWheeledVehicleDesc makeVehicleDesc() const;

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        /** @brief 스텝이 끝난 상태(속도 · 기어 · 접지)를 읽어 둡니다. */
        void onPhysicsFrameEnd( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;

    private:
        PROPERTY( Category = "Wheels", DisplayName = "Wheel Radius", Min = 0.05, Units = m )
        float32 _wheelRadius{ 0.35f };
        PROPERTY( Category = "Wheels", DisplayName = "Wheel Width", Min = 0.01, Units = m )
        float32 _wheelWidth{ 0.25f };
        PROPERTY( Category = "Wheels", DisplayName = "Axles", Tooltip = "Front to back; a trailer has no driven axle" )
        vector<VehicleAxle> _listAxle{
            VehicleAxle{ VehicleAxle::kCarAxleOffset, VehicleAxle::kCarHalfTrack,  true, false, false},
            VehicleAxle{-VehicleAxle::kCarAxleOffset, VehicleAxle::kCarHalfTrack, false,  true,  true}
        };
        PROPERTY( Category = "Wheels", DisplayName = "Wheel Mount Height", Tooltip = "Height of the suspension top in chassis space", Units = m )
        float32 _wheelMountHeight{ -0.2f };
        PROPERTY( Category = "Suspension", DisplayName = "Min Length", Min = 0.0, Units = m )
        float32 _suspensionMinLength{ 0.1f };
        PROPERTY( Category = "Suspension", DisplayName = "Max Length", Min = 0.0, Units = m )
        float32 _suspensionMaxLength{ 0.35f };
        PROPERTY( Category = "Suspension", DisplayName = "Frequency", Min = 0.0, Tooltip = "Spring natural frequency", Units = Hz )
        float32 _suspensionFrequency{ 1.5f };
        PROPERTY( Category = "Suspension", DisplayName = "Damping", Min = 0.0, Tooltip = "Damping ratio" )
        float32 _suspensionDamping{ 0.5f };
        PROPERTY( Category = "Steering", DisplayName = "Max Steer Angle", Min = 0.0, Max = 85.9 )
        Radians _maxSteerAngle{ Radians::fromRadians( 0.52f ) };
        PROPERTY( Category = "Brakes", DisplayName = "Max Brake Torque", Min = 0.0, Units = "N*m" )
        float32 _maxBrakeTorque{ 1500.0f };
        PROPERTY( Category = "Brakes", DisplayName = "Max Hand Brake Torque", Min = 0.0, Tooltip = "Hand brake axles only", Units = "N*m" )
        float32 _maxHandBrakeTorque{ 4000.0f };
        PROPERTY( Category = "Engine", DisplayName = "Max Torque", Min = 0.0, Units = "N*m" )
        float32 _engineMaxTorque{ 500.0f };
        PROPERTY( Category = "Engine", DisplayName = "Max RPM", Min = 1000.0 ) // 최저 회전수(`PhysicsWheeledVehicleDesc::_engineMinRpm`)보다 낮으면 차를 만들지 않는다
        float32 _engineMaxRpm{ 6000.0f };
        PROPERTY( Category = "Transmission", DisplayName = "Gear Ratios", Tooltip = "Forward gears from first, all positive" )
        vector<float32> _listGearRatio{ 2.66f, 1.78f, 1.3f, 1.0f, 0.74f };
        PROPERTY( Category = "Transmission", DisplayName = "Reverse Gear Ratios", Tooltip = "All negative" )
        vector<float32> _listReverseGearRatio{ -2.9f };
        PROPERTY( Category = "Transmission", DisplayName = "Final Drive Ratio", Min = 0.01 )
        float32 _finalDriveRatio{ 3.42f };
        PROPERTY( Category = "Transmission", DisplayName = "Gear Switch Time", Min = 0.0, Units = s )
        float32 _gearSwitchTime{ 0.5f };
        PROPERTY( Category = "Motorcycle", DisplayName = "Max Lean Angle", Min = 0.0, Max = 85.9, Tooltip = "Above 0 the car balances like a motorcycle" )
        Radians _maxLeanAngle{ Radians::fromRadians( 0.0f ) };

        PhysicsCommandSlot<VehicleDriverInput> _inputSlot; ///< 운전 입력 칸(`PhysicsPoseStorageSubsystem::getCommandPool`)
        PROPERTY( Transient )
        PhysicsVehicleState _state; ///< 마지막 물리 프레임의 끝(게임 스레드가 쓴다)
        PROPERTY( Transient )
        PhysicsVehicleHandle _vehicle;
        PROPERTY( Transient )
        PhysicsBodyHandle _vehicleChassis; ///< 차를 지은 차체 바디(다시 지어졌는지 본다)
        PROPERTY( Transient )
        VehicleDriveModifier _driveModifier; ///< 손상 컴포넌트가 복원 때 다시 넣는다
    };
} // namespace sw
