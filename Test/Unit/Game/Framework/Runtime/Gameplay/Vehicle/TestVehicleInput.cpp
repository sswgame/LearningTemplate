#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/WheeledVehicleDriveComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestVehicleInput )

// VehicleInputTest — 의도(가고 싶은 월드 방향)를 페달 · 조향으로 바꾸는 규칙(물리 차 · 키네마틱 차(바디 없는 차))과 바퀴 차 서술자. 물리 씬 없이 돈다(nogpu). 실제 주행은 시나리오 game.simulation.vehicles 가 본다.

using namespace sw;

namespace
{
    /** @struct WheeledVehicleDriveComponentTestAccess @brief `WheeledVehicleDriveComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WheeledVehicleDriveComponentTestAccess
    {
        static constexpr const utf8* kToCarInput = "toCarInput";

        static VehicleDriverInput toCarInput( const ControlIntent& intent, const float3& carForward, float32 forwardSpeed, float32 reverseSpeed, optional<int32> handBrakeIndex ) { return test::ReflectedMethod<VehicleDriverInput( const ControlIntent&, const float3&, float32, float32, optional<int32> )>::callStatic<WheeledVehicleDriveComponent>( kToCarInput, intent, carForward, forwardSpeed, reverseSpeed, std::move( handBrakeIndex ) ); }
    };

    /** @struct KinematicVehicleComponentTestAccess @brief `KinematicVehicleComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KinematicVehicleComponentTestAccess
    {
        static constexpr const utf8* kToVehicleInput = "toVehicleInput";

        static KinematicVehicleInput toVehicleInput( const ControlIntent& intent, float32 vehicleYaw, optional<int32> driftIndex, optional<int32> boostIndex, optional<int32> jumpIndex ) { return test::ReflectedMethod<KinematicVehicleInput( const ControlIntent&, float32, optional<int32>, optional<int32>, optional<int32> )>::callStatic<KinematicVehicleComponent>( kToVehicleInput, intent, vehicleYaw, std::move( driftIndex ), std::move( boostIndex ), std::move( jumpIndex ) ); }
    };

    /** @struct WheeledVehicleComponentTestAccess @brief `WheeledVehicleComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WheeledVehicleComponentTestAccess
    {
        static constexpr const utf8* kMakeVehicleDesc = "makeVehicleDesc";

        static PhysicsWheeledVehicleDesc makeVehicleDesc( const WheeledVehicleComponent& self ) { return test::ReflectedMethod<PhysicsWheeledVehicleDesc()>::call( self, kMakeVehicleDesc ); }
    };

    struct VehicleInputTestUtil
    {
        static ControlIntent makeMove( float32 right, float32 forward )
        {
            ControlIntent intent;
            intent._move = float2{ right, forward };
            return intent;
        }
    };
    using Util = VehicleInputTestUtil;
} // namespace

/** @brief [VehicleInputTest] 물리 차: 앞은 페달, 옆은 조향이다 */
SW_TEST_CASE( VehicleInputTest, WheeledVehicleDriveTurnsWorldMoveIntoPedalAndSteering )
{
    const VehicleDriverInput input = WheeledVehicleDriveComponentTestAccess::toCarInput( Util::makeMove( 0.6f, 0.8f ), float3{ 0.0f, 0.0f, 1.0f }, 0.0f, 0.5f, sw::nullopt );
    SW_EXPECT_TRUE( MathUtil::abs( input._forward - 0.8f ) < 1.0e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( input._right - 0.6f ) < 1.0e-4f );
    SW_EXPECT_EQUAL( 0.0f, input._brake );
}

/** @brief [VehicleInputTest] 물리 차: 앞으로 가는 중에 뒤를 원하면 브레이크, 거의 멈췄으면 후진이다 */
SW_TEST_CASE( VehicleInputTest, WheeledVehicleDriveBrakesBeforeReversing )
{
    const ControlIntent      back    = Util::makeMove( 0.0f, -1.0f );
    const VehicleDriverInput moving  = WheeledVehicleDriveComponentTestAccess::toCarInput( back, float3{ 0.0f, 0.0f, 1.0f }, 5.0f, 0.5f, sw::nullopt );
    const VehicleDriverInput stopped = WheeledVehicleDriveComponentTestAccess::toCarInput( back, float3{ 0.0f, 0.0f, 1.0f }, 0.1f, 0.5f, sw::nullopt );
    SW_EXPECT_EQUAL( 1.0f, moving._brake );
    SW_EXPECT_EQUAL( 0.0f, moving._forward );
    SW_EXPECT_EQUAL( 0.0f, stopped._brake );
    SW_EXPECT_EQUAL( -1.0f, stopped._forward );
}

/** @brief [VehicleInputTest] 물리 차: 차가 옆을 보면 같은 월드 방향이 조향이 된다 */
SW_TEST_CASE( VehicleInputTest, WheeledVehicleDriveProjectsOnTheCarHeading )
{
    const VehicleDriverInput input = WheeledVehicleDriveComponentTestAccess::toCarInput( Util::makeMove( 0.0f, 1.0f ), float3{ 1.0f, 0.0f, 0.0f }, 0.0f, 0.5f, sw::nullopt );
    SW_EXPECT_TRUE( MathUtil::abs( input._forward ) < 1.0e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( input._right + 1.0f ) < 1.0e-4f ); // +X 를 보는 차에 +Z 는 왼쪽이다
}

/** @brief [VehicleInputTest] 키네마틱 차(바디 없는 차): 요를 따라 앞 · 옆으로 투영하고 버튼을 옮긴다 */
SW_TEST_CASE( VehicleInputTest, KinematicCarProjectsOnYawAndCarriesButtons )
{
    ControlIntent intent = Util::makeMove( 0.0f, 1.0f );
    intent.setButton( 0, true );
    intent.setButton( 1, true );
    intent.addTrigger( 1, 0.0f, 0.0f, ControlViewTick::makePresent() );
    const KinematicVehicleInput straight = KinematicVehicleComponentTestAccess::toVehicleInput( intent, 0.0f, 0, 1, sw::nullopt );
    SW_EXPECT_TRUE( MathUtil::abs( straight._throttle - 1.0f ) < 1.0e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( straight._steer ) < 1.0e-4f );
    SW_EXPECT_EQUAL( SW_TRUE, static_cast<uint8>( straight._bDriftHeld ) );
    SW_EXPECT_EQUAL( SW_TRUE, static_cast<uint8>( straight._bBoostPressed ) );
    SW_EXPECT_EQUAL( SW_FALSE, static_cast<uint8>( straight._bJumpPressed ) );

    const KinematicVehicleInput turned = KinematicVehicleComponentTestAccess::toVehicleInput( intent, MathUtil::kPi * 0.5f, 0, 1, sw::nullopt );
    SW_EXPECT_TRUE( MathUtil::abs( turned._throttle ) < 1.0e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( turned._steer + 1.0f ) < 1.0e-4f );
}

/** @brief [VehicleInputTest] 바퀴 넷의 순서와 앞바퀴 조향, 뒷바퀴 핸드브레이크, 굴림 차축 */
SW_TEST_CASE( VehicleInputTest, WheeledDescHasFourWheelsInOrder )
{
    GameObject vehicleOwner;
    const WheeledVehicleComponent   vehicle{ vehicleOwner };
    const PhysicsWheeledVehicleDesc desc = WheeledVehicleComponentTestAccess::makeVehicleDesc( vehicle );
    SW_REQUIRE_EQUAL( size_t{ 4 }, desc._listWheel.size() );
    SW_EXPECT_TRUE( desc._listWheel[0]._position._x < 0.0f );
    SW_EXPECT_TRUE( desc._listWheel[0]._position._z > 0.0f );
    SW_EXPECT_TRUE( desc._listWheel[3]._position._x > 0.0f );
    SW_EXPECT_TRUE( desc._listWheel[3]._position._z < 0.0f );
    SW_EXPECT_TRUE( desc._listWheel[0]._maxSteerAngle > 0.0f );
    SW_EXPECT_EQUAL( 0.0f, desc._listWheel[2]._maxSteerAngle );
    SW_EXPECT_EQUAL( 0.0f, desc._listWheel[0]._maxHandBrakeTorque );
    SW_EXPECT_TRUE( desc._listWheel[2]._maxHandBrakeTorque > 0.0f );
    SW_REQUIRE_EQUAL( size_t{ 2 }, desc._listDrivenAxle.size() ); // 기본은 뒷바퀴 굴림
    SW_EXPECT_EQUAL( 2, static_cast<int32>( desc._listDrivenAxle[0] ) );
}

/** @brief [VehicleInputTest] 차축 데이터: 외바퀴 차축은 바퀴 하나와 -1 짝, 구동 차축이 없으면 구동 목록이 빈다 */
SW_TEST_CASE( VehicleInputTest, AxleListDescribesMotorcycleAndTrailer )
{
    GameObject              owner;
    WheeledVehicleComponent vehicle{ owner };
    test::ReflectedFieldRead::write( vehicle, "_listAxle", vector<VehicleAxle>{
                                                               VehicleAxle{ 0.7f, 0.0f,  true, false, false},
                                                               VehicleAxle{-0.7f, 0.0f, false,  true, false}
    } );
    const PhysicsWheeledVehicleDesc motorcycle = WheeledVehicleComponentTestAccess::makeVehicleDesc( vehicle );
    SW_REQUIRE_EQUAL( size_t{ 2 }, motorcycle._listWheel.size() );
    SW_EXPECT_EQUAL( 0.0f, motorcycle._listWheel[0]._position._x );
    SW_REQUIRE_EQUAL( size_t{ 2 }, motorcycle._listDrivenAxle.size() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( motorcycle._listDrivenAxle[0] ) );
    SW_EXPECT_EQUAL( kPhysicsNoWheel, static_cast<int32>( motorcycle._listDrivenAxle[1] ) );
    SW_EXPECT_TRUE( motorcycle.validate() );

    test::ReflectedFieldRead::write( vehicle, "_listAxle", vector<VehicleAxle>{
                                                               VehicleAxle{ -1.0f, 0.9f, false, false, true }
    } );
    const PhysicsWheeledVehicleDesc trailer = WheeledVehicleComponentTestAccess::makeVehicleDesc( vehicle );
    SW_EXPECT_TRUE( trailer._listDrivenAxle.empty() );
    SW_EXPECT_TRUE( trailer.validate() );
}

SW_TEST_FILE_END()
