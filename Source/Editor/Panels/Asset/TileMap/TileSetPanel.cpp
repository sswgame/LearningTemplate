#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/TileMap/Model/TileSetEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/EditorThumbnailCache.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>
#include <utility>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kBrushColumnWeight  = 0.45f; ///< 브러시 목록과 아틀라스가 나눠 갖는 폭
        constexpr float32 kAtlasColumnWeight  = 0.55f;
        constexpr int32   kMoveUp             = -1;   ///< 규칙 목록에서 한 칸 위로
        constexpr int32   kTileRuleRowIDBase  = 1000; ///< 목록마다 겹치지 않는 ImGui id 구간
        constexpr int32   kTileNeighborIDBase = 2000;
    } // namespace

    /**
     * @class TileSetPanel
     * @brief 타일셋 편집 창입니다. 파일 머리말 참고.
     */
    class TileSetPanel : public EditorDocumentPanel
    {
    private:
        static constexpr float32 kListLines       = 10.0f; ///< 브러시 · 규칙 목록이 보이는 줄 수
        static constexpr float32 kPreviewCellEm   = 3.0f;  ///< 규칙 결과 · 프레임 그림 한 칸의 크기(글자 높이 배수)
        static constexpr float32 kPatternButtonEm = 2.0f;  ///< 이웃 패턴 단추 한 칸의 크기(글자 높이 배수)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "tileset_editor";

        TileSetPanel();

        const utf8* getPanelTitle() const override { return "Tile Set Editor"; }
        void        shutdown() override;

        // 감시 값 읽기: 문서를 읽지 않았거나 대상(고른 브러시 · 모습 · 첫 프레임)이 없으면 false 입니다.
        /** @brief 브러시 수입니다(감시 값 `Editor.TileSetBrushCount`). */
        [[nodiscard]] bool tryGetBrushCount( uint32& outCount ) const;
        /** @brief 고른 브러시의 규칙 수입니다(감시 값 `Editor.TileSetRuleCount`). */
        [[nodiscard]] bool tryGetRuleCount( uint32& outCount ) const;
        /** @brief 고친 대상인 모습의 프레임 수입니다(감시 값 `Editor.TileSetFrameCount`). */
        [[nodiscard]] bool tryGetFrameCount( uint32& outCount ) const;
        /** @brief 고친 대상인 모습의 첫 아틀라스 셀입니다(감시 값 `Editor.TileSetFirstCell`). */
        [[nodiscard]] bool tryGetFirstCell( int32& outCell ) const;
        /** @brief 지난 그리기의 규칙 위반 수입니다(감시 값 `Editor.TileSetIssueCount`). */
        [[nodiscard]] bool tryGetIssueCount( uint32& outCount ) const;

    protected:
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        string             captureDocumentText() const override { return _model.captureText(); }
        [[nodiscard]] bool applyDocumentText( string_view text ) override { return _model.applyText( text ); }

    private:
        ReadResult loadDocument( string_view path ) override;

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
        void drawIssues( const optional<int32>& brushIndex, const optional<int32>& ruleIndex );

    private:
        TileSetEditModel     _model;
        EditorThumbnailCache _atlasThumbnail;
        string               _nameBuffer; ///< 고른 브러시 이름 칸(칸을 떠날 때 옮긴다)
        int32                _nameBrush;  ///< `_nameBuffer` 를 채운 브러시 번호 — 고른 것이 바뀌면 다시 채운다
    };

    SW_EDITOR_PANEL( TileSetPanel, TileSetPanel::kPanelID, EditorPanelCategory::Tool, TileSet );
    SW_AUTOMATION_PANEL_WATCH( editorTileSetBrushCount, "Editor.TileSetBrushCount", "Brushes of the tile set the Tile Set Editor holds", TileSetPanel, &TileSetPanel::tryGetBrushCount,
                               Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorTileSetRuleCount, "Editor.TileSetRuleCount", "Rules of the brush selected in the Tile Set Editor", TileSetPanel, &TileSetPanel::tryGetRuleCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorTileSetFrameCount, "Editor.TileSetFrameCount", "Frames of the visual the Tile Set Editor edits (the selected rule, else the brush default)", TileSetPanel,
                               &TileSetPanel::tryGetFrameCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorTileSetFirstCell, "Editor.TileSetFirstCell", "First atlas cell of the visual the Tile Set Editor edits", TileSetPanel, &TileSetPanel::tryGetFirstCell,
                               Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorTileSetIssueCount, "Editor.TileSetIssueCount", "Rule violations in the tile set the Tile Set Editor holds (saving is refused while above 0)", TileSetPanel,
                               &TileSetPanel::tryGetIssueCount, Simulation );

    bool TileSetPanel::tryGetBrushCount( uint32& outCount ) const
    {
        if ( isDocumentLoaded() == false )
            return false;
        outCount = static_cast<uint32>( _model.getContent()._listBrush.size() );
        return true;
    }

    bool TileSetPanel::tryGetRuleCount( uint32& outCount ) const
    {
        const TileBrush* pBrush = isDocumentLoaded() ? _model.findSelectedBrush() : nullptr;
        if ( pBrush == nullptr )
            return false;
        outCount = static_cast<uint32>( pBrush->_listRule.size() );
        return true;
    }

    bool TileSetPanel::tryGetFrameCount( uint32& outCount ) const
    {
        const TileVisual* pVisual = isDocumentLoaded() ? _model.findSelectedVisual() : nullptr;
        if ( pVisual == nullptr )
            return false;
        outCount = static_cast<uint32>( pVisual->_listFrameCell.size() );
        return true;
    }

    bool TileSetPanel::tryGetFirstCell( int32& outCell ) const
    {
        const TileVisual* pVisual = isDocumentLoaded() ? _model.findSelectedVisual() : nullptr;
        if ( pVisual == nullptr || pVisual->_listFrameCell.empty() )
            return false;
        outCell = pVisual->_listFrameCell.front();
        return true;
    }

    bool TileSetPanel::tryGetIssueCount( uint32& outCount ) const
    {
        if ( isDocumentLoaded() == false )
            return false;
        outCount = _model.getIssueCount();
        return true;
    }

    TileSetPanel::TileSetPanel()
        : EditorDocumentPanel{ EditorAssetType{ TileSetAsset::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _atlasThumbnail{}
        , _nameBuffer{}
        , _nameBrush{ constant::invalid_index::kInt32 }
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
    }

    ReadResult TileSetPanel::loadDocument( string_view path )
    {
        const ReadResult result = _model.loadDocument( path );
        if ( result != ReadResult::Invalid )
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
        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##TileSetSplit", { EditorWidgets::TableColumn::stretch( "##Brushes", kBrushColumnWeight ), EditorWidgets::TableColumn::stretch( "##Atlas", kAtlasColumnWeight ) },
                                                                        kSplitFlags, EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            ImGui::TableNextColumn();
            drawBrushList();
            const TileBrush* pBrush = _model.findSelectedBrush();
            if ( pBrush != nullptr )
            {
                // 참조로 그린다: 이 아래 편집은 브러시 목록의 크기를 바꾸지 않는다(추가 · 지우기는 위 drawBrushList 에서 끝났다).
                // 규칙 목록을 바꾸는 편집은 drawRuleSection 이 그 뒤에 규칙 · 모습을 다시 찾는다.
                drawBrushDetail( *pBrush );
                drawRuleSection( *pBrush );
            }
            ImGui::TableNextColumn();
            drawAtlasGrid();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void TileSetPanel::drawAtlasRows()
    {
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "tileSet", SW_LOCKEY( "EditorTileSet", "SaveTip" ) ); // 위반이 있으면 쓰지 않고 dirty 가 남는다
        (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "tileSet", nullptr );

        const TileSetContent& content = _model.getContent();
        string                atlas{ string_view( content._atlasPath ) };
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Atlas" ) );
        if ( EditorWidgets::drawAssetPathField( "##TileSetAtlas", atlas, "atlas", nullptr, "tileSet.atlasPath" )._bDeactivatedAfterEdit )
            (void)_model.setAtlasPath( atlas.c_str() ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        int32 arrGrid[2] = { content._columnCount, content._rowCount };
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "Grid" ), SW_LOCKEY( "EditorTileSet", "GridTip" ) );
        EditorWidgets::inputInt2( SW_WIDGET_ID( "##TileSetGrid" ), arrGrid );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.setAtlasGrid( arrGrid[0], arrGrid[1] ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        float32 tileSize = content._tileSize;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "TileSize" ), SW_LOCKEY( "EditorTileSet", "TileSizeTip" ) );
        EditorWidgets::inputFloat( SW_WIDGET_ID( "##TileSetTileSize" ), &tileSize, 0.0f, 0.0f, "%.3f" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.setTileSize( tileSize ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        drawIssues( nullopt, nullopt );           // 타일셋 전체의 문제
    }

    void TileSetPanel::drawBrushList()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EditorTileSet", "Brushes" ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorTileSet", "AddTile" ) } ) )
            _model.addBrush( false ); // 모델이 "Add Tile Brush" 로 알린다(감사 E-16)
        EditorAutomationTags::record( "tileSet.addTile" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorTileSet", "AddRuleTile" ) } ) )
            _model.addBrush( true ); // 모델이 "Add Rule Tile Brush" 로 알린다
        EditorAutomationTags::record( "tileSet.addRuleTile" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _model.findSelectedBrush() == nullptr );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##brush" ) } ) )
                (void)_model.removeSelectedBrush(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationTags::record( "tileSet.removeBrush" );

        const vector<TileBrush>& listBrush = _model.getContent()._listBrush;
        if ( listBrush.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorTileSet", "NoBrushesHint" ) );
            return;
        }
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##TileSetBrushes", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( kListLines ) }, ImGuiChildFlags_Borders ) )
        {
            // 브러시는 타일 수만큼 늘어난다(수백) — 보이는 줄만 라벨 · 위반 검사를 한다.
            EditorVirtualList virtualList( static_cast<int32>( listBrush.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 brushIndex = virtualList.getBegin(); brushIndex < virtualList.getEnd(); ++brushIndex )
                {
                    const TileBrush&                        brush  = listBrush[static_cast<size_t>( brushIndex )];
                    const bool                              bIssue = _model.hasBrushIssue( brushIndex );
                    fixed_string<constant::buffer::kMax128> label;
                    formatstring( label, "%#  (%#)", brush._name.c_str(),
                                  brush.isRuleTile() ? SW_LOCKEY( "EditorTileSet", "TypeRule" ) : SW_LOCKEY( "EditorTileSet", "TypeTile" ) );
                    const ScopedEditorID idScope( brushIndex );
                    // 위반이 있는 브러시는 빨간 표시 하나다(색만이 아니라 아래 문장이 까닭을 말한다).
                    {
                        ScopedEditorStyle textColor;
                        if ( bIssue )
                            textColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) } );
                        if ( EditorWidgets::drawSelectable( { label.c_str(), _model.getSelectedBrush() == brushIndex } ) )
                            _model.selectBrush( brushIndex );
                    }
                    EditorAutomationTags::recordFormat( "tileSet.brush.%#", brushIndex );
                }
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
        EditorWidgets::drawTextField( "##TileSetBrushName", _nameBuffer, EditorWidth::fill() );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
        {
            if ( _model.renameSelectedBrush( _nameBuffer ) == false ) // 바꿨으면 모델이 "Rename Tile Brush" 로 알린다(감사 E-16)
                _nameBuffer = brush._name.c_str();                    // 거절한 이름은 칸에서도 되돌린다(까닭은 상태 줄)
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTileSet", "BrushNameTip" ) );
        bool bSolid = brush._bSolid == SW_TRUE;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "Solid" ), SW_LOCKEY( "EditorTileSet", "SolidTip" ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##TileSetSolid", &bSolid } ) )
            (void)_model.setSelectedSolid( bSolid ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        EditorAutomationTags::record( "tileSet.solid" );
        int32 navCost = static_cast<int32>( brush._navCost );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "NavCost" ), SW_LOCKEY( "EditorTileSet", "NavCostTip" ) );
        EditorWidgets::inputInt( SW_WIDGET_ID( "##TileSetNavCost" ), &navCost );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            (void)_model.setSelectedNavCost( navCost ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        if ( brush.isRuleTile() )
        {
            bool bOutsideSame = brush._bOutsideIsSame == SW_TRUE;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorTileSet", "OutsideSame" ), SW_LOCKEY( "EditorTileSet", "OutsideSameTip" ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##TileSetOutside", &bOutsideSame } ) )
                (void)_model.setSelectedOutsideSame( bOutsideSame ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
    }

    void TileSetPanel::drawRuleSection( const TileBrush& brush )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EditorTileSet", "Look" ) );
        // 기본 모습은 그냥 타일의 모습이고, 규칙 타일에서는 어느 규칙도 맞지 않을 때의 모습이다.
        if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorTileSet", "DefaultLook" ), _model.getSelectedRule().has_value() == false } ) )
            _model.selectRule( nullopt );
        EditorAutomationTags::record( "tileSet.defaultLook" );
        drawIssues( _model.getSelectedBrush(), nullopt ); // 기본 모습
        if ( brush.isRuleTile() )
        {
            for ( int32 ruleIndex = 0; ruleIndex < static_cast<int32>( brush._listRule.size() ); ++ruleIndex )
            {
                const TileBrush::Rule& rule = brush._listRule[static_cast<size_t>( ruleIndex )];
                {
                    const ScopedEditorID                   idScope( kTileRuleRowIDBase + ruleIndex );
                    fixed_string<constant::buffer::kMax64> label;
                    formatstring( label, "%#  %#", SW_LOCKEYFORMAT( "EditorTileSet", "RuleLabel", TextArgumentList().addInteger( "index", static_cast<int64>( ruleIndex + 1 ) ) ).c_str(),
                                  rule._visual._listFrameCell.empty() ? int32{ constant::invalid_index::kInt32 } : rule._visual._listFrameCell.front() );
                    if ( EditorWidgets::drawSelectable( { label.c_str(), _model.getSelectedRule() == ruleIndex } ) )
                        _model.selectRule( ruleIndex );
                    EditorAutomationTags::recordFormat( "tileSet.rule.%#", ruleIndex );
                }
                drawIssues( _model.getSelectedBrush(), ruleIndex );
            }
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorTileSet", "AddRule" ) } ) )
                (void)_model.addRule(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            EditorAutomationTags::record( "tileSet.addRule" );
            const bool bRuleSelected = _model.getSelectedRule().has_value();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bRuleSelected == false );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##rule" ) } ) )
                    (void)_model.removeSelectedRule(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
                EditorAutomationTags::record( "tileSet.removeRule" );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##ruleUp", ImGuiDir_Up ) ) )
                    (void)_model.moveSelectedRule( kMoveUp ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##ruleDown", ImGuiDir_Down ) ) )
                    (void)_model.moveSelectedRule( 1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTileSet", "RuleOrderTip" ) );
        }

        const TileVisual* pVisual = _model.findSelectedVisual();
        if ( pVisual == nullptr )
            return;
        const TileVisual& visual = *pVisual; // 위 규칙 편집 뒤에 찾았고 아래 편집(프레임 빼기 · fps · 이웃 돌리기)은 제자리라 참조가 산다
        drawVisualRow( visual );
        const optional<int32> selectedRule = _model.getSelectedRule();
        const bool            bRuleInRange = selectedRule.has_value() && 0 <= *selectedRule && *selectedRule < static_cast<int32>( brush._listRule.size() );
        if ( bRuleInRange == false )
            return;
        const int32 ruleIndex = *selectedRule;
        // 이웃 패턴 3 × 3 — 가운데는 이 규칙이 고르는 셀이다. 단추를 누르면 상관없음(.) → 같음(o) → 다름(x) 으로 돈다(파일의 패턴 글자 그대로).
        ImGui::TextUnformatted( SW_LOCKEY( "EditorTileSet", "Pattern" ) );
        EditorWidgets::drawHelpMarker( SW_LOCKEY( "EditorTileSet", "PatternTip" ) );
        const TileBrush::Rule& rule       = brush._listRule[static_cast<size_t>( ruleIndex )];
        const float32          buttonSide = ImGui::GetFontSize() * kPatternButtonEm;
        // 이웃 번호(`kNeighborOffset`)를 3 × 3 칸에 놓는다: 0 1 2 / 3 · 4 / 5 6 7.
        constexpr int32 kArrNeighborOfCell[9] = { 0, 1, 2, 3, -1, 4, 5, 6, 7 };
        for ( int32 cell = 0; cell < 9; ++cell )
        {
            if ( cell % 3 != 0 )
                ImGui::SameLine();
            const int32 neighbor = kArrNeighborOfCell[cell];
            if ( neighbor < 0 )
            {
                drawCellImage( visual._listFrameCell.empty() ? int32{ constant::invalid_index::kInt32 } : visual._listFrameCell.front(), buttonSide );
                continue;
            }
            const ScopedEditorID idScope( kTileNeighborIDBase + neighbor );
            const utf8           arrLabel[2] = { TileBrush::Rule::getPatternCharacter( rule._arrNeighbor[neighbor] ), 0 }; // 파일의 패턴 글자 그대로라 파일과 화면이 같은 말이다
            if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( arrLabel, EditorSize::measured( buttonSide, buttonSide ) ) ) )
                (void)_model.cycleNeighbor( neighbor ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            EditorAutomationTags::recordFormat( "tileSet.neighbor.%#", neighbor );
        }
    }

    void TileSetPanel::drawVisualRow( const TileVisual& visual )
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EditorTileSet", "Frames" ) );
        EditorWidgets::drawHelpMarker( SW_LOCKEY( "EditorTileSet", "FramesTip" ) );
        const float32 side = ImGui::GetFontSize() * kPreviewCellEm;
        for ( size_t frameIndex = 0; frameIndex < visual._listFrameCell.size(); ++frameIndex )
        {
            if ( frameIndex > 0 )
                EditorChrome::sameLineIfFits( side );
            drawCellImage( visual._listFrameCell[frameIndex], side );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( visual._listFrameCell.size() <= 1 );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorTileSet", "RemoveLastFrame" ) } ) )
                (void)_model.removeLastFrame(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationTags::record( "tileSet.removeLastFrame" );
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
        void*                 pTexture = _atlasThumbnail.findTexture( content._atlasPath.c_str() );
        const bool            bInside  = 0 <= cell && cell < content.getCellCount();
        if ( pTexture == nullptr || bInside == false )
        {
            // 그림이 없으면 셀 번호를 같은 크기 칸에 적는다 — 빈 칸만 남기지 않는다.
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label, "%#", cell );
            (void)EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( label.c_str(), EditorSize::measured( side, side ) ) );
            return;
        }
        // 런타임과 같은 셀 해석(`TileSetAsset::computeCellUVRect`)으로 자른다.
        const float4 uv = TileSetAsset::computeCellUVRect( content, cell );
        EditorWidgets::image( pTexture, EditorSize::measured( side, side ), uv );
    }

    void TileSetPanel::drawAtlasGrid()
    {
        const TileSetContent& content = _model.getContent();
        ImGui::SeparatorText( SW_LOCKEY( "EditorTileSet", "AtlasCells" ) );
        void* pTexture = _atlasThumbnail.findTexture( content._atlasPath.c_str() );
        if ( pTexture == nullptr )
        {
            EditorWidgets::drawEmptyHint( content._atlasPath.empty() ? SW_LOCKEY( "EditorTileSet", "NoAtlasHint" ) : SW_LOCKEY( "EditorTileSet", "LoadingAtlasHint" ) );
            return;
        }
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##TileSetAtlas", EditorSize::inherit(), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar ) )
        {
            // 셀은 정사각형으로 본다(타일 아틀라스) — 폭에 맞추고 높이는 행 수만큼이다. 넘치면 창이 스크롤한다.
            const float32 width    = ImGui::GetContentRegionAvail().x;
            const float32 cellSide = width / static_cast<float32>( MathUtil::max( content._columnCount, 1 ) );
            const float32 height   = cellSide * static_cast<float32>( MathUtil::max( content._rowCount, 1 ) );
            const ImVec2  imageMin = ImGui::GetCursorScreenPos();
            EditorWidgets::image( pTexture, EditorSize::measured( width, height ) );
            const bool bHovered = ImGui::IsItemHovered();
            EditorAutomationTags::recordRect( "tileSet.atlas", float2{ imageMin.x, imageMin.y }, float2{ imageMin.x + width, imageMin.y + height } );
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
            if ( bHovered && EditorInputGUI::getPointerState().wasPressed( MouseButton::Left ) )
            {
                const ImVec2 mouse   = ImGui::GetMousePos();
                const int32  column  = static_cast<int32>( ( mouse.x - imageMin.x ) / cellSide );
                const int32  row     = static_cast<int32>( ( mouse.y - imageMin.y ) / cellSide );
                const bool   bInGrid = 0 <= column && column < content._columnCount && 0 <= row && row < content._rowCount;
                const bool   bAppend = EditorInputGUI::getPointerState().hasModifier( ModifierKey::Shift );
                if ( bInGrid )
                    (void)_model.pickCell( row * content._columnCount + column, bAppend ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
            }
        }
    }

    void TileSetPanel::drawIssues( const optional<int32>& brushIndex, const optional<int32>& ruleIndex )
    {
        vector<string> listMessage;
        _model.collectIssueMessages( brushIndex, ruleIndex, listMessage );
        for ( const string& message : listMessage )
        {
            const ScopedEditorStyle textColor{
                { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
            };
            ImGui::TextWrapped( "%s", message.c_str() );
        }
    }
} // namespace sw::editor
