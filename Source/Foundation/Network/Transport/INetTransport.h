/**
 * @file INetTransport.h
 * @brief 전송 — 데이터그램을 주소로 보내고 받는 인터페이스와, 한 프로세스 안의 루프백 망(보낸 순서대로 배달만 합니다)입니다.
 * @details 실제 UDP 는 `UDPNetTransport`. 루프백은 테스트와 "한 프로세스 안의 서버 + 클라이언트"(리슨 서버 · 리플레이 · 봇)에 씁니다.
 *          회선 나쁨(지연 · 흔들림 · 손실 · 중복 · 깨짐 · 순서 뒤바뀜 · 대역폭)은 엔드포인트에 씌우는 `NetEmulationTransport` 하나가 맡습니다 — UDP 에 씌우는 것과 같은 길입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Time/TimePointFwd.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    /** @brief 받은 데이터그램 하나입니다. 일괄 받기(`receiveBatch`)가 채우며 버퍼는 부른 쪽이 다시 쓴다(할당을 되풀이하지 않는다). 루프백 엔드포인트의 받은 편지함 칸도 이 형식이다. */
    struct NetReceivedDatagram
    {
        SecretBuffer _buffer{}; ///< 로그인 토큰 · 비밀번호가 실린 프레임이 지나간다 — 다시 쓸 때 · 사라질 때 받은 바이트를 지운다
        NetAddress   _from{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class INetTransport
     * @brief 데이터그램 한 개를 보내고 받습니다. 받기는 막히지 않습니다(없으면 바로 false) — 기다리려면 `waitForReceive`.
     * @details 스레드 약속: `send` 는 아무 스레드에서나 동시에 불러도 되고, `receive` · `waitForReceive` · `update` 는 한 번에 한 스레드
     *          (그 엔드포인트를 `update` 하는 스레드)가 부릅니다 — `NetEndpoint` 는 잠금을 풀고 보내고 받는다. 구현은 이 약속을 지켜야 한다.
     */
    class SW_API INetTransport
    {
    public:
        INetTransport()
            : _wakeWord{ 0 }
        {
        }
        virtual ~INetTransport() = default;

        // 복사는 깨움 워드를 옮기지 않는다 — 누가 자고 있는지는 그 객체의 일이다.
        INetTransport( const INetTransport& /*other*/ )
            : _wakeWord{ 0 }
        {
        }
        INetTransport& operator=( const INetTransport& /*other*/ ) { return *this; }

        [[nodiscard]] virtual bool send( const NetAddress& to, const uint8* pData, int32 size ) = 0;
        /**
         * @brief 받은 데이터그램 하나를 부른 쪽 버퍼 @p outBuffer 에 채웁니다. 없으면 false 입니다.
         * @details 언리얼 `FSocket::RecvFrom` 처럼 부른 쪽이 버퍼를 빌려주고 다시 쓴다. Godot `PacketPeer::get_packet` 처럼 전송이 안쪽 버퍼를 빌려주면 전송마다 지우기를 따로 짜야 한다.
         *          버퍼 형식이 `SecretBuffer` 라 다시 채울 때 · 사라질 때 앞 데이터그램의 바이트를 쓴 만큼만 지운다(구현이 잊을 수 없다).
         */
        [[nodiscard]] virtual bool receive( NetAddress& outFrom, SecretBuffer& outBuffer ) = 0;
        /**
         * @brief @p count 개를 보내고 보낸 개수를 반환합니다(실패는 손실과 같다 — 재전송이 맡는다). 기본은 `send` 를 하나씩 부른다.
         * @details 시스템 호출이 지배적인 UDP 소켓이 한 번에 보내도록(리눅스 `sendmmsg`) 있는 자리다. 같은 스레드 약속을 지킨다.
         */
        virtual int32 sendBatch( const NetDatagramView* pViews, int32 count );
        /**
         * @brief 받은 데이터그램을 @p pOut 의 앞에서부터 최대 @p maxCount 개 채우고 채운 개수를 반환합니다(없으면 0). 기본은 `receive` 를 하나씩 부른다.
         * @details 리눅스 UDP 는 `recvmmsg` 로 한 번에 받는다. 채운 버퍼의 크기가 데이터그램의 크기다.
         */
        virtual int32      receiveBatch( NetReceivedDatagram* pOut, int32 maxCount );
        virtual NetAddress getLocalAddress() const = 0;
        /** @brief 시간이 흐릅니다 — 루프백은 날아가는 패킷을 배달하고, 흉내는 때가 된 패킷을 안쪽 전송에 넘긴다. UDP 는 하는 일이 없다. */
        virtual void update( MonotonicNanoseconds now );
        /**
         * @brief 받을 것이 생기거나 @p timeout 이 지나거나 `wake` 가 불릴 때까지 잠듭니다. 받을 것이 있으면 true 입니다(전용 네트워크 스레드가 바쁘게 돌지 않게).
         * @details 기본은 받을 것을 알릴 수단이 없는 전송의 대기다 — 기본 `wake` 가 올리는 워드에서 제한 시간까지 잠들고 늘 false 다.
         */
        virtual bool waitForReceive( Duration timeout );
        /**
         * @brief `waitForReceive` 에서 자는 스레드를 깨웁니다. 아무 스레드에서나 부른다 — 다른 스레드가 보낼 것을 넣었을 때(GameNetworkingSockets `WakeSteamDatagramThread`).
         * @details 잠들기 전에 불려도 다음 `waitForReceive` 가 바로 돌아온다(깨움을 잃지 않는다). 기본은 기본 `waitForReceive` 의 워드를 올리고 깨운다.
         *          제 대기 수단(소켓 · 조건 변수)이 있는 전송은 둘을 함께 재정의하고, 그 수단이 없는 상태(닫힌 소켓 · 안쪽 전송 없음)에서는 기본으로 넘긴다.
         */
        virtual void wake();
        /**
         * @brief 엔드포인트가 @p remote 의 접속을 받았습니다(수락 · 경로 옮김). 연결이 있는 전송(스트림)은 이때 핸드셰이크 기한을 풉니다(`IStreamTransport::markHandshakeComplete`).
         * @details 엔드포인트 `update` 스레드가 잠금 밖에서 부른다. 기본은 아무것도 하지 않는다. UDP 에는 쥐고 있을 연결이 없다. 감싸는 전송은 안쪽에 넘긴다.
         */
        virtual void markHandshakeComplete( const NetAddress& remote ) { (void)remote; }

    private:
        atomic<uint32> _wakeWord; ///< 기본 `waitForReceive` 가 잠드는 워드 — 기본 `wake` 가 1 로 올리고 깨운다
    };
} // namespace sw

namespace sw
{
    class LoopbackNetwork;

    /** @brief 루프백 망의 엔드포인트 하나입니다. */
    class SW_API LoopbackTransport final : public INetTransport
    {
    public:
        LoopbackTransport( LoopbackNetwork* pNetwork, const NetAddress& address );

        [[nodiscard]] bool send( const NetAddress& to, const uint8* pData, int32 size ) override;
        [[nodiscard]] bool receive( NetAddress& outFrom, SecretBuffer& outBuffer ) override;
        NetAddress         getLocalAddress() const override { return _address; }
        void               update( MonotonicNanoseconds now ) override;
        /** @brief 날아가는 패킷을 배달하고(`LoopbackNetwork::deliverInFlight`) 받은 편지함이 비었으면 잠듭니다 — 이 주소로 보낸 패킷(`LoopbackNetwork::enqueue`)과 `wake` 가 깨운다. */
        bool waitForReceive( Duration timeout ) override;
        void wake() override;
        /** @brief `waitForReceive` 에서 자는 스레드가 편지함 · 깨움을 다시 보게 합니다. 망이 이 주소로 보낸 패킷을 넣은 뒤 잠금 밖에서 부른다. */
        void notifyActivity();

        // 망이 부릅니다 — 망의 잠금을 잡은 채로.
        void deliver( const NetAddress& from, SecretBuffer&& buffer );
        bool popInbox( NetAddress& outFrom, SecretBuffer& outBuffer );
        bool hasInbox() const { return _listInbox.empty() == false; }

    private:
        LoopbackNetwork*           _pNetwork;
        deque<NetReceivedDatagram> _listInbox;
        NetAddress                 _address;
        atomic<bool>               _bWakeRequested; ///< `wake` 가 켜고 `waitForReceive` 가 끈다(아무 스레드)
        atomic<uint32>             _activityEpoch;  ///< `notifyActivity` 가 올리는 세대 — `waitForReceive` 가 이 워드에서 잠든다
    };
} // namespace sw

namespace sw
{
    /**
     * @class LoopbackNetwork
     * @brief 엔드포인트들을 들고 보낸 패킷을 보낸 순서대로 배달합니다 — 회선을 나쁘게 하지 않습니다(나쁜 회선은 엔드포인트에 씌운 `NetEmulationTransport`).
     *        엔드포인트는 망이 소유하고 주소는 `127.0.0.1:포트` 입니다.
     * @details 보낸 패킷은 다음 `deliverInFlight`(어느 엔드포인트의 `update` 든)에 받는 엔드포인트의 받은 편지함으로 간다 — 한 프레임에서 앞서 돈 엔드포인트가 보낸 것을
     *          뒤에 도는 엔드포인트가 받는다. 받을 엔드포인트가 없는 패킷은 버리고 센다(UDP 의 닫힌 포트).
     *          잠금 하나가 망 전체(날아가는 패킷 · 엔드포인트 받은 편지함)를 지킵니다 — 엔드포인트마다 다른 스레드(`NetEndpointThread`)가 돌아도 된다.
     */
    class SW_API LoopbackNetwork
    {
    public:
        LoopbackNetwork();

        LoopbackNetwork( const LoopbackNetwork& )            = delete;
        LoopbackNetwork& operator=( const LoopbackNetwork& ) = delete;

        /** @brief 엔드포인트를 만듭니다. 같은 포트가 있으면 nullptr 입니다. */
        LoopbackTransport* createEndpoint( uint16 port );
        /** @brief 날아가는 패킷을 모두 받는 엔드포인트의 받은 편지함으로 옮깁니다(보낸 순서). */
        void deliverInFlight();

        /** @brief 받을 엔드포인트가 없어 버린 패킷 수입니다. */
        uint64 getDroppedCount() const;
        uint64 getDeliveredCount() const;

        // LoopbackTransport 가 부른다.
        void enqueue( const NetAddress& from, const NetAddress& to, const uint8* pData, int32 size );
        /** @brief @p pEndpoint 의 받은 편지함에서 하나를 꺼냅니다(잠금 안에서). */
        bool takeDatagram( LoopbackTransport* pEndpoint, NetAddress& outFrom, SecretBuffer& outBuffer );
        bool hasDatagram( const LoopbackTransport* pEndpoint ) const;

    private:
        /** @brief 주소가 @p address 인 엔드포인트입니다. 없으면(닫힌 포트) nullptr 입니다. */
        LoopbackTransport* findEndpointLocked( const NetAddress& address ) SW_REQUIRES_LOCK( _mutex );

    private:
        struct InFlight
        {
            SecretBuffer _buffer{};
            NetAddress   _from{};
            NetAddress   _to{};
        };

        mutable mutex                                                   _mutex;
        PagedArray<LoopbackTransport, PagedArraySequence> _listEndpoint SW_GUARDED_BY( _mutex ); ///< 엔드포인트 주소가 움직이지 않는다
        vector<InFlight> _listInFlight                                  SW_GUARDED_BY( _mutex ); ///< 보낸 순서
        uint64 _droppedCount                                            SW_GUARDED_BY( _mutex );
        uint64 _deliveredCount                                          SW_GUARDED_BY( _mutex );
    };
} // namespace sw
