/**
 * @file EditorStateTextHistory.h
 * @brief 글로 담을 수 있는 상태의 되돌리기입니다. 편집 구간 하나(`DocumentEditTransaction`)를 바뀐 가운데 글만 쥔 한 단계로 올립니다(ImGui 없음).
 * @details 에셋 문서 패널(`EditorDocumentPanel` — 문서 글)과 상태 패널(프로젝트 설정 · 환경설정 · 전역 변수 — 대상의 상태 글)이 함께 쓴다. 두 패널이 알림 → 구간 → 기록 차례를 따로 짜면
 *          쥔 구간의 미저장 판정 · 상호작용 쥐기가 갈린다. 언리얼은 설정 객체도 `FScopedTransaction` 안에서 고쳐 같은 Ctrl+Z 로 되돌린다.
 *          단계는 자기 대상의 함수를 값으로 쥐므로 다른 대상을 고른 뒤 되돌려도 그 편집이 있던 대상으로 돌아간다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/DocumentEditTransaction.h"
#include "Editor/Common/Workspace/Undo/UndoRecorder.h"

namespace sw::editor
{
    /**
     * @struct EditorStateTextSource
     * @brief 되돌리기 대상 하나입니다. 지금 상태 글을 만드는 함수와 그 글을 적용하는 함수입니다. 단계가 값으로 쥐므로 대상(페이지)이 사라지면 기록을 비운다(`clear`).
     * @details `_restore` 는 적용했으면 true 다. 읽지 못하면 대상을 그대로 두고 false 를 돌려준다 — 단계가 그 답을 스택에 넘겨 위치를 옮기지 않는다(`UndoRecorder::push`).
     */
    struct EditorStateTextSource
    {
        Delegate<string()>            _capture{};
        Delegate<bool( string_view )> _restore{};
    };

    /** @class EditorStateTextHistory @brief 파일 머리말 참고. */
    class SW_EDITOR_API EditorStateTextHistory final
    {
    public:
        /** @brief 지금 위젯을 끄는 중인지 답합니다. 패널은 `EditorWidgets::getEditInteraction` 을, 테스트는 자기 값을 건다. */
        using InteractionDelegate = Delegate<EditInteraction()>;

        /**
         * @brief 단계를 @p stack(문서 패널의 스택 — `EditorDocumentPanelBase::getDocumentCommandStack`)에 올립니다. 스택은 이 기록보다 오래 산다.
         * @param readInteraction 편집 알림 · `flush` 가 구간을 쥘지 정할 때 읽습니다. Model 은 상호작용을 넘기지 않는다.
         */
        EditorStateTextHistory( CommandStack& stack, InteractionDelegate readInteraction );
        EditorStateTextHistory( const EditorStateTextHistory& )            = delete;
        EditorStateTextHistory& operator=( const EditorStateTextHistory& ) = delete;

        /** @brief Ctrl+Z 가 갈 스택입니다(`EditorPanel::findPanelCommandStack`). */
        CommandStack& getStack() { return _recorder.getStack(); }
        /**
         * @brief Model 이 상태를 고친 뒤 알리는 창구입니다(`DocumentEditRecorder::edit` · `notifyEdited`).
         * @details 저장 방식(지금 대상의 상태 글 전 · 후)은 이 기록이 정한다. 글은 구간의 시작과 끝에만 만든다(`DocumentEditTransaction`). 글이 같으면 아무것도 올리지 않는다.
         */
        const DocumentEditRecorder& getEditRecorder() const { return _editRecorder; }
        /** @brief 편집할 대상을 @p source 로 바꿉니다. 쥔 편집이 있으면 먼저 앞 대상의 단계로 올리고, 새 대상의 지금 글이 기준이 된다. */
        void selectSource( const EditorStateTextSource& source );
        /** @brief 쥔 구간이 있고 위젯이 풀렸으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush();
        /** @brief 위젯을 끄는 동안의 편집 구간을 쥐고 있으면 true 입니다. 쥔 편집은 문서를 이미 바꿨으므로 미저장이다. */
        [[nodiscard]] bool isHolding() const { return _recorder.isHolding(); }
        /** @brief 지금 대상을 기록 밖에서 고쳤거나(파일로 되돌리기 · 다시 읽기 · 되돌리기 단계) 대상을 새로 읽었습니다. 기준 글을 다시 잡고 쥔 구간을 놓는다. */
        void resetBaseline();
        /** @brief 이미 적용한 편집 @p edit(전 · 후 글)을 지금 대상의 한 단계로 올립니다. 알림을 거치지 않고 글을 바꾼 길(자동 저장 사본 복원)이 쓴다. */
        void recordEdit( const DocumentEdit& edit );
        /**
         * @brief 글이 아닌 기록(표 문서의 노드 기록 · 현지화 레코드)을 움직이는 단계를 같은 스택에 올립니다. 편집한 차례대로 되돌아가게 한 스택을 쓴다.
         * @param heldBytes 두 단계가 함께 쥔 자료의 바이트입니다(되돌리기 바이트 한도가 센다). 다른 곳의 기록을 가리키기만 하면 0 이다.
         */
        void pushStep( string_view label, const Delegate<bool()>& undo, const Delegate<bool()>& redo, uint64 heldBytes );
        /** @brief 이 기록이 올린 단계를 스택에서 모두 빼고 대상을 놓습니다(같은 스택의 다른 단계는 남는다). */
        void clear();

    private:
        void notifyEdited( string_view label );
        void finishSpan( EditInteraction interaction );

    private:
        UndoRecorder            _recorder; ///< 단계를 올리고 쥔 구간 동안 되돌리기를 거절한다(감사 E-2). 맨 앞 — 마지막에 사라지며 `this` 를 쥔 단계를 뺀다
        DocumentEditTransaction _span;
        EditorStateTextSource   _source;
        InteractionDelegate     _readInteraction;
        DocumentEditRecorder    _editRecorder; ///< `getEditRecorder` — 알림을 `notifyEdited` 로 보낸다
    };
} // namespace sw::editor
