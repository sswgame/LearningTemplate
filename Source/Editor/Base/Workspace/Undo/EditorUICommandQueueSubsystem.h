/**
 * @file EditorUICommandQueueSubsystem.h
 * @brief 에디터 UI 가 엔진 상태(뷰 렌더 타깃 크기 · 플레이 세션)를 바꾸려는 의도를 담는 명령 큐입니다. UI 는 넣기만 하고 게임 스레드가 다음 게임 틱 시작에 적용합니다.
 * @details 에디터 UI 는 스레드를 따로 두지 않고 게임 스레드에서 돈다(docs/agents/EditorUI.md). 이 큐는 UI 가 엔진 상태를 직접 쓰지 않고 명령으로 넘기게 하는 MVVM 쪽 출력 계약이다.
 *          **UI 프레임 N 에 넣은 명령은 게임 틱 N+1 시작에 적용되고, 직접 바꿀 때와 지연이 같다.** 호스트 프레임은 게임 모듈 갱신 → UI 프레임 → 씬 틱 순이고,
 *          호스트가 UI 프레임 뒤 · 씬 틱과 틱 여부 질의 앞에서 `applyUICommands` 를 부르므로 UI 프레임 N 의 Step · Pause 는 바로 뒤의 씬 틱이, Play 는 다음 게임 모듈 갱신이 받는다.
 *          입력 큐(`InputSubsystem::postRawEventAt`)와 같은 모양이다. 칸마다 적용할 프레임 번호를 들고, `takeDue` 가 그 번호까지를 넣은 순서대로 꺼내고 뒤 번호는 남긴다. 언리얼 Slate 가 게임 스레드에 명령을 큐로 넘기는 자리다.
 *          적용(엔진 상태를 실제로 바꾸는 쪽)은 `applyDue` · `EditorUICommand::apply` 이고 본문(.cpp)만 엔진을 본다 — 이 헤더는 값과 큐만 안다(큐는 엔진 없이 테스트한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Container/vector.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/View/EditorViewRect.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief UI 가 보내는 명령의 종류입니다. */
    ENUM()
    enum class EditorUICommandType : uint8
    {
        None = 0,          ///< 종류를 정하지 않은 명령(만들기 함수가 늘 채운다). 큐(`ConcurrentQueue`)가 그대로 복사하는 값만 받아 `optional` 대신 열거자로 둔다
        FitViewTarget,     ///< 뷰 렌더 타깃을 `_width` x `_height` 로 맞춘다(`EditorRenderViewSubsystem::ensureViewTargetSize`)
        FitPreviewTarget,  ///< 미리보기 타깃 `_targetID` 를 `_width` x `_height` 로 맞춘다 — 없으면 만든다(`EditorRenderViewSubsystem::ensurePreviewTargetSize`)
        FreePreviewTarget, ///< 미리보기 타깃 `_targetID` 를 놓는다(`EditorRenderViewSubsystem::freePreviewTarget`)
        StartPlay,         ///< 플레이어가 조종하는 재생을 시작한다(`_bStartAtCamera` 면 에디터 카메라 위치에서, 멈춤에서 시작할 때만)
        StartSimulate,     ///< 월드만 도는 재생을 시작한다
        Pause,
        Resume, ///< 멈춘 재생을 다시 돌린다(Paused → Playing)
        Step,   ///< `_stepFrameCount` 프레임 진행한다
        Stop,   ///< 재생을 멈추고 선택을 이름으로 편집 씬의 오브젝트에 다시 잇는다
        /**
         * F8 Eject/Possess — 조종 중이면 Simulate 로, Eject 한 세션이면 다시 조종으로(`EditorPlayCommands::toggleEject` 가 보낸다).
         * 세션 종류와 `_bEjected` 를 한 명령이 함께 바꾼다 — 따로 보내면 그 사이 틱이 반쯤 바뀐 상태를 본다. 배치 · 패널 포커스는 UI 가 그 전이를 보고 정한다.
         */
        ToggleEject,
        /**
         * Keep Simulation Changes — 메인 씬에서 고른 오브젝트의 지금 상태를 Stop 뒤에도 남기게 적는다(`EditorPlaySessionSubsystem::keepObjectState`). 적었으면 알림을 띄운다.
         * 고른 오브젝트는 적용할 때(게임 틱 시작) 읽는다 — UI 가 보낸 프레임과 적용 사이에 씬이 틱하지 않는다(UI 프레임 뒤 · 씬 틱 앞).
         */
        KeepSelectedChanges,
        Count,
    };

    /** @brief UI 명령 하나입니다 — 값만 든다(포인터 없음). 종류마다 쓰는 칸은 `EditorUICommandType` 에 적었다. */
    struct EditorUICommand
    {
        EditorUICommandType _type{ EditorUICommandType::None };
        EditorViewType      _view{ EditorViewType::Scene };
        uint8               _bStartAtCamera{ SW_FALSE };
        uint32              _width{ 0 };
        uint32              _height{ 0 };
        uint32              _stepFrameCount{ 0 };
        uint32              _targetID{ 0 }; ///< 미리보기 타깃 id(`EditorRenderViewSubsystem::allocatePreviewTarget`)

        static EditorUICommand makeFitViewTarget( EditorViewType view, uint32 width, uint32 height );
        static EditorUICommand makeFitPreviewTarget( uint32 targetID, uint32 width, uint32 height );
        static EditorUICommand makeFreePreviewTarget( uint32 targetID );
        static EditorUICommand makeStart( EditorPlaySessionMode mode, bool bStartAtCamera );
        static EditorUICommand makeStep( uint32 frameCount );
        /** @brief 칸이 없는 종류(Pause · Resume · Stop · ToggleEject · KeepSelectedChanges)입니다. */
        static EditorUICommand make( EditorUICommandType type );

        /**
         * @brief 이 명령을 엔진 상태에 적용합니다 — 게임 스레드만 부른다(`EditorUICommandQueueSubsystem::applyDue`).
         * @details 플레이 세션의 게임 스레드 열쇠(`EditorPlaySessionWriteKey`)를 만드는 입구다 — UI 쪽은 열쇠가 없어 세션을 바로 바꾸지 못하고 명령을 보낸다.
         */
        void apply() const;
    };

    /**
     * @class EditorUICommandQueueSubsystem
     * @brief UI → 게임 스레드 명령 큐입니다(`editor::EditorSubsystem::getSubsystem<EditorUICommandQueueSubsystem>()`). 넣기는 어느 스레드에서나, 꺼내기(`takeDue`)는 게임 스레드 하나만 한다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorUICommandQueueSubsystem final : public EditorSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "EditorUICommandQueueSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;
        /** @brief 적용하지 않은 명령을 버립니다(모듈 리로드 · 종료 — 적용할 엔진 상태가 내려간다). */
        void shutdownSubsystem() override;

        EditorUICommandQueueSubsystem();

        /** @brief 게임 틱 시작에 부른다 — `takeDue` 로 이번 프레임 차례의 명령을 꺼내 넣은 순서대로 적용합니다(호스트가 UI 프레임 뒤 · 씬 틱 앞에서 부르는 `ImGuiEditor::applyUICommands`). */
        void applyDue();
        /** @brief @p command 를 지금 에디터 범위의 큐에 넣습니다(UI 쪽 창구). 에디터 범위가 없으면 아무것도 하지 않습니다(컨텍스트 없이 도는 테스트 · 종료 정리). */
        static void postToEditor( const EditorUICommand& command );

    private:
        /** @brief 명령을 지금 모으는 프레임(`getCollectingFrame`)에 넣습니다 — 다음 `takeDue` 가 꺼냅니다. 큐가 차면 오류를 남기고 false 입니다. */
        FUNCTION( TestCallable )
        bool post( const EditorUICommand& command );
        /** @brief 명령을 프레임 @p frame 에 적용하도록 넣습니다. 그 번호의 `takeDue`(이미 지났으면 다음 `takeDue`)가 넣은 순서대로 꺼냅니다. */
        FUNCTION( TestCallable )
        bool postAt( const EditorUICommand& command, uint32 frame );
        /** @brief 지금 명령을 모으는 프레임 번호입니다(1 부터). 다음 `takeDue` 가 이 번호까지를 꺼내고 하나 올린다. */
        FUNCTION( TestCallable )
        uint32 getCollectingFrame() const { return _collectingFrame.load( std::memory_order_acquire ); }
        /**
         * @brief 게임 틱 시작 — 지금 프레임 번호까지의 명령을 넣은 순서대로 @p outList 에 담고(비운 뒤) 번호를 하나 올립니다. 뒤 번호 칸은 남깁니다.
         * @details 번호를 먼저 올린다 — 올리기 전에 번호를 읽고 꺼낸 뒤에 넣은 명령은 지난 번호라 다음 `takeDue` 가 꺼낸다(잃지 않는다).
         */
        FUNCTION( TestCallable )
        void takeDue( vector<EditorUICommand>& outList );

    private:
        /** @brief 큐 칸 — 명령과 적용할 프레임 번호입니다. */
        struct QueuedCommand
        {
            EditorUICommand _command{};
            uint32          _frame{ 0 };
        };

        static constexpr uint32 kCapacity = 256; ///< 한 프레임의 UI 명령은 많아야 몇 개다(뷰 둘 · 플레이 단추 하나). 차면 UI 쪽 결함이다

        atomic<uint32> _collectingFrame; ///< 지금 명령을 모으는 프레임 번호(`getCollectingFrame`). `takeDue` 가 올린다
        PROPERTY( NoSave )
        atomic<uint32>                            _droppedCount;
        ConcurrentQueue<QueuedCommand, kCapacity> _queue;
        vector<QueuedCommand>                     _listTaken; ///< 큐에서 꺼낸 칸 — 뒤 번호 칸은 그 프레임의 `takeDue` 까지 넣은 순서대로 남는다(게임 스레드만 만진다)
        vector<EditorUICommand>                   _listDue;   ///< `applyDue` 가 꺼낸 이번 프레임 명령(프레임마다 재사용, 게임 스레드만 만진다)
    };
} // namespace sw::editor
