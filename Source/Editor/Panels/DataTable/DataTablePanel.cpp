#include "pch.h"

#include "Editor/Panels/DataTable/DataTablePanel.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct DataTablePanelInternal
        {
            /** @brief 문화권 진행 막대의 폭(글자 수)입니다. */
            static constexpr float32 kProgressColumns = 28.0f;

            /** @brief 열린 데이터 테이블 창의 현지화 표 레코드 수 · 보이는 행 수를 읽습니다. 창이 닫혔거나 표를 읽지 않았으면 false 입니다. */
            [[nodiscard]] static bool readRecordCounts( uint32& outRecordCount, uint32& outVisibleCount )
            {
                const DataTablePanel* pPanel = EditorPanelWatch::findPanel<DataTablePanel>();
                return pPanel != nullptr && pPanel->findLocalizationRecordCounts( outRecordCount, outVisibleCount );
            }

            [[nodiscard]] static bool readRecordCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                uint32 recordCount{ 0 };
                uint32 visibleCount{ 0 };
                if ( readRecordCounts( recordCount, visibleCount ) == false )
                    return false;
                outValue = static_cast<float64>( recordCount );
                return true;
            }

            [[nodiscard]] static bool readVisibleRecordCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                uint32 recordCount{ 0 };
                uint32 visibleCount{ 0 };
                if ( readRecordCounts( recordCount, visibleCount ) == false )
                    return false;
                outValue = static_cast<float64>( visibleCount );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( DataTablePanel, DataTablePanel::kPanelID, EditorPanelCategory::Tool, 1700 );
    // 활동 수 없음(셋 다): 표는 워커의 문서 읽기 잡 하나가 다 읽은 뒤 한 번에 넘긴다 — 그 앞에 셀 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorDataTableRecordCount, "Editor.DataTableRecordCount", "Records of the localization table the Data Table window holds (fails while it is closed or not loaded)",
                              &DataTablePanelInternal::readRecordCount, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorDataTableVisibleRecordCount, "Editor.DataTableVisibleRecordCount", "Localization rows the Data Table window drew after its search in the last frame",
                              &DataTablePanelInternal::readVisibleRecordCount, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorDataTableGameDataRowCount, "Editor.DataTableGameDataRowCount",
                              "Rows (elements under the root) of the game data table open in the Data Table window (fails while it is closed or no table is open)",
                              (&EditorPanelWatch::readGetter<DataTablePanel, &DataTablePanel::findGameDataRowCount>), nullptr, Simulation );

    DataTablePanel::DataTablePanel()
        : EditorDocumentPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
        , _model{ getDocumentEditRecorder(), getDocumentCommandStack(), SW_DELEGATE_FUNCTION( Delegate<EditInteraction()>, &EditorWidgets::getEditInteraction ) } // 번역 표 편집도 문서 글 편집과 한 스택에 차례로 쌓인다
        , _localizationFilter{}
        , _newKeyBuffer{}
        , _listVisibleLocalizationIndex{}
        , _gameDataTable{}
        , _gameDataEditError{}
        , _seenGameDataLoadCount{ 0 }
        , _bGameDataRaw{ false }
        , _bNeedsWorkOnly{ false }
        , _bLocalizationTab{ true }
    {
    }

    bool DataTablePanel::saveDocument( AssetWriter& writer )
    {
        const bool bSaved = _model.saveDocument( writer );
        syncDocumentDirty();
        return bSaved;
    }

    void DataTablePanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        _model.collectFilesToSave( outListPath );
    }

    bool DataTablePanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return EditorContentScan::isDataXMLPath( assetPath ); // Data 종류 가운데 XML 문서만(JSON 데이터는 표로 열지 않는다)
    }

    ToolAssetLoadResult DataTablePanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ToolAssetLoadResult::Missing; // 아직 연 표가 없다 — 저장은 현지화 표만 본다
        // 읽지 못하면 모델은 앞 표를 그대로 들고, 기반이 앞 문서의 경로로 되돌린다(`reloadDocument`).
        return _model.loadDocument( path );
    }

    void DataTablePanel::revertDocument()
    {
        _model.revertLocalization();
        EditorDocumentPanel::revertDocument(); // 게임 데이터 표는 디스크에서 다시 읽는다
        syncDocumentDirty();
    }

    bool DataTablePanel::findLocalizationRecordCounts( uint32& outRecordCount, uint32& outVisibleCount ) const
    {
        if ( _model.isLocalizationLoaded() == false )
            return false;
        outRecordCount  = static_cast<uint32>( _model.getSheet()._listRecord.size() );
        outVisibleCount = static_cast<uint32>( _listVisibleLocalizationIndex.size() );
        return true;
    }

    bool DataTablePanel::findGameDataRowCount( uint32& outRowCount ) const
    {
        if ( _model.getGameDataPath().empty() || _model.getGameDataDocument().isParsed() == false )
            return false;
        outRowCount = _model.getGameDataDocument().countRows();
        return true;
    }

    string DataTablePanel::captureDocumentText() const
    {
        return _model.captureGameDataText();
    }

    bool DataTablePanel::applyDocumentText( string_view text )
    {
        return _model.applyGameDataText( text );
    }

    void DataTablePanel::syncDocumentDirty()
    {
        // 기반 클래스의 dirty 비트는 "무언가 바뀌었다" 만 알려 주므로, 어느 쪽인지는 모델의 두 비트가 안다.
        if ( _model.isAnyDirty() )
            markDocumentDirty();
        else
            clearDocumentDirty();
    }

    void DataTablePanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        _model.pollBackgroundJobs();

        if ( const EditorTabScope tabBar = EditorWidgets::beginTabBar( "##DataTableTabs" ) )
        {
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "LocalizationStrings" ) ) )
            {
                _bLocalizationTab = true;
                drawLocalizationTab();
            }

            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "GameDataXMLTables" ) ) )
            {
                _bLocalizationTab = false;
                drawGameDataTab();
            }
        }
    }

    void DataTablePanel::drawLocalizationTab()
    {
        drawLocalizationToolbar();

        ImGui::Separator();

        if ( _model.isLocalizationLoaded() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "LoadingLocalization" ) );
            return;
        }

        drawLocalizationTools();
        {
            const EditorChromeScope readOnlyScope = EditorChrome::beginDisabled( _model.isLocalizationToolRunning() ); // 도구가 표 파일을 쓰는 동안 칸 편집은 그 결과와 부딪힌다
            drawLocalizationTable();
        }
        _model.flushRecordEdit(); // 놓은 편집을 한 단계로 올린다
    }

    void DataTablePanel::drawLocalizationTools()
    {
        using Tool           = DataTableViewModel::LocalizationTool;
        const bool bCanStart = _model.canStartLocalizationTool();
        bool       bGather   = false;
        bool       bCheck    = false;
        bool       bExport   = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanStart == false );
            bGather                               = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorDataTable", "GatherText" ) } );
            EditorAutomationMarks::record( "dataTable.gatherText" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "GatherTextTip" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorDataTable", "CheckText" ) ) );
            bCheck = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorDataTable", "CheckText" ) } );
            EditorAutomationMarks::record( "dataTable.checkText" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "CheckTextTip" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorDataTable", "ExportPo" ) ) );
            bExport = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorDataTable", "ExportPo" ) } );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ExportPoTip" ) );
        }
        if ( bGather )
            (void)_model.startLocalizationTool( Tool::GatherText, 0 ); // 띄울 수 없으면 단추가 꺼져 있다
        else if ( bCheck )
            (void)_model.startLocalizationTool( Tool::CheckText, 0 );
        else if ( bExport )
            (void)_model.startLocalizationTool( Tool::ExportPo, 0 );
        if ( _model.isLocalizationToolRunning() == false && _model.isLocalizationDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorDataTable", "SaveBeforeTools" ) ); // 도구가 파일을 고쳐 편집과 부딪힌다
        }
        else if ( _model.getLocalizationToolStatus().empty() == false )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( _model.getLocalizationToolStatus().c_str() );
        }

        const vector<string>& listCulture = _model.getSheet()._listCulture;
        const uint32          totalCount  = static_cast<uint32>( _model.getSheet()._listRecord.size() );
        for ( size_t cultureIndex = 0; cultureIndex < listCulture.size(); ++cultureIndex )
        {
            const LocalizationCultureProgress        progress = _model.countCultureProgress( cultureIndex );
            const EditorIDScope                      idScope( static_cast<int32>( cultureIndex ) );
            StringBuilder<constant::buffer::kMax256> overlay;
            overlay.appendFormat( "%#  %#/%#", listCulture[cultureIndex], progress._currentCount, totalCount );
            const string  overlayText{ overlay.view() };
            const float32 fraction = totalCount > 0 ? static_cast<float32>( progress._currentCount ) / static_cast<float32>( totalCount ) : 0.0f;
            EditorWidgets::progressBar( fraction, EditorSize{ EditorWidth::columns( DataTablePanelInternal::kProgressColumns ), EditorHeight::inherit() }, overlayText.c_str() );
            ImGui::SameLine();
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EditorDataTable", "CultureProgress",
                                                     TextArgumentList()
                                                         .addInteger( "stale", static_cast<int64>( progress._staleCount ) )
                                                         .addInteger( "review", static_cast<int64>( progress._reviewCount ) )
                                                         .addInteger( "missing", static_cast<int64>( progress._missingCount ) ) )
                                        .c_str() );
            ImGui::SameLine();
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanStart == false );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EditorDataTable", "ImportPo" ) } ) )
                    (void)_model.startLocalizationTool( Tool::ImportPo, cultureIndex );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ImportPoTip" ) );
        }
    }

    void DataTablePanel::drawLocalizationToolbar()
    {
        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##locToolbar" ) )
        {
            const vector<string>& listProject          = _model.getLocalizationProjects();
            const int32           selectedProjectIndex = _model.getSelectedProjectIndex();
            const bool            bHasProject          = selectedProjectIndex >= 0 && static_cast<size_t>( selectedProjectIndex ) < listProject.size();
            const string          projectLabel         = bHasProject ? string( PathText::getFileNamePart( listProject[static_cast<size_t>( selectedProjectIndex )] ) ) : string( SW_LOCKEY( "EditorDataTable", "NoProject" ) );
            EditorChrome::setNextItemWidthColumns( 29.0f );
            {
                const EditorMenuScope combo = EditorWidgets::beginCombo( "##locProject", projectLabel.c_str() );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ProjectTip" ) );
                if ( combo.isOpen() )
                {
                    for ( size_t projectIndex = 0; projectIndex < listProject.size(); ++projectIndex )
                    {
                        const bool   bSelected = static_cast<int32>( projectIndex ) == selectedProjectIndex;
                        const string label{ PathText::getFileNamePart( listProject[projectIndex] ) };
                        if ( EditorWidgets::drawSelectable( { label.c_str(), bSelected } ) && bSelected == false )
                            _model.selectProject( projectIndex ); // 고친 것이 남았으면 모델이 바꾸지 않는다
                    }
                }
            }
            constexpr float32 kSearchColumns = 34.0f; ///< 검색 칸의 글자 칸 수
            EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kSearchColumns ) );
            EditorWidgets::drawSearchField( "##locFilter", _localizationFilter, SW_LOCKEY( "EditorDataTable", "SearchHint" ), EditorWidth::columns( kSearchColumns ), false, "dataTable.search" );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EditorDataTable", "NeedsWorkOnly" ) ) );
            (void)EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EditorDataTable", "NeedsWorkOnly" ), &_bNeedsWorkOnly } );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "NeedsWorkOnlyTip" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "SaveLocalization" ) ) );

            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "SaveLocalization" ) } ) )
                _model.saveLocalization( getAssetWriter() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "SaveLocalizationTip" ) );

            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Reload" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Reload" ) } ) )
                _model.reloadLocalization();
            EditorAutomationMarks::record( "dataTable.reload" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ReloadTip" ) );

            EditorChrome::sameLineIfFits( EditorChrome::measureColumns( 21.0f ) ); // 좁은 창에서 새 키 칸이 오른쪽 끝에서 잘렸다(uiaudit 23)
            EditorChrome::setNextItemWidthColumns( 21.0f );
            EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##newKey" ), SW_LOCKEY( "EditorDataTable", "NewKeyHint" ), _newKeyBuffer );
            EditorAutomationMarks::record( "dataTable.newKey" );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdLabel", "AddKey" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdLabel", "AddKey" ) } ) && _model.addKey( _newKeyBuffer.c_str() ) )
                _newKeyBuffer.clear();
            EditorAutomationMarks::record( "dataTable.addKey" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "AddKeyTip" ) );
        }
    }

    void DataTablePanel::drawTranslationCell( LocalizationRecord& record, size_t cultureIndex )
    {
        string&                text         = record._listTranslation[cultureIndex];
        const TranslationState state        = record._listState[cultureIndex];
        const bool             bTooLong     = record.isTranslationTooLong( cultureIndex );
        const bool             bConfirmable = state == TranslationState::Stale || state == TranslationState::Review;

        bool bChanged = false;
        {
            EditorStyleScope cellStyle;
            if ( state == TranslationState::Stale )
                cellStyle.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) } );
            else if ( state == TranslationState::Review )
                cellStyle.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Info" ) } );
            if ( bTooLong )
                cellStyle.push( EditorStyleColor{ ImGuiCol_Border, SW_THEME_COLOR( "Signal", "Error" ) } );
            // 확인 단추 자리를 남기고 칸이 나머지 폭을 채운다(폭 인자 0 은 이 값을 쓴다).
            ( bConfirmable ? EditorWidth::fillLeaving( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorDataTable", "ConfirmTranslation" ) ) + ImGui::GetStyle().ItemSpacing.x ) : EditorWidth::fill() ).applyToNextItem();
            bChanged = EditorWidgets::drawTextField( "##tr", text );
            if ( ImGui::IsItemActivated() )
                _model.beginRecordEdit( record ); // 활성이 된 프레임에는 아직 글이 바뀌지 않았다
        }

        if ( ImGui::IsItemHovered() )
        {
            const utf8* pState = SW_LOCKEY( "EditorDataTable", "StateTranslated" );
            if ( state == TranslationState::Stale )
                pState = SW_LOCKEY( "EditorDataTable", "StateStale" );
            else if ( state == TranslationState::Review )
                pState = SW_LOCKEY( "EditorDataTable", "StateReview" );
            else if ( state == TranslationState::Missing )
                pState = SW_LOCKEY( "EditorDataTable", "StateMissing" );
            const utf8*  pOverflow = bTooLong ? SW_LOCKEY( "EditorDataTable", "OverMaxLength" ) : "";
            const string tooltip   = SW_LOCKEYFORMAT( "EditorDataTable", "TranslationCellTip",
                                                      TextArgumentList()
                                                          .addText( "context", record._context.empty() ? record._comment : record._context )
                                                          .addText( "state", pState )
                                                          .addInteger( "length", static_cast<int64>( record.measureTranslation( cultureIndex ) ) )
                                                          .addText( "overflow", pOverflow ) );
            EditorWidgets::showTooltip( tooltip );
        }
        if ( bChanged )
            _model.markTranslationEdited( record, cultureIndex );
        if ( bConfirmable )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EditorDataTable", "ConfirmTranslation" ) } ) )
                _model.confirmTranslation( record, cultureIndex );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ConfirmTranslationTip" ) );
        }
    }

    void DataTablePanel::drawLocalizationTable()
    {
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                                          ImGuiTableFlags_SizingStretchProp;

        // 테이블을 열기 전에 걸러 둔다. 테이블이 남은 영역을 모두 차지하므로 0건 안내를 테이블 뒤에 그리면
        // 화면 밖으로 밀린다. 테이블을 아예 열지 않아야 보인다. 행마다 필터를 다시 만들지 않는 효과도 있다.
        const EditorListFilter filter{ _localizationFilter.c_str() };

        vector<size_t>& listVisibleIndex = _listVisibleLocalizationIndex;
        _model.collectVisibleRecords( filter, listVisibleIndex, _bNeedsWorkOnly ? LocalizationRowFilter::NeedsWork : LocalizationRowFilter::All );

        if ( listVisibleIndex.empty() )
        {
            if ( _bNeedsWorkOnly && filter.isActive() == false )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "NoWorkLeftHint" ) );
            else if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "NoRecordsHint" ) );
            return;
        }

        const LocalizationSheet&               sheet        = _model.editSheet();
        const size_t                           cultureCount = sheet._listCulture.size();
        fixed_string<constant::buffer::kMax64> sourceHeader;
        sourceHeader.assignFormatTruncated( "Source (%#)", sheet._sourceCulture );
        // 머리에 진행도를 적는다(유니티 Localization 표의 완료율 자리). 줄마다 세지 않고 문화권마다 한 번 센다. 열 목록이 글을 가리키므로 표를 열 때까지 둔다.
        vector<string> listCultureHeader;
        listCultureHeader.reserve( cultureCount );
        for ( size_t cultureIndex = 0; cultureIndex < cultureCount; ++cultureIndex )
        {
            StringBuilder<constant::buffer::kMax256> cultureHeaderBuilder;
            cultureHeaderBuilder.appendFormat( "%# (%#/%#)", sheet._listCulture[cultureIndex].c_str(), static_cast<uint64>( _model.countCurrentTranslations( cultureIndex ) ), static_cast<uint64>( sheet._listRecord.size() ) );
            listCultureHeader.emplace_back( cultureHeaderBuilder.view() );
        }
        vector<EditorTableColumn> listColumn;
        listColumn.reserve( cultureCount + 3 );
        listColumn.push_back( EditorTableColumn::stretch( "Key", 0.22f ) );
        listColumn.push_back( EditorTableColumn::stretch( sourceHeader.c_str(), 0.28f ) );
        for ( const string& cultureHeader : listCultureHeader )
        {
            listColumn.push_back( EditorTableColumn::stretch( cultureHeader.c_str(), 0.5f / static_cast<float32>( cultureCount ) ) );
        }
        listColumn.push_back( EditorTableColumn::fixed( "Action", EditorWidth::px( EditorPx{ 50.0f } ) ) );
        if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##locTable", listColumn, flags, EditorSize::fill() ) )
        {

            // 수천 줄의 입력칸을 프레임마다 그리지 않는다. 줄 높이가 같아 보이는 줄만 그린다.
            int32             deleteIndex = constant::invalid_index::kInt32;
            EditorVirtualList virtualList( static_cast<int32>( listVisibleIndex.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 rowPosition = virtualList.getBegin(); rowPosition < virtualList.getEnd(); ++rowPosition )
                {
                    const size_t recordIndex = listVisibleIndex[static_cast<size_t>( rowPosition )];
                    if ( drawLocalizationRow( recordIndex, cultureCount ) )
                        deleteIndex = static_cast<int32>( recordIndex );
                }
            }

            if ( deleteIndex >= 0 )
                _model.deleteRecord( static_cast<size_t>( deleteIndex ) );
        }
    }

    bool DataTablePanel::drawLocalizationRow( size_t recordIndex, size_t cultureCount )
    {
        bool                bDeleteRequested = false;
        LocalizationRecord& record           = _model.editSheet()._listRecord[recordIndex];

        {
            const EditorIDScope idScope( static_cast<int32>( recordIndex ) );
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex( 0 );
            ImGui::TextUnformatted( record._key.c_str() );
            const bool bHasNote = record._context.empty() == false || record._comment.empty() == false;
            if ( ImGui::IsItemHovered() && bHasNote )
            {
                const string tooltip = SW_LOCKEYFORMAT( "EditorDataTable", "KeyTip",
                                                        TextArgumentList()
                                                            .addText( "context", record._context )
                                                            .addText( "comment", record._comment )
                                                            .addInteger( "maxLength", static_cast<int64>( record._maxLength ) ) );
                EditorWidgets::showTooltip( tooltip );
            }

            ImGui::TableSetColumnIndex( 1 );
            const bool bSourceChanged = EditorWidgets::drawTextField( "##source", record._source, EditorWidth::fill() );
            if ( ImGui::IsItemActivated() )
                _model.beginRecordEdit( record );
            EditorAutomationMarks::recordFormat( "dataTable.source.%#", record._key.c_str() );
            if ( bSourceChanged )
                _model.markSourceEdited( record );

            for ( size_t cultureIndex = 0; cultureIndex < cultureCount; ++cultureIndex )
            {
                ImGui::TableSetColumnIndex( static_cast<int32>( 2 + cultureIndex ) );
                const EditorIDScope idScope2( static_cast<int32>( cultureIndex ) );
                drawTranslationCell( record, cultureIndex );
            }

            ImGui::TableSetColumnIndex( static_cast<int32>( 2 + cultureCount ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Del" ) } ) )
                bDeleteRequested = true;
            EditorAutomationMarks::recordFormat( "dataTable.delete.%#", record._key.c_str() ); // 시나리오가 더한 키를 지운다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "DeleteKeyTip" ) );
        }
        return bDeleteRequested;
    }

    void DataTablePanel::drawGameDataTab()
    {
        {
            const EditorChromeScope groupScope = EditorChrome::beginGroup();
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "XMLDataFiles" ) );
            ImGui::Separator();
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RefreshFilesAlt" ) } ) )
                _model.reloadGameDataFiles();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "RefreshFilesTip" ) );

            editor::EditorSectionDesc listDesc{};
            listDesc._pID       = "##DataFileList";
            listDesc._childSize = EditorSize{ EditorWidth::columns( 29.0f ), EditorHeight::inherit() }; // 표 이름 목록이라 글자 칸 수
            listDesc._flags     = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::ResizeX;
            if ( const EditorChildScope list = EditorChrome::beginSection( listDesc ) )
            {
                const vector<GameDataFileEntry>& listGameDataFile = _model.getGameDataFiles();
                for ( const GameDataFileEntry& entry : listGameDataFile )
                {
                    const bool bSelected = entry._absolutePath.isSamePath( _model.getGameDataPath() ); // 연 자리는 문서 id 를 푼 디스크 경로라 표기가 목록과 다를 수 있다
                    const bool bBlocked  = _model.isGameDataDirty() && bSelected == false;             // 고친 표를 두고 다른 표로 가지 않는다 — 저장하거나 되돌린 뒤 고른다
                    {
                        const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bBlocked );
                        if ( EditorWidgets::drawSelectable( { entry._label.c_str(), bSelected } ) && bSelected == false )
                        {
                            // 콘텐츠 브라우저와 같은 길 — 에셋 id 로 바꿔 문서 열기(포커스)로 넘기고, 다음 그리기의 `updateFocusedDocument` 가 연다.
                            const string assetID = DataTableViewModel::makeGameDataAssetID( entry._absolutePath );
                            if ( assetID.empty() == false )
                                requestOpenDocument( assetID );
                        }
                    }
                    if ( bBlocked )
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "SaveBeforeSwitchingTip" ) );
                }
            }
        }

        ImGui::SameLine();

        // 오른쪽: 파일 내용 보기 · 편집
        {
            const EditorChromeScope groupScope = EditorChrome::beginGroup();
            if ( _seenGameDataLoadCount != _model.getGameDataLoadCount() )
            {
                _gameDataTable.reset(); // 새로 읽은(되돌린) 문서다 — 앞 문서의 고른 칸을 들지 않는다
                _gameDataEditError.clear();
                _seenGameDataLoadCount = _model.getGameDataLoadCount();
            }
            if ( _model.getGameDataPath().empty() == false )
            {
                // 에셋 id 로 보인다 — 팩마다 같은 이름의 표가 있어 파일 이름만으로는 어느 팩의 것인지 모른다.
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "File", TextArgumentList().addText( "file", getDocumentAssetPath() ) ).c_str() );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "SaveFile" ) ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "SaveFile" ) } ) )
                {
                    (void)_model.saveGameDataFile( getAssetWriter() ); // 이 표만 쓴다 — 실패는 모델이 알리고 dirty 가 남는다
                    syncDocumentDirty();
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "SaveFileTip" ) );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Revert" ) ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Revert" ) } ) )
                    EditorDocumentPanel::reloadDocument(); // 이 표만 디스크에서 다시 읽는다 — 현지화 표는 그대로다
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "RevertTip" ) );

                EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "RawXML" ) ) );
                (void)EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "RawXML" ), &_bGameDataRaw } );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TableEditsKeepCommentsAndIndentationNested" ) );

                ImGui::Separator();

                if ( _bGameDataRaw || _model.getGameDataDocument().isParsed() == false )
                {
                    // XML 원문 텍스트 상자 - 테이블로 못 읽는 문서도 여기서 고친다. 고정 버퍼면 그 크기를 넘게 붙여 넣은 글이 말없이 잘린다.
                    const float32 boxHeight = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().FramePadding.y * 2.0f;
                    const uint32  lineCount = MathUtil::max( static_cast<uint32>( boxHeight / ImGui::GetTextLineHeight() ), 4u );
                    if ( EditorWidgets::drawTextFieldMultiline( "##rawXMLEdit", _model.editGameDataRawText(), lineCount, nullptr, ImGuiInputTextFlags_AllowTabInput ) )
                        _model.commitGameDataRawEdit();
                }
                else
                {
                    // 거절된 편집은 이유를 표 아래에 남긴다(카탈로그 창의 상태 줄과 같다). 다음 편집이 되면 지운다.
                    const CatalogTableEditResult result = _gameDataTable.draw( _model.editGameDataDocument() );
                    if ( result == CatalogTableEditResult::Changed )
                    {
                        _model.commitGameDataTableEdit();
                        _gameDataEditError.clear();
                    }
                    else if ( result == CatalogTableEditResult::Refused )
                    {
                        _gameDataEditError = _gameDataTable.getLastActionText();
                    }
                    if ( _gameDataEditError.empty() == false )
                        EditorThemeUtil::textError( _gameDataEditError.c_str() );
                }
            }
            else
            {
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "SelectTableHint" ) );
            }
        }
    }

} // namespace sw::editor
