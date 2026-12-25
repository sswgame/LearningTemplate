/**
 * @file FoundationThreadAccess.h
 * @brief Foundation 층의 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details Core 의 열쇠는 이 형식을 모르고 `PassKeyAccess<ThreadCreationKey>` 만 친구로 받는다. Foundation 의 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다
 *          (`EngineThreadAccess` 와 같은 꼴).
 */
#pragma once
#include "Core/Concurrency/thread.h"

namespace sw
{
    class ThreadPoolAsyncFileIOBackend;
    class IocpAsyncFileIOBackend;
    class IOUringAsyncFileIOBackend;
    class IocpStreamTransport;
    class EpollStreamTransport;
    class DelayedStreamTransport;
    class NetEndpointThread;

    /** @struct FoundationThreadAccess @brief 아래 Foundation 주인에게만 스레드 열쇠를 냅니다. */
    struct FoundationThreadAccess : private PassKeyAccess<ThreadCreationKey>
    {
    private:
        friend class ThreadPoolAsyncFileIOBackend; // 위치 지정 읽기가 OS 에서 막힌다(io_uring 없는 리눅스 · 기타). 수는 동시 요청 수다
        friend class IocpAsyncFileIOBackend;       // IOCP 완료 대기
        friend class IOUringAsyncFileIOBackend;    // io_uring 완료 대기
        friend class IocpStreamTransport;          // 소켓 IOCP 완료 대기
        friend class EpollStreamTransport;         // 소켓 epoll 대기
        friend class DelayedStreamTransport;       // 측정용 지연 흉내의 타이머(안쪽 전송이 IO 스레드를 가질 때만)
        friend class NetEndpointThread;            // 연결 하나의 소켓 대기 루프

        static ThreadCreationKey getKey() { return makeKey(); }
    };
} // namespace sw
