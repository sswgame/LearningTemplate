/**
 * @file ReplicationTestFixture.h
 * @brief 복제 서버 하나와 클라이언트 하나를 루프백으로 이은 테스트 판입니다(Tests 폴더라 배포에 없다).
 * @details 월드에 넣은 클라이언트 하나, 기본 설정의 서버 · 클라이언트, 테스트 형식 표(`kReplicationTestTypes`)를 쓴다. 정책 · 설정이 다른 판은 생성자에서 서버를 다시 `initialize` 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/Message/INetMessageHandlerTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestTypeTable.h"

namespace sw::test
{
    /** @brief 서버 · 클라이언트의 `PROPERTY( NoSave )` 칸을 읽는 도우미입니다. */
    struct ReplicationTestAccess
    {
        static constexpr const utf8* kWorldField    = "_world";        ///< `ReplicationServer` 의 칸
        static constexpr const utf8* kSnapshotField = "_listSnapshot"; ///< `ReplicationClient` 의 칸

        /** @brief 서버가 이번 틱에 모은 월드 스냅샷입니다. */
        static const NetSnapshot& readWorld( const ReplicationServer& server ) { return ReflectedFieldRead::readReference<NetSnapshot>( server, kWorldField ); }

        /** @brief 클라이언트가 스냅샷을 하나라도 받았으면 true 입니다. */
        static bool hasSnapshot( const ReplicationClient& client ) { return ReflectedFieldRead::readReference<KeyedRingBuffer<NetSnapshot>>( client, kSnapshotField ).hasNewest(); }
    };

    struct ReplicationTestFixture
    {
        LoopbackCluster   _cluster;
        ReplicationServer _server;
        NetClock          _worldClock;
        ReplicationClient _client{ kReplicationTestTypes };
        int32             _connectionID{ -1 }; ///< 서버가 본 클라이언트의 연결 번호

        /** @param seed 흉내 씨앗 @param serverPort · clientPort 루프백 포트(케이스 파일마다 달라 로그에서 판을 가른다) */
        ReplicationTestFixture( uint32 seed, uint16 serverPort, uint16 clientPort )
            : _cluster{ seed }
        {
            SW_EXPECT_TRUE( _cluster.connectSingleClient( serverPort, clientPort ) );
            _cluster.enterWorld();
            SW_EXPECT_TRUE( _server.initialize( &_cluster.getServer(), ReplicationServerDesc{} ) );
            SW_EXPECT_TRUE( _client.initialize( &_cluster.getClient( 0 ), _worldClock, ReplicationClientDesc{} ) );
            _connectionID = _cluster.findSingleServerConnection();
            SW_EXPECT_TRUE( _connectionID >= 0 );
        }

        /** @brief 망을 @p stepCount 걸음 돌리고 받은 메시지를 양쪽에 넘깁니다. 클라이언트는 받은 스냅샷마다 곧 확인을 보낸다. */
        void poll( int32 stepCount = 1 )
        {
            _cluster.deliver( [this]( int32 connectionID, const SecretBuffer& buffer, NetChannelType )
            { (void)sw::INetMessageHandlerTestAccess::handleMessage( _server, connectionID, buffer ); }, [this]( const SecretBuffer& buffer, NetChannelType )
            { (void)sw::INetMessageHandlerTestAccess::handleMessage( _client, 0, buffer ); }, stepCount );
        }

        /** @brief 보낸 것이 상대에게 닿고 확인이 돌아올 만큼(8 걸음) 망을 돌립니다. */
        void pollUntilDelivered() { poll( 8 ); }
    };
} // namespace sw::test
