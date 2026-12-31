#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorCommandTarget.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorCommandGUI.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyGridUndo.h"

#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorPropertyGridInternal
        {
            static constexpr float32 kNameColumnWidth = 150.0f;

            /** @brief 자체 테스트 표식 하나(`<머리>.<꼬리>`)를 방금 그린 항목으로 남깁니다. 테스트가 꺼져 있으면 글을 짓지 않는다. */
            static void recordMark( const utf8* pHead, const string& tail )
            {
                if ( tail.empty() == false )
                    EditorAutomationTags::recordFormat( "%#.%#", pHead, tail );
            }

            /** @brief 화면 밖 행의 자체 테스트 표식을 그 자리 사각형으로 남깁니다 — 시나리오가 요청하면 그 창이 스크롤해 행이 보이게 되고, 다음 프레임에 값이 채워진다. */
            static void recordSkippedMark( const utf8* pHead, const string& tail, float32 minX, float32 minY, float32 maxX, float32 maxY )
            {
                EditorAutomationTags::recordRectFormat( float2{ minX, minY }, float2{ maxX, maxY }, "%#.%#", pHead, tail );
            }

            /**
             * @brief 비트 플래그 열거형을 콤보로 그립니다. 전체 선택 · 해제 · 항목 체크는 @p inoutEditedValue 를 바꾸고 만진 비트를 @p inoutTouchedBits 에 더합니다
             *        (다중 선택은 만진 비트만 나머지에 쓴다). 읽기 전용 행은 부른 쪽(`drawEnumRow`)이 그린다.
             */
            static void drawBitFlagEnum( const PropertyValueRow& row, const PropertyGridViewModel& model, vector<PropertyEnumChoice>& inoutListChoice, int64& inoutEditedValue, uint64& inoutTouchedBits )
            {
                const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##value", row._valueText.c_str() );
                if ( combo.isOpen() == false )
                    return;
                if ( ImGui::IsWindowAppearing() )
                    model.collectEnumChoices( row._typeName, inoutListChoice ); // 선택지는 콤보가 열리는 프레임에만 짓는다
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "SelectAll" ) } ) )
                {
                    for ( const PropertyEnumChoice& choice : inoutListChoice )
                    {
                        inoutEditedValue |= choice._value;
                        inoutTouchedBits |= static_cast<uint64>( choice._value );
                    }
                }
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "ClearAll" ) } ) )
                {
                    inoutEditedValue = 0;
                    inoutTouchedBits = ~uint64{ 0 };
                }
                ImGui::Separator();

                for ( const PropertyEnumChoice& choice : inoutListChoice )
                {
                    if ( choice._value == 0 )
                        continue;
                    bool bChecked = ( ( inoutEditedValue & choice._value ) == choice._value );
                    if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, choice._label.c_str(), &bChecked } ) )
                    {
                        inoutTouchedBits |= static_cast<uint64>( choice._value );
                        if ( bChecked )
                            inoutEditedValue |= choice._value;
                        else
                            inoutEditedValue &= ~choice._value;
                    }
                    EditorWidgets::drawTooltip( choice._tooltip.c_str() );
                }
            }

            /** @brief 하나만 고르는 열거형을 콤보로 그립니다. 고른 값은 @p outEditedValue 에 둡니다. 읽기 전용 행은 부른 쪽(`drawEnumRow`)이 그린다. */
            static void drawPlainEnum( const PropertyValueRow& row, const PropertyGridViewModel& model, vector<PropertyEnumChoice>& inoutListChoice, int64& outEditedValue )
            {
                const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##value", row._valueText.c_str() );
                if ( combo.isOpen() == false )
                    return;
                if ( ImGui::IsWindowAppearing() )
                    model.collectEnumChoices( row._typeName, inoutListChoice ); // 선택지는 콤보가 열리는 프레임에만 짓는다
                for ( const PropertyEnumChoice& choice : inoutListChoice )
                {
                    const bool bSelected = ( choice._value == row._enumValue );
                    if ( EditorWidgets::drawSelectable( { choice._label.c_str(), bSelected } ) )
                        outEditedValue = choice._value;
                    EditorWidgets::drawTooltip( choice._tooltip.c_str() );
                    // 시나리오가 콤보 항목을 누를 수 있게 한다(`inspector.enum.<프로퍼티>.<열거자>`) — 콤보를 연 프레임에만 그려진다.
                    EditorAutomationTags::recordFormat( "inspector.enum.%#.%#", row._propName.c_str(), choice._name );
                    if ( bSelected )
                        ImGui::SetItemDefaultFocus();
                }
            }
        };
    } // namespace

    EditorPropertyGrid::EditorPropertyGrid()
        : _mapMethodArgumentSlot{}
        , _mapRunLabel{}
        , _containerAddDraft{}
        , _listMethodArgumentChoice{}
        , _listEnumChoice{}
        , _methodArgumentTagCombo{}
        , _model{}
        , _viewState{}
        , _invokeResultText{}
        , _inheritsText{}
        , _listItemHidden{}
        , _listOpenScope{}
        , _listOpenNode{}
        , _listRowIDScope{}
        , _listRowDisabledScope{}
        , _pendingEditText{}
        , _propertyFilter{}
        , _pendingEdit{ PendingRowEdit::None }
        , _pendingEditRowID{ 0 }
        , _pendingEditIndex{ 0 }
        , _measureRowID{ constant::InvalidIndex::kUint32 }
        , _measureStartY{ 0.0f }
        , _openAllRequest{ OpenAllRequest::None }
        , _bFavoritesOnly{ SW_FALSE }
        , _bShowAllMethods{ SW_FALSE }
        , _bShowModifiedOnly{ SW_FALSE }
        , _countFrame{ constant::InvalidIndex::kInt32 }
        , _methodRowCount{ 0 }
        , _hiddenMethodCount{ 0 }
        , _favoriteMethodRowCount{ 0 }
        , _filledRowCount{ 0 }
        , _skippedRowCount{ 0 }
    {
    }

    EditorPropertyGrid::~EditorPropertyGrid() = default;

    void EditorPropertyGrid::drawSearchBarWithOptions( const utf8* pFieldTooltip )
    {
        // 보기 옵션 단추(한 변이 프레임 높이)와 그 앞 간격을 줄 끝에 남긴다. 지우기 단추 자리는 검색 칸이 스스로 뺀다.
        const float32 viewMenuButtonWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        EditorWidgets::drawSearchField( "##propFilter", _propertyFilter, SW_LOCKEY( "EditorInspector", "SearchPropertiesHint" ), EditorWidth::fillLeaving( viewMenuButtonWidth ) );
        if ( pFieldTooltip != nullptr )
            EditorWidgets::drawTooltip( pFieldTooltip );
        ImGui::SameLine();
        // 거르는 중이면 단추가 켜진 바탕으로 그려진다 — 꺼진 줄 모르고 프로퍼티가 사라졌다고 여기지 않게 한다(예전 아이콘 토글은 켜도 모양이 같았다).
        if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##InspectorViewOptions", _bShowModifiedOnly == SW_TRUE, SW_EDITOR_ICON( "Filter" ), SW_LOCKEY( "EditorInspector", "ViewOptions" ) } ) )
            EditorInputGUI::openPopup( "##InspectorViewOptions" );
        EditorAutomationTags::record( "inspector.viewOptions" );
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##InspectorViewOptions" ) )
        {
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ShowOnlyModifiedProperties" ), _bShowModifiedOnly == SW_TRUE } ) )
                _bShowModifiedOnly = _bShowModifiedOnly == SW_TRUE ? SW_FALSE : SW_TRUE;
            EditorAutomationTags::record( "inspector.viewOptions.modifiedOnly" );
            ImGui::Separator();
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ExpandAll" ) } ) )
                _openAllRequest = OpenAllRequest::ExpandAll;
            EditorAutomationTags::record( "inspector.viewOptions.expandAll" );
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "CollapseAll" ) } ) )
                _openAllRequest = OpenAllRequest::CollapseAll;
            EditorAutomationTags::record( "inspector.viewOptions.collapseAll" );
            ImGui::Separator();
            // 진단 보기 — CallInEditor 가 없는 FUNCTION 도 호출할 수 있게 한다. 실행 안전성을 선언하지 않은 함수라 기본 목록에서 뺀다.
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ShowAllFunctions" ), _bShowAllMethods == SW_TRUE } ) )
                _bShowAllMethods = _bShowAllMethods == SW_TRUE ? SW_FALSE : SW_TRUE;
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ShowAllFunctionsTooltip" ) );
            EditorAutomationTags::record( "inspector.viewOptions.allFunctions" );
        }
    }

    void EditorPropertyGrid::drawSearchBar( const utf8* pMarkKey )
    {
        if ( pMarkKey != nullptr )
        {
            EditorWidgets::drawSearchField( "##propFilter", _propertyFilter, SW_LOCKEY( "EditorInspector", "SearchPropertiesHint" ), EditorWidth::fill(), false, pMarkKey );
            return;
        }
        EditorWidgets::drawSearchField( "##propFilter", _propertyFilter, SW_LOCKEY( "EditorInspector", "SearchPropertiesHint" ) );
    }

    void EditorPropertyGrid::drawProperties( const EditorPropertyGridTarget& target, const utf8* pSectionTitle, const vector<hashed_string>& listDrawnName )
    {
        // 씬 대상은 이 프레임에 id 로 다시 찾는다 — 사라졌으면 그리지 않는다.
        if ( _model.beginTarget( target ) )
        {
            drawTargetProperties( pSectionTitle, listDrawnName );
            _model.endTarget();
        }
        _bFavoritesOnly = SW_FALSE;
    }

    void EditorPropertyGrid::drawItemEditor( const ItemEditorDesc& desc )
    {
        if ( desc._bEditable == false )
        {
            EditorWidgets::drawEmptyHint( desc._pNotEditableText );
            return;
        }
        if ( desc._pBaseID[0] != '\0' )
        {
            const string_view baseID = desc._pBaseID;
            ImGui::TextDisabled( "%s", _inheritsText.getOrCreateByText( baseID, [baseID]
            {
                return SW_LOCKEYFORMAT( "EdFormat", "InheritsFrom", TextArgumentList().addText( "base", baseID ) );
            } ).c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdText", "InheritsFromTip" ) );
        }
        if ( desc._target._pInstance == nullptr )
        {
            EditorWidgets::drawEmptyHint( desc._pSelectText );
            return;
        }
        const bool bDuplicate = EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Duplicate" ), desc._pDuplicateID ) } );
        EditorAutomationTags::record( desc._pDuplicateMark );
        if ( desc._pDuplicateTip != nullptr )
            EditorWidgets::drawTooltip( desc._pDuplicateTip );
        ImGui::SameLine();
        bool bRemove = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( desc._bCanRemove == false );
            bRemove                                = EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), desc._pRemoveID ) } );
        }
        EditorAutomationTags::record( desc._pRemoveMark );
        drawSearchBar( desc._pSearchMark );
        _listItemHidden.clear();
        if ( desc._hiddenProperty.empty() == false )
            _listItemHidden.push_back( desc._hiddenProperty );
        drawProperties( desc._target, nullptr, _listItemHidden );
        if ( bDuplicate )
            desc._onDuplicate();
        else if ( bRemove )
            desc._onRemove();
    }

    void EditorPropertyGrid::drawFavoriteProperties( const EditorPropertyGridTarget& target )
    {
        // 즐겨찾기가 없는 타입은 모델이 행을 내지 않아 아무것도 그리지 않는다.
        if ( _model.hasFavorites() == false )
            return;
        // 본문 그리드와 같은 카테고리 · 프로퍼티 id 를 쓰므로 id 공간을 나눈다.
        const ScopedEditorID idScope( "##favorites" );
        _bFavoritesOnly = SW_TRUE;
        drawProperties( target, nullptr, {} );
    }

    void EditorPropertyGrid::drawMethodsAndEvents( const EditorPropertyGridTarget& target, PropertyGridMemberList list )
    {
        if ( _model.beginTarget( target ) == false )
            return;
        drawTypeMethods( _model.getType() );
        if ( list == PropertyGridMemberList::MethodsAndEvents )
            drawTypeEvents( _model.getType() );
        _model.endTarget();
    }

    void EditorPropertyGrid::drawListedMethods( const EditorPropertyGridTarget& target )
    {
        if ( _model.beginTarget( target ) == false )
            return;
        const TypeInfo* pType = _model.getType();
        bool            bAny  = false;
        pType->forEachMethod( [this, &bAny]( const FunctionInfo& method )
        { bAny = bAny || isMethodListed( method ); } );
        if ( bAny )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Methods" ) );
            drawTypeMethods( pType );
        }
        _model.endTarget();
    }

    void EditorPropertyGrid::resetFrameCounts()
    {
        const int32 frame = ImGui::GetFrameCount();
        if ( frame == _countFrame )
            return;
        _countFrame             = frame;
        _methodRowCount         = 0;
        _hiddenMethodCount      = 0;
        _favoriteMethodRowCount = 0;
        _filledRowCount         = 0;
        _skippedRowCount        = 0;
    }

    PropertyGridRowVisibleRange EditorPropertyGrid::makeRowVisibleRange()
    {
        // 보이는 영역은 그리는 창의 자르기 사각형이다(스크롤 · 도킹 · 팝업 모두 같다). 잰 적 없는 행은 한 줄 위젯 높이로 셈한다.
        const ImGuiWindow*          pWindow = ImGui::GetCurrentWindowRead();
        const ImGuiStyle&           style   = ImGui::GetStyle();
        PropertyGridRowVisibleRange window{};
        window._originY          = ImGui::GetCursorScreenPos().y;
        window._clipMinY         = pWindow->ClipRect.Min.y;
        window._clipMaxY         = pWindow->ClipRect.Max.y;
        window._rowHeight        = ImGui::GetFrameHeight() + style.CellPadding.y * 2.0f;
        window._headerHeight     = ImGui::GetFrameHeight() + style.ItemSpacing.y;
        window._bSkipOffscreen   = SW_TRUE;
        window._bNameSkippedRows = EditorAutomationTags::isEnabled() ? SW_TRUE : SW_FALSE;
        return window;
    }

    void EditorPropertyGrid::drawTargetProperties( const utf8* pSectionTitle, const vector<hashed_string>& listDrawnName )
    {
        resetFrameCounts();
        PropertyGridGatherParams params{};
        params._window         = makeRowVisibleRange();
        params._filterText     = _propertyFilter.c_str();
        params._pListDrawnName = &listDrawnName;
        params._openAllRequest = _openAllRequest;
        params._bFavoritesOnly = _bFavoritesOnly;
        params._bModifiedOnly  = _bShowModifiedOnly ? SW_TRUE : SW_FALSE;
        _bFavoritesOnly        = SW_FALSE; // 이번 한 번만이다
        _model.gather( params, _viewState );
        _filledRowCount += _viewState._filledCount;

        if ( _viewState._bHasRows == SW_FALSE )
        {
            // 검색어가 아무 프로퍼티도 맞히지 못하면 그렇다고 알려 준다.
            if ( _viewState._bNoMatch != SW_FALSE )
                EditorWidgets::drawNoSearchResultHint( string_view{ _propertyFilter.c_str() } );
            return;
        }
        if ( pSectionTitle != nullptr )
            ImGui::SeparatorText( pSectionTitle );
        drawRows();
        applyPendingRowEdit();
    }

    void EditorPropertyGrid::drawRows()
    {
        _listOpenScope.clear();
        _measureRowID = constant::InvalidIndex::kUint32;
        ScopedEditorTable categoryTable; // 펴진 카테고리의 표(머리를 그릴 때 열고 다음 카테고리 · 끝에서 닫는다)
        uint32            index = 0;
        while ( index < _viewState._rowCount )
        {
            const PropertyValueRow& row = _viewState._listRow[index];
            if ( row._type == PropertyRowType::Category )
            {
                while ( _listOpenScope.empty() == false )
                {
                    closeRowScope();
                }
                if ( categoryTable.isOpen() )
                    endTable( categoryTable );
                categoryTable = drawCategoryRow( row );
                ++index;
                continue;
            }
            // 이번 프레임에 접은 카테고리 · 노드의 행은 모델이 아직 펴진 것으로 냈다 — 다음 gather 부터 빠진다.
            if ( categoryTable.isOpen() == false )
            {
                ++index;
                continue;
            }
            while ( _listOpenScope.empty() == false && _listOpenScope.back()._depth >= row._depth )
            {
                closeRowScope();
            }
            const bool bParentClosed = _listOpenScope.empty() || _listOpenScope.back()._bTreeOpen == 0;
            if ( row._depth > 0 && bParentClosed )
            {
                ++index;
                continue;
            }
            if ( row._type == PropertyRowType::Skipped )
            {
                index = drawSkippedRows( index );
                continue;
            }
            if ( row._depth == 0 )
            {
                beginTableRow( 0.0f );
                _measureRowID  = row._rowID;
                _measureStartY = ImGui::GetCursorScreenPos().y;
                drawRowNameColumn( row );
                ImGui::TableNextColumn();
            }
            openRowScope( row );
            ++index;
        }
        while ( _listOpenScope.empty() == false )
        {
            closeRowScope();
        }
        if ( categoryTable.isOpen() )
            endTable( categoryTable );
    }

    ScopedEditorTable EditorPropertyGrid::drawCategoryRow( const PropertyValueRow& row )
    {
        // 펼침 상태는 모델이 든다(창이 `SetNextItemOpen` 으로 넘기고 머리의 결과를 돌려준다 — Unreal Outliner `ExpansionState`).
        const float32 startY    = ImGui::GetCursorScreenPos().y;
        const bool    bExpanded = row._bExpanded != SW_FALSE;
        ImGui::SetNextItemOpen( bExpanded );
        const ScopedEditorTreeNode openHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, row._label.c_str(), EditorTreeNodeFlags::DefaultOpen } );
        const bool                 bOpen      = openHeader.isOpen();
        if ( bOpen != bExpanded )
            _model.setRowExpanded( row._rowID, bOpen );
        // 줄무늬 바탕은 두지 않는다(앱 화면 규칙 — 행은 간격으로 가른다)
        ScopedEditorTable table = bOpen ? EditorWidgets::beginTable( row._label.c_str(),
                                                                     {
                                                                         EditorWidgets::TableColumn::fixed( "Name", EditorWidth::px( EditorPx{ EditorPropertyGridInternal::kNameColumnWidth }
                                                                            ) ),
                                                                         { "Value", ImGuiTableColumnFlags_WidthStretch }
        },
                                                                     ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable )
                                        : ScopedEditorTable{};
        _model.setRowHeight( row._rowID, ImGui::GetCursorScreenPos().y - startY );
        return table;
    }

    void EditorPropertyGrid::beginTableRow( float32 minHeight )
    {
        ImGui::TableNextRow( ImGuiTableRowFlags_None, minHeight );
        ImGui::TableNextColumn();
        // 앞 깊이 0 행의 높이는 행 시작에서 다음 행 시작까지다(자식 행 · 칸 여백 포함). 모델이 다음 gather 에 화면 밖 판정으로 쓴다.
        if ( _measureRowID != constant::InvalidIndex::kUint32 )
            _model.setRowHeight( _measureRowID, ImGui::GetCursorScreenPos().y - _measureStartY );
        _measureRowID = constant::InvalidIndex::kUint32;
    }

    void EditorPropertyGrid::endTable( ScopedEditorTable& table )
    {
        table = ScopedEditorTable{}; // 표를 닫는다 — 아래 높이는 닫은 표의 사각형으로 잰다
        if ( _measureRowID != constant::InvalidIndex::kUint32 )
            _model.setRowHeight( _measureRowID, ImGui::GetItemRectMax().y - _measureStartY + ImGui::GetStyle().CellPadding.y );
        _measureRowID = constant::InvalidIndex::kUint32;
    }

    uint32 EditorPropertyGrid::drawSkippedRows( uint32 firstIndex )
    {
        // 화면 밖 행은 높이만 차지한다 — 이어진 묶음을 표 행 하나로 두어 스크롤 길이와 다음 행 자리를 지킨다(`HierarchyPanel` 의 묶음과 같다).
        float32 totalHeight = 0.0f;
        uint32  endIndex    = firstIndex;
        while ( endIndex < _viewState._rowCount && _viewState._listRow[endIndex]._type == PropertyRowType::Skipped )
        {
            totalHeight += _viewState._listRow[endIndex]._height;
            ++endIndex;
        }
        beginTableRow( totalHeight );
        _skippedRowCount += endIndex - firstIndex;
        if ( EditorAutomationTags::isEnabled() )
        {
            // 시나리오가 화면 밖 행의 표식을 찾으면 그 자리로 스크롤해 온다 — 이름 칸 · 값 칸 자리를 행마다 남긴다.
            const float32 nameMinX = ImGui::GetCursorScreenPos().x;
            const float32 nameMaxX = nameMinX + ImGui::GetContentRegionAvail().x;
            float32       rowY     = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().CellPadding.y;
            ImGui::TableSetColumnIndex( 1 );
            const float32 valueMinX = ImGui::GetCursorScreenPos().x;
            const float32 valueMaxX = valueMinX + ImGui::GetContentRegionAvail().x;
            for ( uint32 index = firstIndex; index < endIndex; ++index )
            {
                const PropertyValueRow& skipped = _viewState._listRow[index];
                if ( skipped._markName.empty() == false )
                {
                    EditorPropertyGridInternal::recordSkippedMark( "inspector.label", skipped._markName, nameMinX, rowY, nameMaxX, rowY + skipped._height );
                    EditorPropertyGridInternal::recordSkippedMark( "inspector.property", skipped._markName, valueMinX, rowY, valueMaxX, rowY + skipped._height );
                }
                rowY += skipped._height;
            }
        }
        return endIndex;
    }

    void EditorPropertyGrid::drawRowNameColumn( const PropertyValueRow& row )
    {
        ImGui::AlignTextToFramePadding();
        if ( row._bMixed != SW_FALSE )
        {
            EditorWidgets::drawMixedMark();
            ImGui::SameLine();
        }
        if ( row._bFavorite != SW_FALSE )
        {
            ImGui::TextUnformatted( SW_EDITOR_ICON( "Star" ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "FavoriteProperty" ) );
            ImGui::SameLine();
        }
        ImGui::TextUnformatted( row._label.c_str() );
        EditorWidgets::drawTooltip( row._tooltip.c_str() );
        // 시나리오가 행 메뉴를 오른쪽 클릭으로 열 수 있게 이름 글에 레이블을 남긴다(`inspector.label.<타입>.<프로퍼티>`).
        EditorPropertyGridInternal::recordMark( "inspector.label", row._markName );
        handleRowPointer( row, canResetRow( row ) && EditorInputGUI::wasItemResetRequested(), ImGui::IsItemHovered() );

        drawPropertyRowMenu( row );

        // 기본값과 다르면 이름 영역 끝에 되돌리기 버튼(언리얼의 노란 화살표)을 둔다. 기본값은 모델이 고른다(`PropertyGridViewModel::BoundTarget::findDefaultInstance` — 프리팹 원형, CDO, 메타 텍스트 차례).
        if ( row._bModified != SW_FALSE )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Small, "##reset", false, SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EditorInspector", "ResetToDefaultTooltip" ) } ) )
            {
                // 값을 통째로 바꾼다(컨테이너면 원소 자리도) — 이 행의 자식을 다 그린 뒤에 부른다.
                _pendingEdit      = PendingRowEdit::ResetToDefault;
                _pendingEditRowID = row._rowID;
            }
            EditorPropertyGridInternal::recordMark( "inspector.reset", row._markName );
        }

        if ( row._bTransient != SW_FALSE )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(T)" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "TransientProperty" ) );
        }
    }

    void EditorPropertyGrid::drawPropertyRowMenu( const PropertyValueRow& row )
    {
        const ScopedEditorPopup popupScope = EditorInputGUI::beginItemContextMenu( "PropCtx" );
        if ( popupScope.isOpen() == false )
            return;

        // 언리얼 Details 의 행 메뉴 Add to Favorites · Remove from Favorites 에 해당한다. 바꾸면 바로 저장한다.
        if ( row._bFavoriteTarget != SW_FALSE )
        {
            if ( EditorWidgets::drawMenuItem( { row._bFavorite != SW_FALSE ? SW_LOCKEY( "EditorInspector", "RemoveFromFavorites" ) : SW_LOCKEY( "EditorInspector", "AddToFavorites" ) } ) )
                _model.toggleFavorite( row._favoriteKey );
            ImGui::Separator();
        }
        // 기본값 · 붙여넣기는 값을 통째로 바꾼다(컨테이너면 원소 자리도) — 이 행의 자식을 다 그린 뒤에 부른다.
        if ( row._bCanReset != SW_FALSE && EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "ResetToDefault" ) } ) )
        {
            _pendingEdit      = PendingRowEdit::ResetToDefault;
            _pendingEditRowID = row._rowID;
        }
        const string copyShortcut = findShortcutLabel( kActionCopyValue );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "CopyValue" ), false, nullptr, EditorButtonShortcut::ofText( copyShortcut.c_str() ) } ) )
            copyRowValue( row );
        EditorAutomationTags::record( "inspector.menu.copyValue" );
        // 타입 핸들은 선택기만이 입력 길이다. 그 밖은 클립보드 글이 그 칸 타입으로 읽힐 때만 켠다(R13 — 눌러도 아무 일 없는 항목을 켜 두지 않는다).
        const utf8*  pClipboard    = ImGui::GetClipboardText();
        const bool   bPasteAllowed = isPasteAllowed( row, pClipboard );
        const string pasteShortcut = findShortcutLabel( kActionPasteValue );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "PasteValue" ), false, bPasteAllowed ? nullptr : "", EditorButtonShortcut::ofText( pasteShortcut.c_str() ) } ) )
            requestPaste( row, pClipboard );
        EditorAutomationTags::record( "inspector.menu.pasteValue" );
        if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "CopyPropertyName" ) } ) )
            ImGui::SetClipboardText( row._propName.c_str() );
        drawAssetRowMenuItems( row );
    }

    void EditorPropertyGrid::drawAssetRowMenuItems( const PropertyValueRow& row )
    {
        // 에셋 칸은 콘텐츠 브라우저의 에셋 명령을 빌린다(R13 — 언리얼 Details 의 Browse to Asset · 참조 찾기). 대상 id 는 끌기 · 콘텐츠 브라우저와 같은 에셋 id 의 에셋 페이로드 id 다.
        if ( row._bAssetPath == SW_FALSE )
            return;
        const string              assetPath = row._type == PropertyRowType::Text ? row._valueText : _model.formatPropertyText( row._rowID );
        const EditorCommandTarget target    = EditorCommandSubsystem::makeAssetTarget( assetPath ); // 디스크에 없는 에셋이면 명령의 켜짐 판정(`hasFileTarget`)이 끈다
        ImGui::Separator();
        (void)EditorCommandGUI::drawCommandMenuItem( EditorCommandIDs::kAssetBrowseTo, target );       // 눌렀는지는 쓰지 않는다 — 다음 프레임에 돈다
        (void)EditorCommandGUI::drawCommandMenuItem( EditorCommandIDs::kAssetFindReferences, target ); // 위와 같다
    }

    bool EditorPropertyGrid::canResetRow( const PropertyValueRow& row )
    {
        // 기본값과 다른 칸만 — 되돌리기 단추가 보이는 칸과 같은 조건(R10).
        return row._bModified != SW_FALSE && row._bCanReset != SW_FALSE;
    }

    bool EditorPropertyGrid::isPasteAllowed( const PropertyValueRow& row, const utf8* pClipboard ) const
    {
        return pClipboard != nullptr && row._bPasteAllowed != SW_FALSE && _model.canPasteText( row._rowID, string_view{ pClipboard } );
    }

    void EditorPropertyGrid::copyRowValue( const PropertyValueRow& row ) const
    {
        // 개발 구성 칸(Dev State)은 값 자리가 없는 행이라 보이는 글을 그대로 복사한다.
        const string text = _model.formatPropertyText( row._rowID );
        ImGui::SetClipboardText( text.empty() && row._type == PropertyRowType::Unreadable ? row._valueText.c_str() : text.c_str() );
    }

    void EditorPropertyGrid::requestPaste( const PropertyValueRow& row, const utf8* pClipboard )
    {
        // 붙여넣기는 값을 통째로 바꾼다(컨테이너면 원소 자리도) — 이 행의 자식을 다 그린 뒤에 부른다.
        _pendingEdit      = PendingRowEdit::PasteText;
        _pendingEditRowID = row._rowID;
        _pendingEditText  = pClipboard;
    }

    void EditorPropertyGrid::handleRowPointer( const PropertyValueRow& row, bool bResetRequested, bool bHovered )
    {
        // 휠클릭 = 기본값으로(R10). 값을 통째로 바꾼다 — 이 행의 자식을 다 그린 뒤에 부른다.
        if ( bResetRequested )
        {
            _pendingEdit      = PendingRowEdit::ResetToDefault;
            _pendingEditRowID = row._rowID;
        }
        // 칸 위의 Ctrl+C · Ctrl+V 는 행 메뉴의 Copy · Paste 다(R13 — 언리얼 Details 의 행 위 복사 · 붙여넣기). 키는 입력 맵(전역 액션)이 판정하고,
        // 그리드 창이 포커스일 때만 읽는다 — 다른 패널이 포커스면 그 패널의 Ctrl+C · Ctrl+V(계층 복사 · 콘솔 복사)만 돈다.
        if ( bHovered == false || ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) == false )
            return;
        if ( EditorInputGUI::wasActionTriggered( kActionCopyValue ) )
            copyRowValue( row );
        if ( EditorInputGUI::wasActionTriggered( kActionPasteValue ) )
        {
            const utf8* pClipboard = ImGui::GetClipboardText();
            if ( isPasteAllowed( row, pClipboard ) )
                requestPaste( row, pClipboard );
        }
    }

    string EditorPropertyGrid::findShortcutLabel( EditorInputAction action )
    {
        string                            label;
        const EditorInputActionSubsystem* pInputActions = EditorSubsystem::findInEditorScope<EditorInputActionSubsystem>();
        if ( pInputActions != nullptr )
            pInputActions->getShortcuts().formatShortcutLabel( EditorShortcutMap::getActionName( action ), label );
        return label;
    }

    void EditorPropertyGrid::openRowScope( const PropertyValueRow& row )
    {
        // id 는 예전 재귀 그리기와 같다 — 깊이 0 · 구조체 필드는 프로퍼티 이름, 원소 · 맵 항목은 자리(위젯 id 가 되돌리기 키다).
        // 닫기(`closeRowScope`)가 다른 함수라 범위를 쌓아 둔다.
        if ( row._child == nullopt || row._child == PropertyPathStep::Field )
            _listRowIDScope.emplace_back( row._propName.c_str() );
        else
            _listRowIDScope.emplace_back( static_cast<int32>( row._ordinal ) );

        if ( row._type == PropertyRowType::KeyedElement )
        {
            drawKeyedElementRow( row );
            _listRowDisabledScope.push_back( EditorChrome::beginDisabled( false ) ); // 닫기가 행마다 하나씩 뺀다
            _listOpenScope.push_back( ScopedOpenRow{ row._rowID, row._depth, 0 } );
            return;
        }
        if ( row._child.has_value() )
        {
            switch ( *row._child )
            {
                case PropertyPathStep::Field:
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::BulletText( "%s", row._label.c_str() );
                    ImGui::SameLine();
                    break;
                }
                case PropertyPathStep::Element:
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted( row._label.c_str() );
                    ImGui::SameLine();
                    break;
                }
                case PropertyPathStep::MapValue:
                {
                    drawRemoveElementButton( row, PendingRowEdit::RemoveMapEntry );
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted( row._label.c_str() );
                    ImGui::SameLine();
                    break;
                }
            }
        }
        ImGui::SetNextItemWidth( -FLT_MIN );
        _listRowDisabledScope.push_back( EditorChrome::beginDisabled( row._bDisabled != SW_FALSE ) );
        // 되돌리기 구간은 행 단위다 — 행을 그리는 사이 활성 위젯이 그려졌으면 그 행의 구간이 이어진다(위젯 여럿인 행도 하나다).
        const bool bActiveDrawnBefore = PropertyGridUndo::isActiveItemDrawn();
        // 노드 머리는 펼치면 들여쓰기를 연 채 자식 행으로 이어져 묶음으로 감싸지 않는다 — 그 행의 휠클릭 자리는 이름 칸이다.
        const bool bNodeRow  = row._type == PropertyRowType::Sequence || row._type == PropertyRowType::KeyedSequence || row._type == PropertyRowType::Map ||
                               row._type == PropertyRowType::Struct;
        bool       bTreeOpen = false;
        if ( bNodeRow )
        {
            bTreeOpen = drawRowWidget( row );
        }
        else
        {
            ScopedEditorChrome resetGroup = EditorWidgets::beginResetToDefaultGroup();
            bTreeOpen                     = drawRowWidget( row );
            bool       bHovered           = false;
            const bool bResetRequested    = resetGroup.finishResetToDefaultGroup( canResetRow( row ), bHovered );
            handleRowPointer( row, bResetRequested, bHovered );
        }
        PropertyGridUndo::trackRow( _model, row._rowID, bActiveDrawnBefore );
        _listOpenScope.push_back( ScopedOpenRow{ row._rowID, row._depth, static_cast<uint8>( bTreeOpen ? 1 : 0 ) } );
    }

    void EditorPropertyGrid::closeRowScope()
    {
        const ScopedOpenRow scope = _listOpenScope.back();
        _listOpenScope.pop_back();
        const PropertyValueRow& row = _viewState._listRow[scope._rowID];
        if ( scope._bTreeOpen != 0 )
        {
            // 맵 · `set` 의 끝에 "추가" 입력란을 둔다. Enter 로 받은 글은 행을 다 그린 뒤에 넣는다(같은 키가 있으면 모델이 넣지 않는다).
            const bool bAddRow = row._bCanAddRemove != SW_FALSE && ( row._type == PropertyRowType::Map || row._type == PropertyRowType::KeyedSequence );
            string     addText;
            if ( bAddRow && drawContainerAddRow( row._type == PropertyRowType::Map ? SW_LOCKEY( "EditorInspector", "NewKeyHint" ) : SW_LOCKEY( "EditorInspector", "NewElementHint" ), addText ) )
            {
                _pendingEdit      = row._type == PropertyRowType::Map ? PendingRowEdit::AddMapEntry : PendingRowEdit::AddKeyedElement;
                _pendingEditRowID = row._rowID;
                _pendingEditText  = std::move( addText );
            }
            _listOpenNode.pop_back();
        }
        _listRowDisabledScope.pop_back();
        // 시나리오가 누를 수 있게 값 입력란에 이름을 남긴다(`inspector.property.<타입>.<프로퍼티>`) — 펴진 노드는 예전처럼 마지막으로 그린 자식 위젯이다.
        if ( row._markName.empty() == false )
            EditorPropertyGridInternal::recordMark( "inspector.property", row._markName );
        _listRowIDScope.pop_back();
    }

    bool EditorPropertyGrid::drawRowWidget( const PropertyValueRow& row )
    {
        // 그리기 확장(내장 값 위젯 포함)이 먼저 그린다. 맡지 않으면 행 종류대로 그린다.
        IPropertyDrawer* pDrawer = PropertyGridViewModel::getPropertyDrawerSubsystem().find( row._typeName.c_str() );
        if ( pDrawer != nullptr && pDrawer->draw( row, _model ) )
            return false;
        switch ( row._type )
        {
            case PropertyRowType::Enum:
            case PropertyRowType::BitFlagEnum:
            {
                drawEnumRow( row );
                return false;
            }
            case PropertyRowType::Sequence:
            case PropertyRowType::KeyedSequence:
            case PropertyRowType::Map:
            case PropertyRowType::Struct:
            {
                return drawNodeHeader( row );
            }
            default:
            {
                // 그리지 못하는 값도 글을 남긴다 — 빈 칸이면 값이 비었는지, 그리지 못하는 것인지 화면만 보고는 구분할 수 없다.
                ImGui::TextDisabled( "%s", row._valueText.c_str() );
                return false;
            }
        }
    }

    bool EditorPropertyGrid::drawNodeHeader( const PropertyValueRow& row )
    {
        const bool bStruct   = row._type == PropertyRowType::Struct;
        const bool bExpanded = row._bExpanded != SW_FALSE;
        bool       bOpen     = false;
        // optional 칸은 추가 · 비우기 대신 머리 앞의 "값 있음" 체크로 값을 만들고 비운다. 누름은 행을 다 그린 뒤에 부른다.
        if ( row._bOptional != SW_FALSE && row._bCanAddRemove != SW_FALSE )
        {
            bool bSet = row._elementCount != 0;
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##optionalSet", &bSet } ) )
            {
                _pendingEdit      = bSet ? PendingRowEdit::AddElement : PendingRowEdit::ClearElements;
                _pendingEditRowID = row._rowID;
            }
            ImGui::SameLine();
        }
        {
            ScopedEditorStyle headerColor;
            if ( bStruct )
                headerColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Header, SW_THEME_COLOR( "Base", "HeaderBg" ) } );
            EditorWidgets::TreeNodeDesc desc{ EditorTreeNodeType::Node, row._valueText.c_str(), EditorTreeNodeFlags::SpanFullWidth, "##value" };
            desc._setOpen             = bExpanded;
            ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( desc );
            bOpen                     = node.isOpen();
            if ( bOpen )
                _listOpenNode.push_back( std::move( node ) ); // 자식 행을 다 그린 뒤 `closeRowScope` 가 뺀다
        }
        // 펼침은 모델이 든다 — 펼친 다음 gather 가 자식 행을 낸다.
        if ( bOpen != bExpanded )
            _model.setRowExpanded( row._rowID, bOpen );
        // 고정 배열은 원소 수가 정해져 있어 모델이 단추를 두지 않게 한다(`_bCanAddRemove`). 누름은 행을 다 그린 뒤에 부른다.
        const bool bOpenSequence = bOpen && row._type == PropertyRowType::Sequence;
        const bool bCanResize    = row._bCanAddRemove != SW_FALSE && row._bOptional == SW_FALSE;
        if ( bOpenSequence && bCanResize )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Add" ) } ) )
            {
                _pendingEdit      = PendingRowEdit::AddElement;
                _pendingEditRowID = row._rowID;
            }
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Clear" ) } ) )
            {
                _pendingEdit      = PendingRowEdit::ClearElements;
                _pendingEditRowID = row._rowID;
            }
            ImGui::Separator();
        }
        return bOpen;
    }

    void EditorPropertyGrid::drawEnumRow( const PropertyValueRow& row )
    {
        if ( row._bReadOnly != SW_FALSE )
        {
            ImGui::TextDisabled( "%s", row._valueText.c_str() ); // 값 칸의 다른 읽기 전용 행과 같다(`BuiltinPropertyBase::drawReadOnlyText`)
            return;
        }
        int64  editedValue = row._enumValue;
        uint64 touchedBits = 0; // 하나만 고르는 열거형은 0 — 값 전체를 쓴다
        if ( row._type == PropertyRowType::BitFlagEnum )
            EditorPropertyGridInternal::drawBitFlagEnum( row, _model, _listEnumChoice, editedValue, touchedBits );
        else
            EditorPropertyGridInternal::drawPlainEnum( row, _model, _listEnumChoice, editedValue );
        // 만진 비트가 있으면 주 대상의 값이 그대로여도 낸다 — 다중 선택의 나머지는 그 비트가 다를 수 있다.
        if ( editedValue != row._enumValue || touchedBits != 0 )
            _model.setEnumValue( row._rowID, editedValue, touchedBits );
    }

    void EditorPropertyGrid::drawRemoveElementButton( const PropertyValueRow& row, PendingRowEdit edit )
    {
        // 지우기는 행을 다 그린 뒤에 한다(뒤의 원소 행이 옛 자리를 그리지 않게).
        if ( row._bRemovable == SW_FALSE )
            return;
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_EDITOR_ICON( "Close" ), false, nullptr, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
        {
            _pendingEdit      = edit;
            _pendingEditRowID = row._parentRowID;
            _pendingEditIndex = row._ordinal;
        }
        ImGui::SameLine();
    }

    void EditorPropertyGrid::drawKeyedElementRow( const PropertyValueRow& row )
    {
        drawRemoveElementButton( row, PendingRowEdit::RemoveKeyedElement );
        // 원소는 텍스트 입력란이다. Enter 로 확정한 텍스트를 원소 타입으로 읽어 지우고 다시 넣는다. 원소가 곧 정렬 키이므로 제자리에 쓰면 트리가 깨진다.
        string     elementText = row._valueText;
        const bool bEditable   = row._bReadOnly == SW_FALSE;
        ImGui::SetNextItemWidth( -FLT_MIN );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##element" ), elementText, bEditable ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_ReadOnly ) && bEditable )
        {
            _pendingEdit      = PendingRowEdit::ReplaceKeyedElement;
            _pendingEditRowID = row._parentRowID;
            _pendingEditIndex = row._ordinal;
            _pendingEditText  = std::move( elementText );
        }
    }

    bool EditorPropertyGrid::drawContainerAddRow( const utf8* pHint, string& outText )
    {
        ImGui::SetNextItemWidth( -FLT_MIN );
        return EditorWidgets::drawCommittedHintText( SW_WIDGET_ID( "##add" ), pHint, _containerAddDraft, outText );
    }

    void EditorPropertyGrid::applyPendingRowEdit()
    {
        const PendingRowEdit edit = _pendingEdit;
        _pendingEdit              = PendingRowEdit::None;
        switch ( edit )
        {
            case PendingRowEdit::None:
                break;
            case PendingRowEdit::PasteText:
                _model.setPropertyText( _pendingEditRowID, _pendingEditText, "Paste Value" );
                break;
            case PendingRowEdit::ResetToDefault:
                _model.resetToDefault( _pendingEditRowID );
                break;
            case PendingRowEdit::AddElement:
                _model.addElement( _pendingEditRowID );
                break;
            case PendingRowEdit::ClearElements:
                _model.clearElements( _pendingEditRowID );
                break;
            case PendingRowEdit::RemoveMapEntry:
                _model.removeMapEntry( _pendingEditRowID, _pendingEditIndex );
                break;
            case PendingRowEdit::AddMapEntry:
                _model.addMapEntry( _pendingEditRowID, _pendingEditText ); // 같은 키(텍스트가 같다)가 이미 있으면 값을 덮어쓰지 않는다
                break;
            case PendingRowEdit::ReplaceKeyedElement:
                _model.replaceKeyedElement( _pendingEditRowID, _pendingEditIndex, _pendingEditText );
                break;
            case PendingRowEdit::RemoveKeyedElement:
                _model.removeKeyedElement( _pendingEditRowID, _pendingEditIndex );
                break;
            case PendingRowEdit::AddKeyedElement:
                _model.addKeyedElement( _pendingEditRowID, _pendingEditText );
                break;
        }
        _pendingEditText.clear();
    }

    void EditorPropertyGrid::drawTypeMethods( const TypeInfo* pTypeInfo )
    {
        resetFrameCounts();

        // 그릴 메서드: 생성자는 빼고, 진단 보기가 아니면 CallInEditor 만. 숨긴 것이 있으면 빈 칸 글이 그렇다고 말한다("메서드 없음" 으로 읽히지 않게).
        // 상속한 메서드도 보인다 — 호출이 이미 계층에서 찾는다(`ReflectionInvoke::callByName`, 언리얼 Details 의 CallInEditor 도 기반 클래스 것을 보인다).
        uint32 drawableCount = 0;
        uint32 hiddenCount   = 0;
        if ( pTypeInfo != nullptr )
        {
            pTypeInfo->forEachMethod( [this, &drawableCount, &hiddenCount]( const FunctionInfo& method )
            {
                if ( method._metadata->hasFlag( FunctionMetadataFlag::Constructor ) )
                    return;
                if ( isMethodListed( method ) )
                    ++drawableCount;
                else
                    ++hiddenCount;
            } );
        }
        _hiddenMethodCount += hiddenCount;

        if ( drawableCount == 0 )
        {
            EditorWidgets::drawEmptyHint( hiddenCount == 0 ? SW_LOCKEY( "EditorInspector", "NoFunctionMethods" ) : SW_LOCKEY( "EditorInspector", "NoCallInEditorMethods" ) );
            return;
        }

        drawLastInvokeResult();
        if ( _model.isMultiEdit() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "MultiCallHint" ) );

        // 액션 즐겨찾기(별)를 먼저, 나머지를 선언 순서로 — 반복 작업에 쓰는 메서드가 목록 길이와 상관없이 맨 위에 있다.
        for ( const bool bFavoritePass : { true, false } )
        {
            pTypeInfo->forEachMethod( [this, pTypeInfo, bFavoritePass]( const FunctionInfo& method )
            {
                if ( isMethodListed( method ) == false )
                    return;
                if ( _model.isActionFavorite( *pTypeInfo, method ) != bFavoritePass )
                    return;
                ++_methodRowCount;
                if ( bFavoritePass )
                    ++_favoriteMethodRowCount;
                drawTypeMethod( pTypeInfo, method );
            } );
        }
    }

    void EditorPropertyGrid::drawMethodFavoriteToggle( const TypeInfo* pTypeInfo, const FunctionInfo& method )
    {
        if ( _model.hasActionFavorites() == false )
            return;
        // 행마다 같은 아이콘이라 꺼진 별은 흐린 글자색, 켜진 별만 본문 색이다(`EditorButtonType::RowStateIcon`, 강조색은 쓰지 않는다).
        const bool bFavorite = _model.isActionFavorite( *pTypeInfo, method );
        if ( EditorWidgets::drawButton( { EditorButtonType::RowStateIcon, "##actionFavorite", bFavorite, SW_EDITOR_ICON( "Star" ), SW_LOCKEY( "EditorInspector", "RemoveFromActions" ),
                                          SW_EDITOR_ICON( "Star" ), SW_LOCKEY( "EditorInspector", "AddToActions" ), false } ) )
            _model.toggleActionFavorite( *pTypeInfo, method );
        EditorAutomationTags::recordFormat( "inspector.method.favorite.%#", method._name.c_str() );
        ImGui::SameLine();
    }

    void EditorPropertyGrid::drawLastInvokeResult()
    {
        const PropertyGridInvokeResult& result = _model.getLastInvokeResult();
        if ( result._methodName.empty() || result._targetCount == 0 )
            return;
        if ( result.hasFailure() == false )
        {
            // 반환값이 없으면(void) 빈 값 표시는 회색 대시다(앱 화면 규칙: 없는 값은 대시).
            ImGui::TextDisabled( "%s", _invokeResultText.getOrCreate( result._version, [&result]
            {
                const string_view returnText = result._returnText.empty() ? string_view( "-" ) : string_view( result._returnText );
                if ( result._targetCount > 1 )
                {
                    return SW_LOCKEYFORMAT( "EdFormat", "LastResultTargets",
                                            TextArgumentList()
                                                .addText( "lastInvokeResult", returnText )
                                                .addInteger( "targetCount", static_cast<int64>( result._targetCount ) ) );
                }
                return SW_LOCKEYFORMAT( "EdFormat", "LastResult", TextArgumentList().addText( "lastInvokeResult", returnText ) );
            } ).c_str() );
            return;
        }
        // 실패는 그 블록 안의 한 문장이고 신호색은 작은 아이콘에만 둔다(앱 화면 규칙: 오류 상태). 글은 본문 색 — 흐린 글이면 지나친다.
        const utf8* pReason = SW_LOCKEY( "EditorInspector", "CallFailedNotBound" );
        switch ( result._firstFailure )
        {
            case ReflectCallResult::NullInstance:
                pReason = SW_LOCKEY( "EditorInspector", "CallFailedNullInstance" );
                break;
            case ReflectCallResult::TooManyArguments:
                pReason = SW_LOCKEY( "EditorInspector", "CallFailedTooManyArguments" );
                break;
            case ReflectCallResult::MissingArgument:
                pReason = SW_LOCKEY( "EditorInspector", "CallFailedMissingArgument" );
                break;
            case ReflectCallResult::ArgumentMismatch:
                pReason = SW_LOCKEY( "EditorInspector", "CallFailedArgumentMismatch" );
                break;
            case ReflectCallResult::Ok:
            case ReflectCallResult::NotBound:
                break;
        }
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_EDITOR_ICON( "Error" ) );
        ImGui::SameLine();
        ImGui::TextWrapped( "%s", _invokeResultText.getOrCreate( result._version, [&result, pReason]
        {
            return SW_LOCKEYFORMAT( "EdFormat", "CallFailed", TextArgumentList().addText( "method", result._methodName ).addInteger( "failureCount", static_cast<int64>( result._failureCount ) ).addInteger( "targetCount", static_cast<int64>( result._targetCount ) ).addText( "reason", pReason ) );
        } ).c_str() );
        EditorAutomationTags::record( "inspector.method.callFailed" );
    }

    bool EditorPropertyGrid::isMethodListed( const FunctionInfo& method ) const
    {
        // 생성자 호출기는 초기화되지 않은 저장 공간(placement new)을 기대한다. 살아 있는 인스펙터 인스턴스에 호출하면 안전하지 않아 어느 보기에도 들지 않는다.
        if ( method._metadata->hasFlag( FunctionMetadataFlag::Constructor ) )
            return false;
        return method._metadata->getEditor()._bCallInEditor || _bShowAllMethods == SW_TRUE;
    }

    void EditorPropertyGrid::drawTypeMethod( const TypeInfo* pTypeInfo, const FunctionInfo& method )
    {
        const utf8* pLabelName = method._name.c_str();
        if ( method._metadata->getEditor()._displayName.empty() == false )
            pLabelName = method._metadata->getEditor()._displayName.c_str();

        const uint32 paramCount = method.getParameterCount();
        // 네트워크 함수(Server · Client · Multicast)를 여기서 부르면 RPC 경로(`RemoteCall`)를 지나지 않고 이 프로세스에서 바로 돈다 — 툴팁이 그렇게 알린다.
        const bool bNetRole = method._metadata->_netRole != FunctionNetRole::Local;

        if ( method._metadata->getEditor()._bCallInEditor && paramCount == 0 )
        {
            // 강조색을 쓰지 않는다 — 앱 화면 규칙상 강조는 데이터 · 선택에만 둔다(전에는 패널 전용 파란 단추였다).
            {
                const ScopedEditorID idScope( method._hashName.c_str() );
                drawMethodFavoriteToggle( pTypeInfo, method );
                const string_view labelView   = pLabelName;
                const string&     buttonLabel = _mapRunLabel[Hash::compute( labelView, TextCase::Exact )].getOrCreateByText( labelView, [labelView]
                {
                    return SW_LOCKEYFORMAT( "EdFormat", "RunMethod", TextArgumentList().addText( "method", labelView ) );
                } );
                if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( buttonLabel.c_str(), EditorSize{ EditorWidth::fill(), EditorHeight::inherit() } ) ) )
                    _model.invokeMethod( method, {} );
                EditorAutomationTags::recordFormat( "inspector.method.run.%#", method._name.c_str() );
                EditorWidgets::drawTooltip( bNetRole ? SW_LOCKEY( "EditorInspector", "NetRoleMethodRunsLocally" ) : method._metadata->getEditor()._tooltip.c_str() );
            }
            return;
        }

        const ScopedEditorID idScope( method._hashName.c_str() );
        drawMethodFavoriteToggle( pTypeInfo, method );
        ImGui::Text( "%s (%s)", pLabelName,
                     method._returnTypeName.empty() ? "?" : method._returnTypeName.c_str() );
        if ( method._metadata->getEditor()._bCallInEditor == false )
        {
            // 진단 보기에서만 보이는 줄이다 — 실행 안전성을 선언하지 않은 함수라는 표시를 색이 아니라 글로 단다.
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "DiagnosticMethodTag" ) );
        }
        if ( bNetRole )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "NetRoleNotRoutedTag" ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "NetRoleMethodRunsLocally" ) );
        }
        EditorWidgets::drawTooltip( method._metadata->getEditor()._tooltip.c_str() );
        // 키는 타입 · 메서드 이름 원문의 해시이고, 칸에 원문을 함께 둬 부딪히면 다른 메서드의 인자 슬롯을 쓰지 않고 새로 비운다.
        StringBuilder<constant::buffer::kMax512> slotKeyBuilder;
        slotKeyBuilder.appendFormat( "%#\x1F%#", pTypeInfo->_fullyQualifiedName.c_str(), method._hashName.c_str() );
        MethodArgumentSlots& slots = _mapMethodArgumentSlot[Hash::compute( slotKeyBuilder.view(), TextCase::Exact )];
        if ( string_view{ slots._key } != slotKeyBuilder.view() )
        {
            slots._key = slotKeyBuilder.toString();
            slots._listSlot.clear();
        }
        vector<PropertyGridMethodArgumentSlot>& listSlot = slots._listSlot;
        const bool                              bArgsOk  = PropertyGridBuiltinValue::prepareMethodArgs( method, listSlot );
        drawMethodArgumentInputs( method, listSlot );

        if ( paramCount > PropertyGridBuiltinValue::kMaxMethodArgumentCount )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "TooManyArgumentsMax", TextArgumentList().addInteger( "maxMethodArgCount", static_cast<int64>( PropertyGridBuiltinValue::kMaxMethodArgumentCount ) ) ).c_str() );

        if ( bArgsOk == false )
        {
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled();
                EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Invoke" ) } );
            }
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "UnsupportedFUNCTIONArgsInvokeSkipped" ) );
        }
        else
        {
            const bool bInvoke = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Invoke" ) } );
            EditorAutomationTags::recordFormat( "inspector.method.invoke.%#", method._name.c_str() );
            if ( bInvoke )
                _model.invokeMethod( method, PropertyGridBuiltinValue::makeMethodArgs( listSlot ) );
        }
    }

    void EditorPropertyGrid::drawMethodArgumentInputs( const FunctionInfo& method, vector<PropertyGridMethodArgumentSlot>& inoutListSlot )
    {
        for ( uint32 paramIndex = 0; paramIndex < static_cast<uint32>( inoutListSlot.size() ); ++paramIndex )
        {
            const ScopedEditorID idScope( static_cast<int32>( paramIndex ) );
            // 선언에 인자 이름이 있으면 그것을 쓰고, 없으면 순번을 쓴다.
            const FunctionParameterInfo&           parameter = method._listParameter[paramIndex];
            fixed_string<constant::buffer::kMax64> label;
            if ( parameter._name.empty() )
                formatstring( label, "arg%# (%#)", paramIndex, parameter._typeName.c_str() );
            else
                formatstring( label, "%# (%#)", parameter._name.c_str(), parameter._typeName.c_str() );
            PropertyDrawerSubsystem::drawMethodArgumentSlot( label.c_str(), inoutListSlot[paramIndex], parameter, _model, _listMethodArgumentChoice, _methodArgumentTagCombo );
            if ( EditorAutomationTags::isEnabled() )
            {
                // 시나리오가 인자 입력란을 누른다(핸들 선택기의 콤보가 마지막 항목이다). 인자 레이블 글("mesh (ComponentHandle)")이 오른쪽에 붙어
                // 좁은 창에서 위젯 사각형의 가운데가 레이블 글 위에 놓이므로 입력 칸만 표식으로 남긴다.
                StringBuilder<constant::buffer::kMax256> argumentMarkBuilder;
                argumentMarkBuilder.appendFormat( "inspector.method.arg.%#.%#", method._name.c_str(), paramIndex );
                const string argumentMark = argumentMarkBuilder.toString();
                EditorAutomationTags::recordInputFrame( argumentMark.c_str() );
            }
        }
    }

    void EditorPropertyGrid::drawTypeEvents( const TypeInfo* pTypeInfo )
    {
        if ( pTypeInfo == nullptr )
            return;
        bool bHasEvent = false;
        pTypeInfo->forEachEvent( [&bHasEvent]( const EventInfo& )
        { bHasEvent = true; } );
        if ( bHasEvent == false )
            return;

        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Events" ) );
        pTypeInfo->forEachEvent( [this]( const EventInfo& event )
        {
            const ScopedEditorID idScope( event._name.c_str() );
            const string         signature = PropertyGridLayout::formatParameterList( event._listParameter );
            ImGui::BulletText( "%s(%s)", event._name.c_str(), signature.c_str() );
            EditorWidgets::drawTooltip( event._metadata->getEditor()._tooltip.c_str() );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", _model.isEventBound( event ) ? SW_LOCKEY( "EditorInspector", "EventBound" ) : SW_LOCKEY( "EditorInspector", "EventUnbound" ) );
            if ( event.getParameterCount() == 0 && EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Broadcast" ) } ) )
                _model.broadcastEvent( event );
        } );
    }
} // namespace sw::editor
