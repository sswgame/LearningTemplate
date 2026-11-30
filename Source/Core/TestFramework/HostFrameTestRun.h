/**
 * @file HostFrameTestRun.h
 * @brief 프레임 루프를 가진 호스트(에디터)가 그 루프 안에서 `TestRunner::run` 을 거는 길입니다.
 * @details 실행기는 동기 함수라 프레임 안에서 바로 부르면 프레임을 돌릴 수 없다. 그래서 실행기를 제 스레드에 두고, 프레임 구동기(`TestRunOptions::_frameDriver`)가
 *          케이스 본문 한 번(단계형 케이스는 한 단계)을 호스트에 맡긴 뒤 기다린다. 호스트는 프레임마다 `runPendingCall` 로 그 본문을 자기 스레드에서 부른다.
 *          한 번에 한쪽만 돌아 둘이 같은 상태를 동시에 만지지 않는다. 본문이 끝나면 실행기가 다음 본문을 맡기거나 끝날 때까지 기다렸다 돌아가므로,
 *          호스트 프레임 하나에 본문이 하나씩 돌고 실행마다 프레임 수가 같다.
 *          언리얼 Automation 은 latent command 를 엔진 틱에서 부르고 테스트 본문은 게임 스레드에서 돈다. 여기서도 본문은 호스트 스레드에서만 돈다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Memory/Memory.h"
#include "Core/TestFramework/TestRunner.h"

namespace sw::test
{
    /**
     * @class HostFrameTestRun
     * @brief 실행 하나입니다. 만들면 실행기 스레드가 서고, 없애면 남은 본문을 부르지 않고(구동기가 false) 실행기를 끝까지 보낸 뒤 합류한다.
     */
    class SW_API HostFrameTestRun
    {
    public:
        /** @brief @p options 로 실행기를 제 스레드에서 시작하고, 첫 본문을 맡기거나 끝날 때까지 기다립니다. `_frameDriver` 는 이 형식이 채운다(준 값은 덮는다). */
        explicit HostFrameTestRun( TestRunOptions options );
        ~HostFrameTestRun();

        HostFrameTestRun( const HostFrameTestRun& )            = delete;
        HostFrameTestRun& operator=( const HostFrameTestRun& ) = delete;

        /** @brief 맡긴 본문이 기다리는 대기 종류(`Continue` · `WaitStable`)입니다. 맡긴 본문이 없으면(끝났으면) 없다. */
        [[nodiscard]] optional<TestStep> findPendingWait() const;
        /** @brief 맡긴 본문을 이 스레드에서 부르고, 실행기가 다음 본문을 맡기거나 끝날 때까지 기다립니다. 맡긴 것이 없으면 아무것도 하지 않는다. */
        void runPendingCall();
        /** @brief 실행기가 끝났으면 true 입니다. */
        [[nodiscard]] bool isFinished() const;
        /** @brief 실행기가 끝났고 모든 케이스가 통과했으면 true 입니다(`TestRunner::run` 의 반환값). */
        [[nodiscard]] bool hasPassed() const;

    private:
        struct State;
        unique_ptr<State> _pState;
    };
} // namespace sw::test
