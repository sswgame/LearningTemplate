/**
 * @file ProjectSettingsPage.h
 * @brief 프로젝트 설정 창이 고칠 수 있는 설정 파일의 목록과, 파일 하나의 편집 상태입니다. ImGui 없이 값만 다룹니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsDocument.h"
#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsJSONDocument.h"

namespace sw
{
    class ConfigSubsystem;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /** @brief 설정 파일 하나입니다. 설정 테이블(`ConfigSubsystem`)이 읽은 파일마다 하나씩 나옵니다. */
    struct ProjectSettingsEntry
    {
        string   _page;         ///< 페이지 키(리플렉션 타입 이름). 목록 이름 · 자체 검사 표식이 쓴다
        string   _relativePath; ///< 프로젝트 루트 기준 경로(슬래시) - 보여 주기용
        DiskPath _absolutePath; ///< 설정 테이블이 읽은 자리(절대, 슬래시). 창은 이것을 열고 쓴다 - 상대 경로에서 다시 풀지 않는다(R8)
        string   _typeName;     ///< 리플렉션 타입 이름(`EngineConfig`). 비면 표 페이지다(`collectTables`)
        string   _elementName;  ///< 비면 파일 전체가 설정(JSON)이다. 있으면 XML 파일 안의 그 요소 하나가 설정이다(팩 `*.gamesettings.xml` 의 `<Engine>`)
        string   _gameName;     ///< 게임별 프리셋(`Config/Game` · `Config/Server` 의 `<게임>.json`)이면 그 게임 이름, 아니면 빈 글

        /**
         * @brief @p configManager 가 파일에서 읽은 설정 중 고칠 수 있는 것을 모읍니다(먼저 비운다). 순서는 페이지 이름 사전순입니다.
         * @details 언리얼 · 유니티의 Project Settings 처럼 설정 종류마다 페이지를 두고, 목록의 정본은 로드된 설정이다. 고르는 규칙: @p projectRoot 아래 `Config/` 나 `Content/` 의 `.json` 이다. 모듈 매니페스트(`Source/`)와 XML 설정은 뺀다 —
         *          매니페스트는 Modules 창이, XML 은 손으로 쓴 주석이 있어 다시 쓰면 잃기 때문이다.
         *          게임별 프리셋 폴더(`config::kDirRuntimeGamePreset` · `kDirRuntimeServerPreset`)의 파일은 `_gameName` 에 게임 이름을 적는다(게임은 하나다).
         */
        static void collectLoaded( const ConfigSubsystem& configManager, const DiskPath& projectRoot, vector<ProjectSettingsEntry>& outListEntry );

        /** @brief 표 페이지를 훑는 폴더(프로젝트 루트 기준)입니다. */
        static constexpr const utf8* kTableFolder = "Config";

        /**
         * @brief @p projectRoot 의 `Config/` 아래 모든 JSON 가운데 @p listTyped(반사 형식 페이지)가 들지 않은 파일을 표 페이지로 @p outListTable 에 모읍니다(먼저 비운다). 순서는 경로 사전순입니다.
         * @details 린트 · 격리 · 환경 표와 C++ 가 직접 읽는 개발 표처럼 에디터가 형식으로 읽지 않는 설정도 고칠 수 있게 한다 — `_typeName` 이 비어 범용 JSON 페이지(`ProjectSettingsJSONDocument`)로 연다
         *          (Godot ProjectSettings 가 형식 없는 값을 칸으로 고치는 자리). 도구가 만든 표(루트에 `_generated` 칸)도 목록에 들되 읽기 전용이다.
         * @return 폴더를 훑지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collectTables( const DiskPath& projectRoot, const vector<ProjectSettingsEntry>& listTyped, vector<ProjectSettingsEntry>& outListTable );
        /** @brief 반사 형식 없이 범용 JSON 페이지로 여는 표면 true 입니다. */
        [[nodiscard]] bool isTable() const { return _typeName.empty(); }

        /** @brief 경로가 `Config/` 나 `Content/` 아래의 JSON 이면 true 입니다. */
        [[nodiscard]] static bool isEditableLocation( string_view relativePath );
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
            , _bOpened{ SW_FALSE }
            , _bTypeFound{ SW_FALSE }
        {
        }

        /** @brief 파일을 열고 그 내용을 @p writer(창의 쓰기 문 — 페이지마다 여는 때가 달라 여기서 적는다)의 기준으로 적습니다. 형식을 찾지 못하면(표는 읽지 못하거나 JSON 이 틀리면) `_bTypeFound` 를 내립니다. */
        void open( AssetWriter& writer );
        /** @brief 연 문서에 저장하지 않은 편집이 있으면 true 입니다. */
        [[nodiscard]] bool isUnsaved() const { return _bOpened && ( _entry.isTable() ? _tableDocument.isUnsaved() : _document.isUnsaved() ); }
        /** @brief 파일에 쓰고 호스트에 알립니다. 호스트가 반영했으면 @p outbApplied 가 true 입니다. 쓰지 못하거나 연 뒤 밖에서 바뀐 파일이면(알린다 — 다시 저장하면 덮는다) false 이고 미저장은 그대로입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, bool& outbApplied );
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
    };
} // namespace sw::editor
