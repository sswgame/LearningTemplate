#include "pch.h"

#include "Core/Container/PagedArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Task/TaskSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestTypeTable.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"

SW_TEST_FILE_BEGIN( TestReplicationParallel )

// 권위 서버의 연결별 스냅샷을 작업 스레드에 나눠도 결과가 같은가 — 결정적인 루프백 망에서 한 스레드 · 여러 스레드로 같은 판을 돌려
// 클라이언트가 받은 바이트를 비교한다(연결마다 독립이라 보낸 내용이 바이트까지 같아야 한다).

using namespace sw;

namespace
{
    struct ReplicationParallelTestInternal
    {
        static constexpr int32 kClientCount = 24;

        static uint64 mixBytes( uint64 hash, vector_reference<const uint8> bytes )
        {
            return Hasher{ hash }.add( bytes.data(), bytes.size() ).add( static_cast<uint8>( 0xFFu ) ).finish();
        }

        /** @brief 연결마다 다른 관련 · 우선도 — 나눠 돌 때 섞이면 드러나게. 상태를 바꾸지 않는다(여러 스레드가 동시에 부른다). */
        class StripedPolicy final : public IReplicationPolicy
        {
        public:
            bool evaluateNetObject( int32 connectionID, const NetObjectState& netObject, float32& outPriority ) const override
            {
                if ( ( netObject._netObjectID + static_cast<uint32>( connectionID ) ) % 3 == 0 )
                    return false;
                outPriority = static_cast<float32>( ( netObject._netObjectID * 7u + static_cast<uint32>( connectionID ) * 13u ) % 31u );
                return true;
            }
        };


        /** @brief 권위 서버 판 — 클라이언트마다 받은 메시지 바이트의 해시입니다. */
        static vector<uint64> runReplication( TaskSubsystem* pTaskManager )
        {
            NetEndpointDesc settings;
            settings._sendInterval = Duration::fromSeconds( 1 ) / 60;
            test::LoopbackCluster cluster( 21u );
            cluster.connectFixedSaltClients( settings, kClientCount );

            StripedPolicy         policy;
            ReplicationServer     server;
            ReplicationServerDesc serverSettings;
            serverSettings._snapshotBudgetBytes = 400; // 예산이 모자라 우선도 순서가 결과를 바꾼다
            SW_EXPECT_TRUE( server.initialize( &cluster.getServer(), serverSettings, &policy ) );
            server.setTaskManager( pTaskManager, 1 );
            NetClock                                          worldClock;
            PagedArray<ReplicationClient, PagedArraySequence> listReplication; // 메시지 처리기(NetTableHandler)라 주소가 걸린다 — 옮기지 않는다
            for ( int32 index = 0; index < cluster.getClientCount(); ++index )
            {
                listReplication.emplace_back( test::kReplicationTestTypes );
                SW_EXPECT_TRUE( listReplication.back().initialize( &cluster.getClient( index ), worldClock, ReplicationClientDesc{} ) );
            }

            vector<uint64> listHash( kClientCount, Hash::kSeed64 );
            SecretBuffer   buffer;
            for ( uint32 tick = 0; tick < 60; ++tick )
            {
                server.beginTick( tick );
                for ( uint32 netObjectID = 0; netObjectID < 120; ++netObjectID )
                {
                    BitWriter writer;
                    writer.writeVarUint( ( netObjectID * 31u + tick * ( netObjectID % 5u ) ) % 1000u );
                    server.setNetObject( netObjectID, test::kArrIndexedTestType[netObjectID % 4u], writer.getBytes() );
                }
                server.endTick();
                server.sendSnapshots();
                cluster.step( 1.0 / 60.0 );
                int32          connectionID = -1;
                NetChannelType channel      = NetChannelType::Unreliable;
                test::NetInboundReader serverReader{ cluster.getServer() };
                while ( serverReader.tryReadMessage( connectionID, channel, buffer ) )
                {
                    (void)test::NetTestUtil::dispatchTo( server, connectionID, buffer ); // 클라이언트의 확인 — 판의 결과는 해시가 본다
                }
                for ( int32 index = 0; index < kClientCount; ++index )
                {
                    test::NetInboundReader clientReader{ cluster.getClient( index ) };
                    while ( clientReader.tryReadMessage( connectionID, channel, buffer ) )
                    {
                        listHash[static_cast<size_t>( index )] = mixBytes( listHash[static_cast<size_t>( index )], buffer );
                        (void)test::NetTestUtil::dispatchTo( listReplication[static_cast<size_t>( index )], 0, buffer ); // 받은 스냅샷 — 판의 결과는 해시가 본다
                    }
                    listReplication[static_cast<size_t>( index )].onPollFinished();
                }
            }
            for ( int32 index = 0; index < kClientCount; ++index )
            {
                if ( test::ReplicationTestAccess::hasSnapshot( listReplication[static_cast<size_t>( index )] ) == false )
                    listHash[static_cast<size_t>( index )] = 0; // 받은 것이 없으면 판이 틀렸다
            }
            return listHash;
        }
    };
} // namespace

SW_TEST_CASE( ReplicationParallelTest, ReplicationServerSendsTheSameSnapshotsOnWorkerThreads )
{
    // 키트는 엔진 서비스 표(EngineSubsystems.h)를 include 하지 못한다 — 이 케이스만 쓰는 작업 스레드 셋을 둔다.
    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 3 ) );
    const vector<uint64> listSerial   = ReplicationParallelTestInternal::runReplication( nullptr );
    const vector<uint64> listParallel = ReplicationParallelTestInternal::runReplication( &taskManager );
    taskManager.shutdown();
    SW_REQUIRE_EQUAL( listSerial.size(), listParallel.size() );
    for ( size_t index = 0; index < listSerial.size(); ++index )
    {
        SW_EXPECT_TRUE( listSerial[index] != 0 );
        SW_EXPECT_TRUE( listSerial[index] == listParallel[index] );
    }
}

SW_TEST_FILE_END()
