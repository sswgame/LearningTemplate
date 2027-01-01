// HubPickupStateTest — 바닥에 놓인 것의 복제 상태는 긴 이름 · 경로도 그대로 왕복하고, NaN 은 쓰지 않는다(nogpu).
// HubTameableStateTest — 길들일 수 있는 생물의 복제 상태는 길든 값 · 주인 · 자리가 왕복하고 복제 객체 하나에 든다(nogpu).
// HubPawnStateTest — 허브 폰의 소유자 상태는 칸 선언이 바이트를 정한다: 왕복이 비트까지 같고, NaN · 잘린 바이트는 거절하며, 재조정 판정은 몸(걷기 · 말)과 자리를 본다(nogpu).
#include "pch.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"
#include "Game/Samples/Hub/Network/HubPawnReplicationComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Layout/LayoutBitReport.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestHubPawnState )

using namespace sw;

namespace
{
    /** @struct HubPawnReplicationComponentTestAccess @brief `HubPawnReplicationComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubPawnReplicationComponentTestAccess
    {
        static constexpr const utf8* kToLocalState = "toLocalState";
        static constexpr const utf8* kToAbsoluteState = "toAbsoluteState";
        static constexpr const utf8* kIsClose = "isClose";

        static HubPawnState toLocalState( const WorldOrigin& origin, const HubPawnState& state ) { return test::ReflectedMethod<HubPawnState( const WorldOrigin&, const HubPawnState& )>::callStatic<HubPawnReplicationComponent>( kToLocalState, origin, state ); }
        static HubPawnState toAbsoluteState( const WorldOrigin& origin, const HubPawnState& state ) { return test::ReflectedMethod<HubPawnState( const WorldOrigin&, const HubPawnState& )>::callStatic<HubPawnReplicationComponent>( kToAbsoluteState, origin, state ); }
        static bool         isClose( const HubPawnState& left, const HubPawnState& right, float32 tolerance ) { return test::ReflectedMethod<bool( const HubPawnState&, const HubPawnState&, float32 )>::callStatic<HubPawnReplicationComponent>( kIsClose, left, right, tolerance ); }
    };

    HubPawnState makeRidingState()
    {
        HubPawnState state;
        state._walk._motion._position      = float3{ 12.5f, 0.05f, -33.25f };
        state._walk._motion._verticalSpeed = -2.5f;
        state._walk._motion._movementMode  = CharacterMovementMode::Falling;
        state._walk._velocity              = float3{ 1.0f, 0.0f, 3.0f };
        state._walk._facingYaw             = -2.75f;
        state._ride._position              = float3{ 70.125f, 0.0f, 8.5f };
        state._ride._facingYaw             = 1.25f;
        state._ride._forwardSpeed          = 9.75f;
        state._ride._gait                  = static_cast<uint8>( MountGait::Gallop );
        state._mountNumber                 = 2;
        return state;
    }
} // namespace

/** @brief [HubPawnStateTest] 걷는 몸 · 말 상태가 양자화 없이 왕복한다 — 예측이 서버와 같은 값에서 시작한다 */
SW_TEST_CASE( HubPawnStateTest, OwnerStateRoundTripsExactly )
{
    const HubPawnState sent = makeRidingState();
    vector<uint8>      bytes;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( sent, bytes ) );
    SW_EXPECT_TRUE( static_cast<int32>( bytes.size() ) <= NetSnapshot::kMaxInlineStateBytes );
    HubPawnState received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFullBytes( bytes, received ) );
    SW_EXPECT_TRUE( received._walk._motion._position == sent._walk._motion._position );
    SW_EXPECT_EQUAL( sent._walk._motion._verticalSpeed, received._walk._motion._verticalSpeed );
    SW_EXPECT_TRUE( received._walk._velocity == sent._walk._velocity );
    SW_EXPECT_EQUAL( sent._walk._facingYaw, received._walk._facingYaw );
    SW_EXPECT_TRUE( received._ride._position == sent._ride._position );
    SW_EXPECT_EQUAL( sent._ride._forwardSpeed, received._ride._forwardSpeed );
    SW_EXPECT_EQUAL( sent._ride._gait, received._ride._gait );
    SW_EXPECT_EQUAL( sent._mountNumber, received._mountNumber );
}

/** @brief [HubPawnStateTest] 폰 하나가 싣는 비트를 칸마다 센다 — 다시 돌리는 자기 상태는 실수가 원본 32 비트이고, 그리기만 하는 남의 자세는 `Step` 으로 깎여 그 십분의 일이 안 된다. */
SW_TEST_CASE( HubPawnStateTest, PawnBitsByField )
{
    const test::LayoutBitReport owner = test::LayoutBitReport::make( ReplicatedLayout::requireSchema<HubPawnState>(), HubPawnState{} );
    owner.log( "HubPawnState" );
    SW_EXPECT_EQUAL( 4 * 96 + 32 + 3 + 1 + 128, owner.computeTotalBits( "_walk._motion." ) );
    SW_EXPECT_EQUAL( 5 + 3 * 96 + 7 * 32 + 20 + 8, owner.computeTotalBits( "_walk._traversal." ) );
    SW_EXPECT_EQUAL( 96 + 2 * 32 + 3 + 3 + 1, owner.computeTotalBits( "_ride." ) );
    SW_EXPECT_EQUAL( 8, owner.computeTotalBits( "_mountNumber" ) ); // 범위가 없는 번호는 가변 길이다 — 127 까지 한 바이트
    SW_EXPECT_EQUAL( 1437, owner.computeTotalBits( {} ) );          // 180 바이트

    const test::LayoutBitReport pose = test::LayoutBitReport::make( ReplicatedLayout::requireSchema<HubPawnPose>(), HubPawnPose{} );
    pose.log( "HubPawnPose" );
    SW_EXPECT_EQUAL( 3 * 23, pose.computeTotalBits( "_position" ) );
    SW_EXPECT_EQUAL( 13, pose.computeTotalBits( "_yaw" ) );
    SW_EXPECT_EQUAL( 109, pose.computeTotalBits( {} ) ); // 14 바이트
}

/** @brief [HubPawnStateTest] 걷는 동안의 소유자 상태는 확인된 기준에서 바뀐 조각만 가고(통째는 180 바이트), 멈춰 있으면 조각이 하나도 가지 않는다. */
SW_TEST_CASE( HubPawnStateTest, WalkingOwnerStateSendsOnlyTheChangedChunks )
{
    HubPawnState state;
    state._walk._motion._position     = float3{ 12.5f, 0.05f, -33.25f };
    state._walk._motion._walkVelocity = float3{ 1.0f, 0.0f, 3.0f };
    state._walk._velocity             = float3{ 1.0f, 0.0f, 3.0f };
    NetOwnerState ownerState;
    ownerState._bPresent = true;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( state, ownerState._buffer ) );
    SW_EXPECT_EQUAL( size_t{ 180 },ownerState._buffer.size() );

    const vector<NetObjectState> listWorld{};
    const vector<uint32>         listRelevant{};
    const vector<int32>          listOrder{};
    NetSnapshotBody              body;
    NetSentSnapshot              first;
    NetSentSnapshot              second;
    vector<uint8>                listCurrent;
    NetSnapshot::writeDelta( NetSnapshot::DeltaSource{ listWorld, listRelevant, listOrder, ownerState, 1, 0 }, nullptr, 1000, body, first, listCurrent );
    SW_EXPECT_TRUE( body._ownerChangedGroup.empty() );
    SW_EXPECT_TRUE( body._ownerState._buffer == ownerState._buffer );

    NetSnapshot::writeDelta( NetSnapshot::DeltaSource{ listWorld, listRelevant, listOrder, ownerState, 2, 0 }, &first, 1000, body, second, listCurrent );
    SW_EXPECT_EQUAL( 6u, body._ownerChangedGroup.size() ); // 조각 45 개를 여덟씩 묶었다
    SW_EXPECT_TRUE( body._ownerState._buffer.empty() ); // 멈춰 있다

    // 자리 둘 · 걷는 속도 둘은 조각 하나씩, 조각 경계에 걸친 이동기 속도 둘 · 요는 조각 둘씩이다. 묶음마다 마스크 한 바이트가 더 든다.
    state._walk._motion._position     = float3{ 12.625f, 0.05f, -32.875f };
    state._walk._motion._walkVelocity = float3{ 1.5f, 0.0f, 3.5f };
    state._walk._velocity             = float3{ 1.5f, 0.0f, 3.5f };
    state._walk._facingYaw            = 0.4f;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( state, ownerState._buffer ) );
    NetSnapshot::writeDelta( NetSnapshot::DeltaSource{ listWorld, listRelevant, listOrder, ownerState, 3, 0 }, &second, 1000, body, first, listCurrent );
    SW_EXPECT_TRUE( body._ownerState._buffer.empty() == false );
    SW_EXPECT_TRUE( body._ownerState._buffer.size() <= size_t{ 10 * 4 + 6 } );
}

/** @brief [HubPawnStateTest] 결함: 탈것 번호가 네 비트라 탈것을 여덟 마리보다 많이 놓은 콘텐츠가 서지 못했다 */
SW_TEST_CASE( HubPawnStateTest, MountNumberPastTheOldCapRoundTrips )
{
    HubPawnState sent = makeRidingState();
    sent._mountNumber = 300;
    vector<uint8> bytes;
    HubPawnState  received;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( sent, bytes ) );
    SW_REQUIRE_TRUE( ReplicatedLayout::readFullBytes( bytes, received ) );
    SW_EXPECT_EQUAL( uint16{ 300 }, received._mountNumber );
}

/** @brief [HubPawnStateTest] NaN 은 쓰지 않고, 잘린 바이트는 읽지 않는다 */
SW_TEST_CASE( HubPawnStateTest, BrokenStatesAreRefused )
{
    vector<uint8> bytes;
    HubPawnState  broken              = makeRidingState();
    broken._walk._motion._position._x = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_FALSE( ReplicatedLayout::writeFullBytes( broken, bytes ) );

    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( makeRidingState(), bytes ) );
    const vector<uint8> truncated( bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>( bytes.size() / 2 ) );
    HubPawnState        received;
    SW_EXPECT_FALSE( ReplicatedLayout::readFullBytes( truncated, received ) );
    SW_EXPECT_EQUAL( uint16{ 0 }, received._mountNumber ); // 실패하면 값을 바꾸지 않는다
}

/** @brief [HubPawnStateTest] 재조정 판정 — 타고 있는 동안은 말의 자리만, 타고 내림이 갈리면 늘 다르다 */
SW_TEST_CASE( HubPawnStateTest, ClosenessFollowsTheDrivenBody )
{
    const HubPawnState riding     = makeRidingState();
    HubPawnState       walkedAway = riding;
    walkedAway._walk._motion._position._x += 5.0f;
    SW_EXPECT_TRUE( HubPawnReplicationComponentTestAccess::isClose( riding, walkedAway, 0.01f ) ); // 탄 동안 걷는 몸의 자리는 뜻이 없다
    HubPawnState moved = riding;
    moved._ride._position._z += 0.5f;
    SW_EXPECT_FALSE( HubPawnReplicationComponentTestAccess::isClose( riding, moved, 0.01f ) );
    HubPawnState onFoot = riding;
    onFoot._mountNumber = 0;
    SW_EXPECT_FALSE( HubPawnReplicationComponentTestAccess::isClose( riding, onFoot, 0.01f ) );
}

/** @brief [HubPawnStateTest] 원점이 다른 두 씬의 같은 절대 자리는 같은 상태다 — 씬 자리로 옮겼다 돌아오면 그대로이고, 타지 않은 말 상태는 옮기지 않는다 */
SW_TEST_CASE( HubPawnStateTest, StatesSurviveAnOriginShift )
{
    const HubPawnState absolute = makeRidingState();
    const WorldOrigin  origin{
        double3{ 8192.0, 0.0, -4096.0 }
    };
    const HubPawnState local = HubPawnReplicationComponentTestAccess::toLocalState( origin, absolute );
    SW_EXPECT_TRUE( local._ride._position == float3( 70.125f - 8192.0f, 0.0f, 8.5f + 4096.0f ) );
    SW_EXPECT_TRUE( HubPawnReplicationComponentTestAccess::isClose( absolute, HubPawnReplicationComponentTestAccess::toAbsoluteState( origin, local ), 0.001f ) );
    SW_EXPECT_FALSE( HubPawnReplicationComponentTestAccess::isClose( absolute, local, 0.001f ) );

    HubPawnState walking            = absolute;
    walking._mountNumber            = 0;
    const HubPawnState walkingLocal = HubPawnReplicationComponentTestAccess::toLocalState( origin, walking );
    SW_EXPECT_TRUE( walkingLocal._ride._position == walking._ride._position );
    SW_EXPECT_TRUE( HubPawnReplicationComponentTestAccess::isClose( walking, HubPawnReplicationComponentTestAccess::toAbsoluteState( origin, walkingLocal ), 0.001f ) );
    SW_EXPECT_TRUE( HubPawnReplicationComponentTestAccess::toLocalState( WorldOrigin{}, absolute )._ride._position == absolute._ride._position );
}

/** @brief [HubPawnStateTest] 바닥 틱 차이는 서버가 정한다 — 몰려 온 입력에는 그대로라 명령마다 한 틱씩 가고, 시계가 벌어졌을 때만 다시 맞춘다 */
SW_TEST_CASE( HubPawnStateTest, FloorTickOffsetStaysUntilTheClocksDrift )
{
    HubPawnState       state;
    MovingPlatformTickOffset& offset = state._floorTickOffset;
    SW_EXPECT_FALSE( offset.findTick( 20 ).has_value() );
    SW_EXPECT_EQUAL( int64{ 500 }, offset.update( 500, 20 ) );
    SW_EXPECT_EQUAL( 480, offset._offset );
    (void)offset.update( 503, 21 ); // 세 틱치를 한 서버 틱에 몰아 푼다
    (void)offset.update( 503, 22 );
    SW_EXPECT_EQUAL( int64{ 503 }, offset.update( 503, 23 ) );
    SW_EXPECT_EQUAL( 480, offset._offset );
    SW_EXPECT_EQUAL( int64{ 600 }, offset.update( 600, 24 ) ); // 클라이언트가 오래 멈췄다
    SW_EXPECT_EQUAL( 576, offset._offset );
    offset.reset();
    SW_EXPECT_FALSE( offset.findTick( 24 ).has_value() );
    SW_EXPECT_EQUAL( 0, offset._offset ); // 모르면 차이를 그대로 더하는 그리기 시각이 입력 틱이 된다
}

/** @brief [HubPickupStateTest] 예전 글자 상한(64 · 160)을 넘는 이름 · 경로가 복제 객체 상한 안에서 왕복한다 */
SW_TEST_CASE( HubPickupStateTest, LongNamesFitOneNetObject )
{
    HubPickupState sent;
    sent._position      = float3{ 12.5f, 0.25f, -33.75f };
    sent._name          = string( size_t{ 300 }, 'n' );
    sent._prefabPath    = string( size_t{ 600 }, 'p' );
    sent._teleportCount = 255;
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( sent, bytes ) );
    SW_EXPECT_TRUE( static_cast<int32>( bytes.size() ) <= NetStateDelta::getMaxStateBytes() );
    HubPickupState received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFullBytes( bytes, received ) );
    SW_EXPECT_TRUE( float3::getDistance( received._position, sent._position ) < 0.02f );
    SW_EXPECT_TRUE( received._name == sent._name );
    SW_EXPECT_TRUE( received._prefabPath == sent._prefabPath );
    SW_EXPECT_EQUAL( sent._teleportCount, received._teleportCount );
}

/** @brief [HubPickupStateTest] 월드 범위 밖의 자리는 경계로 잘라 쓰고(`Step` 을 적은 실수, `LayoutFieldCodec`), NaN 자리는 쓰지 않는다 */
SW_TEST_CASE( HubPickupStateTest, OutOfRangePositionClampsAndBrokenStatesAreRefused )
{
    vector<uint8>  bytes;
    HubPickupState far;
    far._position._y = -40000.0f;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( far, bytes ) );
    HubPickupState received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFullBytes( bytes, received ) );
    SW_EXPECT_NEAR( -32768.0f, received._position._y, 0.02f );
    HubPickupState broken;
    broken._position._y = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_FALSE( ReplicatedLayout::writeFullBytes( broken, bytes ) );
}

/** @brief [HubTameableStateTest] 길든 상태 · 주인 · 큰 누적 경험치 · 굴린 크기 · 가장 많이 입은 장비가 왕복한다 */
SW_TEST_CASE( HubTameableStateTest, TamedStateRoundTrips )
{
    HubTameableState sent;
    sent._position             = float3{ -9.0f, 0.1f, 5.5f };
    sent._yaw                  = -3.1f;
    sent._tamed._healthRatio  = 0.42f;
    sent._tamed._experience   = int64{ 1 } << 40;
    sent._tamed._affinity     = 100;
    sent._tamed._loyalty      = 60;
    sent._tamed._order        = PartyOrder::Wait;
    sent._ownerAvatarID        = 99999;
    sent._teleportCount        = 255;
    sent._look._seed           = 0xFFFFFFFFu;
    sent._look._scale          = 1.137f;
    for ( uint32 index = 0; index < 300; ++index ) // 장비칸 수에 상한이 없다(예전 상한 24)
    {
        sent._look._listWorn.push_back( CharacterWornItem{ 0xFFFFFF00u + index, 0xFFFF0000u + index } );
    }
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( sent, bytes ) );
    SW_EXPECT_TRUE( bytes.size() > size_t{ 255 } ); // 예전 상한을 넘는 상태다 — 그때는 이 객체가 통째로 전송에서 빠졌다
    SW_EXPECT_TRUE( static_cast<int32>( bytes.size() ) <= NetStateDelta::getMaxStateBytes() );
    HubTameableState received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFullBytes( bytes, received ) );
    SW_EXPECT_TRUE( float3::getDistance( received._position, sent._position ) < 0.02f );
    SW_EXPECT_NEAR( sent._yaw, received._yaw, 0.002f );
    SW_EXPECT_NEAR( sent._tamed._healthRatio, received._tamed._healthRatio, 0.01f );
    SW_EXPECT_TRUE( received._tamed._experience == sent._tamed._experience );
    SW_EXPECT_EQUAL( 100, received._tamed._affinity );
    SW_EXPECT_EQUAL( 60, received._tamed._loyalty );
    SW_EXPECT_TRUE( received._tamed._order == PartyOrder::Wait );
    SW_EXPECT_EQUAL( uint32{ 99999 }, received._ownerAvatarID );
    SW_EXPECT_EQUAL( uint8{ 255 }, received._teleportCount );
    SW_EXPECT_EQUAL( sent._look._seed, received._look._seed );
    SW_EXPECT_TRUE( received._look._scale == sent._look._scale ); // 캡슐 크기라 깎지 않는다
    SW_EXPECT_TRUE( received._look._listWorn == sent._look._listWorn );
}

SW_TEST_FILE_END()
