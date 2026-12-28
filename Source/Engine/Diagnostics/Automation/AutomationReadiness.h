/**
 * @file AutomationReadiness.h
 * @brief 시나리오를 붙잡는 조건(시작 · 시계 · 캡처 · 끝 · 렌더 정착)이 내는 세 값(`AutomationReadiness`)입니다. 진척 수를 세는 시계는 실행기 쪽(`Dev/Engine/…/AutomationStallDetector.h`)이다.
 * @details `bool()` 조건이면 "이 구성에는 그 일이 없다"(TAA 패스가 없는 Forward 뷰)와 "아직" 이 같은 값이라 대기가 시한까지 기다린 뒤에야 진다.
 *          세 값이면 해당 없음은 막지 않고, 진행 중은 진척 수를 함께 내 그 수가 정지 시한 동안 그대로면 바로 진다(`WaitStalled`).
 *          상용 엔진 비교: 언리얼 Gauntlet 의 하트비트(활동이 없으면 진다), 에디터 `<EditorWaitStable/>` 의 "할 일이 없는데 움직인다" 판정과 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AutomationReadiness
     * @brief 조건 하나의 지금 상태입니다 — 준비됨 · 해당 없음 · 진행 중(진척 수와 무엇을 기다리는지 한 줄). 기본 생성자가 없어 셋 중 하나를 골라야 한다.
     */
    class AutomationReadiness
    {
    public:
        /** @brief 기다릴 것이 없습니다. */
        [[nodiscard]] static constexpr AutomationReadiness ready() { return AutomationReadiness{ State::Ready, 0, nullptr }; }
        /** @brief 이 구성에는 이 일이 없습니다(파이프라인에 TAA 패스가 없다 · 자동 노출을 쓰지 않는다). 막지 않는다. */
        [[nodiscard]] static constexpr AutomationReadiness notApplicable() { return AutomationReadiness{ State::NotApplicable, 0, nullptr }; }
        /**
         * @brief 아직입니다.
         * @param progress 일이 나아가면 바뀌는 수(쌓인 정지 프레임 · 남은 일 수). 진척을 낼 수 없는 일은 0 — 그 대기는 시한만 본다
         * @param pWhat 무엇을 기다리는지 한 줄(정적 글 — 등록한 이미지의 저장소에 있다)
         */
        [[nodiscard]] static constexpr AutomationReadiness waiting( uint64 progress, const utf8* pWhat ) { return AutomationReadiness{ State::Waiting, progress, pWhat }; }

        /** @brief 진행 중이면 true 입니다(준비됨 · 해당 없음은 막지 않는다). */
        [[nodiscard]] constexpr bool        isWaiting() const { return _state == State::Waiting; }
        [[nodiscard]] constexpr bool        isNotApplicable() const { return _state == State::NotApplicable; }
        [[nodiscard]] constexpr uint64      getProgress() const { return _progress; }
        [[nodiscard]] constexpr const utf8* getWhat() const { return _pWhat != nullptr ? _pWhat : ""; }

    private:
        ENUM()
        enum class State : uint8
        {
            Ready,
            NotApplicable,
            Waiting,
        };

        constexpr AutomationReadiness( State state, uint64 progress, const utf8* pWhat )
            : _progress{ progress }
            , _pWhat{ pWhat }
            , _state{ state }
        {
        }

    private:
        uint64      _progress;
        const utf8* _pWhat;
        State       _state;
    };

    /** @brief 조건 하나의 지금 상태를 냅니다. 게임 스레드에서 프레임마다 불린다 — 비싼 훑기를 하지 않는다. */
    using AutomationReadinessFunction = AutomationReadiness ( * )();
} // namespace sw
