/**
 * @file CatalogPanel.h
 * @brief 카탈로그 편집기 창입니다. 에셋 종류 표(`AssetTypeRegistry`)에서 경로 규칙이 있는 종류의 카탈로그 파일을 종류별로 늘어놓고, 테이블로 고치고, 저장한 뒤 그 종류의 실제 로더로 검증합니다.
 * @details 언리얼 `UDataTable` / `UPrimaryDataAsset` 편집기와 Fix Up Redirectors 에 해당합니다. 종류 목록을 이 창이 따로 두지 않고 카탈로그 코드 옆의 등록 줄(`SW_ASSET_TYPE`)에서 얻으므로,
 *          새 카탈로그를 더하면 이 창에도 자동으로 나타납니다. 저장하면 파일을 쓰고 로더로 다시 읽어, 모르는 키 · 열거자 · 참조가 있으면 경고를 창에 보입니다.
 *          검증이 실패해도 파일은 쓴 대로 남고 "이전 파일로 되돌리기" 가 저장 직전 글을 되쓴다(저장이 실행 중 게임의 핫 리로드를 부르기 때문에 틀린 파일을 오래 두지 않게 한다).
 *          이 창은 디스크 · 로더 · 그리기만 한다. 파일 목록은 `CatalogFileList`, 열린 파일의 상태는 `CatalogFileSession` 이 맡는다(화면 없이 테스트한다).
 *          여는 길은 문서 기반(`EditorDocumentPanel`, Data 종류 가운데 카탈로그 종류 하나에 맞는 파일)이다 — 목록 클릭 · 콘텐츠 브라우저 · `asset.openScratch` 가 모두 워크스페이스 포커스로 연다.
 *          예전에는 목록 클릭만 여는 자체 길이라 시나리오가 사본(`scratch/…`)을 가리킬 수 없었고, 다른 파일을 고르면 미저장 편집을 확인 없이 버릴 수 있었다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Panels/Catalog/CatalogPanelBase.h"
#include "Editor/Panels/Catalog/CatalogTableEditor.h"
#include "Editor/Panels/Catalog/Model/CatalogFileSession.h"

namespace sw::editor
{
    /**
     * @class CatalogPanel
     * @brief 카탈로그 파일 목록과 테이블 편집을 채운 카탈로그 창입니다. 저장 · 되돌리기 · 검증 결과는 틀(`CatalogPanelBase`)이 그린다.
     */
    class CatalogPanel final : public CatalogPanelBase
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "catalog_editor";

        CatalogPanel();

        const utf8*         getPanelTitle() const override { return "Catalog Editor"; }
        EditorDocumentScope getDocumentScope() const override { return EditorDocumentScope::Catalog; }

        /** @brief 목록의 파일 수입니다. 찾기가 끝나기 전에는 0 입니다(감시 값). */
        uint32 getFileCount() const { return static_cast<uint32>( _fileList.getRows().size() ); }
        /** @brief 열린 파일의 행 수입니다(감시 값). */
        uint32 countRows() const { return _session.getDocument().countRows(); }
        /** @brief 고치는 원문의 크기입니다(감시 값). */
        size_t                 getTextByteCount() const { return _session.getDocument().getText().size(); }
        CatalogValidationState getValidationState() const override { return _session.getValidationState(); }

    protected:
        /** @brief 카탈로그 종류 하나에 맞는 파일만 받습니다(목록에 서는 파일과 같은 규칙 — 종류가 겹치는 파일은 스키마 테스트가 잡는다). */
        bool canAcceptDocumentPath( string_view assetPath ) const override;
        /** @brief 파일 색인 잡을 냅니다(아직 색인이 없을 때만). */
        void onPanelOpened() override;

        const CatalogDocument& getCatalogDocument() const override { return _session.getDocument(); }
        CatalogDocument&       editCatalogDocument() override { return _session.editDocument(); }
        const string&          getCatalogStatus() const override { return _session.getStatus(); }
        void                   setCatalogStatus( string_view status ) override { _session.setStatus( status ); }
        const vector<string>&  getValidationWarnings() const override { return _session.getWarnings(); }
        /** @brief 열린 파일의 종류를 그 종류의 실제 로더로 읽습니다(`CatalogValidation::validate`). 툴바 Validate 도 부른다. */
        void        validateSavedFile() override;
        void        onCatalogSaved( string replacedText ) override { _session.onSaved( std::move( replacedText ) ); }
        void        onCatalogTextReplaced() override { _tableEditor.reset(); }
        void        updateCatalog() override;
        void        drawToolbarLead() override;
        void        drawToolbarTail() override;
        void        drawValidationDetail() override;
        void        drawCatalogList() override;
        void        drawCatalogEditor() override;
        const utf8* getNoFileHint() const override;

    private:
        void rebuildFileList( const vector<EditorAssetIndexEntry>& listEntry );
        /** @brief 목록의 @p rowIndex 번째 파일 줄(이름 + 회색 폴더)을 그립니다. @p bFirstFile 이면 시나리오 표식 `catalog.file.first` 를 단다. */
        void drawCatalogFileRow( uint32 rowIndex, bool bFirstFile );
        void restorePreviousFile();

    private:
        /** @brief 기반이 고른 경로 @p path 의 글을 세션에 읽습니다(`CatalogFileSession::loadDocument`). 읽지 못하면 `Malformed` 라 저장이 막히고 앞 파일이 그대로다. */
        ToolAssetLoadResult loadDocument( string_view path ) override;

    private:
        fixed_string<constant::buffer::kMax128> _filter;
        CatalogFileList                         _fileList; ///< 거른 묶음도 든다(거르개 · 목록이 바뀐 때만 다시 모은다)
        EditorAssetIndexJob                     _indexJob;
        CatalogFileSession                      _session; ///< 문서는 틀의 상속 읽기 자리(`getInheritanceSource`)를 가리킨다
        CatalogTableEditor                      _tableEditor;
        string                                  _rawText; ///< 원문 글 상자 버퍼(프레임마다 원문 사본을 짓지 않는다 — 문서와 다를 때만 다시 채운다)
        uint8                                   _bIndexLoaded : 1;
        uint8                                   _bRawMode;
    };
} // namespace sw::editor
