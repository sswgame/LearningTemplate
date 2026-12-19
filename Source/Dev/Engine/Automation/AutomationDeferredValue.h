/**
 * @file AutomationDeferredValue.h
 * @brief 단계가 요청한 뒤 다른 스레드(워커)가 나중에 채우는 판정 값 하나입니다. 실행기가 `<Pass/>` 에서 읽어 판정한다(`IAutomationStepContext::deferExpectAtMost`).
 * @details 값은 워커가 한 번 쓰고(`publish` · `abandon`) 게임 스레드가 읽는다. 순서는 `AsyncLoadSlot` 이 맡는다(값을 먼저 두고 단계를 release 로 올린다).
 *          값을 낼 수 없으면 단계는 `Failed` 다.
 *          만들기는 EngineDev 안(`create`)이다. shared_ptr 의 제어 블록 코드가 다시 올리지 않는 이미지에 있어야 단계를 등록한 모듈(편집기)이 내려간 뒤 판정이 마지막 참조를 놓아도 안전하다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/AsyncLoadSlot.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /** @class AutomationDeferredValue @brief 나중에 나오는 실수 값 하나입니다. */
    class SW_DEV_ENGINE_API AutomationDeferredValue
    {
    public:
        /** @brief 엔진 안에서 만듭니다(제어 블록이 엔진 코드에 있다). */
        [[nodiscard]] static shared_ptr<AutomationDeferredValue> create();

        AutomationDeferredValue()
            : _slot{}
        {
        }

        /**
         * @brief 값을 냅니다(한 번, 아무 스레드).
         * @details 유한하지 않은 값(NaN · 무한)은 잰 값이 아니라 Missing 으로 둔다. NaN 은 어떤 상한 비교(`value > limit`)도 거짓이라 Ready 로 두면 판정이 통과로 읽는다.
         */
        void publish( float64 value );
        /** @brief 값을 낼 수 없었음(읽기 실패 등, 까닭은 내는 쪽이 로그로 남긴다)을 알립니다(한 번, 아무 스레드). */
        void abandon() { _slot.publish( AsyncLoadState::Failed ); }
        /** @brief 지금 단계(`Pending` · `Ready` · `Failed`)입니다. `Ready` 면 @p outValue 에 값을 담습니다. */
        AsyncLoadState findValue( float64& outValue ) const
        {
            const AsyncLoadState state = _slot.getState();
            if ( state == AsyncLoadState::Ready )
                outValue = _slot.getValue();
            return state;
        }

    private:
        AsyncLoadSlot<float64> _slot;
    };
} // namespace sw
