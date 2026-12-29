/**
 * @file InteractionSession.h
 * @brief 상호작용 한 번의 진행입니다. 단계마다 입력 방식(누름, 누르고 있기, 연타, 반응)대로 차오르고, 마지막 단계를 끝내면 완료되며, 놓거나 떠나면 취소됩니다.
 * @details 누르고 있기는 기반인 `InteractionProgress`(끊기면 처음부터)를, 반응은 `TimedReaction` 을 그대로 쓴다. 시간은 `update` 로만 흐르며 결정적이다 — 반응 단계가 열리는 때도
 *          하는 쪽 id · 시작한 횟수 · 단계 번호로만 정한다(같은 순서로 하면 같은 때에 열린다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionProgress.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/TimedReaction.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 진행 중에 일어난 일입니다. */
    ENUM()
    enum class InteractionSessionEvent : uint8
    {
        Started = 0,
        StepCompleted, ///< 마지막이 아닌 단계를 끝냈다
        Completed,
        Cancelled,
        Count,
    };

    /** @brief 진행 상태입니다. */
    ENUM()
    enum class InteractionSessionState : uint8
    {
        Idle = 0,
        Active,
        Completed,
        Cancelled,
        Count,
    };

    /**
     * @class InteractionSession
     * @brief 정의 하나를 쥐고 진행합니다. 정의가 든 테이블을 다시 읽어도 진행 중인 세션은 옛 정의를 끝까지 읽습니다. 다시 쓰려면 `begin` 을 다시 부릅니다.
     */
    class SW_GAME_API InteractionSession
    {
    public:
        InteractionSession();

        /**
         * @brief 시작합니다. 누름 단계이면 즉시 끝납니다. 시작을 일으킨 누름이 그 단계의 누름입니다.
         * @return 시작했으면 true 입니다. 정의가 없거나 단계가 없으면 false 입니다.
         */
        bool begin( shared_ptr<const InteractionDef> pDef, uint32 participantID );
        /**
         * @brief 시간을 진행합니다. @p bHeld 는 지금 누르고 있는지, @p bPressed 는 이번 프레임에 새로 눌렀는지 나타냅니다.
         * @details 누르고 있기 단계에서 떼면 취소되고 진행은 처음부터 다시 시작한다. 연타 단계는 누를 때마다 1/presses 만큼 오르고, 쉬면 decay 만큼 줄어든다.
         */
        void update( GameSeconds frameTime, bool bHeld, bool bPressed );
        /** @brief 취소합니다. 범위를 벗어나거나, 대상이 사라지거나, 맞았을 때 씁니다. 진행 중이 아니면 아무것도 하지 않습니다. */
        void cancel();

        InteractionSessionState getState() const { return _state; }
        bool                    isActive() const { return _state == InteractionSessionState::Active; }
        int32                   getStepIndex() const { return _stepIndex; }
        int32                   getStepCount() const { return _pDef != nullptr ? static_cast<int32>( _pDef->_listStep.size() ) : 0; }
        /** @brief 지금 단계의 진행량(0..1)입니다. */
        float32 getStepProgress() const;
        /** @brief 반응 단계가 지금 열려 있으면 true 입니다(이때 누르면 그 단계를 끝낸다 — 입질). */
        bool isReactionOpen() const;
        /** @brief 지금 단계의 정의입니다. 진행 중이 아니면 nullptr 입니다. */
        const InteractionStepDef* getStep() const;
        const InteractionDef*     getDefinition() const { return _pDef.get(); }
        /** @brief 쌓인 이벤트를 @p outListEvent 뒤에 추가하고 비웁니다. */
        void pollEvents( vector<InteractionSessionEvent>& outListEvent );
        /**
         * @brief 진행(상태 · 단계 · 연타 · 반응 판정 · 누르고 있기 진행 · 아직 꺼내지 않은 이벤트)을 쓰고 읽습니다. 정의는 싣지 않고, 읽을 때 부르는 쪽이 id 로 다시 찾은 @p def 를 쥡니다.
         * @details 진행 중인데 정의가 없거나 단계 번호가 정의 밖이면 거절한다. 꺼내지 않은 이벤트가 남았는데 정의가 없어도 거절한다. 끝난 세션은 정의 없이 받는다. 읽다 실패하면 값이 섞이므로 부르는 쪽은 새 세션에 읽어 맞을 때만 옮긴다.
         */
        void serializeState( StateIO& io, shared_ptr<const InteractionDef> def );

    private:
        /** @brief 누르고 있기 단계의 진행 규칙입니다. 단계 시작과 상태 읽기가 같은 규칙으로 초기화한다. */
        static InteractionRules makeHoldDesc( const InteractionStepDef& step );
        void                    beginStep();
        void                    completeStep();
        struct ModeOps; ///< 입력 방식(`InteractionInputMode`)마다의 시작 · 갱신 · 진행도 줄(.cpp)

    private:
        shared_ptr<const InteractionDef>            _pDef;
        InteractionProgress                         _holdProgress;
        NotificationBuffer<InteractionSessionEvent> _eventBuffer;
        uint32                                      _participantID;
        uint32                                      _beginCount; ///< 시작한 횟수 — 반응 단계가 열리는 때의 난수 씨앗에 든다
        int32                                       _stepIndex;
        float32                                     _mashProgress;
        TimedReaction                               _reaction; ///< 반응 단계의 판정
        InteractionSessionState                     _state;
    };
} // namespace sw
