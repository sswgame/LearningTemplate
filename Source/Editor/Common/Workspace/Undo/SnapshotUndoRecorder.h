/**
 * @file SnapshotUndoRecorder.h
 * @brief 편집 모델의 스냅샷 편집을 명령 스택(`CommandStack`)에 올리는 기록기입니다. `EditorDocumentState` 가 든다(형식 없는 절반 — 헤더가 스택 형식을 끌지 않는다).
 * @details 예전에는 모델마다 자기 스냅샷 스택(`EditSnapshotHistory`)을 들어 Ctrl+Z · History 창 · 바이트 한도 · 열린 상호작용 거절이 닿지 않았고, 창의 Undo 단추만 그 기록을 움직였다.
 *          지금은 모든 편집이 명령 스택의 명령이다 — 모델은 만들 때 받은 스택(문서 패널의 `EditorDocumentPanel::getDocumentCommandStack`, 테스트는 자기 스택)에 올린다.
 *          언리얼 트랜잭션 버퍼 · 유니티 Undo 는 하나이고 Godot 은 문서마다 history 를 둔다 — 문서 스택 하나인 Godot 쪽과 같다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/Workspace/Undo/EditInteraction.h"

namespace sw
{
    class CommandStack;
    class CommandStackInteractionScope;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;
    class UndoStepOwner;

    /**
     * @class SnapshotUndoRecorder
     * @brief 명령 하나(되돌리기 · 다시 하기)를 스택에 올리고, 같은 키의 연속 편집(끌기)을 한 단계로 합칩니다. 사라지거나 비우면 자기 명령을 스택에서 뺍니다.
     */
    class SW_EDITOR_API SnapshotUndoRecorder final
    {
    public:
        ~SnapshotUndoRecorder();
        SnapshotUndoRecorder( const SnapshotUndoRecorder& )            = delete;
        SnapshotUndoRecorder& operator=( const SnapshotUndoRecorder& ) = delete;

        /** @brief 명령을 @p stack(문서 패널의 스택)에 올립니다. 스택은 이 기록기보다 오래 산다. 스택 없이는 만들 수 없다(묶지 않으면 Ctrl+Z · History 창이 닿지 않는 자기 스택에 쌓였다). */
        explicit SnapshotUndoRecorder( CommandStack& stack );

        /**
         * @brief @p coalesceKey 가 비어 있지 않고 방금 올린 명령의 키와 같으며 그 명령이 스택의 맨 위면 true 입니다 — 새 명령 없이 그 명령이 이 편집까지 되돌린다.
         * @details 그 사이 다른 모델이 같은 스택에 올렸거나 되돌리기가 지나갔거나 그 명령에서 저장했으면 합치지 않는다.
         */
        [[nodiscard]] bool canCoalesce( string_view coalesceKey );
        /** @brief 명령을 올리고 새 편집 단계로 갑니다(`getEditStep`). @p heldBytes 는 단계가 쥔 자료의 바이트입니다(되돌리기 바이트 한도가 센다). */
        void push( string_view label, string_view coalesceKey, const Delegate<void()>& undo, const Delegate<void()>& redo, uint64 heldBytes );
        /** @brief 끌기가 끝났음을 알립니다. 다음 편집은 같은 키여도 새 명령입니다. */
        void endCoalescing();
        /** @brief 방금 올린 명령이 맨 위면 되돌리고 다시 하기에서도 지웁니다 — 편집을 거절해 없던 일로 할 때 씁니다. */
        void cancelLast();
        /** @brief 이 기록기가 올린 명령을 스택에서 모두 뺍니다(다른 모델의 명령은 남는다). */
        void clear();
        /** @brief 명령이 올라가는 스택입니다. 되돌리기 · 다시 하기는 이 스택에만 있다(기록기에 두면 스택을 나눠 쓸 때 남의 맨 위 명령을 되돌린다). */
        CommandStack& getStack() const { return _stack; }

        /**
         * @brief 이 기록기 문서의 지금 편집 단계 번호입니다. 새 편집(`push`)마다 새 번호이고, 이 기록기의 명령을 되돌리거나 다시 하면 그 명령 앞 · 뒤 번호로 돌아간다.
         * @details 저장 지점은 스택이 아니라 이 번호로 둔다. 창 하나에 파일 여럿이 스택 하나를 쓰면(캐릭터 편집 창) 스택 판 번호로는 파일을 가를 수 없다.
         *          언리얼은 트랜잭션 버퍼 하나에 패키지마다 dirty 를, Godot `EditorUndoRedoManager` 는 history 마다 저장한 판을 둔다 — 파일마다 저장 지점을 두는 쪽이다.
         */
        uint64 getEditStep() const { return _editStep; }
        /** @brief 이 기록기의 명령이 상태를 @p editStep 의 것으로 넣었습니다(명령의 undo · redo 가 부른다). 끌기 합치기도 끊는다. */
        void enterEditStep( uint64 editStep );
        /** @brief @p editStep 을 저장 지점으로 삼습니다. 비동기 저장은 맡길 때의 번호를 넘긴다. */
        void markSavedAt( uint64 editStep ) { _savedEditStep = editStep; }
        /** @brief 지금 단계를 저장 지점으로 삼습니다(읽은 직후 · 저장 직후). */
        void markSaved() { _savedEditStep = _editStep; }
        /** @brief 기록 없이 문서를 바꿨습니다. 새 단계로 가서 다음 저장까지 미저장이다. */
        void markUnsaved();
        /** @brief 지금 단계가 저장 지점이 아니면 true 입니다. 같은 값으로 고쳐 써도 편집 한 번은 미저장이다(언리얼 · Godot 과 같다). */
        [[nodiscard]] bool isUnsaved() const { return _editStep != _savedEditStep; }

        // --- 편집 창구(`DocumentEditRecorder::edit`) ------------------------------------------------------------------

        /** @brief 지금 위젯 · 기즈모를 끄는 중인지 답합니다. 패널은 `EditorWidgets::getEditInteraction`(기즈모가 있으면 그 상태도)을, 테스트는 자기 값을 건다. */
        using InteractionDelegate = Delegate<EditInteraction()>;
        /**
         * @brief 창구가 부를 스냅숏 쪽 일입니다 — @p captureBefore 는 편집 전 값을 잡고, @p pushBefore 는 잡은 값을 이름과 함께 한 단계로 올린다.
         * @param readInteraction 끄는 구간을 쥘지 정할 때 읽습니다. 묶지 않으면 편집마다 한 단계다(끌기가 없는 초안 문서).
         */
        void bindEdit( Delegate<void()> captureBefore, Delegate<void( string_view )> pushBefore, InteractionDelegate readInteraction );
        /**
         * @brief Model 의 편집 함수가 쓰는 창구입니다. `edit` 이 mutate 앞에서 전 값을 잡고, 바뀌었으면 단계로 올린다.
         * @details 끄는 중(Continuous)이면 구간을 쥐고 올리지 않는다 — 구간의 전 값은 첫 편집의 것이고 `flush` 가 위젯을 놓은 뒤 한 단계로 올린다.
         *          합치기 키 문자열 대신 구간이라 끌기 한 번이 한 단계다(언리얼이 누를 때 `FScopedTransaction` 을 열고 뗄 때 닫는 것, Godot `MERGE_ENDS`).
         */
        const DocumentEditRecorder& getEditRecorder() const { return *_pEditRecorder; }
        /** @brief 쥔 구간이 있고 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush();
        /** @brief 끄는 구간을 쥐고 있으면 true 입니다(쥔 동안 이 스택은 되돌리기를 거절한다). */
        [[nodiscard]] bool isHolding() const { return _bHolding != 0; }

    private:
        void beginEdit();
        void finishEdit( string_view label );
        void pushHeld( string_view label );
        void releaseHold();

    private:
        CommandStack&                            _stack;         ///< 명령을 올릴 스택(문서 패널의 것)
        unique_ptr<UndoStepOwner>                _pOwner;        ///< 올린 명령의 주인. 바꾸면 앞 주인의 명령이 스택에서 빠진다
        unique_ptr<DocumentEditRecorder>         _pEditRecorder; ///< `getEditRecorder` — 헤더가 창구를 값으로 들면 View 가 막힌 헤더를 끈다
        unique_ptr<CommandStackInteractionScope> _pInteraction;  ///< 구간을 쥔 동안 되돌리기를 거절한다
        Delegate<void()>                         _captureBefore;
        Delegate<void( string_view )>            _pushBefore;
        InteractionDelegate                      _readInteraction;
        string                                   _heldLabel; ///< 쥔 구간의 되돌리기 이름(구간의 마지막 편집)
        string                                   _lastCoalesceKey;
        uint64                                   _lastVersion;   ///< 방금 올린 명령의 판 번호(`CommandStack::getVersion`). 없으면 0 이다(명령의 번호는 1 부터)
        uint64                                   _editStep;      ///< `getEditStep`
        uint64                                   _savedEditStep; ///< 저장 지점의 편집 단계 번호
        uint64                                   _nextEditStep;  ///< 다음 편집에 매길 번호(늘기만 한다)
        uint8                                    _bHolding : 1;  ///< 끄는 구간을 쥐고 있다
        [[maybe_unused]] uint8                   _reserved : 7;
    };
} // namespace sw::editor
