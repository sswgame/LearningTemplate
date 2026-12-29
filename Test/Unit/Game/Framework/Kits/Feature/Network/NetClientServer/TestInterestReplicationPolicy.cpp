#include "pch.h"

#include "Core/Container/PagedArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/InterestReplicationPolicy.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestTypeTable.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"
#include "Engine/Base/WorldOrigin.h"

SW_TEST_FILE_BEGIN( TestInterestReplicationPolicy )

// 관심 영역 정책이 관찰자의 보이는 목록만 돌아도(collectRelevantNetObjects 재정의) 모든 복제 객체에 묻는 기본 구현과 같은 스냅샷을 내는가 —
// 같은 판을 두 정책으로 돌려 클라이언트가 받은 바이트를 비교한다(네트 바이트가 같아야 한다).

using namespace sw;

namespace
{
    struct InterestReplicationPolicyTestInternal
    {
        static constexpr int32  kClientCount    = 6;
        static constexpr uint32 kNetObjectCount = 90;
        static constexpr uint32 kPositioned     = 70; ///< 이 번호 아래만 자리를 알린다 — 위는 판 상태처럼 모두에게 간다
        static constexpr uint32 kTickCount      = 50;

        /**
         * @brief 기본 구현(모든 복제 객체에 `evaluateNetObject`)으로 답하는 정책입니다. 판단은 감싼 관심 영역 정책에 그대로 묻는다 — 비교의 기준이다.
         * @details `collectRelevantNetObjects` 를 재정의하지 않으므로 `IReplicationPolicy` 의 길(복제 객체 × 연결)로 돈다.
         */
        class AllNetObjectReference final : public IReplicationPolicy
        {
        public:
            explicit AllNetObjectReference( InterestReplicationPolicy& policy )
                : _policy{ policy }
            {
            }
            void    collectWokenNetObjects( vector<uint32>& outListNetObjectID ) override { _policy.collectWokenNetObjects( outListNetObjectID ); } // 휴면 깨움은 같은 판단을 따른다
            bool evaluateNetObject( int32 connectionID, const NetObjectState& netObject, float32& outPriority ) const override
            {
                return _policy.evaluateNetObject( connectionID, netObject, outPriority );
            }

        private:
            InterestReplicationPolicy& _policy;
        };

        static uint64 mixBytes( uint64 hash, vector_reference<const uint8> bytes )
        {
            return Hasher{ hash }.add( bytes.data(), bytes.size() ).add( static_cast<uint8>( 0xFFu ) ).finish();
        }

        /** @brief 복제 객체 @p netObjectID 의 틱 @p tick 자리입니다 — 줄 위를 오가며 관찰자 반경을 드나든다. */
        static float3 makePosition( uint32 netObjectID, uint32 tick )
        {
            const float32 phase = static_cast<float32>( ( netObjectID * 13u + tick * ( 1u + netObjectID % 3u ) ) % 200u );
            return float3{ phase - 100.0f, 0.0f, static_cast<float32>( netObjectID % 7u ) * 4.0f };
        }

        /**
         * @brief 서버 + 클라이언트 kClientCount 를 세우고 판을 돌려 클라이언트마다 받은 바이트의 해시를 돌려줍니다.
         * @param bReference true 면 서버가 기본 구현 정책(`AllNetObjectReference`)으로, false 면 관심 영역 정책을 그대로 쓴다. 정책 상태는 두 판이 같다.
         */
        static vector<uint64> runReplication( bool bReference )
        {
            NetEndpointDesc settings;
            settings._sendInterval = Duration::fromSeconds( 1 ) / 60;
            settings._saltSeed     = 77;
            test::LoopbackCluster cluster( 31u );
            (void)cluster.addEndpoint( 4300, settings ); // 빈 클러스터라 포트가 겹치지 않는다
            for ( int32 index = 0; index < kClientCount; ++index )
            {
                settings._saltSeed = 2000u + static_cast<uint64>( index );
                (void)cluster.addEndpoint( static_cast<uint16>( 4400 + index ), settings );
            }
            (void)cluster.connectClients( 30 ); // 연결 실패는 해시가 0 이 되어 드러난다
            cluster.enterWorld();

            InterestReplicationPolicy interest;
            SW_EXPECT_TRUE( interest.initialize( 16.0f, 40.0f, 48.0f ) );
            AllNetObjectReference reference( interest );
            ReplicationServer     server;
            ReplicationServerDesc serverSettings;
            serverSettings._snapshotBudgetBytes = 300; // 예산이 모자라 우선도가 결과를 바꾼다
            IReplicationPolicy* pPolicy         = bReference ? static_cast<IReplicationPolicy*>( &reference ) : static_cast<IReplicationPolicy*>( &interest );
            SW_EXPECT_TRUE( server.initialize( &cluster.getServer(), serverSettings, pPolicy ) );
            NetClock                                          worldClock;
            PagedArray<ReplicationClient, PagedArraySequence> listReplication; // 메시지 처리기(NetTableHandler)라 주소가 걸린다 — 옮기지 않는다
            for ( int32 index = 0; index < cluster.getClientCount(); ++index )
            {
                listReplication.emplace_back( test::kReplicationTestTypes );
                SW_EXPECT_TRUE( listReplication.back().initialize( &cluster.getClient( index ), worldClock, ReplicationClientDesc{} ) );
            }
            vector<int32> listConnection;
            cluster.getServer().collectConnected( listConnection );

            vector<uint64> listHash( kClientCount, Hash::kSeed64 );
            SecretBuffer   buffer;
            for ( uint32 tick = 0; tick < kTickCount; ++tick )
            {
                server.beginTick( tick );
                for ( uint32 netObjectID = 0; netObjectID < kNetObjectCount; ++netObjectID )
                {
                    BitWriter writer;
                    writer.writeVarUint( ( netObjectID * 31u + tick * ( netObjectID % 5u ) ) % 1000u );
                    server.setNetObject( netObjectID, test::kArrIndexedTestType[netObjectID % 4u], writer.getBytes() );
                    // 자리를 알린 복제 객체 몇은 중간에 자리를 지운다 — 보이는 목록에 남은 채 자리 없는 복제 객체가 되는 길까지 같아야 한다.
                    const bool bDropped = netObjectID % 11u == 0u && tick >= 20u;
                    if ( netObjectID < kPositioned && bDropped == false )
                        interest.setNetObjectPosition( netObjectID, AbsolutePosition{ makePosition( netObjectID, tick ) } );
                    else if ( netObjectID < kPositioned && tick == 20u )
                        interest.removeNetObject( netObjectID );
                }
                // 관찰자는 연결마다 다른 자리 — 하나(마지막 연결)는 관찰자를 두지 않는다(자리 없는 복제 객체만 간다).
                for ( size_t index = 0; index + 1 < listConnection.size(); ++index )
                {
                    interest.setObserver( listConnection[index], AbsolutePosition{
                                                                     float3{ static_cast<float32>( index ) * 30.0f - 75.0f + static_cast<float32>( tick ), 0.0f, 8.0f }
                    } );
                }
                server.endTick();
                interest.updateRelevancy();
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

SW_TEST_CASE( InterestReplicationPolicyTest, VisibleListWalkSendsTheSameSnapshotBytes )
{
    const vector<uint64> listReference = InterestReplicationPolicyTestInternal::runReplication( true );
    const vector<uint64> listVisible   = InterestReplicationPolicyTestInternal::runReplication( false );
    SW_REQUIRE_EQUAL( listReference.size(), listVisible.size() );
    for ( size_t index = 0; index < listReference.size(); ++index )
    {
        SW_EXPECT_TRUE( listReference[index] != 0 );
        SW_EXPECT_TRUE( listReference[index] == listVisible[index] );
    }
}

SW_TEST_CASE( InterestReplicationPolicyTest, CollectMatchesEvaluateForEveryNetObject )
{
    // 같은 입력에서 재정의한 모으기와 기본 구현(모든 복제 객체에 evaluateNetObject)이 차례 · 우선도까지 같다.
    InterestReplicationPolicy policy;
    SW_REQUIRE_TRUE( policy.initialize( 16.0f, 40.0f, 48.0f ) );
    vector<NetObjectState> listWorld;
    for ( uint32 netObjectID = 0; netObjectID < 60; ++netObjectID )
    {
        const NetObjectState& netObject = listWorld.emplace_back( NetObjectState{ {}, netObjectID * 2u + 1u, test::kArrIndexedTestType[0] } ); // 이빠진 id
        if ( netObjectID < 45 )
            policy.setNetObjectPosition( netObject._netObjectID, AbsolutePosition{ InterestReplicationPolicyTestInternal::makePosition( netObjectID, 3u ) } );
    }
    policy.setObserver( 0, AbsolutePosition{
                               float3{ -20.0f, 0.0f, 0.0f }
    } );
    policy.setObserver( 2, AbsolutePosition{
                               float3{ 60.0f, 0.0f, 10.0f }
    } );
    policy.updateRelevancy();
    policy.removeNetObject( listWorld[4]._netObjectID ); // 보이는 목록에 남은 채 자리를 지운 복제 객체
    policy.prepareSnapshots( listWorld );
    vector<uint32> listAllIndex;
    vector<uint32> listOddIndex; // 휴면으로 후보가 줄어든 틱 — 후보 밖은 묻지도 넣지도 않는다
    for ( uint32 worldIndex = 0; worldIndex < static_cast<uint32>( listWorld.size() ); ++worldIndex )
    {
        listAllIndex.push_back( worldIndex );
        if ( worldIndex % 2u == 1u )
            listOddIndex.push_back( worldIndex );
    }
    vector<NetRelevantObject> listVisible;
    vector<NetRelevantObject> listAll;
    for ( const vector<uint32>* pCandidate : { &listAllIndex, &listOddIndex } )
    {
        for ( int32 connectionID = 0; connectionID < 4; ++connectionID ) // 1 · 3 은 관찰자가 없다
        {
            policy.collectRelevantNetObjects( connectionID, listWorld, *pCandidate, listVisible );
            policy.IReplicationPolicy::collectRelevantNetObjects( connectionID, listWorld, *pCandidate, listAll );
            SW_REQUIRE_EQUAL( listAll.size(), listVisible.size() );
            for ( size_t index = 0; index < listAll.size(); ++index )
            {
                SW_EXPECT_EQUAL( listAll[index]._worldIndex, listVisible[index]._worldIndex );
                SW_EXPECT_TRUE( listAll[index]._priority == listVisible[index]._priority );
            }
        }
    }
}

SW_TEST_FILE_END()
