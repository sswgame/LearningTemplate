/**
 * @file CatalogPanel.cpp
 * @brief 카탈로그 편집기 창입니다. 에셋 종류 표(`AssetTypeRegistry`)에서 경로 규칙이 있는 종류의 카탈로그 파일을 종류별로 늘어놓고, 테이블로 고치고, 저장한 뒤 그 종류의 실제 로더로 검증합니다.
 * @details 언리얼 `UDataTable` / `UPrimaryDataAsset` 편집기와 Fix Up Redirectors 에 해당합니다. 종류 목록을 이 창이 따로 두지 않고 카탈로그 코드 옆의 등록 줄(`SW_ASSET_TYPE`)에서 얻으므로,
 *          새 카탈로그를 더하면 이 창에도 자동으로 나타납니다. 저장하면 파일을 쓰고 로더로 다시 읽어, 모르는 키 · 열거자 · 참조가 있으면 경고를 창에 보입니다.
 *          검증이 실패해도 파일은 쓴 대로 남고 "이전 파일로 되돌리기" 가 저장 직전 글을 되쓴다(저장이 실행 중 게임의 핫 리로드를 부르기 때문에 틀린 파일을 오래 두지 않게 한다).
 *          이 창은 디스크 · 로더 · 그리기만 한다. 파일 목록은 `CatalogFileList`, 열린 파일의 상태는 `CatalogFileSession` 이 맡는다(화면 없이 테스트한다).
 *          여는 길은 문서 기반(`EditorDocumentPanel`, Data 종류 가운데 카탈로그 종류 하나에 맞는 파일)이다 — 목록 클릭 · 콘텐츠 브라우저 · `asset.openScratch` 가 모두 워크스페이스 포커스로 연다.
 *          예전에는 목록 클릭만 여는 자체 길이라 시나리오가 사본(`scratch/…`)을 가리킬 수 없었고, 다른 파일을 고르면 미저장 편집을 확인 없이 버릴 수 있었다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Panels/Asset/Catalog/CatalogPanelBase.h"
#include "Editor/Panels/Asset/Catalog/CatalogTableEditor.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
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
            uint32 getFileCount() const { return static_cast<uint32>( _files.getRows().size() ); }
            /** @brief 열린 파일의 행 수입니다(감시 값). */
            uint32 countRows() const { return _session.getDocument().countRows(); }
            /** @brief 고치는 원문의 크기입니다(감시 값). */
            size_t getTextByteCount() const { return _session.getDocument().getText().size(); }

        protected:
            /** @brief 카탈로그 종류 하나에 맞는 파일만 받습니다(목록에 서는 파일과 같은 규칙 — 종류가 겹치는 파일은 스키마 테스트가 잡는다). */
            bool canAcceptDocumentPath( string_view assetPath ) const override;
            /** @brief 파일 색인 잡을 냅니다(아직 색인이 없을 때만). */
            void onPanelOpened() override;

            const CatalogFileSession& getCatalogSession() const override { return _session; }
            CatalogFileSession&       editCatalogSession() override { return _session; }
            void                      onCatalogTextReplaced() override { _tableEditor.reset(); }
            void                      updateCatalog() override;
            void                      drawToolbarLead() override;
            void                      drawToolbarTail() override;
            void                      drawValidationDetail() override;
            void                      drawCatalogList() override;
            void                      drawCatalogEditor() override;
            const utf8*               getNoFileHint() const override;

        private:
            void rebuildFileList( const vector<EditorAssetIndexEntry>& listEntry );
            /** @brief 목록의 @p rowIndex 번째 파일 줄(이름 + 회색 폴더)을 그립니다. @p bFirstFile 이면 시나리오 표식 `catalog.file.first` 를 단다. */
            void drawCatalogFileRow( uint32 rowIndex, bool bFirstFile );
            void restorePreviousFile();

        private:
            /** @brief 기반이 고른 경로 @p path 의 글을 세션에 읽습니다(`CatalogFileSession::loadDocument`). 읽지 못하면 `Invalid` 라 저장이 막히고 앞 파일이 그대로다. */
            ReadResult loadDocument( string_view path ) override;

        private:
            fixed_string<constant::buffer::kMax128> _filter;
            CatalogFileList                         _files; ///< 거른 묶음도 든다(거르개 · 목록이 바뀐 때만 다시 모은다)
            EditorAssetIndexJob                     _indexJob;
            CatalogFileSession                      _session; ///< 문서는 틀의 상속 읽기 자리(`getInheritanceSource`)를 가리킨다
            CatalogTableEditor                      _tableEditor;
            string                                  _rawText; ///< 원문 글 상자 버퍼(프레임마다 원문 사본을 짓지 않는다 — 문서와 다를 때만 다시 채운다)
            uint8                                   _bIndexLoaded : 1;
            uint8                                   _bRawMode;
        };

        struct CatalogPanelInternal
        {
            static constexpr EditorTextExtent kInitialSize     = EditorTextExtent::ofText( 133.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr float32          kFileListColumns = 43.0f;                                     ///< 파일 목록 폭(글자 칸 수)
        };
    } // namespace

    CatalogPanel::CatalogPanel()
        : CatalogPanelBase( CatalogPanelDesc{ CatalogPanelInternal::kInitialSize, "catalog", EditorWidth::columns( CatalogPanelInternal::kFileListColumns ) } )
        , _filter{}
        , _files{}
        , _indexJob{}
        , _session{ getDocumentCommandStack(), &getInheritanceSource(), SW_DELEGATE_LAMBDA( CatalogDocument::InteractionDelegate, []()
    { return EditorWidgets::getEditInteraction(); } ) } // 기반이 먼저 섰다. 문서의 편집이 이 패널의 문서 스택에 올라 Ctrl+Z · History 창이 닿는다
        , _tableEditor{}
        , _rawText{}
        , _bIndexLoaded{ SW_FALSE }
        , _bRawMode{ SW_FALSE }
    {
        _session.editDocument().setUndoAppliedDelegate( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
        { _tableEditor.reset(); } ) ); // 되돌린 원문에서 표 편집기의 열린 칸 · 고른 곡선이 낡는다. Ctrl+Z · History 창 · 단추 어느 입구든 돈다
    }

    void CatalogPanel::updateCatalog()
    {
        vector<EditorAssetIndexEntry> listEntry;
        const AsyncLoadState          poll = _indexJob.take( listEntry );
        if ( poll == AsyncLoadState::Ready )
        {
            rebuildFileList( listEntry );
            _bIndexLoaded = SW_TRUE;
        }
    }

    void CatalogPanel::onPanelOpened()
    {
        // 색인은 열 때 한 번 낸다 — 결과가 오기 전 목록은 "찾는 중" 뼈대다(`drawCatalogList`). 다시 연 패널은 앞 색인을 그대로 쓴다(새로 고침은 툴바).
        if ( _bIndexLoaded == SW_FALSE )
            _indexJob.request();
    }

    void CatalogPanel::rebuildFileList( const vector<EditorAssetIndexEntry>& listEntry )
    {
        vector<CatalogFileList::Row> listRow;
        for ( const EditorAssetIndexEntry& entry : listEntry )
        {
            const AssetTypeDesc* pType = AssetTypeRegistry::findSingleMatch( entry._path );
            if ( pType == nullptr )
                continue; // 카탈로그가 아니거나(0) 종류가 겹치는(스키마 테스트가 잡는다) 파일은 이 창이 다루지 않는다
            listRow.push_back( CatalogFileList::Row{ entry._path, string{ pType->_name } } );
        }
        _files.setRows( std::move( listRow ) );
    }

    void CatalogPanel::drawToolbarLead()
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "RefreshFiles" ) } ) )
        {
            _bIndexLoaded = SW_FALSE;
            _indexJob.request();
        }
        EditorAutomationTags::record( "catalog.refresh" );
    }

    void CatalogPanel::drawToolbarTail()
    {
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Validate" ) } ) )
            validateSavedFile();
        EditorAutomationTags::record( "catalog.validate" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "RawText" ) ) );
        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "RawText" ) }, _bRawMode );
    }

    void CatalogPanel::drawCatalogList()
    {
        EditorWidgets::drawSearchField( "##catalogFilter", _filter, SW_LOCKEY( "EditorCatalog", "FilterHint" ), EditorWidth::fill(), false, "catalog.filter" );
        if ( _bIndexLoaded == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorCatalog", "Scanning" ) );
            return;
        }
        if ( _files.getRows().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorCatalog", "NoTypes" ) );
            return;
        }

        const vector<CatalogFileList::Group>& listGroup = _files.updateGroups( _filter.c_str() );
        if ( listGroup.empty() )
        {
            EditorWidgets::drawNoSearchResultHint( _filter.c_str() ); // 머리만 남으면 왜 비었는지 알 수 없다
            return;
        }
        for ( const CatalogFileList::Group& group : listGroup )
        {
            StringBuilder<constant::buffer::kMax128> header;
            header.appendFormat( "%# (%#)###type_%#", group._typeLabel, group._listRow.size(), group._typeLabel );
            // 종류는 트리 노드(띠 없는 머리)로, 줄은 파일 이름 + 회색 폴더 — 좁은 왼쪽 칸에서 전체 경로가 잘려 같은 종류의 파일이 구분되지 않았다(ui_audit 24).
            const ScopedEditorTreeNode typeNode = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Node, header.c_str(), EditorTreeNodeFlags::DefaultOpen | EditorTreeNodeFlags::SpanAvailWidth | EditorTreeNodeFlags::NoPushOnOpen } );
            if ( typeNode.isOpen() == false )
                continue;
            // 팩의 모든 카탈로그 파일이라 길이가 묶이지 않는다. 종류마다 보이는 줄만 그린다.
            EditorVirtualList virtualList( static_cast<int32>( group._listRow.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 groupRow = virtualList.getBegin(); groupRow < virtualList.getEnd(); ++groupRow )
                {
                    drawCatalogFileRow( group._listRow[static_cast<size_t>( groupRow )], &group == &listGroup.front() && groupRow == 0 );
                }
            }
        }
    }

    void CatalogPanel::drawCatalogFileRow( uint32 rowIndex, bool bFirstFile )
    {
        const CatalogFileList::Row&              file      = _files.getRows()[rowIndex];
        const bool                               bSelected = file._assetID == getLoadedAssetPath();
        const string_view                        fileName  = PathUtil::getFileNamePart( file._assetID );
        StringBuilder<constant::buffer::kMax512> label;
        label.appendFormat( "%###%#", fileName, file._assetID );
        if ( EditorWidgets::drawSelectable( { label.c_str(), bSelected } ) && bSelected == false )
        {
            if ( _session.getDocument().isUnsaved() )
                _session.setStatus( SW_LOCKEY( "EditorCatalog", "SaveOrRevertFirst" ) );
            else
                requestOpenDocument( file._assetID ); // 콘텐츠 브라우저와 같은 길 — 다음 그리기의 `updateFocusedDocument` 가 연다
        }
        if ( bFirstFile )
            EditorAutomationTags::record( "catalog.file.first" ); // 표식은 마지막 항목을 가리킨다 — 회색 폴더 글보다 먼저
        EditorWidgets::drawTooltip( file._assetID.c_str() );
        const string_view folder = string_view( file._assetID ).substr( 0, file._assetID.size() - fileName.size() );
        if ( folder.empty() == false )
        {
            // 선택 줄은 폭 전체를 쓰므로 같은 줄에 잇지 않고 그 줄 위, 파일 이름 뒤에 회색으로 얹는다(배치는 바꾸지 않는다).
            const ImVec2  itemMin = ImGui::GetItemRectMin();
            const float32 textY   = itemMin.y + ( ImGui::GetItemRectSize().y - ImGui::GetFontSize() ) * 0.5f; // 선택 줄이 이름을 세로 가운데에 그리는 자리
            const ImVec2  at{ itemMin.x + ImGui::CalcTextSize( fileName.data(), fileName.data() + fileName.size() ).x + ImGui::GetStyle().ItemSpacing.x, textY };
            ImGui::GetWindowDrawList()->AddText( at, ImGui::GetColorU32( ImGuiCol_TextDisabled ), folder.data(), folder.data() + folder.size() );
        }
    }

    const utf8* CatalogPanel::getNoFileHint() const
    {
        return SW_LOCKEY( "EdLabel", "PickACatalogFileOnTheLeft" );
    }

    void CatalogPanel::drawCatalogEditor()
    {
        CatalogDocument& document = _session.editDocument();
        document.flushEdit(); // 지난 프레임에 칸 · 글 상자를 떠났으면 친 편집이 되돌리기 한 단계로 오른다
        ImGui::Text( "%s", getLoadedAssetPath().c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "[%s]%s", _session.getTypeLabel().c_str(), document.isUnsaved() ? " *" : "" );
        ImGui::Separator();

        if ( _bRawMode == SW_TRUE || document.isParsed() == false )
        {
            if ( document.isParsed() == false )
                ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "TheFileIsNot", TextArgumentList().addText( "error", document.getError().c_str() ) ).c_str() );
            if ( string_view( _rawText ) != string_view( document.getText() ) )
                _rawText = document.getText();
            // 줄 수를 부호 있게 센다 — 남은 높이가 한 줄도 안 되면 부호 없는 뺄셈이 넘쳐 글 상자가 터무니없는 높이가 되었다.
            const int32 lineCount = MathUtil::max( static_cast<int32>( ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing() ) - 1, 4 );
            if ( EditorWidgets::drawTextFieldMultiline( "##catalogRaw", _rawText, static_cast<uint32>( lineCount ) ) )
                document.replaceText( _rawText );
            return;
        }

        if ( _tableEditor.draw( document ) != ChangeResult::Unchanged )
            _session.setStatus( _tableEditor.getLastActionText() ); // 바꾼 설명 · 거절 이유
    }

    void CatalogPanel::drawValidationDetail()
    {
        // 이번 저장 전 글이 없으면(방금 연 파일) 되쓸 것이 없다 — 같은 글을 되쓰는 단추를 보이지 않는다.
        if ( _session.canRestorePrevious() == false )
            return;
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "RestorePreviousFile" ) } ) )
            restorePreviousFile();
        EditorAutomationTags::record( "catalog.restore" );
    }

    bool CatalogPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetTypeRegistry::findSingleMatch( assetPath ) != nullptr;
    }

    ReadResult CatalogPanel::loadDocument( string_view path )
    {
        const ReadResult result = _session.loadDocument( path ); // 읽지 못하면 앞 파일이 그대로다 — 앞 글을 이 파일에 저장하지 않는다
        if ( result != ReadResult::Invalid )
            _tableEditor.reset();
        return result;
    }

    void CatalogPanel::restorePreviousFile()
    {
        if ( hasFile() == false )
            return;
        const optional<DiskPath> absolutePath = getDocumentDiskPath();
        const AssetWriteResult   written      = absolutePath.has_value() ? getAssetWriter().writeText( *absolutePath, _session.getPreviousText() ) : AssetWriteResult::Failed;
        if ( written == AssetWriteResult::Refused )
            return; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotRestoreCatalog", "Could not restore catalog file '%#'", getLoadedAssetPath().c_str() );
            _session.setStatus( SW_LOCKEY( "EdStatus", "CatalogRestoreFailed" ) );
            return;
        }
        _session.onRestored();
        _tableEditor.reset();
        validateSavedFile();
        _session.setStatus( SW_LOCKEY( "EdStatus", "CatalogRestored" ) ); // 검증이 상태 줄을 비우므로 그 뒤에 적는다
        SW_LOG_INFO_ID( "CatalogPanel.CatalogRestored", "Catalog restored %#", getLoadedAssetPath().c_str() );
    }

    SW_EDITOR_PANEL( CatalogPanel, CatalogPanel::kPanelID, EditorPanelCategory::Tool, Catalog );
} // namespace sw::editor

namespace sw
{
    SW_AUTOMATION_PANEL_WATCH( catalogFileCount, "Editor.CatalogFileCount", "Catalog files the Catalog Editor lists (0 until its scan finishes)",
                               editor::CatalogPanel, &editor::CatalogPanel::getFileCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( catalogRowCount, "Editor.CatalogRowCount", "Rows (elements under the root) of the catalog file open in the Catalog Editor",
                               editor::CatalogPanel, &editor::CatalogPanel::countRows, Simulation );
    SW_AUTOMATION_PANEL_WATCH( catalogTextBytes, "Editor.CatalogTextBytes", "Size in bytes of the text of the catalog file open in the Catalog Editor",
                               editor::CatalogPanel, &editor::CatalogPanel::getTextByteCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( catalogValidation, "Editor.CatalogValidation", "CatalogValidationState name of the last validation of the open catalog file",
                               editor::CatalogPanel, &editor::CatalogPanel::getValidationState, Simulation );
} // namespace sw
