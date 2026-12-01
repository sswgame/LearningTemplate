/**
 * @file EditorStateTextHistory.h
 * @brief 에셋 문서가 없는 상태 패널(프로젝트 설정 · 환경설정)의 되돌리기입니다 — 상태를 글로 담아 편집 구간 하나를 한 단계로 올립니다(ImGui 없음).
 * @details 에셋 문서 패널은 `EditorDocumentPanel` 이 문서 글로 같은 일을 한다. 상태 패널은 대상이 여럿(설정 페이지 · 섹션)이고 파일이 아니라 리플렉션 인스턴스라
 *          그 길을 쓸 수 없어 그리드 편집 · 기본값 되돌리기가 기록 없이 남았다. 언리얼은 설정 객체도 `FScopedTransaction` 안에서 고쳐 같은 Ctrl+Z 로 되돌린다.
 *          단계는 자기 대상의 복원 함수를 값으로 쥐므로 다른 대상을 고른 뒤 되돌려도 그 편집이 있던 대상으로 돌아간다.
 */
#pragma once
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/TypeAliases.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/DocumentEditSpan.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

namespace sw::editor
{
    /**
     * @struct EditorStateTextSource
     * @brief 되돌리기 대상 하나입니다 — 지금 상태 글을 만드는 함수와 그 글을 적용하는 함수입니다. 단계가 값으로 쥐므로 대상(페이지)이 사라지면 기록을 비운다(`clear`).
     */
    struct EditorStateTextSource
    {
        Delegate<string()>            _capture{};
        Delegate<void( string_view )> _restore{};
    };

    /** @class EditorStateTextHistory @brief 파일 머리말 참고. */
    class SW_EDITOR_API EditorStateTextHistory final
    {
    public:
        /** @brief 지금 위젯을 끄는 중인지 답합니다. 패널은 `EditorWidgets::getEditInteraction` 을, 테스트는 자기 값을 건다. */
        using InteractionDelegate = Delegate<EditInteraction()>;

        /**
         * @brief 단계를 @p stack(문서 패널의 스택 — `EditorDocumentPanelBase::getDocumentCommandStack`)에 올립니다. 스택은 이 기록보다 오래 산다.
         * @param readInteraction 편집 알림 · `flush` 가 구간을 쥘지 정할 때 읽습니다. 에셋 문서 패널이 알림마다 위젯 상태를 읽는 것과 같은 자리라, Model 은 상호작용을 넘기지 않는다.
         */
        EditorStateTextHistory( CommandStack& stack, InteractionDelegate readInteraction );
        ~EditorStateTextHistory();
        EditorStateTextHistory( const EditorStateTextHistory& )            = delete;
        EditorStateTextHistory& operator=( const EditorStateTextHistory& ) = delete;

        /** @brief Ctrl+Z 가 갈 스택입니다(`EditorPanel::findPanelCommandStack`). */
        CommandStack& getStack() { return _stack; }
        /**
         * @brief Model 이 상태를 고친 뒤 알리는 창구입니다(`DocumentEditRecorder::edit` · `notifyEdited`). 에셋 문서 Model 과 같은 입구다.
         * @details 저장 방식(지금 대상의 상태 글 전 · 후)은 이 기록이 정한다. 글은 구간의 시작과 끝에만 만든다(`DocumentEditSpan`). 글이 같으면 아무것도 올리지 않는다.
         */
        const DocumentEditRecorder& getEditRecorder() const { return _recorder; }
        /** @brief 편집할 대상을 @p source 로 바꿉니다. 쥔 편집이 있으면 먼저 앞 대상의 단계로 올리고, 새 대상의 지금 글이 기준이 된다. */
        void selectSource( const EditorStateTextSource& source );
        /** @brief 쥔 구간이 있고 위젯이 풀렸으면 한 단계로 올립니다. 패널이 그리기마다 부른다. */
        void flush();
        /** @brief 위젯을 끄는 동안의 편집 구간을 쥐고 있으면 true 입니다. */
        [[nodiscard]] bool isHolding() const { return _span.isHolding(); }
        /** @brief 지금 대상을 기록 밖에서 고쳤습니다(파일로 되돌리기) — 기준 글을 다시 잡는다. */
        void resetBaseline();
        /**
         * @brief 글이 아닌 기록(표 문서의 노드 기록 · 현지화 레코드)을 움직이는 단계를 같은 스택에 올립니다 — 편집한 차례대로 되돌아가게 한 스택을 쓴다.
         * @param heldBytes 단계가 쥔 자료의 바이트입니다(되돌리기 바이트 한도가 센다). 다른 곳의 기록을 가리키기만 하면 0 이다.
         */
        void pushStep( string_view label, const Delegate<void()>& undo, const Delegate<void()>& redo, uint64 heldBytes );
        /** @brief 이 기록이 올린 단계를 스택에서 모두 빼고 대상을 놓습니다(같은 스택의 다른 단계는 남는다). */
        void clear();

    private:
        void     notifyEdited( string_view label );
        void     finishSpan( EditInteraction interaction );
        void     record( const DocumentEdit& edit );
        void     syncInteraction();
        UndoStep makeRestoreStep( const shared_ptr<const string>& pText );

    private:
        CommandStack&                _stack;       ///< 문서 패널의 스택(빌려 쓴다)
        unique_ptr<UndoStepOwner>    _pOwner;      ///< 단계의 주인 — 바꾸거나 사라지면 그 단계가 스택에서 빠진다
        CommandStackInteractionScope _interaction; ///< 구간을 쥔 동안 되돌리기를 거절한다(감사 E-2)
        DocumentEditSpan             _span;
        EditorStateTextSource        _source;
        InteractionDelegate          _readInteraction;
        DocumentEditRecorder         _recorder; ///< `getEditRecorder` — 알림을 `notifyEdited` 로 보낸다
    };
} // namespace sw::editor
