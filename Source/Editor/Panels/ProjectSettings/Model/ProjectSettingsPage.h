/**
 * @file ProjectSettingsPage.h
 * @brief 프로젝트 설정 창의 파일 하나와 그 편집 상태입니다. ImGui 없이 값만 다룹니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsDocument.h"
#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsEntry.h"
#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsJSONDocument.h"

namespace sw::editor
{
    class AssetWriter;

    /** @brief 감시 값이 읽는 지난 프레임의 값입니다. 패널 인스턴스는 감시 값에서 보이지 않으므로 에디터 범위의 상태 저장소가 소유한다(`ProjectSettingsPage::getWatchValues`). */
    struct ProjectSettingsWatchValues
    {
        uint32 _pageCount{ 0 };
        uint32 _selectedKeyCount{ 0 };
        uint32 _dirtyPageCount{ 0 };
    };

    /**
     * @struct ProjectSettingsPage
     * @brief 목록의 파일 하나입니다. 처음 고를 때 엽니다. 저장 · 되돌리기 · 기본값이 저장하지 않은 표시를 함께 맞춥니다.
     */
    struct ProjectSettingsPage
    {
        ProjectSettingsEntry        _entry;
        ProjectSettingsDocument     _document;      ///< 반사 형식 페이지의 문서
        ProjectSettingsJSONDocument _tableDocument; ///< 표 페이지(`ProjectSettingsEntry::isTable`)의 문서
        DiskPath                    _absolutePath;
        uint8                       _bOpened    : 1;
        uint8                       _bTypeFound : 1;

        /**
         * @brief 두 문서의 되돌리기를 @p stack(창 문서의 스택)에 올립니다. 창의 페이지는 모두 이 스택 하나를 쓰고, 미저장은 문서마다 편집 단계 번호로 가른다.
         * @param readInteraction 두 문서의 편집 구간이 읽는 위젯 상호작용입니다(`ProjectSettingsDocument::InteractionDelegate`).
         */
        ProjectSettingsPage( CommandStack& stack, const ProjectSettingsDocument::InteractionDelegate& readInteraction )
            : _entry{}
            , _document{ stack, readInteraction }
            , _tableDocument{ stack, readInteraction }
            , _absolutePath{}
            , _bOpened{ SW_FALSE }
            , _bTypeFound{ SW_FALSE }
        {
        }

        /** @brief 파일을 열고 그 내용을 @p writer(창의 쓰기 문 — 페이지마다 여는 때가 달라 여기서 적는다)의 기준으로 적습니다. 형식을 찾지 못하면(표는 읽지 못하거나 JSON 이 틀리면) `_bTypeFound` 를 내립니다. */
        void open( AssetWriter& writer );
        /** @brief 연 문서에 저장하지 않은 편집이 있으면 true 입니다. */
        [[nodiscard]] bool isUnsaved() const { return _bOpened && ( _entry.isTable() ? _tableDocument.isUnsaved() : _document.isUnsaved() ); }
        /** @brief 파일에 쓰고 호스트에 알립니다. 호스트가 반영했으면 @p outApplied 가 true 입니다. 쓰지 못하거나 연 뒤 밖에서 바뀐 파일이면(알린다 — 다시 저장하면 덮는다) false 이고 미저장은 그대로입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, bool& outApplied );
        /** @brief 저장하면 쓸 값의 글입니다(자동 저장 사본) — 반사 형식은 기본값과 다른 값의 글, 표는 파일 글입니다. 열리지 않았으면 오류입니다. */
        [[nodiscard]] expected<string> tryMakeText() const;
        /** @brief 사본 글 @p text(`tryMakeText`)를 저장하지 않은 편집으로 입힙니다. 열리지 않았으면 먼저 엽니다. 읽지 못하면 false 이고 값은 그대로입니다. */
        [[nodiscard]] bool restoreText( AssetWriter& writer, string_view text );
        /** @brief 파일 내용으로 되돌립니다. 결과는 문서의 상태로 보입니다. */
        void revert( AssetWriter& writer );
        /** @brief 모든 값을 기본값으로 바꿉니다. 저장해야 파일에 씁니다. 표 페이지는 기본값이 없어 아무것도 하지 않습니다. */
        void resetToDefault();

        /** @brief 지금 값의 키 수입니다 — 반사 형식은 기본값과 다른 말단 키, 표는 말단 값 수(감시 값 `Editor.ProjectSettingsKeyCount`). 열리지 않았으면 0 입니다. */
        [[nodiscard]] uint32 countKeys() const;

        /** @brief 저장하지 않은 쪽이 하나라도 있으면 true 입니다. */
        static bool hasUnsaved( const vector<unique_ptr<ProjectSettingsPage>>& listPage );
        /**
         * @brief 창의 목록을 다시 만듭니다(@p outListPage 를 비우고 채운다): 활성 팩의 `<Engine>` 요소가 맨 앞, 다음은 설정 테이블이 파일에서 읽은 설정(`ProjectSettingsEntry::collectLoaded`),
         *        끝은 형식 페이지가 들지 않은 `Config/` 의 나머지 JSON 표입니다(`ProjectSettingsEntry::collectTables`).
         * @details 팩 폴더를 찾지 못했거나 설정 관리자가 없으면 그 페이지를 만들지 않고 오류를 남긴다(빈 루트에 이어 붙이면 작업 폴더의 파일을 열고 쓴다).
         */
        static void collectPages( CommandStack& stack, const ProjectSettingsDocument::InteractionDelegate& readInteraction, vector<unique_ptr<ProjectSettingsPage>>& outListPage );
        /** @brief 에디터 범위의 감시 값 칸입니다. 창이 그리기마다 채운다. */
        static ProjectSettingsWatchValues& getWatchValues();
    };
} // namespace sw::editor
