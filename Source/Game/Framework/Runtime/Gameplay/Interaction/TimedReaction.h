/**
 * @file TimedReaction.h
 * @brief 기다렸다가 열린 동안 제때 누르는 판정 하나입니다(낚시의 입질). 낚시하는 키트와 상호작용의 반응 단계(`InteractionSession`)가 함께 씁니다.
 * @details 언제 열릴지(난수 · 고정), 무엇이 잡히는지, 던질 수 있는지는 쓰는 쪽의 규칙이다. 한 걸음에 시간과 누름을 함께 받으면 `updateWithPress` 를,
 *          누름이 틱 밖에서 따로 오면 `update` 와 `press` 를 쓴다. 목표 시각과의 차이로 등급을 내는 판정(리듬 · 스킬 체크)은 `TimingJudge` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 제때 누르기의 단계입니다. */
    ENUM()
    enum class TimedReactionPhase : uint8
    {
        Idle = 0, ///< 걸지 않았거나 끝났다
        Waiting,  ///< 열리기를 기다린다. 누르면 놓친다
        Open,     ///< 지금 누르면 성공이다
    };

    /**
     * @class TimedReaction
     * @brief 단계와 남은 시간 하나를 듭니다. 열려 있는 길이는 정의가 가진 값이라 상태에 싣지 않고 부를 때마다 받습니다.
     */
    REFLECT()
    class SW_GAME_API TimedReaction
    {
    public:
        REFLECT_BODY();

        /** @brief @p delay 뒤에 열리게 겁니다. 이미 걸려 있었으면 처음부터 다시 기다립니다. */
        void start( Duration delay );
        /** @brief 지금 @p window 동안 엽니다. 규칙을 돌리지 않는 쪽(넷 클라이언트)이 받은 상태를 세울 때도 씁니다. */
        void open( Duration window );
        /**
         * @brief 시간을 흘립니다. 기다림이 끝나면 @p window 동안 열리고, 그동안 누르지 않으면 놓쳐서 `Idle` 이 됩니다.
         * @details 긴 걸음이 열린 단계를 건너뛰지 않게 한 번에 한 단계만 넘어간다.
         */
        void update( GameSeconds frameTime, Duration window );
        /**
         * @brief 한 걸음입니다. 시간을 흘린 뒤 @p bPressed 면 누릅니다. 이번 걸음에 막 열렸으면 성공이고, 막 닫혔으면 놓친 것입니다.
         * @return 이번 걸음에 제때 눌렀으면 true 입니다. 놓쳤으면 false 이고 `isActive` 도 false 입니다.
         */
        [[nodiscard]] bool updateWithPress( GameSeconds frameTime, Duration window, bool bPressed );
        /** @brief 누릅니다. 열려 있었으면 true 이고, 아니면 놓친 것입니다. 어느 쪽이든 끝납니다. */
        [[nodiscard]] bool press();
        /** @brief 결과 없이 거둡니다. */
        void cancel();

        TimedReactionPhase getPhase() const { return _phase; }
        bool               isActive() const { return _phase != TimedReactionPhase::Idle; }
        bool               isOpen() const { return _phase == TimedReactionPhase::Open; }
        /** @brief 열린 시간 @p window 가운데 남은 비율(1..0)입니다. 열려 있지 않으면 0 입니다. */
        float32 getOpenRatio( Duration window ) const;

    private:
        PROPERTY( RuntimeState )
        Countdown _remaining{}; ///< 열릴 때까지, 열렸으면 닫힐 때까지 남은 시간
        PROPERTY( RuntimeState )
        TimedReactionPhase _phase{ TimedReactionPhase::Idle };
    };
} // namespace sw
