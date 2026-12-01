#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/EditorThumbnailCache.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/TileSet/Model/TileSetEditModel.h"

#include "Engine/Input/RawInputEvent.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

#include <imgui.h>
#include <utility>

namespace sw::editor
{
    /**
     * @class TileSetPanel
     * @brief 타일셋 편집 창입니다. 파일 머리말 참고.
     */
    class TileSetPanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "tileset_editor";

        TileSetPanel();

        const utf8*        getPanelTitle() const override { return "Tile Set Editor"; }
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        void               shutdown() override;

        bool                    isTileSetDocumentLoaded() const { return isDocumentLoaded(); }
        const TileSetEditModel& getModel() const { return _model; }
        /** @brief 지난 그리기의 규칙 위반 수입니다(감시 값 `Editor.TileSetIssueCount`). */
        uint32 getIssueCount() const { return _model.getIssueCount(); }

    private:
        ToolAssetLoadResult loadDocument( string_view path ) override;
        string              captureDocumentText() const override { return _model.captureText(); }
        void                applyDocumentText( string_view text ) override { _model.applyText( text ); }

        /** @brief 저장 · 다시 읽기 단추와 아틀라스 경로 · 격자 · 타일 크기 칸입니다. */
        void drawAtlasRows();
        /** @brief 브러시 목록(위반이 있는 브러시는 빨간 표시 하나)과 더하기 · 지우기 단추입니다. */
        void drawBrushList();
        /** @brief 고른 브러시의 이름 · solid · 이동 비용 · 맵 밖 칸입니다. */
        void drawBrushDetail( const TileBrush& brush );
        /** @brief 고른 브러시의 기본 모습과 규칙 목록, 고른 규칙의 이웃 패턴(3 × 3) · 결과 셀입니다. */
        void drawRuleSection( const TileBrush& brush );
        /** @brief 고친 대상인 모습의 프레임 · fps 줄입니다. */
        void drawVisualRow( const TileVisual& visual );
        /** @brief 아틀라스 격자입니다. 누른 셀이 고른 모습이 되고 Shift 는 프레임으로 덧붙입니다. 고른 모습의 셀은 강조색 틀입니다. */
        void drawAtlasGrid();
        /** @brief 셀 하나의 아틀라스 그림입니다(@p side 픽셀 정사각형). 아틀라스가 없으면 셀 번호 글입니다. */
        void drawCellImage( int32 cell, float32 side );
        /** @brief 고른 브러시 · 규칙의 위반을 그 자리에서 보입니다. @p ruleIndex 가 비어 있으면 브러시 자체의 위반입니다. */
        void drawIssues( optional<int32> brushIndex, optional<int32> ruleIndex );

    private:
        TileSetEditModel     _model;
        EditorThumbnailCache _atlasThumbnail;
        string               _nameBuffer; ///< 고른 브러시 이름 칸(칸을 떠날 때 옮긴다)
        int32                _nameBrush;  ///< `_nameBuffer` 를 채운 브러시 번호 — 고른 것이 바뀌면 다시 채운다
    };

    namespace
    {
        struct TileSetPanelInternal
        {
            static constexpr float32 kListLines       = 10.0f; ///< 브러시 · 규칙 목록이 보이는 줄 수
            static constexpr float32 kPreviewCellEm   = 3.0f;  ///< 규칙 결과 · 프레임 그림 한 칸의 크기(글자 높이 배수)
            static constexpr float32 kPatternButtonEm = 2.0f;  ///< 이웃 패턴 단추 한 칸의 크기(글자 높이 배수)

            /** @brief 문서를 읽은 열린 타일셋 창입니다. 없으면 nullptr 입니다. */
            [[nodiscard]] static const TileSetPanel* findLoadedPanel()
            {
                const TileSetPanel* pPanel = EditorPanelRegistrySubsystem::findOpenPanelInEditorScope<TileSetPanel>();
                return pPanel != nullptr && pPanel->isTileSetDocumentLoaded() ? pPanel : nullptr;
            }

            [[nodiscard]] static bool readBrushCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TileSetPanel* pPanel = findLoadedPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getModel().getContent()._listBrush.size() );
                return true;
            }

            [[nodiscard]] static bool readRuleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TileSetPanel* pPanel = findLoadedPanel();
                const TileBrush*    pBrush = pPanel != nullptr ? pPanel->getModel().findSelectedBrush() : nullptr;
                if ( pBrush == nullptr )
                    return false;
                outValue = static_cast<float64>( pBrush->_listRule.size() );
                return true;
            }

            [[nodiscard]] static bool readFrameCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TileSetPanel* pPanel  = findLoadedPanel();
                const TileVisual*   pVisual = pPanel != nullptr ? pPanel->getModel().findSelectedVisual() : nullptr;
                if ( pVisual == nullptr )
                    return false;
                outValue = static_cast<float64>( pVisual->_listFrameCell.size() );
                return true;
            }

            [[nodiscard]] static bool readFirstCell( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TileSetPanel* pPanel  = findLoadedPanel();
                const TileVisual*   pVisual = pPanel != nullptr ? pPanel->getModel().findSelectedVisual() : nullptr;
                if ( pVisual == nullptr || pVisual->_listFrameCell.empty() )
                    return false;
                outValue = static_cast<float64>( pVisual->_listFrameCell.front() );
                return true;
            }

            [[nodiscard]] static bool readIssueCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TileSetPanel* pPanel = findLoadedPanel();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getIssueCount() );
                return true;
            }
        };
    } // namespace

    SW_EDITOR_PANEL( TileSetPanel, TileSetPanel::kPanelID, EditorPanelCategory::Tool, 1510 );
    SW_AUTOMATION_WATCH( editorTileSetBrushCount, "Editor.TileSetBrushCount", "Brushes of the tile set the Tile Set Editor holds", &TileSetPanelInternal::readBrushCount, Simulation );
    SW_AUTOMATION_WATCH( editorTileSetRuleCount, "Editor.TileSetRuleCount", "Rules of the brush selected in the Tile Set Editor", &TileSetPanelInternal::readRuleCount, Simulation );
    SW_AUTOMATION_WATCH( editorTileSetFrameCount, "Editor.TileSetFrameCount", "Frames of the visual the Tile Set Editor edits (the selected rule, else the brush default)",
                         &TileSetPanelInternal::readFrameCount, Simulation );
    SW_AUTOMATION_WATCH( editorTileSetFirstCell, "Editor.TileSetFirstCell", "First atlas cell of the visual the Tile Set Editor edits", &TileSetPanelInternal::readFirstCell, Simulation );
    SW_AUTOMATION_WATCH( editorTileSetIssueCount, "Editor.TileSetIssueCount", "Rule violations in the tile set the Tile Set Editor holds (saving is refused while above 0)",
                         &TileSetPanelInternal::readIssueCount, Simulation );

    TileSetPanel::TileSetPanel()
        : EditorDocumentPanel{ EditorAssetType{ TileSetAsset::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _atlasThumbnail{}
        , _nameBuffer{}
        , _nameBrush{ constant::invalid_index::kInt32 }
    {
        _model.bindDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
    }

    ToolAssetLoadResult TileSetPanel::loadDocument( string_view path )
    {
        const ToolAssetLoadResult result = _model.loadDocument( path );
        if ( result != ToolAssetLoadResult::Malformed )
            _nameBrush = constant::invalid_index::kInt32; // 이름 칸은 앞 문서의 브러시를 가리켰다. 읽지 못하면 앞 문서 그대로라 둔다
        return result;
    }

    bool TileSetPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer, getLoadedAssetPath() ); // 까닭은 상태 줄에 있다
    }

    void TileSetPanel::shutdown()
    {
        _atlasThumbnail.clear();
    }

    void TileSetPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawDocumentOpenBar( "tileSet" );
        _atlasThumbnail.update();
        (void)_model.refreshIssues();

        drawAtlasRows();
        constexpr ImGuiTableFlags kSplitFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
        if ( const EditorTableScope table = EditorWidgets::beginTable( "##TileSetSplit", {
                                                                                             {"##Brushes", ImGuiTableColumnFlags_WidthStretch, 0.45f},
                                                                                             {  "##Atlas", ImGuiTableColumnFlags_WidthStretch, 0.55f}
        },
                                                                       kSplitFlags, ImVec2{ 0.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() } ) )
        {
            ImGui::TableNextColumn();
            drawBrushList();
            const TileBrush* pBrush = _model.findSelectedBrush();
            if ( pBrush != nullptr )
            {
                const TileBrush brush = *pBrush; // 편집이 목록을 바꾸므로 사본으로 그린다
                drawBrushDetail( brush );
                drawRuleSection( brush );
            }
            ImGui::TableNextColumn();
            drawAtlasGrid();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void TileSetPanel::drawAtlasRows()
    {
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) )
            (void)saveDocumentAndClearDirty(); // 위반이 있으면 쓰지 않고 dirty 가 남는다 — 까닭은 상태 줄
        EditorAutomationMarks::record( "tileSet.save" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTileSet", "SaveTip" ) );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "tileSet", nullptr );

        const TileSetContent&                   content = _model.getContent();
        fixed_string<constant::buffer::kMax256> atlas;
        atlas = string_view( content._atlasPath );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Atlas" ) );
        if ( EditorWidgets::drawAssetPathField( "##TileSetAtlas", atlas, "atlas", nullptr, "tileSet.atlasPath" )._bDeactivatedAfterEdit )
            (void)_model.setAtlasPath( atlas.c_str() ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        int32 grid[2] = { content._columnCount, content._rowCount };
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "Grid" ), SW_LOCKEY( "EditorTileSet", "GridTip" ) );
        EditorWidgets::inputInt2( SW_WIDGET_ID( "##TileSetGrid" ), grid );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.setAtlasGrid( grid[0], grid[1] ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        float32 tileSize = content._tileSize;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "TileSize" ), SW_LOCKEY( "EditorTileSet", "TileSizeTip" ) );
        EditorWidgets::inputFloat( SW_WIDGET_ID( "##TileSetTileSize" ), &tileSize, 0.0f, 0.0f, "%.3f" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.setTileSize( tileSize ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        drawIssues( nullopt, nullopt );           // 타일셋 전체의 문제
    }

    void TileSetPanel::drawBrushList()
    {
        using Internal = TileSetPanelInternal;
        ImGui::SeparatorText( SW_LOCKEY( "EditorTileSet", "Brushes" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorTileSet", "AddTile" ) } ) )
        {
            _model.addBrush( false ); // 모델이 "Add Tile Brush" 로 알린다(감사 E-16)
        }
        EditorAutomationMarks::record( "tileSet.addTile" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EditorTileSet", "AddRuleTile" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorTileSet", "AddRuleTile" ) } ) )
        {
            _model.addBrush( true ); // 모델이 "Add Rule Tile Brush" 로 알린다
        }
        EditorAutomationMarks::record( "tileSet.addRuleTile" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Remove" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.findSelectedBrush() == nullptr );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##brush" ) } ) )
                (void)_model.removeSelectedBrush(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationMarks::record( "tileSet.removeBrush" );

        const vector<TileBrush>& listBrush = _model.getContent()._listBrush;
        if ( listBrush.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorTileSet", "NoBrushesHint" ) );
            return;
        }
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##TileSetBrushes", ImVec2{ 0.0f, ImGui::GetTextLineHeightWithSpacing() * Internal::kListLines }, ImGuiChildFlags_Borders ) )
        {
            for ( int32 brushIndex = 0; brushIndex < static_cast<int32>( listBrush.size() ); ++brushIndex )
            {
                const TileBrush&                        brush  = listBrush[static_cast<size_t>( brushIndex )];
                const bool                              bIssue = _model.hasBrushIssue( brushIndex );
                fixed_string<constant::buffer::kMax128> label;
                formatstring( label.data(), label.capacity(), "%#  (%#)", brush._name.c_str(),
                              brush.isRuleTile() ? SW_LOCKEY( "EditorTileSet", "KindRule" ) : SW_LOCKEY( "EditorTileSet", "KindTile" ) );
                const EditorIDScope idScope( brushIndex );
                // 위반이 있는 브러시는 빨간 표시 하나다(색만이 아니라 아래 문장이 까닭을 말한다).
                {
                    EditorStyleScope textColor;
                    if ( bIssue )
                        textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) } );
                    if ( EditorWidgets::drawSelectable( { label.c_str(), _model.getSelectedBrush() == brushIndex } ) )
                        _model.selectBrush( brushIndex );
                }
                EditorAutomationMarks::recordFormat( "tileSet.brush.%#", brushIndex );
            }
        }
    }

    void TileSetPanel::drawBrushDetail( const TileBrush& brush )
    {
        if ( _nameBrush != _model.getSelectedBrush() )
        {
            _nameBuffer = brush._name.c_str();
            _nameBrush  = _model.getSelectedBrush();
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Name" ) );
        EditorWidgets::drawTextField( "##TileSetBrushName", _nameBuffer, -1.0f );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
        {
            if ( _model.renameSelectedBrush( _nameBuffer ) == false ) // 바꿨으면 모델이 "Rename Tile Brush" 로 알린다(감사 E-16)
                _nameBuffer = brush._name.c_str();                    // 거절한 이름은 칸에서도 되돌린다(까닭은 상태 줄)
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTileSet", "BrushNameTip" ) );
        bool bSolid = brush._bSolid == SW_TRUE;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "Solid" ), SW_LOCKEY( "EditorTileSet", "SolidTip" ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##TileSetSolid", &bSolid } ) )
            (void)_model.setSelectedSolid( bSolid ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorAutomationMarks::record( "tileSet.solid" );
        int32 navCost = static_cast<int32>( brush._navCost );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "NavCost" ), SW_LOCKEY( "EditorTileSet", "NavCostTip" ) );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##TileSetNavCost" ), &navCost );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.setSelectedNavCost( navCost ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        if ( brush.isRuleTile() )
        {
            bool bOutsideSame = brush._bOutsideIsSame == SW_TRUE;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "OutsideSame" ), SW_LOCKEY( "EditorTileSet", "OutsideSameTip" ) );
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##TileSetOutside", &bOutsideSame } ) )
                (void)_model.setSelectedOutsideSame( bOutsideSame ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
    }

    void TileSetPanel::drawRuleSection( const TileBrush& brush )
    {
        using Internal = TileSetPanelInternal;
        ImGui::SeparatorText( SW_LOCKEY( "EditorTileSet", "Look" ) );
        // 기본 모습은 그냥 타일의 모습이고, 규칙 타일에서는 어느 규칙도 맞지 않을 때의 모습이다.
        if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorTileSet", "DefaultLook" ), _model.getSelectedRule().has_value() == false } ) )
            _model.selectRule( nullopt );
        EditorAutomationMarks::record( "tileSet.defaultLook" );
        drawIssues( _model.getSelectedBrush(), nullopt ); // 기본 모습
        if ( brush.isRuleTile() )
        {
            for ( int32 ruleIndex = 0; ruleIndex < static_cast<int32>( brush._listRule.size() ); ++ruleIndex )
            {
                const TileRule& rule = brush._listRule[static_cast<size_t>( ruleIndex )];
                {
                    const EditorIDScope                    idScope( 1000 + ruleIndex );
                    fixed_string<constant::buffer::kMax64> label;
                    formatstring( label.data(), label.capacity(), "%#  %#", SW_LOCKEYFORMAT( "EditorTileSet", "RuleLabel", TextArgumentList().addInteger( "index", static_cast<int64>( ruleIndex + 1 ) ) ).c_str(),
                                  rule._visual._listFrameCell.empty() ? -1 : rule._visual._listFrameCell.front() );
                    if ( EditorWidgets::drawSelectable( { label.c_str(), _model.getSelectedRule() == ruleIndex } ) )
                        _model.selectRule( ruleIndex );
                    EditorAutomationMarks::recordFormat( "tileSet.rule.%#", ruleIndex );
                }
                drawIssues( _model.getSelectedBrush(), ruleIndex );
            }
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorTileSet", "AddRule" ) } ) )
                (void)_model.addRule(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            EditorAutomationMarks::record( "tileSet.addRule" );
            const bool bRuleSelected = _model.getSelectedRule().has_value();
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bRuleSelected == false );
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Remove" ) ) );
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##rule" ) } ) )
                    (void)_model.removeSelectedRule(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
                EditorAutomationMarks::record( "tileSet.removeRule" );
                EditorChrome::sameLineIfFits( EditorChrome::measureArrowButton() );
                if ( EditorWidgets::drawButton( EditorButtonDesc::arrow( "##ruleUp", ImGuiDir_Up ) ) )
                    (void)_model.moveSelectedRule( -1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
                EditorChrome::sameLineIfFits( EditorChrome::measureArrowButton() );
                if ( EditorWidgets::drawButton( EditorButtonDesc::arrow( "##ruleDown", ImGuiDir_Down ) ) )
                    (void)_model.moveSelectedRule( 1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTileSet", "RuleOrderTip" ) );
        }

        const TileVisual* pVisual = _model.findSelectedVisual();
        if ( pVisual == nullptr )
            return;
        const TileVisual visual = *pVisual;
        drawVisualRow( visual );
        const optional<int32> selectedRule = _model.getSelectedRule();
        if ( selectedRule.has_value() == false || *selectedRule < 0 || *selectedRule >= static_cast<int32>( brush._listRule.size() ) )
            return;
        const int32 ruleIndex = *selectedRule;
        // 이웃 패턴 3 × 3 — 가운데는 이 규칙이 고르는 셀이다. 단추를 누르면 상관없음(.) → 같음(o) → 다름(x) 으로 돈다(파일의 패턴 글자 그대로).
        ImGui::TextUnformatted( SW_LOCKEY( "EditorTileSet", "Pattern" ) );
        EditorWidgets::drawHelpMarker( SW_LOCKEY( "EditorTileSet", "PatternTip" ) );
        const TileRule& rule       = brush._listRule[static_cast<size_t>( ruleIndex )];
        const float32   buttonSide = ImGui::GetFontSize() * Internal::kPatternButtonEm;
        // 이웃 번호(`kNeighborOffset`)를 3 × 3 칸에 놓는다: 0 1 2 / 3 · 4 / 5 6 7.
        constexpr int32 kArrNeighborOfCell[9] = { 0, 1, 2, 3, -1, 4, 5, 6, 7 };
        for ( int32 cell = 0; cell < 9; ++cell )
        {
            if ( cell % 3 != 0 )
                ImGui::SameLine();
            const int32 neighbor = kArrNeighborOfCell[cell];
            if ( neighbor < 0 )
            {
                drawCellImage( visual._listFrameCell.empty() ? -1 : visual._listFrameCell.front(), buttonSide );
                continue;
            }
            const EditorIDScope idScope( 2000 + neighbor );
            const utf8          arrLabel[2] = { TileRule::getPatternCharacter( rule._arrNeighbor[neighbor] ), 0 }; // 파일의 패턴 글자 그대로라 파일과 화면이 같은 말이다
            if ( EditorWidgets::drawButton( EditorButtonDesc::sizedText( arrLabel, buttonSide, buttonSide ) ) )
                (void)_model.cycleNeighbor( neighbor ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            EditorAutomationMarks::recordFormat( "tileSet.neighbor.%#", neighbor );
        }
    }

    void TileSetPanel::drawVisualRow( const TileVisual& visual )
    {
        using Internal = TileSetPanelInternal;
        ImGui::TextUnformatted( SW_LOCKEY( "EditorTileSet", "Frames" ) );
        EditorWidgets::drawHelpMarker( SW_LOCKEY( "EditorTileSet", "FramesTip" ) );
        const float32 side = ImGui::GetFontSize() * Internal::kPreviewCellEm;
        for ( size_t frameIndex = 0; frameIndex < visual._listFrameCell.size(); ++frameIndex )
        {
            if ( frameIndex > 0 )
                EditorChrome::sameLineIfFits( side );
            drawCellImage( visual._listFrameCell[frameIndex], side );
        }
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( visual._listFrameCell.size() <= 1 );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EditorTileSet", "RemoveLastFrame" ) } ) )
                (void)_model.removeLastFrame(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationMarks::record( "tileSet.removeLastFrame" );
        if ( visual._listFrameCell.size() > 1 )
        {
            float32 fps = visual._framesPerSecond;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "Fps" ) );
            EditorWidgets::inputFloat( SW_WIDGET_ID( "##TileSetFps" ), &fps, 0.0f, 0.0f, "%.2f" );
            if ( ImGui::IsItemDeactivatedAfterEdit() )
                (void)_model.setFramesPerSecond( fps ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
    }

    void TileSetPanel::drawCellImage( int32 cell, float32 side )
    {
        const TileSetContent& content  = _model.getContent();
        void*                 pTexture = content._atlasPath.empty() ? nullptr : _atlasThumbnail.findTexture( content._atlasPath.c_str() );
        const bool            bInside  = 0 <= cell && cell < content.getCellCount();
        if ( pTexture == nullptr || bInside == false )
        {
            // 그림이 없으면 셀 번호를 같은 크기 칸에 적는다 — 빈 칸만 남기지 않는다.
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label.data(), label.capacity(), "%#", cell );
            (void)EditorWidgets::drawButton( EditorButtonDesc::sizedText( label.c_str(), side, side ) );
            return;
        }
        // 런타임과 같은 셀 해석(`TileSetAsset::computeCellUVRect`)으로 자른다.
        const float4 uv = TileSetAsset::computeCellUVRect( content, cell );
        ImGui::Image( reinterpret_cast<ImTextureID>( pTexture ), ImVec2{ side, side }, ImVec2{ uv._x, uv._y }, ImVec2{ uv._x + uv._z, uv._y + uv._w } );
    }

    void TileSetPanel::drawAtlasGrid()
    {
        const TileSetContent& content = _model.getContent();
        ImGui::SeparatorText( SW_LOCKEY( "EditorTileSet", "AtlasCells" ) );
        void* pTexture = content._atlasPath.empty() ? nullptr : _atlasThumbnail.findTexture( content._atlasPath.c_str() );
        if ( pTexture == nullptr )
        {
            EditorWidgets::drawEmptyHint( content._atlasPath.empty() ? SW_LOCKEY( "EditorTileSet", "NoAtlasHint" ) : SW_LOCKEY( "EditorTileSet", "LoadingAtlasHint" ) );
            return;
        }
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##TileSetAtlas", ImVec2{ 0.0f, 0.0f }, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar ) )
        {
            // 셀은 정사각형으로 본다(타일 아틀라스) — 폭에 맞추고 높이는 행 수만큼이다. 넘치면 창이 스크롤한다.
            const float32 width    = ImGui::GetContentRegionAvail().x;
            const float32 cellSide = width / static_cast<float32>( MathUtil::max( content._columnCount, 1 ) );
            const float32 height   = cellSide * static_cast<float32>( MathUtil::max( content._rowCount, 1 ) );
            const ImVec2  imageMin = ImGui::GetCursorScreenPos();
            ImGui::Image( reinterpret_cast<ImTextureID>( pTexture ), ImVec2{ width, height } );
            const bool bHovered = ImGui::IsItemHovered();
            EditorAutomationMarks::recordRect( "tileSet.atlas", float2{ imageMin.x, imageMin.y }, float2{ imageMin.x + width, imageMin.y + height } );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTileSet", "AtlasCellTip" ) );

            // 고른 모습의 셀은 강조색 틀이다(선택). 첫 프레임은 굵게.
            ImDrawList*       pDrawList = ImGui::GetWindowDrawList();
            const ImU32       accent    = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) );
            const TileVisual* pVisual   = _model.findSelectedVisual();
            if ( pVisual != nullptr )
            {
                for ( size_t frameIndex = 0; frameIndex < pVisual->_listFrameCell.size(); ++frameIndex )
                {
                    const int32 cell = pVisual->_listFrameCell[frameIndex];
                    if ( cell < 0 || cell >= content.getCellCount() )
                        continue;
                    const float32 x       = imageMin.x + cellSide * static_cast<float32>( cell % content._columnCount );
                    const int32   cellRow = cell / content._columnCount;
                    const float32 y       = imageMin.y + cellSide * static_cast<float32>( cellRow );
                    pDrawList->AddRect( ImVec2{ x, y }, ImVec2{ x + cellSide, y + cellSide }, accent, 0.0f, 0, frameIndex == 0 ? 2.0f : 1.0f );
                }
            }
            if ( bHovered && EditorInputGUI::readPointer().wasPressed( EditorMouseButton::Left ) )
            {
                const ImVec2 mouse   = ImGui::GetMousePos();
                const int32  column  = static_cast<int32>( ( mouse.x - imageMin.x ) / cellSide );
                const int32  row     = static_cast<int32>( ( mouse.y - imageMin.y ) / cellSide );
                const bool   bInGrid = 0 <= column && column < content._columnCount && 0 <= row && row < content._rowCount;
                const bool   bAppend = EditorInputGUI::readPointer().hasModifier( ModifierKey::Shift );
                if ( bInGrid )
                    (void)_model.pickCell( row * content._columnCount + column, bAppend ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            }
        }
    }

    void TileSetPanel::drawIssues( optional<int32> brushIndex, optional<int32> ruleIndex )
    {
        vector<string> listMessage;
        _model.collectIssueMessages( std::move( brushIndex ), std::move( ruleIndex ), listMessage );
        for ( const string& message : listMessage )
        {
            const EditorStyleScope textColor{
                { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
            };
            ImGui::TextWrapped( "%s", message.c_str() );
        }
    }
} // namespace sw::editor
