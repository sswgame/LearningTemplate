/**
 * @file DataTablePanel.h
 * @brief 로컬라이제이션 프로젝트 표(원문 · 문화권 번역 · 낡음/검토 상태) 및 게임 XML 데이터 테이블 편집기 패널
 * @details 문서 · 목록 · 읽기 · 저장은 `DataTableViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기와 입력란 글 · 원문 보기 토글 · 표 편집기만 든다.
 *          게임 데이터 표를 여는 길은 문서 기반(`EditorDocumentPanel`, Data 종류 가운데 `.xml`)이다 — 목록 클릭 · 콘텐츠 브라우저 · `asset.openScratch` 가 모두 워크스페이스 포커스로 연다.
 *          예전에는 목록 번호로만 고르는 자체 길이라 시나리오가 사본(`scratch/…`)을 가리킬 수 없었다. 현지화 표는 프로젝트 콤보가 고르는 두 번째 문서로 남는다(여러 파일 묶음이라 사본이 뜻이 없다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"

#include "Editor/Panels/Asset/Catalog/CatalogTableEditor.h"
#include "Editor/Panels/Asset/DataTable/Model/DataTableViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"

namespace sw::editor
{
    /**
     * @class DataTablePanel
     * @brief 로컬라이제이션 프로젝트(엔진 · 게임)의 원문 테이블과 문화권 번역을 한 테이블로 편집하고, 데이터 XML 파일을 원소별 표(또는 XML 원문)로 편집 · 저장하는 에디터 창입니다.
     * @details 번역 칸의 색이 상태입니다 — 주황은 원문이 바뀐 뒤의 번역(낡음), 노랑은 검토 표시, 빨강 테두리 글은 최대 길이를 넘은 번역입니다.
     *          저장하면 실행 중인 게임이 그 프로젝트를 다시 읽습니다.
     */
    class DataTablePanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "data_table";

        /** @brief 데이터 테이블 창을 만듭니다. */
        DataTablePanel();
        /** @brief 소멸자. */
        ~DataTablePanel() override = default;

        // ------------------------------------------------------------------------------
        // 1) EditorPanel — 제목/그리기
        // ------------------------------------------------------------------------------
        /** @brief 창 제목을 반환합니다. */
        const utf8* getPanelTitle() const override { return "Data Table Editor"; }
        /** @brief 데이터 XML 이면 모두 받는 창이라 전용 창 · 카탈로그 편집기가 받는 파일은 그쪽이 연다. */
        EditorDocumentScope getDocumentScope() const override { return EditorDocumentScope::AnyData; }
        /** @brief 떠 있는 도구 창입니다(문서 기반의 기본인 가운데 탭이 아니다 — 옮기기 전 자리를 지킨다). */
        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::Floating; }
        /** @brief 연 문서가 아니라 모델이 쓸 파일들이다(현지화 표 · 게임 데이터 파일 — `DataTableViewModel::collectFilesToSave`). */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        /** @brief 현지화 표의 레코드 수입니다. 표를 아직 읽지 않았으면 false 입니다(감시 값 `Editor.DataTableRecordCount`). */
        [[nodiscard]] bool tryGetLocalizationRecordCount( uint32& outRecordCount ) const;
        /** @brief 지난 그리기에서 검색을 지난 현지화 행 수입니다. 표를 아직 읽지 않았으면 false 입니다(감시 값 `Editor.DataTableVisibleRecordCount`). */
        [[nodiscard]] bool tryGetVisibleLocalizationRecordCount( uint32& outVisibleCount ) const;
        /** @brief 열린 게임 데이터 표의 행(루트 아래 원소) 수입니다. 열린 표가 없거나 XML 로 읽히지 않으면 false 입니다(감시 값 `Editor.DataTableGameDataRowCount`). */
        [[nodiscard]] bool tryGetGameDataRowCount( uint32& outRowCount ) const;

    protected:
        /** @brief 데이터 XML(`.xml`)을 받습니다 — 어떤 데이터 XML 이든 원소 표(또는 원문)로 연다. */
        bool canAcceptDocumentPath( string_view assetPath ) const override;
        /** @brief 고친 현지화 표를 되돌리고 열린 게임 데이터 표를 디스크에서 다시 읽습니다("저장 안 함" · `panel.reloadDocument`). */
        void revertDocument() override;

        /** @brief 패널 UI를 그립니다. */
        void drawDocumentContent() override;

        /** @brief 고친 현지화 표와 열린 게임 데이터 표를 저장합니다(`DataTableViewModel::saveDocument`). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        /** @brief 모델의 두 표 dirty 비트를 문서의 미저장에 반영합니다(`markDocumentDirty` · `clearDocumentDirty`). */
        void syncDocumentDirty() override;

        /** @brief 열린 게임 데이터 표의 원문입니다(문서 되돌리기 — 감사 E-13). 현지화 표는 연 문서가 아니라 되돌리기에 들지 않는다. */
        string captureDocumentText() const override;

        /** @brief 되돌리기가 준 원문으로 게임 데이터 표를 맞춥니다. */
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

    private:
        void drawLocalizationTab();
        /** @brief 로컬라이즈 툴바를 그립니다. */
        void drawLocalizationToolbar();
        /** @brief 현지화 도구 줄입니다 — 수집 · 확인 · PO 내보내기 단추와 문화권마다의 진행도 · PO 가져오기 단추(언리얼 Localization Dashboard 자리). */
        void drawLocalizationTools();
        /** @brief 로컬라이즈 레코드 테이블을 그립니다. */
        void drawLocalizationTable();
        /** @brief 현지화 테이블의 한 줄(키 · 원문 · 번역 필드 · 삭제 단추)을 그립니다. 삭제 단추를 눌렀으면 true 입니다. */
        [[nodiscard]] bool drawLocalizationRow( size_t recordIndex, size_t cultureCount );
        /** @brief 번역 필드 하나를 상태 색 · 길이 경고 · 맥락 툴팁과 함께 그리고, 낡음 · 검토면 확인 단추를 답니다. 고친 것은 모델에 알립니다. */
        void drawTranslationCell( LocalizationRecord& record, size_t cultureIndex );
        void drawGameDataTab();

    private:
        /** @brief 받아들인 게임 데이터 파일을 디스크 자리(`getDocumentDiskPath`)에서 읽습니다. 읽지 못하면 `Invalid` 라 저장이 막힌다. */
        ReadResult loadDocument( string_view path ) override;

    private:
        DataTableViewModel _model;
        string             _newKeyBuffer; ///< 새 현지화 키 칸의 글(길이 상한 없음 — 잘린 키가 그대로 더해지지 않게)
        /** @brief 보일 행의 인덱스입니다. 표 판 · 검색어 · 보기가 바뀔 때 지우고 다시 채우는 재사용 버퍼입니다. */
        vector<size_t>                      _listVisibleLocalizationIndex;
        vector<LocalizationCultureProgress> _listCultureProgress; ///< 문화권별 진행도(`collectCultureProgress`). 표 판이 바뀔 때 다시 센다
        vector<string>                      _listCultureHeader;   ///< 표 머리의 문화권 열 글. 열 목록이 가리키므로 표를 그리는 동안 둔다
        string                              _visibleFilterText;   ///< `_listVisibleLocalizationIndex` 를 거른 검색어
        CatalogTableEditor                  _gameDataTable;
        string                              _gameDataEditError; ///< 마지막으로 거절된 표 편집의 이유. 다음 편집이 되거나 문서를 다시 읽으면 지운다
        /** @brief 표 편집기가 본 모델의 게임 데이터 읽기 횟수입니다. 다르면 표 편집기 상태(고른 칸 · 되돌리기 위치)를 지운다. */
        uint32 _seenGameDataLoadCount;
        /** @brief 진행도 · 보이는 줄을 센 때의 표 판(`LocalizationSheetEditModel::getSheetRevision`)입니다. 0 이면 아직 세지 않았다. 표 전체를 훑으니 판 · 검색어 · 보기가 그대로인 프레임은 다시 세지 않는다. */
        uint32                                  _progressRevision;
        uint32                                  _visibleRevision;
        fixed_string<constant::buffer::kMax128> _localizationFilter;
        uint8                                   _bGameDataRaw;
        uint8                                   _bNeedsWorkOnly;        ///< 할 일이 남은 행만 본다
        uint8                                   _bVisibleNeedsWorkOnly; ///< `_listVisibleLocalizationIndex` 를 거른 때의 `_bNeedsWorkOnly`
    };
} // namespace sw::editor
