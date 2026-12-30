#include "pch.h"

#include "Editor/Panels/Asset/Catalog/CatalogTableEditor.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct CatalogTableEditorInternal
        {
            static constexpr float32 kActionButtonGapCount = 3.0f;   ///< 행 단추 넷 사이의 틈 수
            static constexpr float32 kChildPopupColumns    = 100.0f; ///< 글자 칸 · 줄 수
            static constexpr float32 kChildPopupLines      = 30.0f;
            static constexpr float32 kCurvePreviewLines    = 3.0f;
            static constexpr float32 kCurvePopupColumns    = 75.0f;
            static constexpr float32 kCurvePopupLines      = 40.0f;
            static constexpr float32 kRowShadeAlpha        = 0.12f;

            static constexpr EditorPx kColumnWidth{ 130.0f };            ///< 96 DPI 기준입니다
            static constexpr float32  kCurveKeyFieldColumns = 16.0f;     ///< 곡선 키 줄의 칸 폭(글자 칸 수)
            static constexpr EditorPx kChildColumnWidth{ 120.0f };       ///< 수와 Children · Curves 단추
            static constexpr EditorPx kChildActionColumnWidth{ 210.0f }; ///< 자식 창의 Up · Down · Reset · Remove 단추
            static constexpr int32    kExtraColumnCount = 2;             ///< 자식 수 · 행 동작
            static constexpr int32    kMaxVisibleRows   = 12;            ///< 넘으면 테이블 안에서 세로로 스크롤한다
            static constexpr float32  kCurveGraphLines  = 12.0f;         ///< 곡선 창 그래프의 높이(글자 줄 수 — 시퀀서 곡선 편집기와 같다)

            /**
             * @brief 그룹 테이블의 바깥 높이입니다 — 행 수만큼(최대 `kMaxVisibleRows`)만 차지합니다.
             * @details 스크롤 표(ScrollX · ScrollY)에 바깥 높이 0 을 주면 ImGui 는 남은 높이를 모두 준다. 그러면 첫 그룹이 패널을 다 차지해
             *          그 아래의 "Add row" 단추와 다음 그룹이 창 밖으로 밀린다.
             */
            static float32 computeOuterHeight( size_t rowCount )
            {
                const ImGuiStyle& style        = ImGui::GetStyle();
                const float32     headerHeight = ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f;
                const float32     rowHeight    = ImGui::GetFrameHeight() + style.CellPadding.y * 2.0f;
                const int32       shownRows    = rowCount < static_cast<size_t>( kMaxVisibleRows ) ? static_cast<int32>( rowCount ) : kMaxVisibleRows;
                const int32       paddedRows   = shownRows > 0 ? shownRows : 1;
                return headerHeight + rowHeight * static_cast<float32>( paddedRows ) + style.ScrollbarSize + style.FrameBorderSize * 2.0f + 2.0f;
            }
        };
    } // namespace

    CatalogTableEditor::CatalogTableEditor()
        : _listCurve{}
        , _listGradient{}
        , _curveKey{}
        , _childKey{}
        , _listProbeCurve{}
        , _mapRowHasCurve{}
        , _pProbeDocument{ nullptr }
        , _cellText{}
        , _listSample{}
        , _listGradientColor{}
        , _visibleRow{}
        , _listChildSection{}
        , _curveOwner{}
        , _childOwner{}
        , _graphCurveLabel{}
        , _probeGeneration{ 0 }
        , _openCurvePopup{}
        , _openChildPopup{}
        , _editText{}
        , _lastActionText{}
        , _pending{}
        , _graphState{}
        , _editID{ 0 }
        , _rowFilter{}
    {
    }

    void CatalogTableEditor::reset()
    {
        _editText.clear();
        _editID  = 0;
        _pending = CatalogTableEditModel{};
        _curveOwner.reset();
        _childOwner.reset();
        _graphCurveLabel.clear();
        _openCurvePopup = {};
        _openChildPopup = {};
    }

    ChangeResult CatalogTableEditor::draw( CatalogDocument& inoutDocument )
    {
        if ( inoutDocument.isParsed() == false )
        {
            EditorWidgets::drawEmptyHint( inoutDocument.getError().empty() ? "Nothing to show" : inoutDocument.getError().c_str() );
            return ChangeResult::Unchanged;
        }

        if ( inoutDocument.getInheritanceError().empty() == false )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", inoutDocument.getInheritanceError().c_str() );
        // 언리얼 Data Table 의 행 검색처럼 칸 값으로 거른다.
        EditorWidgets::drawSearchField( "##catalogRowFilter", _rowFilter, SW_LOCKEY( "EdCommon", "SearchHint" ), EditorWidth::fill(), false, "catalog.rowFilter" );

        bool bFirstCell        = true;
        bool bFirstCurveButton = true;
        bool bFirstVariantRow  = true;
        _visibleRow.sync( inoutDocument, _rowFilter.c_str() );
        const vector<CatalogDocument::Group>& listGroup = inoutDocument.getGroups();
        for ( size_t groupIndex = 0; groupIndex < listGroup.size(); ++groupIndex )
        {
            drawGroup( inoutDocument, listGroup[groupIndex], _visibleRow.get( groupIndex ), groupIndex == 0, bFirstCell, bFirstCurveButton, bFirstVariantRow );
        }
        drawCurvePopup( inoutDocument );
        drawChildPopup( inoutDocument );
        return applyPending( inoutDocument );
    }

    void CatalogTableEditor::drawGroup( const CatalogDocument& document, const CatalogDocument::Group& group, const vector<int32>& listVisibleRow, bool bFirstGroup, bool& inoutbFirstCell,
                                        bool& inoutbFirstCurveButton, bool& inoutbFirstVariantButton )
    {
        const ScopedEditorID                    idScope( group._name.c_str() );
        StringBuilder<constant::buffer::kMax64> subtitle;
        if ( listVisibleRow.size() == group._listRow.size() )
            subtitle.appendFormat( "%# rows", group._listRow.size() );
        else
            subtitle.appendFormat( "%# / %# rows", listVisibleRow.size(), group._listRow.size() );
        EditorWidgets::drawSectionHeader( group._name.c_str(), subtitle.c_str() );
        if ( group._duplicateID.empty() == false )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "Two rows share the id '%s' - the loader refuses this", group._duplicateID.c_str() );

        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
        const EditorSize          outerSize{ EditorWidth::inherit(), EditorHeight::measured( CatalogTableEditorInternal::computeOuterHeight( listVisibleRow.size() ) ) };
        // 동작 칸은 맨 앞에 고정한다 - 맨 뒤면 칸이 많은 표에서 가로 스크롤 밖으로 밀려 행을 복사 · 삭제하지 못한다.
        // 폭은 줄 동작 단추를 모두 한 줄에 담는 값이다 - 고정 폭이면 글꼴 · 번역에 따라 뒤 단추가 칸 밖으로 잘린다.
        const float32                      spacing     = ImGui::GetStyle().ItemSpacing.x;
        const float32                      actionWidth = EditorChrome::measureSmallButton( SW_LOCKEY( "EdLabel", "Duplicate" ) ) + EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Remove" ) ) +
                                                         EditorChrome::measureSmallButton( SW_LOCKEY( "EdLabel", "CreateVariant" ) ) + EditorChrome::measureSmallButton( SW_LOCKEY( "EditorCatalog", "Children" ) ) + spacing * CatalogTableEditorInternal::kActionButtonGapCount;
        vector<EditorWidgets::TableColumn> listTableColumn;
        listTableColumn.reserve( group._listColumn.size() + static_cast<size_t>( CatalogTableEditorInternal::kExtraColumnCount ) );
        listTableColumn.push_back( EditorWidgets::TableColumn::fixed( "##actions", EditorWidth::measured( actionWidth ) ) );
        for ( const string& column : group._listColumn )
        {
            listTableColumn.push_back( EditorWidgets::TableColumn::fixed( column.c_str(), EditorWidth::px( CatalogTableEditorInternal::kColumnWidth ) ) );
        }
        listTableColumn.push_back( EditorWidgets::TableColumn::fixed( "children", EditorWidth::px( CatalogTableEditorInternal::kChildColumnWidth ) ) );
        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##CatalogRows", listTableColumn, kTableFlags, outerSize ) )
        {
            ImGui::TableSetupScrollFreeze( 1, 1 );
            ImGui::TableHeadersRow();

            EditorVirtualList virtualList( static_cast<int32>( listVisibleRow.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 rowPosition = virtualList.getBegin(); rowPosition < virtualList.getEnd(); ++rowPosition )
                {
                    drawRow( document, group, listVisibleRow[static_cast<size_t>( rowPosition )], rowPosition, bFirstGroup, inoutbFirstCell, inoutbFirstCurveButton, inoutbFirstVariantButton );
                }
            }
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "AddRow" ) } ) )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::AddRow, nullopt, string(), group._name };
        if ( bFirstGroup )
            EditorAutomationTags::record( "catalog.addrow.first" );
    }

    void CatalogTableEditor::drawRow( const CatalogDocument& document, const CatalogDocument::Group& group, int32 elementIndex, int32 rowPosition, bool bFirstGroup, bool& inoutbFirstCell,
                                      bool& inoutbFirstCurveButton, bool& inoutbFirstVariantButton )
    {
        const ScopedEditorID idScope( elementIndex );
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex( 0 );
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdLabel", "Duplicate" ) } ) )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::DuplicateRow, elementIndex, string(), string() };
        if ( rowPosition == 0 && bFirstGroup )
            EditorAutomationTags::record( "catalog.row.duplicate.first" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::RemoveRow, elementIndex, string(), string() };
        if ( rowPosition == 0 && bFirstGroup )
            EditorAutomationTags::record( "catalog.row.remove.first" );
        const bool bCanCreateVariant = document.canCreateVariant( elementIndex );
        if ( bCanCreateVariant )
        {
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdLabel", "CreateVariant" ) } ) )
                _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::CreateVariant, elementIndex, string(), string() };
            // 자식 창 버튼은 줄 동작과 함께 고정 열에 둔다 - 끝 열이면 칸이 많은 표에서 가로로 스크롤해야 보인다.
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "Children" ) } ) )
            {
                _childOwner = elementIndex;
                _openChildPopup.request();
            }
            if ( rowPosition == 0 && bFirstGroup )
                EditorAutomationTags::record( "catalog.children.open" );
            // 시나리오가 "물려받는 첫 행" 을 고를 수 있게 한다.
            if ( inoutbFirstVariantButton && document.getParsed().getElement( elementIndex ).findAttribute( AssetXMLFormat::kBaseAttribute ).has_value() )
            {
                EditorAutomationTags::record( "catalog.children.open.variant" );
                inoutbFirstVariantButton = false;
            }
        }

        for ( size_t columnIndex = 0; columnIndex < group._listColumn.size(); ++columnIndex )
        {
            ImGui::TableSetColumnIndex( static_cast<int32>( columnIndex ) + 1 );
            drawCell( document, elementIndex, group._listColumn[columnIndex], inoutbFirstCell, EditorWidth::fill() );
            inoutbFirstCell = false;
        }

        const CatalogXMLElement& element = document.getParsed().getElement( elementIndex );
        ImGui::TableSetColumnIndex( static_cast<int32>( group._listColumn.size() ) + 1 );
        if ( element._listChild.empty() )
            ImGui::TextDisabled( "-" );
        else
            ImGui::Text( "%d", static_cast<int32>( element._listChild.size() ) );
        const bool bHovered = bCanCreateVariant == false && element._listChild.empty() == false && ImGui::IsItemHovered();
        if ( element._listChild.empty() == false && probeRowHasCurve( document, elementIndex ) )
        {
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Curves" ) } ) )
            {
                _curveOwner = elementIndex;
                _openCurvePopup.request();
                _graphCurveLabel.clear(); // 경로는 행 안쪽 경로라 두면 다른 행의 같은 경로 곡선이 그래프에 열린다
            }
            if ( inoutbFirstCurveButton )
                EditorAutomationTags::record( "catalog.curves.open" );
            inoutbFirstCurveButton = false;
        }
        if ( bHovered )
        {
            if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
            {
                for ( const int32 childIndex : element._listChild )
                {
                    ImGui::TextUnformatted( document.getParsed().getElement( childIndex )._name.c_str() );
                }
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "EditNestedElementsInTheRawTextView" ) );
            }
        }
    }

    bool CatalogTableEditor::probeRowHasCurve( const CatalogDocument& document, int32 elementIndex )
    {
        if ( _pProbeDocument != &document || _probeGeneration != document.getGeneration() )
        {
            _mapRowHasCurve.clear();
            _pProbeDocument  = &document;
            _probeGeneration = document.getGeneration();
        }
        const auto found = _mapRowHasCurve.find( elementIndex );
        if ( found != _mapRowHasCurve.end() )
            return found->second;
        CatalogCurve::collectCurves( document.getParsed(), elementIndex, _listProbeCurve );
        const bool bHasCurve = _listProbeCurve.empty() == false;
        _mapRowHasCurve.emplace( elementIndex, bHasCurve );
        return bHasCurve;
    }

    void CatalogTableEditor::drawCell( const CatalogDocument& document, int32 elementIndex, const string& column, bool bFirstCell, EditorWidth width )
    {
        const ScopedEditorID idScope( column.c_str() );
        const string*        pValue     = document.findCellValue( elementIndex, column );
        const utf8*          pInherited = pValue == nullptr ? document.findInheritedValue( elementIndex, column ) : nullptr;
        const string_view    shown      = pValue != nullptr ? string_view( *pValue ) : ( pInherited != nullptr ? string_view( pInherited ) : string_view{} );
        string               committed;
        // 휠클릭 = 상속값으로(EditorUI R10) — `_base` 를 적은 행이 적은 칸만(`CatalogDocument::canRevertToInherited`). 칸을 지우면 `_base` 의 값(없으면 스키마 기본)이 보인다(데이터 상속 규칙). 되돌리기는 행 메뉴의 Unset 과 같은 한 단계다.
        const bool     bCanRevert = document.canRevertToInherited( elementIndex, column );
        const CellEdit cellEdit   = drawValueField( shown, pValue == nullptr, pInherited != nullptr, width, false, bCanRevert, pValue != nullptr, committed );
        // 시나리오가 휠클릭할 칸 — `catalog.revert.<행 id>.<칸>`(되돌릴 수 있는 칸에만).
        const string* pRowID = bCanRevert && EditorAutomationTags::isEnabled() ? document.findCellValue( elementIndex, "id" ) : nullptr;
        if ( pRowID != nullptr )
            EditorAutomationTags::recordFormat( "catalog.revert.%#.%#", pRowID->c_str(), column.c_str() );
        if ( cellEdit == CellEdit::Commit )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::SetCell, elementIndex, column, committed };
        if ( cellEdit == CellEdit::Unset )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::UnsetCell, elementIndex, column, string() };
        if ( bFirstCell )
            EditorAutomationTags::record( "catalog.cell.first" );
    }

    CatalogTableEditor::CellEdit CatalogTableEditor::drawValueField( string_view shown, bool bAbsent, bool bDim, EditorWidth width, bool bMarkFirst, bool bCanRevert, bool bCanUnset, string& outCommitted )
    {
        ScopedEditorChrome resetGroup = EditorWidgets::beginResetToDefaultGroup();
        const ImGuiID      cellID     = ImGui::GetID( "##cell" );
        const bool         bEditing   = _editID == cellID;
        string&            display    = _cellText; // 칸마다 사본을 짓지 않는다 — 버퍼를 재사용하고 이 함수는 재귀하지 않는다
        bool               bChanged   = false;
        if ( bEditing )
            display = _editText;
        else if ( shown.empty() )
            display.clear();
        else
            display.assign( shown.data(), shown.size() );
        {
            ScopedEditorStyle cellStyle;
            if ( bAbsent && bEditing == false )
            {
                cellStyle.push( ScopedEditorStyle::ColorValue{
                    ImGuiCol_FrameBg, Color{ 0.0f, 0.0f, 0.0f, CatalogTableEditorInternal::kRowShadeAlpha }
                } ); // 속성이 없는 칸은 어둡게 — 비어 있는 값과 다르다
            }
            if ( bDim && bEditing == false )
                cellStyle.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } ); // 물려받은 값은 흐리게 — 이 행이 적은 값이 아니다
            bChanged = EditorWidgets::drawTextField( "##cell", display, width );
        }
        if ( bMarkFirst )
            EditorAutomationTags::record( "catalog.children.cell" );
        if ( bChanged )
        {
            _editID   = cellID;
            _editText = display;
        }
        bool bCommitted = false;
        if ( ImGui::IsItemDeactivatedAfterEdit() )
        {
            if ( shown != string_view( _editText ) )
            {
                outCommitted = _editText;
                bCommitted   = true;
            }
            _editID = 0;
        }
        else if ( ImGui::IsItemDeactivated() && bEditing )
        {
            _editID = 0;
        }
        bool bHovered = false;
        bool bUnset   = resetGroup.finishResetToDefaultGroup( bCanRevert, bHovered );
        if ( bCanUnset )
        {
            if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginItemContextMenu( "##cellMenu" ) )
                bUnset = EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "UnsetAttribute" ) } ) || bUnset;
        }
        if ( bUnset )
            return CellEdit::Unset;
        return bCommitted ? CellEdit::Commit : CellEdit::None;
    }

    void CatalogTableEditor::drawChildPopup( const CatalogDocument& document )
    {
        constexpr const utf8* kPopupName = "Children##catalogChildren";
        _openChildPopup.openIfRequested( kPopupName );
        EditorChrome::setNextWindowExtent( EditorTextExtent::ofText( CatalogTableEditorInternal::kChildPopupColumns, CatalogTableEditorInternal::kChildPopupLines ), EditorSizeCond::Appearing );
        bool                    bOpen      = true;
        const ScopedEditorPopup popupScope = EditorInputGUI::beginModal( kPopupName, &bOpen, 0 );
        if ( popupScope.isOpen() == false )
            return;
        // 창이 열린 채 편집기가 비워지면(`reset`) 그릴 표가 없다 — 아래 편집은 표가 있을 때만 `_childOwner` 를 읽는다.
        if ( _childKey.matches( document, _childOwner ) == false )
        {
            if ( _childOwner.has_value() )
                document.collectChildSections( *_childOwner, _listChildSection );
            else
                _listChildSection.clear();
            _childKey.store( document, _childOwner );
        }
        if ( _listChildSection.empty() )
        {
            EditorWidgets::drawEmptyHint( document.getInheritanceError().empty() ? SW_LOCKEY( "EditorCatalog", "NoChildRules" ) : document.getInheritanceError().c_str() );
        }
        else
        {
            const ScopedEditorChild childScope   = EditorWidgets::beginChild( "##childList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } );
            bool                    bFirstCell   = true;
            bool                    bFirstAdd    = true;
            bool                    bFirstRemove = true;
            for ( const CatalogChildSection& section : _listChildSection )
            {
                drawChildSection( section, bFirstCell, bFirstAdd, bFirstRemove );
            }
        }
        const bool bCloseClicked = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Close" ) } );
        EditorAutomationTags::record( "catalog.children.close" );
        if ( bCloseClicked || bOpen == false )
        {
            _childOwner.reset();
            ImGui::CloseCurrentPopup();
        }
    }

    void CatalogTableEditor::drawChildSectionActions( const CatalogChildSection& section, bool& inoutbFirstAdd )
    {
        // 구조체 칸은 하나뿐이라 더할 것이 없다.
        if ( section._type == CatalogChildSectionType::Field )
            return;
        const auto groupEdit = [this, &section]( CatalogTableEditModel::Type type )
        { _pending = CatalogTableEditModel{ type, _childOwner.value(), section._name, string(), section._ownerPath }; };
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "AddChild" ) } ) )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::AddChildNode, _childOwner.value(), section._name, section._keyAttribute, section._ownerPath };
        if ( inoutbFirstAdd )
            EditorAutomationTags::record( "catalog.children.add" );
        inoutbFirstAdd = false;
        if ( section._type != CatalogChildSectionType::Whole || section._bHasParent == false )
            return;
        // 규칙에 없는 칸: 물려받는다 · 적어서 바꾼다 · 비운다 가운데 하나다.
        if ( section._bOverridden || section._bCleared )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "UseInherited" ) } ) )
                groupEdit( CatalogTableEditModel::Type::InheritChildGroup );
        }
        const bool bInherited = section._bOverridden == false && section._bCleared == false;
        if ( bInherited && section._listNode.empty() == false )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "OverrideInherited" ) } ) )
                groupEdit( CatalogTableEditModel::Type::OverrideChildGroup );
        }
        if ( section._bCleared == false )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "ClearInherited" ) } ) )
                groupEdit( CatalogTableEditModel::Type::ClearChildGroup );
            EditorAutomationTags::record( "catalog.children.clear" );
        }
    }

    void CatalogTableEditor::drawChildSection( const CatalogChildSection& section, bool& inoutbFirstCell, bool& inoutbFirstAdd, bool& inoutbFirstRemove )
    {
        const ScopedEditorID idScope( section._title.c_str() );
        const utf8*          pState = nullptr;
        if ( section._bCleared )
            pState = SW_LOCKEY( "EditorCatalog", "ChildCleared" );
        else if ( section._bOverridden && section._bHasParent )
            pState = SW_LOCKEY( "EditorCatalog", "ChildOverridden" );
        StringBuilder<constant::buffer::kMax64> subtitle;
        subtitle.appendFormat( "%# rows", section._listNode.size() );
        EditorWidgets::drawSectionHeader( section._title.c_str(), pState != nullptr ? pState : subtitle.c_str() );
        drawChildSectionActions( section, inoutbFirstAdd );
        if ( section._listNode.empty() == false && section._listColumn.empty() == false )
        {
            const bool                         bActions    = section._type != CatalogChildSectionType::Field;
            constexpr ImGuiTableFlags          kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
            vector<EditorWidgets::TableColumn> listTableColumn;
            listTableColumn.reserve( section._listColumn.size() + 1 );
            if ( bActions )
                listTableColumn.push_back( EditorWidgets::TableColumn::fixed( "##actions", EditorWidth::px( CatalogTableEditorInternal::kChildActionColumnWidth ) ) );
            for ( const string& column : section._listColumn )
            {
                listTableColumn.push_back( EditorWidgets::TableColumn::fixed( column.c_str(), EditorWidth::px( CatalogTableEditorInternal::kColumnWidth ) ) );
            }
            if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##ChildRows", listTableColumn, kTableFlags, EditorSize{ EditorWidth::inherit(), EditorHeight::measured( CatalogTableEditorInternal::computeOuterHeight( section._listNode.size() ) ) } ) )
            {
                ImGui::TableSetupScrollFreeze( bActions ? 1 : 0, 1 );
                ImGui::TableHeadersRow();
                for ( size_t nodeIndex = 0; nodeIndex < section._listNode.size(); ++nodeIndex )
                {
                    drawChildNode( section, section._listNode[nodeIndex], static_cast<int32>( nodeIndex ), inoutbFirstCell, inoutbFirstRemove );
                }
            }
        }
    }

    void CatalogTableEditor::drawChildNode( const CatalogChildSection& section, const CatalogChildNode& node, int32 nodePosition, bool& inoutbFirstCell, bool& inoutbFirstRemove )
    {
        const ScopedEditorID idScope( nodePosition );
        ImGui::TableNextRow();
        const bool bActions = section._type != CatalogChildSectionType::Field;
        const bool bLocked  = node._bRemoved || ( section._type == CatalogChildSectionType::Whole && section._bOverridden == false );
        if ( bActions )
        {
            ImGui::TableSetColumnIndex( 0 );
            const auto nodeEdit = [this, &node]( CatalogTableEditModel::Type type )
            { _pending = CatalogTableEditModel{ type, _childOwner.value(), string(), string(), node._path }; };
            if ( node._bRemoved )
            {
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorCatalog", "ChildRemoved" ) );
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "RestoreChild" ) } ) )
                    nodeEdit( CatalogTableEditModel::Type::RestoreChildNode );
                EditorAutomationTags::record( "catalog.children.restore" );
            }
            else if ( bLocked == false )
            {
                if ( section._type == CatalogChildSectionType::List && section._bHasParent )
                {
                    if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "MoveEarlier" ) } ) )
                        nodeEdit( CatalogTableEditModel::Type::MoveChildEarlier );
                    ImGui::SameLine();
                    if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "MoveLater" ) } ) )
                        nodeEdit( CatalogTableEditModel::Type::MoveChildLater );
                    if ( node._bMoved )
                    {
                        ImGui::SameLine();
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorCatalog", "ResetOrder" ) } ) )
                            nodeEdit( CatalogTableEditModel::Type::ResetChildOrder );
                    }
                    ImGui::SameLine();
                }
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
                    nodeEdit( CatalogTableEditModel::Type::RemoveChildNode );
                if ( inoutbFirstRemove )
                    EditorAutomationTags::record( "catalog.children.remove" );
                inoutbFirstRemove = false;
            }
        }
        const int32 firstColumn = bActions ? 1 : 0;
        for ( size_t cellIndex = 0; cellIndex < node._listCell.size(); ++cellIndex )
        {
            const CatalogChildNode::Cell& cell = node._listCell[cellIndex];
            ImGui::TableSetColumnIndex( firstColumn + static_cast<int32>( cellIndex ) );
            const ScopedEditorID idScope2( cell._column.c_str() );
            const bool           bReadOnly = bLocked || ( cell._bKey && node._bInherited );
            if ( bReadOnly )
            {
                // 물려받은 원소의 열쇠와 뺀 원소는 고칠 수 없다 - 글로만 보인다.
                ImGui::TextDisabled( "%s", cell._value.c_str() );
            }
            else
            {
                // 휠클릭 = 상속값으로(R10) — 이 원소가 적은 열쇠 아닌 칸만(메뉴의 Unset 과 같은 조건 · 같은 편집).
                string         committed;
                const bool     bCanUnset = cell._bWritten && cell._bKey == false;
                const CellEdit cellEdit  = drawValueField( cell._value, cell._bWritten == false, cell._bInherited, EditorWidth::fill(), inoutbFirstCell, bCanUnset, bCanUnset, committed );
                if ( cellEdit == CellEdit::Commit )
                    _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::SetChildCell, _childOwner.value(), cell._column, committed, node._path };
                if ( cellEdit == CellEdit::Unset )
                    _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::UnsetChildCell, _childOwner.value(), cell._column, string(), node._path };
                inoutbFirstCell = false;
            }
        }
    }

    ChangeResult CatalogTableEditor::applyPending( CatalogDocument& inoutDocument )
    {
        if ( _pending._type == CatalogTableEditModel::Type::None )
            return ChangeResult::Unchanged;
        const CatalogTableEditModel edit  = std::move( _pending );
        _pending                          = CatalogTableEditModel{};
        expected<string, string> applied  = edit.apply( inoutDocument );
        const bool               bChanged = applied.has_value();
        _lastActionText                   = bChanged ? std::move( *applied ) : std::move( applied.error() );
        if ( bChanged == false )
        {
            SW_LOG_WARNING_ID( "Catalog.TableEditRefused", "Catalog edit refused: %#", _lastActionText.c_str() );
            return ChangeResult::Failed;
        }
        SW_LOG_INFO_ID( "Catalog.TableEdited", "Catalog %#", _lastActionText.c_str() );
        return ChangeResult::Changed;
    }

    void CatalogTableEditor::drawGradientBar( const CatalogGradient& gradient )
    {
        constexpr uint32 kSegmentCount = 32;
        const float32    width         = ImGui::GetContentRegionAvail().x;
        const float32    height        = ImGui::GetFrameHeight();
        const ImVec2     origin        = ImGui::GetCursorScreenPos();
        EditorWidgets::dummy( EditorSize::measured( width, height ) );
        ImDrawList* pDrawList  = ImGui::GetWindowDrawList();
        const ImU32 frameColor = ImGui::ColorConvertFloat4ToU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "Border" ) ) );
        if ( CatalogCurve::trySampleGradient( _listCurve, gradient, kSegmentCount + 1, _listGradientColor ) == false )
        {
            pDrawList->AddRect( origin, ImVec2{ origin.x + width, origin.y + height }, frameColor ); // 네 채널 중 키가 없는 것이 있다 - 띠 대신 빈 틀만 보인다
            return;
        }
        const auto toColor = [this]( uint32 index )
        {
            const float4& color = _listGradientColor[index];
            return ImGui::ColorConvertFloat4ToU32( ImVec4{ color._x, color._y, color._z, color._w } );
        };
        for ( uint32 segment = 0; segment < kSegmentCount; ++segment )
        {
            const float32 left  = origin.x + width * static_cast<float32>( segment ) / static_cast<float32>( kSegmentCount );
            const float32 right = origin.x + width * static_cast<float32>( segment + 1 ) / static_cast<float32>( kSegmentCount );
            const ImU32   from  = toColor( segment );
            const ImU32   to    = toColor( segment + 1 );
            pDrawList->AddRectFilledMultiColor( ImVec2{ left, origin.y }, ImVec2{ right, origin.y + height }, from, to, to, from );
        }
        pDrawList->AddRect( origin, ImVec2{ origin.x + width, origin.y + height }, frameColor );
    }

    void CatalogTableEditor::drawCurveBlock( const CatalogDocument& document, const CatalogCurve& curve )
    {
        const ScopedEditorID idScope( curve._elementIndex );
        ImGui::TextUnformatted( curve._label.c_str() );
        // 미리보기를 누르면 위 그래프가 이 곡선을 연다 — 키는 그래프에서 끌어 고친다(아래 칸은 숫자로 고치는 길).
        const FloatCurve preview = CatalogCurve::makeFloatCurve( curve );
        if ( preview._listKey.empty() == false )
        {
            if ( EditorCurveEditorState::drawPreview( "##plot", preview, EditorHeight::lines( CatalogTableEditorInternal::kCurvePreviewLines ) ) )
            {
                _graphCurveLabel         = curve._label; // 보기 상태 — 문서는 그래프를 놓을 때 바뀐다
                _graphState              = EditorCurveEditorState{};
                _graphState._working     = preview;
                _graphState._bFitPending = true;
            }
            EditorAutomationTags::record( "catalog.curves.preview" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdText", "CurvePreviewOpensGraphTip" ) );
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoKeysYet" ) );
        }
        for ( const CatalogCurve::Key& key : curve._listKey )
        {
            const ScopedEditorID idScope2( key._elementIndex );
            // 폭을 칸마다 넘긴다 — 남은 폭 전부를 쓰면 첫 칸이 줄을 다 차지해 값 · 보간 칸이 창 밖으로 밀렸다.
            const EditorWidth fieldWidth = EditorWidth::columns( CatalogTableEditorInternal::kCurveKeyFieldColumns );
            drawCell( document, key._elementIndex, CatalogCurve::kKeyTimeName, false, fieldWidth );
            ImGui::SameLine();
            drawCell( document, key._elementIndex, CatalogCurve::kKeyValueName, false, fieldWidth );
            ImGui::SameLine();
            drawCell( document, key._elementIndex, CatalogCurve::kKeyInterpolationName, false, fieldWidth );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
                _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::RemoveRow, key._elementIndex, string(), string() };
            if ( key._bValid == false )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "(time or value is not a number)" );
            }
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "AddKey" ) } ) )
            _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::AddCurveKey, curve._elementIndex, string(), string() };
        EditorAutomationTags::record( "catalog.curves.addkey" );
        ImGui::Separator();
    }

    void CatalogTableEditor::drawCurveGraph()
    {
        // 그래프는 곡선 하나를 크게 연다(언리얼 Curve Editor · 유니티 Curve 창처럼 키를 끌어 고친다). 놓을 때 한 번 문서에 적는다 — 끌기 하나가 되돌리기 한 단계다.
        const CatalogCurve* pCurve = _graphCurveLabel.empty() ? nullptr : CatalogCurve::findByLabel( _listCurve, _graphCurveLabel );
        if ( pCurve == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "PickACurvePreviewToEditItInTheGraph" ) );
            return;
        }
        ImGui::TextUnformatted( pCurve->_label.c_str() );
        // 끄는 중 · 칸 입력 중이 아니면 문서에서 다시 뜬다(되돌리기 · 아래 칸의 숫자 편집이 그래프에 보인다) — 시퀀서 곡선 편집기와 같은 규칙이다.
        if ( _graphState._drag == EditorCurveDrag::None && ImGui::IsAnyItemActive() == false )
            _graphState._working = CatalogCurve::makeFloatCurve( *pCurve );
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##curveGraph", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CatalogTableEditorInternal::kCurveGraphLines ) }, ImGuiChildFlags_Borders ) )
        {
            if ( EditorCurveEditorState::drawEditor( _graphState, "catalog.curves.graph" ) )
                _pending = CatalogTableEditModel{ CatalogTableEditModel::Type::SetCurveKeys, pCurve->_elementIndex, string(), string(), CatalogChildPath{}, _graphState._working };
        }
    }

    void CatalogTableEditor::drawCurvePopup( const CatalogDocument& document )
    {
        constexpr const utf8* kPopupName = "Curves##catalogCurves";
        _openCurvePopup.openIfRequested( kPopupName );
        EditorChrome::setNextWindowExtent( EditorTextExtent::ofText( CatalogTableEditorInternal::kCurvePopupColumns, CatalogTableEditorInternal::kCurvePopupLines ), EditorSizeCond::Appearing ); // 그래프(12 줄) 아래에 곡선 목록이 보일 높이
        bool                    bOpen      = true;
        const ScopedEditorPopup popupScope = EditorInputGUI::beginModal( kPopupName, &bOpen, 0 );
        if ( popupScope.isOpen() == false )
            return;
        // 문서 · 세대 · 원소가 그대로면 전 프레임의 곡선 · 묶음이 맞다(키를 고치면 세대가 올라 다시 모은다).
        if ( _curveKey.matches( document, _curveOwner ) == false )
        {
            if ( _curveOwner.has_value() )
                CatalogCurve::collectCurves( document.getParsed(), *_curveOwner, _listCurve );
            else
                _listCurve.clear();
            CatalogCurve::collectGradients( _listCurve, _listGradient );
            _curveKey.store( document, _curveOwner );
        }
        if ( _listCurve.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoCurvesUnderThisRow" ) );
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "EditAKeySTimeValueAndInterpolation" ) );
            for ( const CatalogGradient& gradient : _listGradient )
            {
                ImGui::TextUnformatted( gradient._label.c_str() );
                drawGradientBar( gradient );
            }
            drawCurveGraph();
            ImGui::Separator();
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##curveList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } );
            for ( const CatalogCurve& curve : _listCurve )
            {
                drawCurveBlock( document, curve );
            }
        }
        const bool bClose = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Close" ) } );
        EditorAutomationTags::record( "catalog.curves.close" );
        if ( bClose || bOpen == false )
        {
            _curveOwner.reset();
            ImGui::CloseCurrentPopup();
        }
    }
} // namespace sw::editor
