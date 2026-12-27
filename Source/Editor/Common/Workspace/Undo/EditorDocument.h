/**
 * @file Editor/Common/Workspace/Undo/EditorDocument.h
 * @brief 에디터 문서 하나의 되돌리기 기록 · 디스크 기준 · 미저장 판정입니다(ImGui 없음).
 * @details 활성 씬(`EditorWorkspaceSubsystem::getSceneDocument` — 메인 스택) · 문서 패널(`EditorDocumentPanelBase`) · 메시 모디파이어 세션이 하나씩 든다. 미저장은 스택의 판 번호가 저장 지점과 다른 것 하나로만 본다.
 *          언리얼은 패키지마다 dirty 를 두고 저장 대화가 dirty 패키지를 모은다. Godot `EditorUndoRedoManager` 는 문서마다 history 와 저장한 판을 둔다.
 *          스택과 쓰기 문을 문서마다 한 벌로 묶는 Godot 쪽을 따른다.
 */
#pragma once
#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"

namespace sw::editor
{
    /** @class EditorDocument @brief 파일 머리말 참고. 옮기거나 복사하지 않는다(스택의 생존 표지 · 단계 주인 구독이 주소를 든다). */
    class EditorDocument final
    {
    public:
        /** @brief 빈 기록으로 시작합니다. 한도는 설정 값이다(`EditorUndoHistorySubsystem::makeConfiguredLimit`). */
        explicit EditorDocument( const UndoBufferLimit& limit )
            : _stack{ limit }
            , _writer{ AssetWriteBaseline::Captured }
        {
        }
        EditorDocument( const EditorDocument& )            = delete;
        EditorDocument& operator=( const EditorDocument& ) = delete;

        /** @brief 이 문서의 되돌리기 스택입니다. 창에 포커스가 오면 Ctrl+Z 가 이리 간다(`EditorPanel::findPanelCommandStack`). */
        CommandStack&       getStack() { return _stack; }
        const CommandStack& getStack() const { return _stack; }
        /** @brief 이 문서가 읽은(쓴) 파일의 기준을 든 쓰기 문입니다. */
        AssetWriter&       getWriter() { return _writer; }
        const AssetWriter& getWriter() const { return _writer; }

        /** @brief 저장한 뒤 바뀐 것이 있으면 true 입니다(판 번호 != 저장 지점). */
        bool isUnsaved() const { return _stack.isAtSavePoint() == false; }
        /** @brief 지금 상태를 저장한 상태로 삼습니다. 저장에 성공한 직후 · 디스크와 같아진 직후에 부른다. */
        void markSaved() { _stack.markSavePoint(); }
        /** @brief 되돌리기 기록 없이 문서를 바꿨습니다. 다음 저장까지 미저장이다(`CommandStack::markUnsaved`). */
        void markUnsaved() { _stack.markUnsaved(); }

    private:
        CommandStack _stack;
        AssetWriter  _writer;
    };
} // namespace sw::editor
