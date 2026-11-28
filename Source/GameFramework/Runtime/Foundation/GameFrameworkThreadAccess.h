/**
 * @file GameFrameworkThreadAccess.h
 * @brief GameFramework 층(런타임 · 키트)의 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details Core 의 열쇠는 이 형식의 이름(`sw::GameFrameworkThreadAccess`)만 친구로 알고, 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다
 *          (`EditorThreadAccess` 와 같은 꼴). 키트는 런타임을 include 하므로 키트 주인도 이 목록에 둔다. 키트마다 따로 두면 Core 가 키트 이름을 알아야 한다.
 */
#pragma once
#include "Core/Concurrency/thread.h"

namespace sw
{
    class ThreadedLocalStore;
    class HTTPClient;
    class TelemetryUploadSubsystem;
    class HTTP2Client;
    class SQLConnectionPool;

    /** @struct GameFrameworkThreadAccess @brief 아래 GameFramework 주인에게만 스레드 열쇠를 냅니다. */
    struct GameFrameworkThreadAccess
    {
    private:
        friend class ThreadedLocalStore;       // 순서 있는 디스크 쓰기 · fsync(DedicatedWorker)
        friend class HTTPClient;               // 이름 해석(getaddrinfo)(DedicatedWorker)
        friend class TelemetryUploadSubsystem; // 크래시 보고 올리기, 막히는 HTTP(DedicatedWorker)
        friend class HTTP2Client;              // 키트 OnlineCore. 이름 해석(getaddrinfo)(DedicatedWorker)
        friend class SQLConnectionPool;        // 키트 SQLStore. DB 드라이버 호출이 망을 막고 기다린다. 연결 하나가 스레드 하나

        static ThreadCreationKey getKey() { return ThreadCreationKey{}; }
    };
} // namespace sw
