/**
 * @file NetEndpointThread.h
 * @brief `NetEndpoint` 를 게임 프레임과 따로 도는 전용 네트워크 스레드입니다 — 소켓을 기다렸다가(`poll`) 받기 · 확인 · 재전송 · 유지 · 타임아웃을 돌립니다.
 *        고정 주기로 돌지 않는다: 받을 것이 오거나, 다음 기한(재전송 · 타임아웃 · 유지 — `NetEndpoint::getNextUpdateTime`)이 되거나, 다른 스레드가 보낼 것을
 *        넣어 깨울 때(`INetTransport::wake`)까지만 잔다. ENet `enet_host_service` 의 제한 시간 · GameNetworkingSockets 의 다음 생각 시각과 같은 자리다.
 * @details 게임 스레드가 멈춰도(로딩 · 긴 프레임 · 중단점) 연결이 끊기지 않고, 받은 패킷의 확인이 프레임 간격만큼 늦지 않습니다(RTT 가 프레임
 *          길이를 포함하지 않는다). 게임은 아무 스레드에서나 `NetEndpoint::sendMessage` · `receiveMessage` · `pollEvents` 를 부릅니다 — `NetEndpoint`
 *          가 잠금으로 지킨다. 스레드가 도는 동안에는 `NetEndpoint::update` 를 직접 부르지 않습니다.
 *
 *          작업 스레드 풀(`TaskSubsystem`)에 맡기지 않는 까닭: 소켓을 기다리며 잠드는 일이라 풀의 워커 하나를 붙잡게 된다. 로그 · 파일 감시와 같은
 *          "기다리는 일은 전용 스레드" 규칙입니다.
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include <thread>

namespace sw
{
    class NetEndpoint;

    /** @brief 네트워크 스레드 설정입니다. 시간은 초입니다. */
    struct NetEndpointThreadConfig
    {
        /**
         * @brief 한 번에 자는 가장 긴 시간입니다 — 기한이 없을 때(연결 없는 서버)와 깨울 수단이 없는 전송(`INetTransport::wake` 가 기본)의 상한.
         *        보통은 다음 기한이나 받을 것 · 깨움이 먼저 온다. 디버거 대기의 멈춤 판정(`update` 사이 0.5 초)보다 짧게 둔다.
         */
        float32 _maxWaitSeconds{ 0.1f };
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetEndpointThread
     * @brief `start` 로 스레드를 띄우고 `stop`(또는 소멸)으로 합류합니다. 엔드포인트 · 전송은 스레드보다 오래 살아야 합니다.
     * @code
     *     if ( host.initialize( &transport, settings ) == false ) return false;
     *     (void)host.listen();
     *     (void)netThread.start( &host );
     *     // 게임 스레드: host.sendMessage( … ) · router.poll( host ) — update 는 부르지 않는다
     *     netThread.stop();
     *     host.disconnectAll();
     * @endcode
     */
    class SW_API NetEndpointThread
    {
    public:
        NetEndpointThread();
        ~NetEndpointThread();

        NetEndpointThread( const NetEndpointThread& )            = delete;
        NetEndpointThread& operator=( const NetEndpointThread& ) = delete;

        /** @brief 스레드를 띄웁니다. 이미 돌고 있거나 @p pHost 가 없으면 false 입니다. */
        [[nodiscard]] bool start( NetEndpoint* pHost, const NetEndpointThreadConfig& settings = NetEndpointThreadConfig{} );
        /** @brief 멈추고 합류합니다 — 자는 스레드를 깨운다(깨울 수단이 없는 전송이면 최대 `_maxWaitSeconds` 남짓). 돌고 있지 않으면 아무것도 하지 않는다. */
        void stop();

        bool isRunning() const { return _bRunning.load( std::memory_order_acquire ); }
        /** @brief 스레드가 `update` 를 돈 수입니다(진단 · 테스트). */
        uint64 getUpdateCount() const { return _updateCount.load( std::memory_order_relaxed ); }
        /** @brief 스레드가 `update` 에 넘기는 시각(초, 단조 증가 — 프로세스 안에서 공통)입니다. */
        static float64 getTime();

    private:
        /** @brief 스레드 본문입니다. @p stopToken 이 정지를 받을 때까지 엔드포인트를 갱신합니다. */
        void run( const StopToken& stopToken );

    private:
        sw::thread              _thread;
        NetEndpoint*            _pHost;
        NetEndpointThreadConfig _settings;
        atomic<uint64>          _updateCount;
        atomic<bool>            _bRunning;
    };
} // namespace sw
