#include "pch.h"

#include "Editor/Panels/Asset/DataTable/DataTablePanel.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Localization/LocalizationTools.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kProjectComboColumns        = 29.0f; ///< 글자 칸 수
        constexpr float32 kNewKeyColumns              = 21.0f;
        constexpr float32 kDataTableFileListColumns   = 29.0f;
        constexpr float32 kKeyColumnWeight            = 0.22f;
        constexpr float32 kSourceColumnWeight         = 0.28f;
        constexpr float32 kDataTableActionColumnWidth = 50.0f; ///< 논리 px

        /** @brief 문화권 진행 막대의 폭(글자 수)입니다. */
        constexpr float32 kProgressColumns = 28.0f;

        /** @brief 번역 칸이 상태를 보이는 글과 글자 색(nullptr 이면 기본색)입니다. */
        struct CellStyle
        {
            const utf8*  _pStateLabel{ nullptr };
            const Color* _pTextColor{ nullptr };
        };

        CellStyle makeCellStyle( TranslationState state )
        {
            switch ( state )
            {
                case TranslationState::Stale:
                    return CellStyle{ SW_LOCKEY( "EditorDataTable", "StateStale" ), &SW_THEME_COLOR( "Signal", "Warning" ) };
                case TranslationState::Review:
                    return CellStyle{ SW_LOCKEY( "EditorDataTable", "StateReview" ), &SW_THEME_COLOR( "Signal", "Info" ) };
                case TranslationState::Missing:
                    return CellStyle{ SW_LOCKEY( "EditorDataTable", "StateMissing" ), nullptr };
                case TranslationState::Current:
                case TranslationState::Orphan:
                case TranslationState::Count:
                    break;
            }
            return CellStyle{ SW_LOCKEY( "EditorDataTable", "StateTranslated" ), nullptr };
        }
    } // namespace

    SW_EDITOR_PANEL( DataTablePanel, DataTablePanel::kPanelID, EditorPanelCategory::Tool, DataTable );
    // 활동 수 없음(셋 다): 표는 워커의 문서 읽기 잡 하나가 다 읽은 뒤 한 번에 넘긴다 — 그 앞에 셀 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorDataTableRecordCount, "Editor.DataTableRecordCount", "Records of the localization table the Data Table window holds (fails while it is closed or not loaded)",
                              (&EditorPanelWatch::readGetter<DataTablePanel, &DataTablePanel::tryGetLocalizationRecordCount>), nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorDataTableVisibleRecordCount, "Editor.DataTableVisibleRecordCount", "Localization rows the Data Table window drew after its search in the last frame",
                              (&EditorPanelWatch::readGetter<DataTablePanel, &DataTablePanel::tryGetVisibleLocalizationRecordCount>), nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorDataTableGameDataRowCount, "Editor.DataTableGameDataRowCount",
                              "Rows (elements under the root) of the game data table open in the Data Table window (fails while it is closed or no table is open)",
                              (&EditorPanelWatch::readGetter<DataTablePanel, &DataTablePanel::tryGetGameDataRowCount>), nullptr, Simulation );

    DataTablePanel::DataTablePanel()
        : EditorDocumentPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
        , _model{ getDocumentEditRecorder(), getDocumentCommandStack(), SW_DELEGATE_FUNCTION( Delegate<EditInteraction()>, &EditorWidgets::getEditInteraction ) } // 번역 표 편집도 문서 글 편집과 한 스택에 차례로 쌓인다
        , _newKeyBuffer{}
        , _listVisibleLocalizationIndex{}
        , _listCultureProgress{}
        , _listCultureHeader{}
        , _visibleFilterText{}
        , _gameDataTable{}
        , _gameDataEditError{}
        , _seenGameDataLoadCount{ 0 }
        , _progressRevision{ 0 }
        , _visibleRevision{ 0 }
        , _localizationFilter{}
        , _bGameDataRaw{ SW_FALSE }
        , _bNeedsWorkOnly{ SW_FALSE }
        , _bVisibleNeedsWorkOnly{ SW_FALSE }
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

    ReadResult DataTablePanel::loadDocument( string_view path )
    {
        // 빈 경로는 아직 연 표가 없다(저장은 현지화 표만 본다). 읽지 못하면 모델은 앞 표를 그대로 들고, 기반이 앞 문서의 경로로 되돌린다(`reloadDocument`).
        return loadModelDocument( _model, path );
    }

    void DataTablePanel::revertDocument()
    {
        _model.editLocalization().revert( getAssetWriter() );
        EditorDocumentPanel::revertDocument(); // 게임 데이터 표는 디스크에서 다시 읽는다
        syncDocumentDirty();
    }

    bool DataTablePanel::tryGetLocalizationRecordCount( uint32& outRecordCount ) const
    {
        if ( _model.getLocalization().isLoaded() == false )
            return false;
        outRecordCount = static_cast<uint32>( _model.getLocalization().getSheet()._listRecord.size() );
        return true;
    }

    bool DataTablePanel::tryGetVisibleLocalizationRecordCount( uint32& outVisibleCount ) const
    {
        if ( _model.getLocalization().isLoaded() == false )
            return false;
        outVisibleCount = static_cast<uint32>( _listVisibleLocalizationIndex.size() );
        return true;
    }

    bool DataTablePanel::tryGetGameDataRowCount( uint32& outRowCount ) const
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
        _model.pollBackgroundJobs( getAssetWriter() );

        if ( const EditorWidgets::ScopedTab tabBar = EditorWidgets::beginTabBar( "##DataTableTabs" ) )
        {
            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "LocalizationStrings" ) ) )
                drawLocalizationTab();

            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "GameDataXMLTables" ) ) )
                drawGameDataTab();
        }
    }

    void DataTablePanel::drawLocalizationTab()
    {
        drawLocalizationToolbar();

        ImGui::Separator();

        if ( _model.getLocalization().isLoaded() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "LoadingLocalization" ) );
            return;
        }

        if ( _progressRevision != _model.getLocalization().getSheetRevision() )
        {
            _model.getLocalization().collectCultureProgress( _listCultureProgress ); // 도구 줄과 표 머리가 같은 값을 쓴다 — 레코드를 문화권마다 훑지 않고 한 번에, 표가 바뀐 프레임에만
            _progressRevision = _model.getLocalization().getSheetRevision();
        }
        drawLocalizationTools();
        {
            const ScopedEditorChrome readOnlyScope = EditorChrome::beginDisabled( _model.getLocalization().isToolRunning() ); // 도구가 표 파일을 쓰는 동안 칸 편집은 그 결과와 부딪힌다
            drawLocalizationTable();
        }
        _model.editLocalization().flushRecordEdit(); // 놓은 편집을 한 단계로 올린다
    }

    void DataTablePanel::drawLocalizationTools()
    {
        using Tool           = LocalizationSheetEditModel::LocalizationTool;
        const bool bCanStart = _model.getLocalization().canStartTool();
        bool       bGather   = false;
        bool       bCheck    = false;
        bool       bExport   = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanStart == false );
            bGather                                = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorDataTable", "GatherText" ) } );
            EditorAutomationTags::record( "dataTable.gatherText" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "GatherTextTip" ) );
            bCheck = EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EditorDataTable", "CheckText" ), SW_LOCKEY( "EditorDataTable", "CheckTextTip" ) ) );
            EditorAutomationTags::record( "dataTable.checkText" );
            bExport = EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EditorDataTable", "ExportPo" ), SW_LOCKEY( "EditorDataTable", "ExportPoTip" ) ) );
        }
        if ( bGather )
            (void)_model.editLocalization().startTool( Tool::GatherText, 0 ); // 띄울 수 없으면 단추가 꺼져 있다
        else if ( bCheck )
            (void)_model.editLocalization().startTool( Tool::CheckText, 0 );
        else if ( bExport )
            (void)_model.editLocalization().startTool( Tool::ExportPo, 0 );
        if ( _model.getLocalization().isToolRunning() == false && _model.getLocalization().isDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorDataTable", "SaveBeforeTools" ) ); // 도구가 파일을 고쳐 편집과 부딪힌다
        }
        else if ( _model.getLocalization().getToolStatus().empty() == false )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( _model.getLocalization().getToolStatus().c_str() );
        }

        const vector<string>& listCulture = _model.getLocalization().getSheet()._listCulture;
        const uint32          totalCount  = static_cast<uint32>( _model.getLocalization().getSheet()._listRecord.size() );
        for ( size_t cultureIndex = 0; cultureIndex < listCulture.size(); ++cultureIndex )
        {
            const LocalizationCultureProgress&       progress = _listCultureProgress[cultureIndex];
            const ScopedEditorID                     idScope( static_cast<int32>( cultureIndex ) );
            StringBuilder<constant::buffer::kMax256> overlay;
            overlay.appendFormat( "%#  %#/%#", listCulture[cultureIndex], progress._arrStateCount[TranslationState::Current], totalCount );
            const float32 fraction = totalCount > 0 ? static_cast<float32>( progress._arrStateCount[TranslationState::Current] ) / static_cast<float32>( totalCount ) : 0.0f;
            EditorWidgets::progressBar( fraction, EditorSize{ EditorWidth::columns( kProgressColumns ), EditorHeight::inherit() }, overlay.c_str() );
            ImGui::SameLine();
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EditorDataTable", "CultureProgress",
                                                     TextArgumentList()
                                                         .addInteger( "stale", static_cast<int64>( progress._arrStateCount[TranslationState::Stale] ) )
                                                         .addInteger( "review", static_cast<int64>( progress._arrStateCount[TranslationState::Review] ) )
                                                         .addInteger( "missing", static_cast<int64>( progress._arrStateCount[TranslationState::Missing] ) ) )
                                        .c_str() );
            ImGui::SameLine();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanStart == false );
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorDataTable", "ImportPo" ) } ) )
                    (void)_model.editLocalization().startTool( Tool::ImportPo, cultureIndex );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ImportPoTip" ) );
        }
    }

    void DataTablePanel::drawLocalizationToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            const vector<string>&                    listProject          = _model.getLocalization().getProjects();
            const int32                              selectedProjectIndex = _model.getLocalization().getSelectedProjectIndex();
            const bool                               bHasProject          = selectedProjectIndex >= 0 && static_cast<size_t>( selectedProjectIndex ) < listProject.size();
            StringBuilder<constant::buffer::kMax256> projectLabel;
            projectLabel.append( bHasProject ? PathUtil::getFileNamePart( listProject[static_cast<size_t>( selectedProjectIndex )] ) : string_view( SW_LOCKEY( "EditorDataTable", "NoProject" ) ) );
            EditorChrome::setNextItemWidthColumns( kProjectComboColumns );
            {
                const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##locProject", projectLabel.c_str() );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "ProjectTip" ) );
                if ( combo.isOpen() )
                {
                    for ( size_t projectIndex = 0; projectIndex < listProject.size(); ++projectIndex )
                    {
                        const bool   bSelected = static_cast<int32>( projectIndex ) == selectedProjectIndex;
                        const string label{ PathUtil::getFileNamePart( listProject[projectIndex] ) };
                        if ( EditorWidgets::drawSelectable( { label.c_str(), bSelected } ) && bSelected == false )
                            _model.editLocalization().selectProject( projectIndex ); // 고친 것이 남았으면 모델이 바꾸지 않는다
                    }
                }
            }
            constexpr float32 kSearchColumns = 34.0f; ///< 검색 칸의 글자 칸 수
            EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kSearchColumns ) );
            EditorWidgets::drawSearchField( "##locFilter", _localizationFilter, SW_LOCKEY( "EditorDataTable", "SearchHint" ), EditorWidth::columns( kSearchColumns ), false, "dataTable.search" );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EditorDataTable", "NeedsWorkOnly" ) ) );
            (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EditorDataTable", "NeedsWorkOnly" ) }, _bNeedsWorkOnly );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "NeedsWorkOnlyTip" ) );

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "SaveLocalization" ), SW_LOCKEY( "EditorDataTable", "SaveLocalizationTip" ) ) ) )
                _model.editLocalization().save( getAssetWriter() );

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Reload" ), SW_LOCKEY( "EditorDataTable", "ReloadTip" ) ) ) )
                _model.editLocalization().reload();
            EditorAutomationTags::record( "dataTable.reload" );

            EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kNewKeyColumns ) ); // 좁은 창에서 새 키 칸이 오른쪽 끝에서 잘렸다(ui_audit 23)
            EditorChrome::setNextItemWidthColumns( kNewKeyColumns );
            EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##newKey" ), SW_LOCKEY( "EditorDataTable", "NewKeyHint" ), _newKeyBuffer );
            EditorAutomationTags::record( "dataTable.newKey" );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdLabel", "AddKey" ), SW_LOCKEY( "EditorDataTable", "AddKeyTip" ) ) ) && _model.editLocalization().addKey( _newKeyBuffer.c_str() ) )
                _newKeyBuffer.clear();
            EditorAutomationTags::record( "dataTable.addKey" );
        }
    }

    void DataTablePanel::drawTranslationCell( LocalizationRecord& record, size_t cultureIndex )
    {
        string&                text         = record._listTranslation[cultureIndex];
        const TranslationState state        = record._listState[cultureIndex];
        const bool             bTooLong     = record.isTranslationTooLong( cultureIndex );
        const bool             bConfirmable = LocalizationTools::needsConfirmation( state );
        const auto             style        = makeCellStyle( state );

        bool bChanged = false;
        {
            ScopedEditorStyle cellStyle;
            if ( style._pTextColor != nullptr )
                cellStyle.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, *style._pTextColor } );
            if ( bTooLong )
                cellStyle.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Border, SW_THEME_COLOR( "Signal", "Error" ) } );
            // 확인 단추 자리를 남기고 칸이 나머지 폭을 채운다(폭 인자 0 은 이 값을 쓴다).
            ( bConfirmable ? EditorWidth::fillLeaving( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorDataTable", "ConfirmTranslation" ) ) + ImGui::GetStyle().ItemSpacing.x ) : EditorWidth::fill() ).applyToNextItem();
            bChanged = EditorWidgets::drawTextField( "##tr", text );
            if ( ImGui::IsItemActivated() )
                _model.editLocalization().beginRecordEdit( record ); // 활성이 된 프레임에는 아직 글이 바뀌지 않았다
        }

        if ( ImGui::IsItemHovered() )
        {
            const utf8*  pOverflow = bTooLong ? SW_LOCKEY( "EditorDataTable", "OverMaxLength" ) : "";
            const string tooltip   = SW_LOCKEYFORMAT( "EditorDataTable", "TranslationCellTip",
                                                      TextArgumentList()
                                                          .addText( "context", record._context.empty() ? record._comment : record._context )
                                                          .addText( "state", style._pStateLabel )
                                                          .addInteger( "length", static_cast<int64>( record.measureTranslation( cultureIndex ) ) )
                                                          .addText( "overflow", pOverflow ) );
            EditorWidgets::showTooltip( tooltip );
        }
        if ( bChanged )
            _model.editLocalization().markTranslationEdited( record, cultureIndex );
        if ( bConfirmable )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorDataTable", "ConfirmTranslation" ) } ) )
                _model.editLocalization().confirmTranslation( record, cultureIndex );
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
        // 줄마다 키 · 원문 · 번역 모두에 검색어를 맞춰 보니 표 전체 x 칸 수다 — 표 판 · 검색어 · 보기가 그대로면 지난 프레임의 목록이 맞다.
        const bool bVisibleCurrent = _visibleRevision == _model.getLocalization().getSheetRevision() && _bVisibleNeedsWorkOnly == _bNeedsWorkOnly && string_view{ _visibleFilterText } == string_view{ _localizationFilter.c_str() };
        if ( bVisibleCurrent == false )
        {
            _model.getLocalization().collectVisibleRecords( filter, listVisibleIndex, _bNeedsWorkOnly == SW_TRUE ? LocalizationRowFilter::NeedsWork : LocalizationRowFilter::All );
            _visibleRevision       = _model.getLocalization().getSheetRevision();
            _bVisibleNeedsWorkOnly = _bNeedsWorkOnly;
            _visibleFilterText     = _localizationFilter.c_str();
        }

        if ( listVisibleIndex.empty() )
        {
            if ( _bNeedsWorkOnly == SW_TRUE && filter.isActive() == false )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "NoWorkLeftHint" ) );
            else if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDataTable", "NoRecordsHint" ) );
            return;
        }

        const LocalizationSheet&               sheet        = _model.editLocalization().editSheet();
        const size_t                           cultureCount = sheet._listCulture.size();
        fixed_string<constant::buffer::kMax64> sourceHeader;
        formatstring( sourceHeader, "Source (%#)", sheet._sourceCulture );
        // 머리에 진행도를 적는다(유니티 Localization 표의 완료율 자리). 줄마다 세지 않고 문화권마다 한 번 센다. 열 목록이 글을 가리키므로 표를 열 때까지 둔다.
        _listCultureHeader.resize( cultureCount ); // 멤버라 문자열 저장 공간을 프레임 사이에 다시 쓴다
        for ( size_t cultureIndex = 0; cultureIndex < cultureCount; ++cultureIndex )
        {
            StringBuilder<constant::buffer::kMax256> cultureHeaderBuilder;
            cultureHeaderBuilder.appendFormat( "%# (%#/%#)", sheet._listCulture[cultureIndex].c_str(), static_cast<uint64>( _listCultureProgress[cultureIndex]._arrStateCount[TranslationState::Current] ), static_cast<uint64>( sheet._listRecord.size() ) );
            const string_view headerText = cultureHeaderBuilder.view();
            _listCultureHeader[cultureIndex].assign( headerText.data(), headerText.size() );
        }
        vector<EditorWidgets::TableColumn> listColumn;
        listColumn.reserve( cultureCount + 3 );
        listColumn.push_back( EditorWidgets::TableColumn::stretch( "Key", kKeyColumnWeight ) );
        listColumn.push_back( EditorWidgets::TableColumn::stretch( sourceHeader.c_str(), kSourceColumnWeight ) );
        for ( const string& cultureHeader : _listCultureHeader )
        {
            listColumn.push_back( EditorWidgets::TableColumn::stretch( cultureHeader.c_str(), 0.5f / static_cast<float32>( cultureCount ) ) );
        }
        listColumn.push_back( EditorWidgets::TableColumn::fixed( "Action", EditorWidth::px( EditorPx{ kDataTableActionColumnWidth } ) ) );
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##locTable", listColumn, flags, EditorSize::fill() ) )
        {

            // 수천 줄의 입력칸을 프레임마다 그리지 않는다. 줄 높이가 같아 보이는 줄만 그린다.
            int32             deleteIndex = constant::InvalidIndex::kInt32;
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
                _model.editLocalization().deleteRecord( static_cast<size_t>( deleteIndex ) );
        }
    }

    bool DataTablePanel::drawLocalizationRow( size_t recordIndex, size_t cultureCount )
    {
        bool                bDeleteRequested = false;
        LocalizationRecord& record           = _model.editLocalization().editSheet()._listRecord[recordIndex];

        {
            const ScopedEditorID idScope( static_cast<int32>( recordIndex ) );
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
                _model.editLocalization().beginRecordEdit( record );
            EditorAutomationTags::recordFormat( "dataTable.source.%#", record._key.c_str() );
            if ( bSourceChanged )
                _model.editLocalization().markSourceEdited( record );

            for ( size_t cultureIndex = 0; cultureIndex < cultureCount; ++cultureIndex )
            {
                ImGui::TableSetColumnIndex( static_cast<int32>( 2 + cultureIndex ) );
                const ScopedEditorID idScope2( static_cast<int32>( cultureIndex ) );
                drawTranslationCell( record, cultureIndex );
            }

            ImGui::TableSetColumnIndex( static_cast<int32>( 2 + cultureCount ) );
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Del" ) } ) )
                bDeleteRequested = true;
            EditorAutomationTags::recordFormat( "dataTable.delete.%#", record._key.c_str() ); // 시나리오가 더한 키를 지운다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "DeleteKeyTip" ) );
        }
        return bDeleteRequested;
    }

    void DataTablePanel::drawGameDataTab()
    {
        {
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "XMLDataFiles" ) );
            ImGui::Separator();
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "RefreshFilesAlt" ) } ) )
                _model.reloadGameDataFiles();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataTable", "RefreshFilesTip" ) );

            editor::EditorChrome::SectionDesc listDesc{};
            listDesc._pID       = "##DataFileList";
            listDesc._childSize = EditorSize{ EditorWidth::columns( kDataTableFileListColumns ), EditorHeight::inherit() }; // 표 이름 목록이라 글자 칸 수
            listDesc._flags     = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::ResizeX;
            if ( const ScopedEditorChild list = EditorChrome::beginSection( listDesc ) )
            {
                const vector<GameDataFileEntry>& listGameDataFile = _model.getGameDataFiles();
                EditorVirtualList                virtualList( static_cast<int32>( listGameDataFile.size() ) ); // 팩마다의 표 파일 수만큼 늘어난다 — 보이는 줄만 그린다
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        const GameDataFileEntry& entry     = listGameDataFile[static_cast<size_t>( rowIndex )];
                        const bool               bSelected = entry._absolutePath.isSamePath( _model.getGameDataPath() ); // 연 자리는 문서 id 를 푼 디스크 경로라 표기가 목록과 다를 수 있다
                        const bool               bBlocked  = _model.isGameDataDirty() && bSelected == false;             // 고친 표를 두고 다른 표로 가지 않는다 — 저장하거나 되돌린 뒤 고른다
                        {
                            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bBlocked );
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
        }

        ImGui::SameLine();

        // 오른쪽: 파일 내용 보기 · 편집
        {
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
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
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "SaveFile" ), SW_LOCKEY( "EditorDataTable", "SaveFileTip" ) ) ) )
                {
                    (void)_model.saveGameDataFile( getAssetWriter() ); // 이 표만 쓴다 — 실패는 모델이 알리고 dirty 가 남는다
                    syncDocumentDirty();
                }
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Revert" ), SW_LOCKEY( "EditorDataTable", "RevertTip" ) ) ) )
                    EditorDocumentPanel::reloadDocument(); // 이 표만 디스크에서 다시 읽는다 — 현지화 표는 그대로다

                EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "RawXML" ) ) );
                (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "RawXML" ) }, _bGameDataRaw );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TableEditsKeepCommentsAndIndentationNested" ) );

                ImGui::Separator();

                if ( _bGameDataRaw == SW_TRUE || _model.getGameDataDocument().isParsed() == false )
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
                    const ChangeResult result = _gameDataTable.draw( _model.editGameDataDocument() );
                    if ( result == ChangeResult::Changed )
                    {
                        _model.commitGameDataTableEdit();
                        _gameDataEditError.clear();
                    }
                    else if ( result == ChangeResult::Failed )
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
