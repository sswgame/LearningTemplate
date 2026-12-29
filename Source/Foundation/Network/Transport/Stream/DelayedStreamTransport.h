/**
 * @file DelayedStreamTransport.h
 * @brief 다른 스트림 전송을 감싸 보내는 바이트에 고정 지연을 겁니다 — 한 기계에서 "먼 망"의 왕복을 흉내 내는 측정용 장식자입니다.
 * @details 서버 사이 링크의 개발 흉내다(언리얼 `PktLag` 자리). 캐시 연결은 서버 설정 `ServerCacheEntry::_linkDelay` 가 0 보다 크면 이것으로 감싼다(`CacheEndpoint.cpp`).
 *          양쪽이 각자 전송을 이것으로 감싸면 왕복에 지연의 두 배가 더해진다.
 *          UDP 쪽 흉내(`NetEmulationTransport`)는 데이터그램용이라 TCP 스트림에는 이것이 같은 일을 한다. 지연은 보내는 쪽에서만 걸고 받는 쪽은 안쪽 전송의 콜백 그대로다.
 *          한계: `send` 는 안쪽 전송에 아직 쌓지 않은 채 `Queued` 를 반환한다 — 보낼 줄 물금(`QueuedAboveHighWatermark`)은 이 층에서 알 수 없다.
 *          지연 중인 바이트는 설정의 `_maxQueuedSendBytes` 를 넘지 않는다(넘으면 `QueueFull`). 안쪽의 상한은 지연 뒤에야 걸려 그 사이 줄이 끝없이 늘지 않게 이 층도 같은 상한을 센다.
 *          `_ioThreadCount == 0`(루프백처럼 부르는 쪽이 `pollIO` 를 도는 전송)이면 타이머 스레드를 두지 않고 `pollIO` 가 때가 된 것을 안쪽에 넘긴다 — 안쪽이 한 스레드 전용이라서다.
 *          그래서 처리량이 아니라 지연(왕복 시간) 측정에만 쓴다. 한 연결의 순서는 지켜진다(지연이 고정이고 보낸 순서대로 안쪽에 넘긴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/deque.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

namespace sw
{

    class SW_API DelayedStreamTransport final : public StreamTransportDecorator
    {
    public:
        /**
         * @param pInner 감쌀 전송(소유권을 받는다). @param sendDelay 보내는 바이트마다 거는 지연(음수는 0).
         * @param clock 지연 시각을 재는 시계(빌려 쓰므로 이 전송보다 오래 산다). 운영은 `ClockReference::realTime()`, 테스트는 `ManualClock` 을 손으로 민다.
         */
        DelayedStreamTransport( unique_ptr<IStreamTransport> pInner, Duration sendDelay, ClockReference clock );
        ~DelayedStreamTransport() override;

        // 덮어쓰지 않은 함수(listen · connect · setReceivePaused · getRemoteAddress · getStats …)는 기반이 안쪽 전송에 그대로 넘긴다.
        [[nodiscard]] bool initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings ) override;
        void               shutdown() override;
        StreamSendResult   send( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void               close( StreamConnectionHandle handle, StreamCloseMode mode ) override;
        int32              pollIO( int32 timeoutMilli ) override;

    private:
        /** @brief 지연을 기다리는 보내기 하나입니다. `_bClose` 이면 바이트 대신 닫기입니다(보낸 바이트보다 먼저 닫지 않게 같은 줄을 지난다). */
        struct DelayedItem
        {
            MonotonicNanoseconds   _dueTime{};
            StreamConnectionHandle _handle{};
            SecretBuffer           _bytes{}; ///< 캐시 링크의 `AUTH` 비밀번호가 지나간다 — 넘긴 뒤 사라지며 지운다
            StreamCloseMode        _closeMode{ StreamCloseMode::Graceful };
            uint8                  _bClose{ SW_FALSE };
        };

        void  runTimer();
        int32 flushDue();

    private:
        Duration           _delay;
        ClockReference     _clock;
        mutex              _mutex;
        deque<DelayedItem> _listItem;               ///< 지연 시각 순서(고정 지연이라 보낸 순서와 같다)
        int64 _queuedBytes SW_GUARDED_BY( _mutex ); ///< `_listItem` 의 바이트 합(`_mutex` 아래)
        int64              _maxQueuedBytes;         ///< `initialize` 가 설정의 `_maxQueuedSendBytes` 로 정한다
        StopSource         _stop;
        uint8              _bManualPoll;
        sw::thread         _timerThread;
    };
} // namespace sw
