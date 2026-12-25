/**
 * @file SplashStartupHandshake.h
 * @brief 스플래시 스레드가 창을 세웠는지 · 못 세웠는지를 기동 스레드에 알리는 합의입니다. Win32 · 리눅스 스플래시 백엔드가 같이 쓴다.
 * @details 기동 스레드는 시한까지만 기다린다. 넘기면 실패로 굳혀 스레드가 뒤늦게 보낸 준비 알림을 버리고, 스레드는 `markReady` 의 false 를 보고 창을 부수고 끝난다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/CoreFwd.h"

#include <condition_variable>

namespace sw
{
    /** @class SplashStartupHandshake @brief 파일 머리말 참고. 두 스레드가 함께 드는 공유 상태 안에 둔다. */
    class SW_API SplashStartupHandshake
    {
    public:
        /** @brief 창을 세웠다. 기동 스레드가 이미 시한을 넘겨 포기했으면 false 이고 알림을 바꾸지 않는다(부른 쪽이 창을 부수고 끝낸다). */
        [[nodiscard]] bool markReady();
        /** @brief 창을 세우지 못했다. 이미 알렸거나 포기했으면 바꾸지 않는다. */
        void markFailed();
        /**
         * @brief 알림을 최대 @p timeout 동안 기다립니다. 알림이 왔으면 true 이고 @p outbReady 가 창이 섰는지다.
         *        시한을 넘기면 실패로 굳히고(뒤늦은 `markReady` 는 false 를 받는다) false 다.
         */
        [[nodiscard]] bool waitUntilReported( Duration timeout, bool& outbReady );

    private:
        static constexpr uint8 kPending = 0;
        static constexpr uint8 kReady   = 1;
        static constexpr uint8 kFailed  = 2;

        /** @brief 아직 알림이 없을 때만 @p state 로 정하고 정했으면 true 입니다. */
        bool report( uint8 state );

    private:
        mutex                       _mutex;
        std::condition_variable_any _condition;
        uint8 _state                SW_GUARDED_BY( _mutex ){ kPending };
    };
} // namespace sw
