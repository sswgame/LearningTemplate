/**
 * @file LoopbackCluster.h
 * @brief 네트워크 테스트의 엔드포인트 묶음 — 루프백 망 하나 위에서 엔드포인트마다 흉내(`NetEmulationTransport`)를 씌운 `NetEndpoint` 여럿을 손 시각이나 네트워크 스레드로 돌립니다.
 * @details Core 의 연결 · 라우터 · 스레드 단위 테스트가 함께 쓴다. 루프백 망은 프로세스 안 메모리라 포트가 실제 소켓과 부딪치지 않는다(고정 포트를 써도 된다).
 *          씬 · 오브젝트 · 라우터까지 세우는 판은 GameFramework 의 `NetSimulationHarness` 를 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Connection/NetEndpointThread.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Unit/Foundation/Network/NetInboundReader.h"

namespace sw::test
{
    /**
     * @class LoopbackCluster
     * @brief 엔드포인트 0 이 서버, 1 부터가 클라이언트입니다(`addEndpoint` 순서). 회선 조건은 모든 엔드포인트의 보내는 쪽 흉내에 한 번에 겁니다(`setConditions`).
     * @details - 손 시각(`step` · `run`): 시각을 넘기고 흉내를 모두 먼저 `update` 한 뒤(이 시각까지 닿을 패킷이 망에 실려 배달된다) 엔드포인트를 더한 순서로
     *            `update` 한다. 흉내는 보내는 쪽 줄이라 엔드포인트만 차례로 돌리면 뒤에 도는 쪽이 보낸 것이 한 프레임 늦는다 — 여기서는 지연 L 이 방향 ·
     *            순서와 상관없이 "보낸 시각 + L 이 지난 첫 `step`" 이다. 한 스레드라 같은 씨앗이면 같은 손실이다.
     *          - 스레드(`startThreads`): 엔드포인트마다 `NetEndpointThread` 가 돈다. 도는 동안 `step` · `addEndpoint` 는 부르지 않는다(단언). 소멸자가 멈춘다.
     *          - 흉내가 꺼져 있으면(기본) 패킷은 그대로 루프백에 넘어간다 — 맨 루프백과 같다.
     *          - 키트 테스트(락스텝 · 복제 병렬)도 쓰므로 Engine.dll 에서 내보낸다(`SW_API`).
     */
    class SW_API LoopbackCluster
    {
    public:
        /** @param seed 흉내 씨앗 — 엔드포인트 n 의 흉내는 @p seed + n 입니다. */
        explicit LoopbackCluster( uint32 seed = 1u );
        ~LoopbackCluster();

        LoopbackCluster( const LoopbackCluster& )            = delete;
        LoopbackCluster& operator=( const LoopbackCluster& ) = delete;

        /**
         * @brief 루프백 엔드포인트(`127.0.0.1:port`) · 흉내 · `NetEndpoint` 를 하나 더합니다. 번호(더한 순서)이고, 포트가 겹치거나 `NetEndpoint::initialize` 가 거절하면 비어 있습니다.
         * @details @p settings 는 테스트가 그대로 준다 — Core 는 Engine 설정(엔진 설정 `_netSendThrottle`)을 읽을 수 없어 `_sendThrottle` 을 비우면 고정 버킷이다.
         */
        [[nodiscard]] optional<int32> addEndpoint( uint16 port, const NetEndpointDesc& settings );
        /**
         * @brief 엔드포인트 0 이 listen 하고 나머지가 0 에 connect 한 뒤 @p stepCount 번 `step` 합니다.
         * @return listen · connect 를 모두 시작했고 클라이언트가 모두 연결됐으면 true 입니다.
         */
        [[nodiscard]] bool connectClients( int32 stepCount, float64 deltaTime = 1.0 / 60.0 );
        /** @brief 빈 클러스터에 기본 설정의 서버(@p serverPort)와 클라이언트(@p clientPort) 하나를 더하고 30 걸음 안에 잇습니다. 이었으면 true 입니다. */
        [[nodiscard]] bool connectSingleClient( uint16 serverPort, uint16 clientPort )
        {
            const NetEndpointDesc settings;
            (void)addEndpoint( serverPort, settings ); // 빈 클러스터라 포트가 겹치지 않는다
            (void)addEndpoint( clientPort, settings );
            return connectClients( 30 );
        }
        /**
         * @brief 빈 클러스터에 서버(포트 4000) + 클라이언트 @p clientCount(5000 부터)를 세우고 30 걸음 돌려 이은 뒤 월드에 넣습니다.
         * @details 소금을 고정해(서버 99, 클라이언트 1000 + n) 핸드셰이크 값까지 같게 한다 — 같은 판을 두 번 돌려 바이트를 견주는 병렬 복제 테스트가 쓴다.
         *          연결 실패는 판의 해시가 달라 드러나므로 여기서 단언하지 않는다.
         */
        void connectFixedSaltClients( const NetEndpointDesc& settings, int32 clientCount )
        {
            NetEndpointDesc fixed = settings;
            fixed._saltSeed       = 99;
            fixed._maxConnections = clientCount + 8;
            (void)addEndpoint( 4000, fixed );
            for ( int32 index = 0; index < clientCount; ++index )
            {
                fixed._saltSeed = 1000u + static_cast<uint64>( index );
                (void)addEndpoint( static_cast<uint16>( 5000 + index ), fixed );
            }
            (void)connectClients( 30 );
            enterWorld();
        }
        /** @brief 서버가 본 연결이 하나뿐이면 그 번호, 아니면 -1 입니다(클라이언트 하나를 이은 판). */
        int32 findSingleServerConnection()
        {
            vector<int32> listConnection;
            getServer().collectConnected( listConnection );
            return listConnection.size() == 1 ? listConnection.front() : -1;
        }
        /**
         * @brief @p stepCount 번 `step` 하며, 걸음마다 서버가 받은 메시지를 @p onServer( connectionID, buffer, channel ) 에, 클라이언트 0 이 받은 메시지를
         *        @p onClient( buffer, channel ) 에 넘깁니다. 받은 쪽의 답(확인 · 결과)이 다음 걸음에 실려 왕복이 닿는다.
         */
        template <typename TOnServer, typename TOnClient>
        void deliver( TOnServer&& onServer, TOnClient&& onClient, int32 stepCount )
        {
            SecretBuffer     buffer;
            int32            connectionID = -1;
            NetChannelType   channel      = NetChannelType::Unreliable;
            NetInboundReader serverReader{ getServer() };
            NetInboundReader clientReader{ getClient( 0 ) };
            for ( int32 step = 0; step < stepCount; ++step )
            {
                this->step();
                while ( serverReader.tryReadMessage( connectionID, channel, buffer ) )
                {
                    onServer( connectionID, buffer, channel );
                }
                while ( clientReader.tryReadMessage( connectionID, channel, buffer ) )
                {
                    onClient( buffer, channel );
                }
            }
        }
        /** @brief 라우터 없는 테스트에서 붙은 클라이언트를 모두 서버의 월드(세대 1)에 넣습니다 — 월드 범위 메시지는 같은 월드의 연결에만 나간다. */
        void enterWorld();
        /** @brief 엔드포인트마다 네트워크 스레드를 띄웁니다. 하나라도 못 띄우면 false 입니다. */
        [[nodiscard]] bool startThreads();
        /** @brief 스레드를 모두 멈춥니다(여러 번 불러도 된다). 그 뒤 `step` 을 다시 쓸 수 있다. */
        void stopThreads();

        /** @brief 시각을 @p deltaTime 넘깁니다 — 흉내 모두 → 엔드포인트 모두(더한 순서). */
        void step( float64 deltaTime = 1.0 / 60.0 );
        /** @brief @p seconds 동안 @p deltaTime 마다 `step` 합니다. */
        void run( float64 seconds, float64 deltaTime = 1.0 / 60.0 );

        /** @brief 모든 엔드포인트의 보내는 쪽 기본 조건입니다 — 왕복이 같은 조건이다. 다음 보내기부터. */
        void setConditions( const NetEmulationConditions& conditions );

        NetEndpoint& getEndpoint( int32 endpointIndex );
        NetEndpoint& getServer() { return getEndpoint( 0 ); }
        /** @brief 클라이언트 @p clientIndex(0 부터)는 엔드포인트 @p clientIndex + 1 입니다. */
        NetEndpoint&       getClient( int32 clientIndex ) { return getEndpoint( clientIndex + 1 ); }
        NetEndpointThread& getThread( int32 endpointIndex );
        int32              getEndpointCount() const { return static_cast<int32>( _listEndpoint.size() ); }
        int32              getClientCount() const { return _listEndpoint.empty() ? 0 : getEndpointCount() - 1; }
        /** @brief 클라이언트가 모두 서버(연결 0)에 연결됐으면 true 입니다. */
        bool isEveryLoopbackClientConnected() const;

    private:
        LoopbackNetwork                                       _network;
        PagedArray<NetEmulationTransport, PagedArraySequence> _listEmulation; ///< 엔드포인트마다. 주소가 움직이지 않는다(엔드포인트가 들고 있다)
        PagedArray<NetEndpoint, PagedArraySequence>           _listEndpoint;  ///< NetEndpoint 는 옮길 수 없다(잠금을 품는다)
        PagedArray<NetEndpointThread, PagedArraySequence>     _listThread;    ///< `startThreads` 뒤에만. 엔드포인트와 같은 번호
        MonotonicNanoseconds                                  _time;
        uint32                                                _seed;
    };
} // namespace sw::test
