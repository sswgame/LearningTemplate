// DestructionNetStateTest — 파괴 복제의 이벤트 · 자세 본문(`DestructionEventBody` · `DestructionPoseBody`).
// 이벤트는 비트 그대로 왕복하고(같은 이벤트열이 같은 상태), 움직이는 자세는 양자화 간격 안에서 돌아오며, 모르는 피해 종류 · NaN 은 쓰지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetDestruction/DestructionReplicationServer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestDestructionNetState )

using namespace sw;
using Bodies = test::NetBodyTestUtil;

/** @brief [DestructionNetStateTest] 이벤트는 실수까지 비트 그대로 돌아오고, 등록 밖 피해 종류와 NaN 은 쓰지 않는다. */
SW_TEST_CASE( DestructionNetStateTest, EventRoundTripsBitExactAndRejectsUnknownType )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    DestructionEventBody sent;
    sent._netID            = 42;
    sent._serverTick       = 3;
    sent._eventIndex       = 1;
    sent._event._type      = static_cast<uint8>( DestructionDamageType::Impact );
    sent._event._leafHint  = DestructionDamageEvent::kNoLeafHint;
    sent._event._groupID   = 300;
    sent._event._position  = float3{ 0.1f, -2.3456789f, 1.0e-7f };
    sent._event._direction = float3{ 0.0f, 0.70710677f, -0.70710677f };
    sent._event._strain    = 12.5f;
    sent._event._impulse   = 4321.125f;
    Bodies::expectStrict<NetDestructionMessage::Table::MessageOf<NetDestructionEventMessage>>( sent ); // 비트 비교다 — 실수를 양자화하지 않는다
    sent._listGroupPose.push_back( DestructionExactPoseNetState{ float3{ 0.1f, 5000.0f, -0.3f }, quaternion{ 0.0f, 0.38268343f, 0.0f, 0.92387953f } } );
    Bodies::expectStrict<NetDestructionMessage::Table::MessageOf<NetDestructionEventMessage>>( sent );

    DestructionEventBody unknownType = sent;
    unknownType._event._type         = static_cast<uint8>( DestructionDamageType::Count );
    Bodies::expectWriteRefused<NetDestructionMessage::Table::MessageOf<NetDestructionEventMessage>>( unknownType );
    DestructionEventBody notANumber = sent;
    notANumber._event._strain       = std::numeric_limits<float32>::quiet_NaN();
    Bodies::expectWriteRefused<NetDestructionMessage::Table::MessageOf<NetDestructionEventMessage>>( notANumber );
    DestructionEventBody twoPoses = sent;
    twoPoses._listGroupPose.resize( 2 );
    Bodies::expectWriteRefused<NetDestructionMessage::Table::MessageOf<NetDestructionEventMessage>>( twoPoses );
}

/**
 * @brief [DestructionNetStateTest] 움직이는 자세는 위치 1 mm · 회전 1/32767 간격으로 돌아온다. 선언 범위의 경계는 `kPositionRange` 와 같다 —
 *        경계 위 값은 그대로, 경계 밖 값은 경계로 잘려 온다(보내는 쪽이 `kPositionRange` 로 거르는 까닭).
 */
SW_TEST_CASE( DestructionNetStateTest, MovingPoseQuantizesWithinStepAndRangeMatchesConstant )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    const float32                       range = DestructionMovingPoseNetState::kPositionRange;
    const DestructionMovingPoseNetState sent{ float3{ 12.3456f, -0.5f, range }, quaternion{ 0.0f, 0.38268343f, 0.0f, 0.92387953f } };
    const DestructionMovingPoseNetState outside{ float3{ range + 1.0f, 0.0f, 0.0f }, quaternion{} };
    DestructionPoseBody                 body;
    body._listMoving        = { DestructionMovingPose{ 5u, sent }, DestructionMovingPose{ 6u, outside } };
    const vector<uint8> bytes = Bodies::write<NetDestructionMessage::Table::MessageOf<NetDestructionPoseMessage>>( body );
    DestructionPoseBody result;
    SW_REQUIRE_TRUE( Bodies::read<NetDestructionMessage::Table::MessageOf<NetDestructionPoseMessage>>( bytes, bytes.size(), result ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, result._listMoving.size() );
    const DestructionMovingPoseNetState& received = result._listMoving[0]._pose;
    SW_EXPECT_TRUE( ( received._position - sent._position ).getLength() <= 0.002f );
    SW_EXPECT_TRUE( MathUtil::abs( received._position._z - range ) <= 0.001f ); // 경계 위 값은 잘리지 않는다
    SW_EXPECT_TRUE( MathUtil::abs( received._rotation._y - sent._rotation._y ) <= 1.0f / 32767.0f );
    SW_EXPECT_TRUE( MathUtil::abs( received._rotation._w - sent._rotation._w ) <= 1.0f / 32767.0f );

    SW_EXPECT_TRUE( MathUtil::abs( result._listMoving[1]._pose._position._x - range ) <= 0.001f ); // 선언 `Max` 가 `kPositionRange` 다

    DestructionPoseBody infinite;
    infinite._listRest = { DestructionRestPose{ 5u, { float3{ 0.0f, std::numeric_limits<float32>::infinity(), 0.0f }, quaternion{} } } };
    Bodies::expectWriteRefused<NetDestructionMessage::Table::MessageOf<NetDestructionPoseMessage>>( infinite );
}

/** @brief [DestructionNetStateTest] 자세 묶음은 빈 것 · 채운 것 모두 그대로 돌아오고 잘림 · 남는 바이트를 거절하며, 개수 상한을 넘으면 쓰지 않는다 */
SW_TEST_CASE( DestructionNetStateTest, PoseBodyIsStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    DestructionPoseBody body;
    body._netID      = 42;
    body._serverTick = 300;
    Bodies::expectStrict<NetDestructionMessage::Table::MessageOf<NetDestructionPoseMessage>>( body );
    body._listRest = { DestructionRestPose{ 5u, { float3{ 0.1f, 2.0f, 3.0f }, quaternion{} } }, DestructionRestPose{ 6u, {} } };
    Bodies::expectStrict<NetDestructionMessage::Table::MessageOf<NetDestructionPoseMessage>>( body );
    body._listRest.resize( static_cast<size_t>( NetDestructionLimit::kMaxPoseCount ) + 1u );
    Bodies::expectWriteRefused<NetDestructionMessage::Table::MessageOf<NetDestructionPoseMessage>>( body );
}

SW_TEST_FILE_END()
