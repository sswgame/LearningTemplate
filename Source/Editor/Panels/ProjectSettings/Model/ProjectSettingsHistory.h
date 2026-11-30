/**
 * @file ProjectSettingsHistory.h
 * @brief 프로젝트 설정 창에서 형식 페이지의 그리드 편집 · 기본값 되돌리기를 창 스택에 올리는 기록입니다(감사 E-13, ImGui 없음).
 * @details 형식 페이지는 인스턴스의 전체 글(`ProjectSettingsDocument::captureText`)을 구간마다 한 단계로 쥔다. 그리드가 인스턴스를 먼저 고친 뒤 알리므로 편집 앞 글을 이 기록이 들고 있어야 한다.
 *          표 문서(`ProjectSettingsJSONDocument`)는 같은 창 스택에 자기 단계를 바로 올린다. 명령 스택은 작업 공간 형식이라 패널 뷰는 이 형식만 본다(`Config/Rules/Layers/EditorLayers.toml`).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/Workspace/Undo/EditInteraction.h"

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    class EditorStateTextHistory;
    struct ProjectSettingsPage;

    /** @brief 단계가 문서를 움직인 뒤 부르는 처리기입니다 — 패널이 초안 · 미저장 표시를 맞춘다. */
    SW_DECLARE_DELEGATE( void, ProjectSettingsMovedDelegate, ProjectSettingsPage& page );

    /**
     * @class ProjectSettingsHistory
     * @brief 설정 페이지 편집 단계의 스택입니다. 단계는 페이지를 가리키므로 페이지를 다시 만들거나 파일로 되돌리면 비운다(`clear`).
     */
    class ProjectSettingsHistory
    {
    public:
        /** @brief 단계를 @p stack(패널 문서의 스택)에 올립니다. 스택은 이 기록보다 오래 산다. */
        explicit ProjectSettingsHistory( CommandStack& stack );
        ~ProjectSettingsHistory();
        ProjectSettingsHistory( const ProjectSettingsHistory& )            = delete;
        ProjectSettingsHistory& operator=( const ProjectSettingsHistory& ) = delete;

        /** @brief 형식 페이지 @p page 의 편집을 기록합니다(고른 페이지가 바뀔 때 부른다 — 지금 글이 기준이다). 표 페이지 · 열지 못한 페이지는 글 기록이 없다. */
        void selectPage( ProjectSettingsPage& page, const ProjectSettingsMovedDelegate& onMoved );
        /** @brief 고른 형식 페이지를 고쳤습니다. @p interaction 이 Continuous 면 놓을 때(`flush`) 한 단계다. */
        void notifyEdited( string_view label, EditInteraction interaction );
        /** @brief 쥔 편집이 있고 위젯이 풀렸으면 한 단계로 올립니다. */
        void flush( EditInteraction interaction );
        /** @brief 이 기록이 올린 단계를 모두 뺍니다(표 문서의 단계는 남는다). 글 기록의 대상도 놓는다 — 이어 고칠 페이지는 다시 `selectPage` 한다. */
        void clear();

    private:
        unique_ptr<EditorStateTextHistory> _pHistory;
    };
} // namespace sw::editor
