/**
 * @file ActionTraceSubsystem.h
 * @brief 범용 동작(Action) 호출 추적입니다. 엔진 창구 `IActionCallListener` 에 걸려 모든 호출을 고정 용량 고리에 적고, 개발 명령 `action.trace` · HUD 섹션 `action` 이 읽는다.
 * @details EngineDev 에 있어 배포 구성에는 없다(배포 엔진의 칸은 비어 호출마다 칸 읽기 하나다). 언리얼 Gameplay Debugger 의 행동 기록 · Visual Logger 자리.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"

namespace sw
{
    /** @brief 동작 호출 하나의 추적 줄입니다. 이름은 베껴 둔다(모듈을 내려도 남는다). */
    struct ActionTraceEntry
    {
        static constexpr uint32 kNameCapacity = 48;

        fixed_string<kNameCapacity> _name{};        ///< 동작 이름(넘치면 UTF-8 글자 경계에서 자르고 표지를 붙인다)
        uint64                      _sequence{ 0 }; ///< 켠 뒤 몇 번째 호출인지
        ActionResult                _result{ ActionResult::Succeeded };
        uint8                       _bJustStarted{ SW_FALSE }; ///< 실행기가 이번에 시작한 호출
        uint8                       _bAborted{ SW_FALSE };     ///< 중단으로 불린 호출
    };

    /**
     * @class ActionTraceSubsystem
     * @brief 동작 호출의 고정 용량 추적입니다. 켜짐은 테스트 전역 변수 `gv_actionTrace` 이고(`action.trace on|off`), 자동화 단계가 시작 값으로 되돌린다.
     * @details 꺼져 있으면 호출마다 변수 읽기 하나다. 켜면 잠금 하나로 고리 `kCapacity` 칸에 이름 · 결과 · 시작/중단을 적는다. 기록은 게임이 끝난 뒤에 읽으므로
     *          게임 인스턴스가 시작할 때 비운다.
     */
    class SW_DEV_ENGINE_API ActionTraceSubsystem final : public Subsystem
    {
    public:
        static constexpr uint32                   kCapacity        = 64;
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 진단 추적
        SW_SUBSYSTEM_NAME( "ActionTraceSubsystem", MemoryTag::EngineMisc );

        ActionTraceSubsystem();

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        void setEnabled( bool bEnabled );
        bool isEnabled() const;
        /** @brief 최근 호출(오래된 것부터)을 @p outListEntry 에 채웁니다(먼저 비운다). */
        void collect( vector<ActionTraceEntry>& outListEntry ) const;
        /** @brief 기록을 비웁니다(켜고 끄기는 그대로). */
        void clear();
        /** @brief 엔진 창구(`IActionCallListener`)로 이 추적을 봅니다. 등록이 이것을 그 칸에 건다. */
        IActionCallListener& getActionCallListener() { return _actionCallListener; }

    private:
        /** @brief 호출 하나를 적습니다(엔진 창구가 켜졌을 때만 부른다). */
        void record( const ActionEntry& entry, const ActionContext& context, ActionResult result );

    private:
        /** @brief 엔진 창구 구현입니다. 다중 상속 대신 멤버로 건다(`VisualLoggerSubsystem` 과 같은 꼴). */
        class ActionCallListener final : public IActionCallListener
        {
        public:
            explicit ActionCallListener( ActionTraceSubsystem& owner )
                : _owner{ owner }
            {
            }

            void onActionCalled( const ActionEntry& entry, const ActionContext& context, ActionResult result ) override
            {
                if ( _owner.isEnabled() )
                    _owner.record( entry, context, result );
            }

        private:
            ActionTraceSubsystem& _owner;
        };

    private:
        mutable mutex                                      _mutex;
        RingBuffer<ActionTraceEntry, kCapacity> _listEntry SW_GUARDED_BY( _mutex );
        uint64 _recordedCount                              SW_GUARDED_BY( _mutex ); ///< 비운 뒤 적은 호출 수(줄의 `_sequence`)
        ActionCallListener                                 _actionCallListener;

        SW_SUBSYSTEM_SLOT( ActionTraceSubsystem, Required, HostOnly );
    };
} // namespace sw
