/**
 * @file ServerDrain.h
 * @brief 전용 서버의 드레인 판정(서버 운영 O3)입니다. 종료 요청을 받은 뒤 접속 · 진행 중인 일이 비기를 언제까지 기다릴지 정합니다.
 * @details 시각과 남은 수를 받기만 하는 값 형식이다. 접속을 세고 알리는 일은 서버 루프(`ServerApp`)가 한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Process/ShutdownSignal.h"

namespace sw
{
    /** @class ServerDrain @brief 드레인 하나의 기한과 끝 판정입니다. */
    class ServerDrain
    {
    public:
        ServerDrain()
            : _deadline{}
            , _bActive{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /** @brief 이 종료 까닭은 접속이 비기를 기다린다. 오케스트레이터의 종료 신호만 — 사람이 내린 것(콘솔 · Ctrl+C) · 테스트 틱 상한 · OS 가 시한을 주는 창 닫기 · 시스템 종료는 바로 내린다. */
        [[nodiscard]] static bool shouldWaitFor( ShutdownCause cause ) { return cause == ShutdownCause::Terminate || cause == ShutdownCause::ServiceStop; }

        /** @brief 드레인을 시작하고 기다릴 시간을 돌려줍니다. 기다리지 않는 까닭이면 0 입니다. 이미 시작했으면 기한을 미루지 않고 0 입니다. */
        Duration begin( ShutdownCause cause, Duration drainWait, MonotonicNanoseconds now )
        {
            if ( isActive() )
                return Duration::zero();
            const Duration wait = shouldWaitFor( cause ) ? drainWait : Duration::zero();
            _deadline           = now + wait;
            _bActive            = SW_TRUE;
            return wait;
        }

        /** @brief 종료 요청을 받아 드레인 중입니다. */
        [[nodiscard]] bool isActive() const { return _bActive == SW_TRUE; }
        /** @brief 내려가도 되는지입니다 — 시작했고, 막는 것(@p blockerCount — 접속 · 진행 중인 일)이 없거나 기한이 됐으면 true 입니다. */
        [[nodiscard]] bool isFinished( MonotonicNanoseconds now, int32 blockerCount ) const { return isActive() && ( blockerCount == 0 || now >= _deadline ); }

    private:
        MonotonicNanoseconds   _deadline;
        uint8                  _bActive  : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
