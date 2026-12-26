/**
 * @file ServiceManagerChannel.h
 * @brief 전용 서버의 상태(준비됨 · 살아 있음 · 내려가는 중)를 자기를 띄운 systemd 에 알립니다(유닛 `Type=notify` · `WatchdogSec`).
 * @details `NOTIFY_SOCKET` 이 가리키는 AF_UNIX 데이터그램 소켓에 글 한 줄을 보내는 규약이라 libsystemd 를 링크하지 않는다(공식 문서가 외부 의존 없는 구현을 안내한다).
 *          출처: https://www.freedesktop.org/software/systemd/man/latest/sd_notify.html · https://www.freedesktop.org/software/systemd/man/latest/systemd.service.html
 *          변수가 없으면(터미널 · 컨테이너 · Windows) 모든 알림이 하는 일이 없다. Windows 서비스의 상태 알림은 `WindowsServiceHost` 가 맡는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class ServiceManagerChannel
     * @brief 서비스 관리자(systemd)에 보내는 알림입니다. 서버 루프의 스레드 하나가 쓴다.
     * @details 생존 알림을 딴 스레드에서 보내지 않는다 — 루프가 멈춰도 알림이 계속 나가면 감시가 멈춘 서버를 찾지 못한다.
     */
    class SW_API ServiceManagerChannel
    {
    public:
        ServiceManagerChannel();

        /**
         * @brief 환경(`NOTIFY_SOCKET` · `WATCHDOG_USEC` · `WATCHDOG_PID`)을 읽습니다. 변수가 없으면 알리지 않는 상태로 true 입니다.
         * @return 변수가 있는데 읽을 수 없는 값이면 오류를 남기고 false 입니다(알림이 가지 않으면 systemd 가 멀쩡한 서버를 기동 시한에 끝낸다).
         */
        [[nodiscard]] bool initialize();
        /** @brief 기동을 마쳤다고 알립니다(`READY=1`). 보낼 곳이 없으면 true, 보내지 못했으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool notifyReady() const;
        /** @brief 내려가기 시작했다고 알립니다(`STOPPING=1`). */
        void notifyStopping() const;
        /** @brief 서버 루프가 바퀴마다 부릅니다. 간격(`getWatchdogInterval`)이 지났을 때만 생존(`WATCHDOG=1`)을 알립니다. */
        void updateWatchdog( MonotonicNanoseconds now );

        /** @brief 생존을 알리는 간격입니다. 0 이면 감시가 꺼져 있다. */
        Duration getWatchdogInterval() const { return _watchdogInterval; }

    private:
        string               _socketAddress;    ///< `NOTIFY_SOCKET` 그대로. 비면 알리지 않는다
        Duration             _watchdogInterval; ///< 감시 시한(`WATCHDOG_USEC`)을 나눈 간격
        MonotonicNanoseconds _nextWatchdog;     ///< 다음 생존 알림 시각
    };
} // namespace sw
