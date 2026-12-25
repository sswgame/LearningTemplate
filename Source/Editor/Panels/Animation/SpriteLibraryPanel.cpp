/**
 * @file SpriteLibraryPanel.cpp
 * @brief 스프라이트 라이브러리 창입니다. 스프라이트 라이브러리(`*.spritelib.xml`)의 분류 · 라벨을 고치고, 아틀라스의 칸을 눌러 라벨의 프레임을 정합니다.
 * @details 유니티 Sprite Library Editor 자리다. 문서 · 되돌리기 · 저장 · 검증과 칸 그리기는 틀(`CatalogDomainPanel`)이, 라벨의 명령과 부모 파일(`_base`)에서 물려받은 라벨의 처리는
 *          `SpriteLibraryEditModel`(Model/, ImGui 없음)이 든다. 클립(`*.sprite.xml`)의 프레임은 라벨 이름만 적으므로 여기서 프레임을 바꾸면 그 라벨을 쓰는 클립이 모두 바뀐다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/EditorThumbnailCache.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Animation/Model/SpriteLibraryEditModel.h"
#include "Editor/Panels/Catalog/CatalogDomainPanel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class SpriteLibraryPanel
     * @brief 파일 머리말 참고.
     */
    class SpriteLibraryPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 120.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns = 36.0f;                                    ///< 라벨 목록의 처음 폭(글자 칸 수)
        static constexpr EditorPx        kAtlasSide{ 256.0f };                                    ///< 아틀라스 그림의 한 변
        static constexpr EditorPx        kLabelSide{ 96.0f };                                     ///< 고른 라벨 그림의 한 변
        static constexpr float32         kStepperColumns = 4.0f;                                  ///< 열 · 행 수 칸의 폭(글자 칸 수)
        static constexpr float32         kFrameThickness = 2.0f;                                  ///< 고른 라벨의 프레임 테두리 두께
        static constexpr int32           kMaxSliceCount  = 64;                                    ///< 아틀라스를 나눌 열 · 행 수의 상한
        static constexpr int32           kInitialSlice   = 4;                                     ///< 처음 열 · 행 수

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "sprite_library";

        SpriteLibraryPanel();

        void        shutdown() override { _atlasThumbnail.clear(); }
        const utf8* getPanelTitle() const override { return "Sprite Library"; }

        /** @brief 부모까지 합친 라벨 수입니다(감시 값 `Editor.SpriteLibraryLabelCount`). */
        uint32 getLabelCount() const { return static_cast<uint32>( _model.getRows().size() ); }
        /** @brief 이 파일이 적은 라벨 수입니다(감시 값 `Editor.SpriteLibraryOwnLabelCount`). */
        uint32 getOwnLabelCount() const;
        /** @brief 고른 라벨의 프레임이 시작하는 가로 자리(아틀라스 비율)입니다(감시 값 `Editor.SpriteLibraryLabelU`). 고르지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedU( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { _selectedRow = 0; }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdSpriteLibrary", "NoFileHint" ); }

    private:
        /** @brief 라벨 더하기 · 분류 더하기 · 빼기 단추입니다. */
        void drawListCommands();
        /** @brief 아틀라스와 칸 격자, 고른 라벨의 그림입니다. 칸을 누르면 고른 라벨의 프레임이 된다. */
        void drawAtlas();
        /** @brief 고른 라벨의 칸입니다. 물려받은 라벨이면 덮어쓰는 법을 보인다. */
        void drawSelectedLabel();

    private:
        SpriteLibraryEditModel _model;
        EditorThumbnailCache   _atlasThumbnail;
        uint32                 _selectedRow;
        int32                  _sliceColumns; ///< 아틀라스를 나눈 열 수. 보기라 문서에 적지 않는다
        int32                  _sliceRows;
    };

    SW_EDITOR_PANEL( SpriteLibraryPanel, SpriteLibraryPanel::kPanelID, EditorPanelCategory::Tool, SpriteLibrary );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpriteLibraryLabelCount, "Editor.SpriteLibraryLabelCount", "Labels of the library open in the Sprite Library window, inherited ones included", SpriteLibraryPanel,
                                   &SpriteLibraryPanel::getLabelCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpriteLibraryOwnLabelCount, "Editor.SpriteLibraryOwnLabelCount", "Labels the file open in the Sprite Library window writes itself", SpriteLibraryPanel,
                                   &SpriteLibraryPanel::getOwnLabelCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpriteLibraryLabelU, "Editor.SpriteLibraryLabelU", "Left edge (atlas fraction) of the label selected in the Sprite Library window", SpriteLibraryPanel,
                                   &SpriteLibraryPanel::tryGetSelectedU, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpriteLibraryValidation, "Editor.SpriteLibraryValidation", "CatalogValidationState name of the last game-loader check of the Sprite Library window",
                                   SpriteLibraryPanel, &SpriteLibraryPanel::getValidationState, Simulation );

    SpriteLibraryPanel::SpriteLibraryPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "spriteLibrary", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _atlasThumbnail{}
        , _selectedRow{ 0 }
        , _sliceColumns{ kInitialSlice }
        , _sliceRows{ kInitialSlice }
    {
    }

    uint32 SpriteLibraryPanel::getOwnLabelCount() const
    {
        uint32 count = 0;
        for ( const SpriteLibraryRow& row : _model.getRows() )
        {
            if ( row._element.has_value() )
                ++count;
        }
        return count;
    }

    bool SpriteLibraryPanel::tryGetSelectedU( float32& outValue ) const
    {
        if ( _selectedRow >= getLabelCount() )
            return false;
        outValue = _model.getLabel( _model.getRows()[_selectedRow] )._uvRect._x;
        return true;
    }

    void SpriteLibraryPanel::drawCatalogList()
    {
        const float32 commandHeight = ImGui::GetFrameHeightWithSpacing() * 2.0f; // 단추 두 줄
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##spriteLibraryLabels", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( commandHeight ) } ) )
        {
            StringBuilder<constant::buffer::kMax256> text;
            for ( uint32 index = 0; index < getLabelCount(); ++index )
            {
                const ScopedEditorID    rowID( static_cast<int32>( index ) );
                const SpriteLibraryRow& row = _model.getRows()[index];
                text.clear();
                text.appendFormat( "%# / %#", _model.getCategory( row )._name, _model.getLabel( row )._name );
                if ( row._element.has_value() == false )
                    text.appendFormat( "   (%#)", SW_LOCKEY( "EdSpriteLibrary", "Inherited" ) );
                if ( EditorWidgets::drawSelectable( { text.c_str(), _selectedRow == index } ) )
                    _selectedRow = index;
                EditorAutomationTags::recordFormat( "spriteLibrary.item.%#", index ); // 시나리오가 라벨을 고른다(editor/sprite_library_edit)
            }
        }
        drawListCommands();
    }

    void SpriteLibraryPanel::drawListCommands()
    {
        const bool bSelected    = _selectedRow < getLabelCount();
        const bool bRemovable   = bSelected && _model.getRows()[_selectedRow]._element.has_value();
        bool       bAddLabel    = false;
        bool       bAddCategory = false;
        bool       bRemove      = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSelected == false );
            bAddLabel                              = EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdSpriteLibrary", "AddLabel" ) } );
            EditorAutomationTags::record( "spriteLibrary.addLabel" );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bRemovable == false );
            bRemove                                = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdSpriteLibrary", "RemoveLabel" ) } );
            EditorAutomationTags::record( "spriteLibrary.removeLabel" );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( hasFile() == false );
            bAddCategory                           = EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdSpriteLibrary", "AddCategory" ) } );
            EditorAutomationTags::record( "spriteLibrary.addCategory" );
        }
        if ( bRemove )
        {
            reportEdit( _model.removeLabel( _selectedRow ) );
            if ( _selectedRow > 0 && _selectedRow >= getLabelCount() )
                --_selectedRow;
        }
        else if ( bAddLabel || bAddCategory )
        {
            const optional<uint32> added = bAddLabel ? _model.addLabel( _selectedRow ) : _model.addCategory();
            reportEdit( added.has_value() );
            _selectedRow = added.value_or( _selectedRow );
        }
    }

    void SpriteLibraryPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        _atlasThumbnail.update();
        drawAtlas();
        drawSelectedLabel();
        ImGui::SeparatorText( SW_LOCKEY( "EdSpriteLibrary", "Library" ) );
        drawFieldRows( "library", _model.getDocument().getParsed().getRootIndex(), *SpriteLibrary::StaticType(), &_model.getLibrary() );
    }

    void SpriteLibraryPanel::drawAtlas()
    {
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdSpriteLibrary", "Columns" ) );
        EditorWidth::measured( EditorChrome::measureStepperInput( kStepperColumns ) ).applyToNextItem();
        EditorWidgets::inputInt( SW_WIDGET_ID( "##Columns" ), &_sliceColumns );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdSpriteLibrary", "Rows" ) );
        EditorWidth::measured( EditorChrome::measureStepperInput( kStepperColumns ) ).applyToNextItem();
        EditorWidgets::inputInt( SW_WIDGET_ID( "##Rows" ), &_sliceRows );
        _sliceColumns = MathUtil::clamp( _sliceColumns, 1, kMaxSliceCount );
        _sliceRows    = MathUtil::clamp( _sliceRows, 1, kMaxSliceCount );

        // 그림이 아직 없어도 칸은 고를 수 있다 — 칸은 비율이라 텍스처의 크기를 묻지 않는다
        const float32 side     = kAtlasSide.toScreen();
        const ImVec2  imageMin = ImGui::GetCursorScreenPos();
        void* const   pTexture = _atlasThumbnail.findTexture( _model.getLibrary()._atlasPath.path() );
        if ( pTexture != nullptr )
            EditorWidgets::image( pTexture, EditorSize::measured( side, side ) );
        else
            EditorWidgets::dummy( EditorSize::measured( side, side ) );
        const bool bHovered = ImGui::IsItemHovered();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdSpriteLibrary", "CellTip" ) );
        if ( pTexture != nullptr && _selectedRow < getLabelCount() )
        {
            // 고른 라벨이 잘라 내는 그림을 아틀라스 옆에 보인다
            ImGui::SameLine();
            EditorWidgets::image( pTexture, EditorSize::measured( kLabelSide.toScreen(), kLabelSide.toScreen() ), _model.getLabel( _model.getRows()[_selectedRow] )._uvRect );
        }

        const uint32  gridColor  = EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) );
        ImDrawList*   pDrawList  = ImGui::GetWindowDrawList();
        const float32 cellWidth  = side / static_cast<float32>( _sliceColumns );
        const float32 cellHeight = side / static_cast<float32>( _sliceRows );
        for ( int32 column = 0; column <= _sliceColumns; ++column )
        {
            const float32 x = imageMin.x + cellWidth * static_cast<float32>( column );
            pDrawList->AddLine( ImVec2( x, imageMin.y ), ImVec2( x, imageMin.y + side ), gridColor );
        }
        for ( int32 row = 0; row <= _sliceRows; ++row )
        {
            const float32 y = imageMin.y + cellHeight * static_cast<float32>( row );
            pDrawList->AddLine( ImVec2( imageMin.x, y ), ImVec2( imageMin.x + side, y ), gridColor );
        }
        const int32 markedCellCount = EditorAutomationTags::isEnabled() ? _sliceColumns * _sliceRows : 0; // 자동화가 꺼졌으면 칸마다 돌지 않는다
        for ( int32 cell = 0; cell < markedCellCount; ++cell )
        {
            const int32  column = cell % _sliceColumns;
            const int32  row    = cell / _sliceColumns;
            const float2 cellMin{ imageMin.x + cellWidth * static_cast<float32>( column ), imageMin.y + cellHeight * static_cast<float32>( row ) };
            const float2 cellMax{ cellMin._x + cellWidth, cellMin._y + cellHeight };
            EditorAutomationTags::recordRectFormat( cellMin, cellMax, "spriteLibrary.cell.%#_%#", column, row ); // 시나리오가 칸을 누른다
        }
        if ( _selectedRow >= getLabelCount() )
            return;
        const float4  uvRect = _model.getLabel( _model.getRows()[_selectedRow] )._uvRect; // 폭이 음수면 뒤집은 프레임이다
        const float32 left   = imageMin.x + side * MathUtil::min( uvRect._x, uvRect._x + uvRect._z );
        const float32 right  = imageMin.x + side * MathUtil::max( uvRect._x, uvRect._x + uvRect._z );
        const float32 top    = imageMin.y + side * MathUtil::min( uvRect._y, uvRect._y + uvRect._w );
        const float32 bottom = imageMin.y + side * MathUtil::max( uvRect._y, uvRect._y + uvRect._w );
        pDrawList->AddRect( ImVec2( left, top ), ImVec2( right, bottom ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ), 0.0f, 0, kFrameThickness );

        const EditorPointerState& pointer = EditorInputGUI::getPointerState();
        if ( bHovered && pointer.wasClickedWithoutDrag( EditorMouseButton::Left ) )
            reportEdit( _model.pickCell( _selectedRow, ( pointer._position._x - imageMin.x ) / side, ( pointer._position._y - imageMin.y ) / side, _sliceColumns, _sliceRows ) );
    }

    void SpriteLibraryPanel::drawSelectedLabel()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSpriteLibrary", "Label" ) );
        if ( _selectedRow >= getLabelCount() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSpriteLibrary", "PickLabelHint" ) );
            return;
        }
        const SpriteLibraryRow&   row             = _model.getRows()[_selectedRow];
        const SpriteLibraryLabel& label           = _model.getLabel( row );
        const optional<int32>     categoryElement = _model.findCategoryElement( _selectedRow );
        if ( categoryElement.has_value() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSpriteLibrary", "InheritedHint" ) );
            return;
        }
        drawFieldRows( "label", *row._element, *SpriteLibraryLabel::StaticType(), &label );
        ImGui::SeparatorText( SW_LOCKEY( "EdSpriteLibrary", "Category" ) );
        drawFieldRows( "category", *categoryElement, *SpriteLibraryCategory::StaticType(), &_model.getCategory( row ) );
    }
} // namespace sw::editor
