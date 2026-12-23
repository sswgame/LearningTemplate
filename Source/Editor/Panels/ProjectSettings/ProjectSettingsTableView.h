/**
 * @file ProjectSettingsTableView.h
 * @brief 프로젝트 설정 창의 표 페이지(반사 형식 없는 설정 JSON)를 그립니다. 키 열 + 값 칸은 프로퍼티 그리드와 같은 모양이고, 배열은 `+ Add` · `x`, 객체는 키 칸에 치고 Enter 로 더합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Editor/Common/Widgets/Model/EditorTextFieldDraft.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class ProjectSettingsJSONDocument;

    /**
     * @class ProjectSettingsTableView
     * @brief 표 문서 하나를 트리 행으로 그리고 편집을 문서에 넣습니다. 더하기 · 빼기는 행을 다 그린 뒤에 적용한다(그리는 중에 자식 목록을 바꾸지 않는다 — `EditorPropertyGrid` 와 같다).
     * @details 글은 칸에서 바로 반영하고, 수는 고치는 동안 초안에 두었다가 칸을 떠날 때 검사해 넣는다 — 치는 도중의 `0.` · `-` 를 거절해 글자가 사라지지 않게 한다.
     *          자체 테스트 표식은 `projectsettings.table.<키 경로>`(경로는 점으로 잇고 배열 원소는 번호) · `….add` · `….remove` 다.
     */
    class ProjectSettingsTableView
    {
    public:
        ProjectSettingsTableView();

        /** @brief @p document 를 그립니다. 값을 바꿨으면 true 입니다. 넣지 못한 수 글이 있으면 @p outStatus 에 그 이유를 적는다. */
        bool draw( ProjectSettingsJSONDocument& document, string& outStatus );
        /** @brief 다른 페이지를 고르거나 되돌릴 때 초안을 버립니다. */
        void resetDraft();

    private:
        ENUM()
        enum class PendingEdit : uint8
        {
            None,
            AddItem,
            AddMember,
            Remove,
        };

        /** @brief 노드 하나를 그립니다. @p pathPart 를 `_path` 에 덧붙여 그리고 돌아오기 전에 되돌린다(행마다 경로 글을 새로 짓지 않는다). */
        void drawNode( ProjectSettingsJSONDocument& document, uint32 node, const utf8* pLabel, string_view pathPart, uint32 parentNode, size_t childIndex );
        /** @brief 배열 · 객체 노드를 트리 노드로 그리고, 열렸으면 자식을 그립니다. 트리 범위가 이 함수 안에서 닫혀 부르는 쪽의 `PopID` 앞에 짝이 맞는다. */
        void drawBranch( ProjectSettingsJSONDocument& document, uint32 node, const utf8* pLabel, uint32 parentNode, size_t childIndex );
        void drawLeaf( ProjectSettingsJSONDocument& document, uint32 node );
        void drawRemoveButton( const ProjectSettingsJSONDocument& document, uint32 parentNode, size_t childIndex );
        bool applyPendingEdit( ProjectSettingsJSONDocument& document );
        /** @brief 수 초안을 넣은 결과 @p result 를 이번 그리기에 반영합니다(넣었으면 바뀜, 수가 아니면 상태 글). */
        void applyDraftResult( const expected<bool>& result );

    private:
        EditorTextFieldDraft _numberDraft;  ///< 고치는 중인 수 칸의 초안(칸 id 는 ImGui id)
        EditorTextFieldDraft _newKeyDraft;  ///< 치는 중인 "새 키" 칸의 글(한 번에 하나만 친다 — 객체마다 버퍼를 두지 않는다. Enter 나 칸을 떠날 때 더한다)
        string               _pendingKey;   ///< 더할 객체 멤버 키
        string               _status;       ///< 이번 그리기의 상태 글(넣지 못한 수)
        string               _path;         ///< 지금 그리는 노드의 키 경로(점으로 잇는다). 그리는 동안 `drawNode` 가 덧붙이고 되돌린다
        string               _leafText;     ///< 글 칸이 고치는 사본(프레임마다 새로 할당하지 않고 용량을 다시 쓴다)
        uint32               _pendingNode;  ///< 더하기 · 빼기의 대상 컨테이너
        size_t               _pendingIndex; ///< 뺄 자식 번호
        uint32               _activeNode;   ///< 입력 중인 말단(화면 밖이어도 그린다), 없으면 `kNoNode`
        PendingEdit          _pendingEdit;
        uint8                _bEdited : 1; ///< 이번 그리기에 글 · 불을 바꿨다

        static constexpr uint32 kNoNode = ~0u;
    };
} // namespace sw::editor
