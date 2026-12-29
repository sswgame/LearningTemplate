#include "pch.h"

#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    WheeledVehicleComponent::WheeledVehicleComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Joint }
        , _inputSlot{ this }
        , _state{}
        , _vehicle{}
        , _vehicleChassis{}
        , _driveModifier{}
    {
    }

    WheeledVehicleComponent::~WheeledVehicleComponent() = default;

    void WheeledVehicleComponent::setDriverInput( const VehicleDriverInput& driverInput )
    {
        _inputSlot.edit( [&driverInput]( VehicleDriverInput& input )
        { input = driverInput; } );
    }

    PhysicsVehicleState WheeledVehicleComponent::getVehicleState() const
    {
        return _state;
    }

    bool WheeledVehicleComponent::tryGetVehicleWheelPose( uint32 wheelIndex, RigidTransform& outPose ) const
    {
        if ( wheelIndex >= _state._wheelCount )
            return false;
        outPose = _state._arrWheelPose[wheelIndex];
        return true;
    }

    PhysicsWheeledVehicleDesc WheeledVehicleComponent::makeVehicleDesc() const
    {
        PhysicsWheeledVehicleDesc desc;
        desc._engineMaxTorque      = _engineMaxTorque;
        desc._engineMaxRpm         = _engineMaxRpm;
        desc._maxLeanAngle         = _maxLeanAngle.radians();
        desc._listGearRatio        = _listGearRatio;
        desc._listReverseGearRatio = _listReverseGearRatio;
        desc._finalDriveRatio      = _finalDriveRatio;
        desc._gearSwitchTime       = _gearSwitchTime;
        // 바퀴 번호는 차축 차례, 차축 안에서는 왼쪽(−X) · 오른쪽이다.
        for ( const VehicleAxle& axle : _listAxle )
        {
            const bool   bSingle    = axle._halfTrack <= 0.0f;
            const uint32 wheelCount = bSingle ? 1u : 2u;
            const int32  firstWheel = static_cast<int32>( desc._listWheel.size() );
            for ( uint32 sideIndex = 0; sideIndex < wheelCount; ++sideIndex )
            {
                PhysicsWheelDesc wheel;
                const float32    side      = bSingle ? 0.0f : ( sideIndex == 0 ? -axle._halfTrack : axle._halfTrack );
                wheel._position            = float3{ side, _wheelMountHeight, axle._position };
                wheel._radius              = _wheelRadius;
                wheel._width               = _wheelWidth;
                wheel._suspensionMinLength = _suspensionMinLength;
                wheel._suspensionMaxLength = _suspensionMaxLength;
                wheel._suspensionFrequency = _suspensionFrequency;
                wheel._suspensionDamping   = _suspensionDamping;
                wheel._maxSteerAngle       = axle._bSteered ? _maxSteerAngle.radians() : 0.0f;
                wheel._maxBrakeTorque      = _maxBrakeTorque;
                wheel._maxHandBrakeTorque  = axle._bHandBrake ? _maxHandBrakeTorque : 0.0f;
                desc._listWheel.push_back( wheel );
            }
            if ( axle._bDriven )
            {
                desc._listDrivenAxle.push_back( firstWheel );
                desc._listDrivenAxle.push_back( bSingle ? kPhysicsNoWheel : firstWheel + 1 );
            }
        }
        return desc;
    }

    void WheeledVehicleComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&WheeledVehicleComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&WheeledVehicleComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
    }

    void WheeledVehicleComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        IPhysicsScene3D* pScene = physics.getScene3D();
        if ( pScene == nullptr )
            return;
        if ( consumeRebuild() )
            releasePhysics( physics );
        const RigidBodyComponent* pBody   = getOwner().getComponent<RigidBodyComponent>();
        const PhysicsBodyHandle   chassis = pBody != nullptr ? pBody->getBodyHandle() : PhysicsBodyHandle{};
        // 차체가 다시 지어졌거나 사라졌으면 차를 다시 짓는다(차체를 지우면 백엔드가 차도 지운다). 차가 사라지는 길은 이 컴포넌트와 차체 삭제(차체
        // 핸들이 바뀐다)뿐이라 프레임마다 백엔드에 묻지 않고 Debug 에서만 확인한다.
        const bool bChassisChanged = chassis != _vehicleChassis;
        SW_ASSERT( _vehicle.isValid() == false || bChassisChanged || pScene->isVehicleValid( _vehicle ) );
        if ( _vehicle.isValid() && bChassisChanged )
            releasePhysics( physics );
        // 차체가 있는지는 핸들로 안다 — 강체 컴포넌트가 바디를 놓으면 핸들을 비운다.
        SW_ASSERT( chassis.isValid() == false || pScene->isBodyValid( chassis ) );
        if ( _vehicle.isValid() == false && chassis.isValid() )
        {
            _vehicle        = pScene->createWheeledVehicle( chassis, makeVehicleDesc() );
            _vehicleChassis = chassis;
        }
        if ( _vehicle.isValid() == false )
            return;
        VehicleDriverInput input;
        _inputSlot.edit( [&input]( const VehicleDriverInput& stored )
        { input = stored; } );
        _driveModifier.apply( input._forward, input._right, _state._forwardSpeed );
        pScene->setVehicleInput( _vehicle, input._forward, input._right, input._brake, input._handBrake );
    }

    void WheeledVehicleComponent::onPhysicsFrameEnd( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        const IPhysicsScene3D* pScene  = physics.findScene3D();
        if ( pScene != nullptr && _vehicle.isValid() )
            (void)pScene->tryGetVehicleState( _vehicle, _state );
    }

    void WheeledVehicleComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        if ( _vehicle.isValid() )
        {
            IPhysicsScene3D* pScene = physics.findScene3D();
            if ( pScene != nullptr )
                pScene->destroyVehicle( _vehicle );
        }
        _vehicle        = PhysicsVehicleHandle{};
        _vehicleChassis = PhysicsBodyHandle{};
        _state          = PhysicsVehicleState{};
    }
} // namespace sw
