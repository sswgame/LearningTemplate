#include "pch.h"

#include "Editor/Panels/Memory/MemoryPanel.h"

#include "Core/Log/Logger.h"

#include "DevTools/Profiling/Memory/MemoryDiffStatus.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/ContentBrowser/ContentBrowserPanel.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct MemoryPanelInternal
        {
            static constexpr float32 kComboWidth       = 220.0f; ///< 스냅숏 · 비교 콤보 폭(96 DPI 픽셀)
            static constexpr float32 kSearchWidth      = 240.0f; ///< 이름 거르기 폭
            static constexpr float32 kKindFilterWidth  = 180.0f; ///< 형식 거르기 폭
            static constexpr float32 kNameColumnWeight = 3.0f;   ///< 이름 칸(첫 칸)의 폭 몫 — 경로 · 콜스택 글
            static constexpr float32 kValueWeight      = 1.0f;   ///< 나머지 칸의 폭 몫
            static constexpr float32 kBarWeight        = 3.0f;   ///< 태그 막대 칸의 폭 몫
            static constexpr float32 kFullWidth        = -1.0f;  ///< ImGui 의 "남은 폭 전부"
            static constexpr int32   kTableIDStride    = 2;      ///< 시트마다 표 id 두 칸(시트 표 · 비교 표)
            static constexpr size_t  kDiffTailColumns  = 2;      ///< 비교 표 끝의 색 칸(Delta · Status)
            /// 빈 바이트의 절반 넘게 가장 큰 구간 밖에 있으면 경고색이다 — 빈 양만 보고 큰 자원(렌더 타깃)이 들어갈 것이라 믿을 수 없는 지점이다.
            static constexpr float32 kFragmentationWarning = 0.5f;

            /** @brief 칸 안에서 글을 오른쪽 끝에 맞춥니다(숫자 칸 — 자릿수가 같은 오른쪽 끝에 선다). */
            static void textRightAligned( const string& text )
            {
                const float32 width = ImGui::CalcTextSize( text.c_str() ).x;
                const float32 room  = ImGui::GetContentRegionAvail().x;
                if ( room > width )
                    ImGui::SetCursorPosX( ImGui::GetCursorPosX() + room - width );
                ImGui::TextUnformatted( text.c_str() );
            }

            /** @brief 비교 상태의 글을 그립니다 — 메모리가 늘면 경고색, 줄면 성공색, 같으면 흐리게(색이 뜻을 말한다: 좋음 · 나쁨). */
            static void drawStatusText( const string& text, MemoryDiffStatus status, bool bRightAligned )
            {
                if ( bRightAligned )
                {
                    const float32 width = ImGui::CalcTextSize( text.c_str() ).x;
                    const float32 room  = ImGui::GetContentRegionAvail().x;
                    if ( room > width )
                        ImGui::SetCursorPosX( ImGui::GetCursorPosX() + room - width );
                }
                switch ( status )
                {
                    case MemoryDiffStatus::New:
                    case MemoryDiffStatus::Grown:
                        EditorThemeUtil::textWarning( text.c_str() );
                        return;
                    case MemoryDiffStatus::Shrunk:
                    case MemoryDiffStatus::Gone:
                        EditorThemeUtil::textSuccess( text.c_str() );
                        return;
                    case MemoryDiffStatus::Same:
                        EditorThemeUtil::textMuted( text.c_str() );
                        return;
                }
            }
        };
    } // namespace

    SW_EDITOR_PANEL( MemoryPanel, MemoryPanel::kPanelID, EditorPanelCategory::Tool, MemoryPanel::kMenuOrder );

    MemoryPanel::MemoryPanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
        , _nameFilter{}
        , _selectedAssetPath{}
    {
    }

    void MemoryPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        drawToolbar();
        if ( _viewState._statusLine.empty() == false )
            EditorThemeUtil::textMuted( _viewState._statusLine.c_str() );
        if ( _viewState._currentIndex < 0 )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorMemory", "NoSnapshots" ) );
            return;
        }
        drawSummary();
        drawSheetTabs();
        drawFilterRow();
        drawTable();
    }

    void MemoryPanel::drawToolbar()
    {
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Camera" ), SW_LOCKEY( "EditorMemory", "Capture" ) ) } ) )
            _viewModel.captureLocal();
        EditorAutomationMarks::record( "memory.capture" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMemory", "CaptureTip" ) );

        const utf8* pRemote = SW_LOCKEY( "EditorMemory", "CaptureRemote" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pRemote ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _viewState._bRemoteAvailable == SW_FALSE );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pRemote } ) )
                _viewModel.captureRemote();
        }
        EditorAutomationMarks::record( "memory.captureRemote" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMemory", "CaptureRemoteTip" ) );

        if ( _viewState._listSnapshotLabel.empty() )
            return;

        // 보는 스냅숏 · 비교 앞 — 범위를 고르는 칸은 왼쪽, 내보내기는 오른쪽(scope 왼쪽 · utility 오른쪽).
        const float32 dpiScale = EditorThemeUtil::getDPIScale();
        ImGui::SetNextItemWidth( MemoryPanelInternal::kComboWidth * dpiScale );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##memorySnapshot", _viewState._listSnapshotLabel[static_cast<size_t>( _viewState._currentIndex )].c_str() ) )
        {
            for ( int32 index = 0; index < static_cast<int32>( _viewState._listSnapshotLabel.size() ); ++index )
            {
                const EditorIDScope idScope( index );
                if ( EditorWidgets::drawSelectable( { _viewState._listSnapshotLabel[static_cast<size_t>( index )].c_str(), index == _viewState._currentIndex } ) )
                    _viewModel.selectSnapshot( index );
            }
        }
        EditorAutomationMarks::record( "memory.snapshot" );

        ImGui::SameLine();
        const utf8* pNoComparison = SW_LOCKEY( "EditorMemory", "NoComparison" );
        const utf8* pPreview      = _viewState._compareIndex >= 0 ? _viewState._listSnapshotLabel[static_cast<size_t>( _viewState._compareIndex )].c_str() : pNoComparison;
        ImGui::SetNextItemWidth( MemoryPanelInternal::kComboWidth * dpiScale );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##memoryCompare", pPreview ) )
        {
            if ( EditorWidgets::drawSelectable( { pNoComparison, _viewState._compareIndex < 0 } ) )
                _viewModel.setCompareIndex( ListSelection::kNone );
            for ( int32 index = 0; index < static_cast<int32>( _viewState._listSnapshotLabel.size() ); ++index )
            {
                if ( index == _viewState._currentIndex )
                    continue;
                const EditorIDScope idScope( index );
                if ( EditorWidgets::drawSelectable( { _viewState._listSnapshotLabel[static_cast<size_t>( index )].c_str(), index == _viewState._compareIndex } ) )
                    _viewModel.setCompareIndex( index );
            }
        }
        EditorAutomationMarks::record( "memory.compareWith" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMemory", "CompareWithTip" ) );

        const utf8* pPrevious = SW_LOCKEY( "EditorMemory", "ComparePrevious" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pPrevious ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _viewState._currentIndex <= 0 );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pPrevious } ) )
                _viewModel.compareWithPrevious();
        }
        EditorAutomationMarks::record( "memory.comparePrevious" );

        const utf8* pExportTable    = SW_LOCKEY( "EditorMemory", "ExportTable" );
        const utf8* pExportSnapshot = SW_LOCKEY( "EditorMemory", "ExportSnapshot" );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _viewState._bExportPending != SW_FALSE );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pExportTable ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pExportTable } ) )
                _viewModel.exportTable();
            EditorAutomationMarks::record( "memory.exportTable" );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pExportSnapshot ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pExportSnapshot } ) )
                _viewModel.exportSnapshot();
            EditorAutomationMarks::record( "memory.exportSnapshot" );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorMemory", "ExportTip" ) );
    }

    void MemoryPanel::drawSummary()
    {
        // 합 두 개가 화면의 첫 답이다 — 이 스냅숏의 CPU · GPU 크기. 그 아래 큰 태그부터 막대(데이터라 강조색).
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EditorMemory", "TotalsLine",
                                                 TextArgumentList().addText( "cpu", _viewState._cpuText ).addText( "gpu", _viewState._gpuText ).addText( "source", _viewState._source ) )
                                    .c_str() );
        if ( _viewState._gpuDescription.empty() == false )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( _viewState._gpuDescription.c_str() );
        }
        drawHeapTable();
        if ( _viewState._listTagBar.empty() )
            return;
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
        const EditorTableScope    table  = EditorWidgets::beginTable( "##memoryTagBars",
                                                                      {
                                                                      {  "Tag", ImGuiTableColumnFlags_WidthStretch, MemoryPanelInternal::kValueWeight},
                                                                      {"Share", ImGuiTableColumnFlags_WidthStretch,   MemoryPanelInternal::kBarWeight},
                                                                      { "Live", ImGuiTableColumnFlags_WidthStretch, MemoryPanelInternal::kValueWeight}
        },
                                                                      kFlags );
        if ( table.isOpen() == false )
            return;
        for ( const MemoryTagBar& bar : _viewState._listTagBar )
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( bar._name.c_str() );
            ImGui::TableNextColumn();
            ImGui::ProgressBar( bar._fraction, ImVec2( MemoryPanelInternal::kFullWidth, ImGui::GetTextLineHeight() ), "" );
            ImGui::TableNextColumn();
            MemoryPanelInternal::textRightAligned( bar._bytesText );
        }
    }

    void MemoryPanel::drawHeapTable()
    {
        // 접힌 채 시작한다 — 첫 답은 위의 CPU · GPU 합이고, 힙은 큰 자원이 들어갈 자리를 따질 때 연다(언리얼 rhi.DumpMemory · 유니티 Memory Profiler 의 GPU 칸).
        const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EditorMemory", "GPUHeaps" ) } );
        if ( section.isOpen() == false )
            return;
        EditorAutomationMarks::record( "memory.gpuHeaps" );
        if ( _viewState._listHeapRow.empty() )
        {
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorMemory", "GPUHeapsUnavailable" ) );
            return;
        }
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoSavedSettings;
        constexpr float32         kValue = MemoryPanelInternal::kValueWeight;
        const EditorTableScope    table  = EditorWidgets::beginHeaderTable( "##memoryHeaps",
                                                                            {
                                                                            {              "Heap", ImGuiTableColumnFlags_WidthStretch, MemoryPanelInternal::kNameColumnWeight},
                                                                            {         "Allocated", ImGuiTableColumnFlags_WidthStretch,                                 kValue},
                                                                            {          "Reserved", ImGuiTableColumnFlags_WidthStretch,                                 kValue},
                                                                            {            "Budget", ImGuiTableColumnFlags_WidthStretch,                                 kValue},
                                                                            {"Largest free range", ImGuiTableColumnFlags_WidthStretch,                                 kValue},
                                                                            {     "Fragmentation", ImGuiTableColumnFlags_WidthStretch,                                 kValue}
        },
                                                                            kFlags );
        if ( table.isOpen() == false )
            return;
        for ( const MemoryHeapRow& row : _viewState._listHeapRow )
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( row._name.c_str() );
            for ( const string* pText : { &row._allocatedText, &row._reservedText, &row._budgetText, &row._largestFreeText } )
            {
                ImGui::TableNextColumn();
                MemoryPanelInternal::textRightAligned( *pText );
            }
            ImGui::TableNextColumn();
            const bool bWarning = row._fragmentation >= MemoryPanelInternal::kFragmentationWarning;
            if ( bWarning )
            {
                const float32 width = ImGui::CalcTextSize( row._fragmentationText.c_str() ).x;
                const float32 room  = ImGui::GetContentRegionAvail().x;
                if ( room > width )
                    ImGui::SetCursorPosX( ImGui::GetCursorPosX() + room - width );
                EditorThemeUtil::textWarning( row._fragmentationText.c_str() );
            }
            else
                MemoryPanelInternal::textRightAligned( row._fragmentationText );
        }
    }

    void MemoryPanel::drawSheetTabs()
    {
        const EditorTabScope tabBar = EditorWidgets::beginTabBar( "##memorySheets" );
        if ( tabBar.isOpen() == false )
            return;
        for ( uint32 sheetIndex = 0; sheetIndex < kMemorySheetCount; ++sheetIndex )
        {
            const MemorySheetKind kind  = static_cast<MemorySheetKind>( sheetIndex );
            const utf8*           pName = MemorySheetSchema::find( kind )._pName;
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( pName ) )
            {
                if ( _viewState._sheet != kind )
                {
                    _viewModel.selectSheet( kind );
                    _selectedAssetPath.clear();
                }
            }
            EditorAutomationMarks::recordFormat( "memory.tab.%#", pName );
        }
    }

    void MemoryPanel::drawFilterRow()
    {
        const float32 dpiScale = EditorThemeUtil::getDPIScale();
        if ( EditorWidgets::drawSearchField( "##memoryNameFilter", _nameFilter, SW_LOCKEY( "EditorMemory", "FilterHint" ), MemoryPanelInternal::kSearchWidth * dpiScale, true, "memory.nameFilter" ) )
            _viewModel.setNameFilter( _nameFilter.c_str() );
        if ( _viewState._listFilterOption.empty() == false )
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth( MemoryPanelInternal::kKindFilterWidth * dpiScale );
            if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##memoryKindFilter", _viewState._listFilterOption[_viewState._filterIndex].c_str() ) )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( _viewState._listFilterOption.size() ); ++index )
                {
                    const EditorIDScope idScope( static_cast<int32>( index ) );
                    if ( EditorWidgets::drawSelectable( { _viewState._listFilterOption[index].c_str(), index == _viewState._filterIndex } ) )
                        _viewModel.setFilterIndex( index );
                }
            }
            EditorAutomationMarks::record( "memory.kindFilter" );
        }
        if ( _viewState._sheet == MemorySheetKind::Assets )
        {
            const utf8* pReveal = SW_LOCKEY( "EditorMemory", "ShowInContentBrowser" );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pReveal ) );
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _selectedAssetPath.empty() );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "FolderOpen" ), pReveal ) } ) )
                    revealSelectedAsset();
            }
            EditorAutomationMarks::record( "memory.reveal" );
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%u / %u", static_cast<uint32>( _viewState._listRow.size() ), _viewState._sheetRowCount );
    }

    void MemoryPanel::drawTable()
    {
        const vector<MemoryTableColumn>& listColumn = _viewState._listColumn;
        if ( listColumn.empty() )
            return;
        if ( _viewState._listRow.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorMemory", "NoRows" ) );
            return;
        }
        // 줄무늬 · 머리 띠 없이 칸 정렬로 읽는다. 시트 · 비교마다 칸이 달라 표 id 를 가른다(정렬 상태가 섞이지 않게).
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoBordersInBody |
                                           ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다
        const EditorIDScope       idScope( static_cast<int32>( _viewState._sheet ) * MemoryPanelInternal::kTableIDStride + ( _viewState._bCompareMode != SW_FALSE ? 1 : 0 ) );
        vector<EditorTableColumn> listTableColumn;
        listTableColumn.reserve( listColumn.size() );
        for ( uint32 column = 0; column < static_cast<uint32>( listColumn.size() ); ++column )
        {
            ImGuiTableColumnFlags flags = listColumn[column]._bNumeric != SW_FALSE ? ImGuiTableColumnFlags_PreferSortDescending : ImGuiTableColumnFlags_None;
            if ( column == _viewState._sortColumn )
                flags |= ImGuiTableColumnFlags_DefaultSort;
            // 이름 칸(첫 칸)이 가장 넓다 — 경로 · 콜스택 글이 잘리지 않게.
            listTableColumn.push_back( EditorTableColumn{ listColumn[column]._name.c_str(), flags, column == 0 ? MemoryPanelInternal::kNameColumnWeight : MemoryPanelInternal::kValueWeight, column } );
        }
        const EditorTableScope table = EditorWidgets::beginHeaderTable( "##memoryTable", listTableColumn, kFlags, ImGui::GetContentRegionAvail() );
        if ( table.isOpen() == false )
        {
            return;
        }
        if ( ImGuiTableSortSpecs* pSortSpecs = ImGui::TableGetSortSpecs(); pSortSpecs != nullptr && pSortSpecs->SpecsDirty && pSortSpecs->SpecsCount > 0 )
        {
            _viewModel.setSort( static_cast<uint32>( pSortSpecs->Specs[0].ColumnUserID ),
                                pSortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Descending ? SortOrder::Descending : SortOrder::Ascending );
            pSortSpecs->SpecsDirty = false;
        }

        const bool        bCompareMode = _viewState._bCompareMode != SW_FALSE;
        const size_t      columnCount  = listColumn.size();
        EditorVirtualList virtualList( static_cast<int32>( _viewState._listRow.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const MemoryTableRow& row = _viewState._listRow[static_cast<size_t>( rowIndex )];
                const EditorIDScope   idScope2( rowIndex );
                ImGui::TableNextRow();
                for ( size_t column = 0; column < columnCount && column < row._listCell.size(); ++column )
                {
                    ImGui::TableNextColumn();
                    const bool bNumeric = listColumn[column]._bNumeric != SW_FALSE;
                    if ( column == 0 )
                    {
                        // 줄 고르기 — 첫 칸의 고르기 칸이 줄 전체에 걸친다(고른 줄만 강조색).
                        const bool bSelected = row._assetPath.empty() == false && row._assetPath == _selectedAssetPath;
                        if ( EditorWidgets::drawSelectable( { row._listCell[column].c_str(), bSelected, EditorSelectableFlags::SpanAllColumns } ) && row._assetPath.empty() == false )
                            _selectedAssetPath = row._assetPath;
                        continue;
                    }
                    const bool bDiffValue = bCompareMode && column + MemoryPanelInternal::kDiffTailColumns >= columnCount; // Delta · Status 칸
                    if ( bDiffValue )
                        MemoryPanelInternal::drawStatusText( row._listCell[column], row._status, bNumeric );
                    else if ( bNumeric )
                        MemoryPanelInternal::textRightAligned( row._listCell[column] );
                    else
                        ImGui::TextUnformatted( row._listCell[column].c_str() );
                }
            }
        }
        if ( _viewState._listRow.empty() == false )
            EditorAutomationMarks::record( "memory.table" );
    }

    void MemoryPanel::revealSelectedAsset()
    {
        EditorPanelRegistrySubsystem* pPanels = EditorPanelRegistrySubsystem::findInEditorScope();
        if ( pPanels == nullptr || pPanels->setPanelOpen<ContentBrowserPanel>( true ) == false )
            return;
        ContentBrowserPanel* pBrowser = pPanels->findPanel<ContentBrowserPanel>();
        if ( pBrowser != nullptr && pBrowser->revealAsset( _selectedAssetPath ) == false )
            SW_LOG_WARNING_ID( "MemoryPanel.AssetNotOnDisk", "'%#' has no loose file to show (it lives only in a cooked pack or is not a path)", _selectedAssetPath );
    }
} // namespace sw::editor
