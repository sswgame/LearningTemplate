#include "pch.h"

#include "Engine/Physics/Component/WheeledVehicleComponent.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/Scene/PhysicsPoseStorageSubsystem.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    WheeledVehicleComponent::WheeledVehicleComponent()
        : PhysicsComponent{ PhysicsComponentPhase::Joint }
        , _wheelRadius{ 0.35f }
        , _wheelWidth{ 0.25f }
        , _halfTrack{ 0.85f }
        , _frontAxle{ 1.3f }
        , _rearAxle{ -1.3f }
        , _wheelMountHeight{ -0.2f }
        , _suspensionMinLength{ 0.1f }
        , _suspensionMaxLength{ 0.35f }
        , _suspensionFrequency{ 1.5f }
        , _suspensionDamping{ 0.5f }
        , _maxSteerAngle{ Radians::fromRadians( 0.52f ) }
        , _maxBrakeTorque{ 1500.0f }
        , _maxHandBrakeTorque{ 4000.0f }
        , _engineMaxTorque{ 500.0f }
        , _engineMaxRpm{ 6000.0f }
        , _drive{ WheelDrive::Rear }
        , _pInputPage{ nullptr }
        , _inputSlot{ PhysicsPoseStorageSubsystem::kInvalidSlot }
        , _state{}
        , _vehicle{}
        , _vehicleChassis{}
    {
        _inputSlot = engine::getSubsystem<PhysicsPoseStorageSubsystem>().getCommandPool<VehicleDriverInput>().allocateSlot( this, _pInputPage );
    }

    WheeledVehicleComponent::~WheeledVehicleComponent()
    {
        engine::getSubsystem<PhysicsPoseStorageSubsystem>().getCommandPool<VehicleDriverInput>().freeSlot( _inputSlot );
    }

    template <typename TFunction>
    void WheeledVehicleComponent::editInput( TFunction&& function ) const
    {
        _pInputPage->editCommand( _inputSlot & VehicleInputPage::kSlotMask, std::forward<TFunction>( function ) );
    }

    void WheeledVehicleComponent::setDriverInput( float32 forward, float32 right, float32 brake, float32 handBrake )
    {
        editInput( [&]( VehicleDriverInput& input )
        { input = VehicleDriverInput{ forward, right, brake, handBrake }; } );
    }

    PhysicsVehicleState WheeledVehicleComponent::getVehicleState() const
    {
        return _state;
    }

    bool WheeledVehicleComponent::getVehicleWheelPose( uint32 wheelIndex, PhysicsWheelPose& outPose ) const
    {
        if ( wheelIndex >= _state._wheelCount )
            return false;
        outPose = _state._arrWheelPose[wheelIndex];
        return true;
    }

    PhysicsWheeledVehicleDesc WheeledVehicleComponent::makeVehicleDesc() const
    {
        PhysicsWheeledVehicleDesc desc;
        desc._engineMaxTorque = _engineMaxTorque;
        desc._engineMaxRpm    = _engineMaxRpm;
        // 앞 왼쪽 · 앞 오른쪽 · 뒤 왼쪽 · 뒤 오른쪽(왼쪽이 −X).
        const float32 arrAxle[2] = { _frontAxle, _rearAxle };
        const float32 arrSide[2] = { -_halfTrack, _halfTrack };
        for ( uint32 axleIndex = 0; axleIndex < 2; ++axleIndex )
        {
            for ( const float32 side : arrSide )
            {
                PhysicsWheelDesc wheel;
                wheel._position            = float3{ side, _wheelMountHeight, arrAxle[axleIndex] };
                wheel._radius              = _wheelRadius;
                wheel._width               = _wheelWidth;
                wheel._suspensionMinLength = _suspensionMinLength;
                wheel._suspensionMaxLength = _suspensionMaxLength;
                wheel._suspensionFrequency = _suspensionFrequency;
                wheel._suspensionDamping   = _suspensionDamping;
                wheel._maxSteerAngle       = axleIndex == 0 ? _maxSteerAngle.radians() : 0.0f;
                wheel._maxBrakeTorque      = _maxBrakeTorque;
                wheel._maxHandBrakeTorque  = axleIndex == 0 ? 0.0f : _maxHandBrakeTorque;
                desc._listWheel.push_back( wheel );
            }
        }
        if ( _drive != WheelDrive::Rear )
            desc._listDrivenAxle.insert( desc._listDrivenAxle.end(), { 0, 1 } );
        if ( _drive != WheelDrive::Front )
            desc._listDrivenAxle.insert( desc._listDrivenAxle.end(), { 2, 3 } );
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
        const RigidBodyComponent* pBody   = getOwner()->getComponent<RigidBodyComponent>();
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
        editInput( [&input]( const VehicleDriverInput& stored )
        { input = stored; } );
        pScene->setVehicleInput( _vehicle, input._forward, input._right, input._brake, input._handBrake );
    }

    void WheeledVehicleComponent::onPhysicsFrameEnd( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        const IPhysicsScene3D* pScene  = physics.findScene3D();
        if ( pScene != nullptr && _vehicle.isValid() )
            (void)pScene->getVehicleState( _vehicle, _state );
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
