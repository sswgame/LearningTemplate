#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFractureNetworkSync )

// FractureNetworkSyncTest — 파괴 컴포넌트의 네트워크 쪽 상태(최근 해시 · 자세 목표 대기열 · 스냅샷 바이트 형식)는 엔진 없이 정해진다.

namespace
{
    struct FractureNetworkSyncTestInternal
    {
        static sw::FractureGroupPose makePose( uint32 groupID, float32 x, bool bGone )
        {
            sw::FractureGroupPose pose;
            pose._groupID  = groupID;
            pose._position = sw::float3{ x, 2.0f, -3.0f };
            pose._rotation = sw::quaternion::makeFromAxisAngle( sw::float3{ 0.0f, 0.0f, 1.0f }, 0.5f );
            pose._bGone    = bGone ? SW_TRUE : SW_FALSE;
            return pose;
        }

        static sw::vector<uint8> makeStateBytes()
        {
            sw::vector<uint8> stateBytes;
            for ( uint32 index = 0; index < 37; ++index )
            {
                stateBytes.push_back( static_cast<uint8>( index * 7 + 1 ) );
            }
            return stateBytes;
        }
    };
} // namespace

/**
 * @brief [FractureNetworkSyncTest] 쓴 스냅샷을 읽으면 상태 바이트와 그룹 자세가 그대로 돌아오고, 사라진 그룹은 번호와 사라짐만 실린다
 */
SW_TEST_CASE( FractureNetworkSyncTest, SnapshotRoundTripsStateBytesAndPoses )
{
    using Internal                               = FractureNetworkSyncTestInternal;
    const sw::vector<uint8>           stateBytes = Internal::makeStateBytes();
    sw::vector<sw::FractureGroupPose> listPose;
    listPose.push_back( Internal::makePose( 3, 1.25f, false ) );
    listPose.push_back( Internal::makePose( 9, 4.0f, true ) );
    sw::vector<uint8> bytes;
    sw::FractureBaseComponent::NetworkSync::writeSnapshot( stateBytes, listPose, bytes );

    sw::vector<uint8>                 readStateBytes;
    sw::vector<sw::FractureGroupPose> listReadPose;
    SW_REQUIRE_TRUE( sw::FractureBaseComponent::NetworkSync::readSnapshot( bytes, readStateBytes, listReadPose ) == sw::ReadResult::Read );
    SW_EXPECT_TRUE( readStateBytes == stateBytes );
    SW_REQUIRE_EQUAL( static_cast<uint32>( listReadPose.size() ), 2u );
    SW_EXPECT_EQUAL( listReadPose[0]._groupID, 3u );
    SW_EXPECT_EQUAL( listReadPose[0]._bGone, static_cast<uint8>( SW_FALSE ) );
    SW_EXPECT_EQUAL( listReadPose[0]._position._x, listPose[0]._position._x );
    SW_EXPECT_EQUAL( listReadPose[0]._position._z, listPose[0]._position._z );
    SW_EXPECT_EQUAL( listReadPose[0]._rotation._z, listPose[0]._rotation._z );
    SW_EXPECT_EQUAL( listReadPose[0]._rotation._w, listPose[0]._rotation._w );
    SW_EXPECT_EQUAL( listReadPose[1]._groupID, 9u );
    SW_EXPECT_EQUAL( listReadPose[1]._bGone, static_cast<uint8>( SW_TRUE ) );
    SW_EXPECT_EQUAL( listReadPose[1]._position._x, 0.0f ); // 사라진 그룹은 자세를 싣지 않는다
}

// 결함: 네트워크로 온 스냅샷 크기에 상한이 없어 받은 바이트가 곧 상태 바이트 길이였다. 상한을 넘는 바이트는 머리를 읽기 전에 거절한다.
SW_TEST_CASE( FractureNetworkSyncTest, SnapshotOverTheByteLimitIsRejected )
{
    using Internal                     = FractureNetworkSyncTestInternal;
    sw::vector<uint8>                 bytes;
    sw::FractureBaseComponent::NetworkSync::writeSnapshot( Internal::makeStateBytes(), {}, bytes );
    bytes.resize( sw::FractureBaseComponent::NetworkSync::kMaxSnapshotBytes + 1, 0 );
    sw::vector<uint8>                 readStateBytes;
    sw::vector<sw::FractureGroupPose> listReadPose;
    SW_EXPECT_TRUE( sw::FractureBaseComponent::NetworkSync::readSnapshot( bytes, readStateBytes, listReadPose ) == sw::ReadResult::Invalid );
    SW_EXPECT_TRUE( readStateBytes.empty() );
}

/**
 * @brief [FractureNetworkSyncTest] 매직이 다르거나, 상태 바이트가 없거나, 자세가 잘린 스냅샷은 거절한다. 상태 바이트가 남았는지가 어느 부분에서 졌는지 말한다
 */
SW_TEST_CASE( FractureNetworkSyncTest, BrokenSnapshotReportsWhereItFailed )
{
    using Internal = FractureNetworkSyncTestInternal;
    sw::vector<sw::FractureGroupPose> listPose;
    listPose.push_back( Internal::makePose( 3, 1.25f, false ) );
    sw::vector<uint8> bytes;
    sw::FractureBaseComponent::NetworkSync::writeSnapshot( Internal::makeStateBytes(), listPose, bytes );

    sw::vector<uint8>                 readStateBytes;
    sw::vector<sw::FractureGroupPose> listReadPose;
    sw::vector<uint8>                 wrongMagic = bytes;
    wrongMagic[0] ^= 0xFF;
    SW_EXPECT_TRUE( sw::FractureBaseComponent::NetworkSync::readSnapshot( wrongMagic, readStateBytes, listReadPose ) == sw::ReadResult::Invalid );
    SW_EXPECT_TRUE( readStateBytes.empty() );

    sw::vector<uint8> emptyState;
    sw::FractureBaseComponent::NetworkSync::writeSnapshot( sw::vector<uint8>{}, listPose, emptyState );
    SW_EXPECT_TRUE( sw::FractureBaseComponent::NetworkSync::readSnapshot( emptyState, readStateBytes, listReadPose ) == sw::ReadResult::Invalid );
    SW_EXPECT_TRUE( readStateBytes.empty() );

    // 마지막 float 하나(32 비트)를 넘게 자른다. 상태 바이트는 앞에 온전히 남는다.
    sw::vector<uint8> cutPose = bytes;
    cutPose.resize( cutPose.size() - 5 );
    SW_EXPECT_TRUE( sw::FractureBaseComponent::NetworkSync::readSnapshot( cutPose, readStateBytes, listReadPose ) == sw::ReadResult::Invalid );
    SW_EXPECT_TRUE( readStateBytes == Internal::makeStateBytes() );
    SW_EXPECT_TRUE( listReadPose.empty() );
}

/**
 * @brief [FractureNetworkSyncTest] 그룹 번호가 겹치거나 내림차순이거나 0 인 자세, 그룹 수 상한을 넘는 자세 수는 꾸민 바이트라 거절한다(감사 040-5)
 */
SW_TEST_CASE( FractureNetworkSyncTest, PoseOrderAndCountAreEnforced )
{
    using Internal = FractureNetworkSyncTestInternal;
    sw::vector<uint8>                 bytes;
    sw::vector<uint8>                 readStateBytes;
    sw::vector<sw::FractureGroupPose> listReadPose;
    const auto                        isRejected = [&]( const sw::vector<sw::FractureGroupPose>& listPose )
    {
        sw::FractureBaseComponent::NetworkSync::writeSnapshot( Internal::makeStateBytes(), listPose, bytes );
        return sw::FractureBaseComponent::NetworkSync::readSnapshot( bytes, readStateBytes, listReadPose ) == sw::ReadResult::Invalid && listReadPose.empty();
    };
    SW_EXPECT_TRUE( isRejected( { Internal::makePose( 3, 1.0f, true ), Internal::makePose( 3, 1.0f, true ) } ) );
    SW_EXPECT_TRUE( isRejected( { Internal::makePose( 9, 1.0f, true ), Internal::makePose( 3, 1.0f, true ) } ) );
    SW_EXPECT_TRUE( isRejected( { Internal::makePose( 0, 1.0f, true ) } ) );
    sw::vector<sw::FractureGroupPose> listTooMany;
    for ( uint32 groupID = 1; groupID <= static_cast<uint32>( sw::FractureBaseComponent::NetworkSync::kMaxDriveTargets ) + 1; ++groupID )
    {
        listTooMany.push_back( Internal::makePose( groupID, 1.0f, true ) );
    }
    SW_EXPECT_TRUE( isRejected( listTooMany ) );
}

/**
 * @brief [FractureNetworkSyncTest] 유한해도 단위 사원수가 아닌 그룹 회전((0,0,0,0) · (1000,0,0,0))은 정규화하지 않고 거절한다 — 바디 생성 · 키네마틱 목표가 단위 회전을 가정한다
 */
SW_TEST_CASE( FractureNetworkSyncTest, NonUnitRotationIsRejected )
{
    using Internal = FractureNetworkSyncTestInternal;
    for ( const sw::quaternion& rotation : {
              sw::quaternion{   0.0f, 0.0f, 0.0f, 0.0f},
              sw::quaternion{1000.0f, 0.0f, 0.0f, 0.0f}
    } )
    {
        sw::vector<sw::FractureGroupPose> listPose;
        listPose.push_back( Internal::makePose( 3, 1.25f, false ) );
        listPose[0]._rotation = rotation;
        sw::vector<uint8> bytes;
        sw::FractureBaseComponent::NetworkSync::writeSnapshot( Internal::makeStateBytes(), listPose, bytes );
        sw::vector<uint8>                 readStateBytes;
        sw::vector<sw::FractureGroupPose> listReadPose;
        SW_EXPECT_TRUE( sw::FractureBaseComponent::NetworkSync::readSnapshot( bytes, readStateBytes, listReadPose ) == sw::ReadResult::Invalid );
        SW_EXPECT_TRUE( readStateBytes.empty() == false );
        SW_EXPECT_TRUE( listReadPose.empty() );
    }
}

/**
 * @brief [FractureNetworkSyncTest] 같은 그룹의 자세 목표는 새 것이 자리를 지켜 바꾸고, 꺼내면 대기열이 빈다
 */
SW_TEST_CASE( FractureNetworkSyncTest, DriveTargetReplacesSameGroupInPlace )
{
    using Internal = FractureNetworkSyncTestInternal;
    sw::FractureBaseComponent::NetworkSync sync;
    SW_EXPECT_TRUE( sync.queueDriveTarget( Internal::makePose( 4, 1.0f, false ) ) );
    SW_EXPECT_TRUE( sync.queueDriveTarget( Internal::makePose( 7, 2.0f, false ) ) );
    SW_EXPECT_TRUE( sync.queueDriveTarget( Internal::makePose( 4, 3.0f, false ) ) );

    sw::vector<sw::FractureGroupPose> listTarget;
    sync.takeDriveTargets( listTarget );
    SW_REQUIRE_EQUAL( static_cast<uint32>( listTarget.size() ), 2u );
    SW_EXPECT_EQUAL( listTarget[0]._groupID, 4u );
    SW_EXPECT_EQUAL( listTarget[0]._position._x, 3.0f );
    SW_EXPECT_EQUAL( listTarget[1]._groupID, 7u );
    sync.takeDriveTargets( listTarget );
    SW_EXPECT_TRUE( listTarget.empty() );
}

/**
 * @brief [FractureNetworkSyncTest] 꾸민 그룹 번호로 자세 목표를 쏟아부어도 그룹 수 상한에서 멈추고, 이미 쌓인 그룹의 갱신은 받는다
 */
SW_TEST_CASE( FractureNetworkSyncTest, DriveTargetsStopAtTheGroupLimit )
{
    using Internal = FractureNetworkSyncTestInternal;
    sw::FractureBaseComponent::NetworkSync sync;
    for ( uint32 groupID = 0; groupID < static_cast<uint32>( sw::FractureBaseComponent::NetworkSync::kMaxDriveTargets ); ++groupID )
    {
        SW_REQUIRE_TRUE( sync.queueDriveTarget( Internal::makePose( groupID, 1.0f, false ) ) );
    }
    SW_EXPECT_FALSE( sync.queueDriveTarget( Internal::makePose( 1000000u, 1.0f, false ) ) );
    SW_EXPECT_TRUE( sync.queueDriveTarget( Internal::makePose( 0, 2.0f, false ) ) );

    sw::vector<sw::FractureGroupPose> listTarget;
    sync.takeDriveTargets( listTarget );
    SW_EXPECT_EQUAL( listTarget.size(), sw::FractureBaseComponent::NetworkSync::kMaxDriveTargets );
    SW_EXPECT_EQUAL( listTarget[0]._position._x, 2.0f );
}

/**
 * @brief [FractureNetworkSyncTest] 기록하지 않은 사건 수의 해시는 없고, 기록한 것은 사건 수로 찾는다
 */
SW_TEST_CASE( FractureNetworkSyncTest, RecentStateHashIsFoundByEventCount )
{
    sw::FractureBaseComponent::NetworkSync sync;
    uint64                  hash = 0;
    SW_EXPECT_FALSE( sync.tryGetStateHash( 1, hash ) );
    sync.recordStateHash( 1, 0x1111u );
    sync.recordStateHash( 2, 0x2222u );
    SW_REQUIRE_TRUE( sync.tryGetStateHash( 1, hash ) );
    SW_EXPECT_EQUAL( hash, static_cast<uint64>( 0x1111u ) );
    SW_REQUIRE_TRUE( sync.tryGetStateHash( 2, hash ) );
    SW_EXPECT_EQUAL( hash, static_cast<uint64>( 0x2222u ) );
    SW_EXPECT_FALSE( sync.tryGetStateHash( 3, hash ) );
}

SW_TEST_FILE_END()
