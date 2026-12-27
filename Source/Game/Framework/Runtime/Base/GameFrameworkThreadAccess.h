/**
 * @file GameFrameworkThreadAccess.h
 * @brief GameFramework 런타임의 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details Core 의 열쇠는 이 형식을 모르고 `PassKeyAccess<ThreadCreationKey>` 만 친구로 받는다. 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다
 *          (`EditorThreadAccess` 와 같은 꼴). 키트 클래스는 이 목록에 두지 않는다. 런타임 헤더가 키트 이름을 알게 되기 때문이다.
 *          막히는 호출이 필요한 키트는 런타임 주인을 멤버로 둔다(이름 해석은 `HostNameResolver`, DB 드라이버 호출은 `SQLConnectionPool`).
 */
#pragma once
#include "Core/Concurrency/thread.h"

namespace sw
{
    class ThreadedLocalStore;
    class HostNameResolver;
    class TelemetryUploadSubsystem;
    class SQLConnectionPool;

    /** @struct GameFrameworkThreadAccess @brief 아래 GameFramework 주인에게만 스레드 열쇠를 냅니다. */
    struct GameFrameworkThreadAccess : private PassKeyAccess<ThreadCreationKey>
    {
    private:
        friend class ThreadedLocalStore;       // 순서 있는 디스크 쓰기 · fsync(DedicatedWorker)
        friend class HostNameResolver;         // 이름 해석(getaddrinfo)(DedicatedWorker). HTTP 클라이언트 · 키트 HTTP/2 클라이언트가 멤버로 둔다
        friend class TelemetryUploadSubsystem; // 크래시 보고 올리기, 막히는 HTTP(DedicatedWorker)
        friend class SQLConnectionPool;        // DB 드라이버 호출이 망을 막고 기다린다. 연결 하나가 스레드 하나

        static ThreadCreationKey getKey() { return makeKey(); }
    };
} // namespace sw
