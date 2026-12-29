/**
 * @file AreaGraphPanel.cpp
 * @brief 지역 그래프 편집 창입니다. 방 그래프(`*.areas.xml`)의 방 사각형을 평면 지도에서 끌어 놓고 크기를 바꾸고, 방 사이 문 · 통로를 이어 조건을 적습니다.
 * @details 카탈로그 편집기의 표로는 방이 맞닿았는지, 문이 어느 방 사이인지 보이지 않는다. 메트로배니아 · 던전 · 저택 게임의 방 지도(LDtk 의 월드 보기, 언리얼 World Partition 미니맵)가 맡는 자리다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 행과 편집 명령은 `AreaGraphEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 그리기와 끌기 결과를 명령으로 넘기는 일만 한다.
 *          방은 놓을 때 한 번 명령을 불러 끌기 한 번이 되돌리기 한 단계다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorPlaneCanvas.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Land/Model/AreaGraphEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class AreaGraphPanel
     * @brief 파일 머리말 참고.
     */
    class AreaGraphPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize   = EditorTextExtent::ofText( 130.0f, 42.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns   = 28.0f;                                     ///< 방 목록 폭(글자 칸 수)
        static constexpr float32          kMapLines      = 16.0f;                                     ///< 지도 높이(줄 수)
        static constexpr float32          kMapPadRatio   = 0.15f;                                     ///< 지도 가장자리 여유(담는 범위의 긴 변 비)
        static constexpr float32          kMapMinExtent  = 20.0f;                                     ///< 방이 없거나 작아도 보이는 범위의 최소 폭(m)
        static constexpr float32          kTextColumns   = 32.0f;                                     ///< 이름 · 지역 · 조건 칸의 폭(글자 칸 수)
        static constexpr float32          kLinkThickness = 2.0f;                                      ///< 연결 선 굵기(픽셀)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "area_graph";

        AreaGraphPanel();

        const utf8* getPanelTitle() const override { return "Area Graph Editor"; }

        /** @brief 연 파일의 방 수입니다(감시 값 `Editor.AreaGraphAreaCount`). */
        uint32 getAreaCount() const { return static_cast<uint32>( _model.getAreaRows().size() ); }
        /** @brief 연 파일의 연결 수입니다(감시 값 `Editor.AreaGraphLinkCount`). */
        uint32 getLinkCount() const { return static_cast<uint32>( _model.getLinkRows().size() ); }
        /** @brief 고른 방의 왼쪽 변 X 입니다(감시 값 `Editor.AreaGraphAreaLeft`). 고른 방이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetAreaLeft( float32& outValue ) const;
        /** @brief 고른 방의 오른쪽 변 X 입니다(감시 값 `Editor.AreaGraphAreaRight`). 고른 방이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetAreaRight( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdAreaGraph", "NoFileHint" ); }

    private:
        /** @brief 고른 방입니다. 없으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const AreaGraphEditModel::Row* findSelectedArea() const;
        /** @brief 방 @p area 를 고릅니다. 잇는 중이면 고른 방과 잇고 고르기는 그대로 둡니다. */
        void pressArea( uint32 area );
        /** @brief 방 지도입니다. 가운데 손잡이는 방을 옮기고, 고른 방의 오른쪽 위 손잡이는 크기를 바꾼다. */
        void drawMap();
        /** @brief 고른 방의 이름 · 지역과 잇기 · 빼기 단추입니다. 편집 명령을 불렀으면 false 입니다(남은 화면을 그리지 않는다). */
        [[nodiscard]] bool drawAreaDetail();
        /** @brief 고른 방에 닿은 연결의 종류 · 조건 · 일방통행입니다. */
        void drawLinkDetail();

    private:
        AreaGraphEditModel       _model;
        EditorPlaneCanvas::State _mapState;     ///< 지도의 끄는 손잡이
        uint32                   _selectedArea; ///< 고른 방 번호. 방 수 이상이면 고른 방이 없다
        uint8                    _bLinking : 1; ///< 잇는 중 — 다음에 누른 방이 상대다
    };

    SW_EDITOR_PANEL( AreaGraphPanel, AreaGraphPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAreaGraphAreaCount, "Editor.AreaGraphAreaCount", "Areas of the file open in the Area Graph Editor window", AreaGraphPanel, &AreaGraphPanel::getAreaCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAreaGraphLinkCount, "Editor.AreaGraphLinkCount", "Links of the file open in the Area Graph Editor window", AreaGraphPanel, &AreaGraphPanel::getLinkCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAreaGraphAreaLeft, "Editor.AreaGraphAreaLeft", "Left edge X of the area selected in the Area Graph Editor window", AreaGraphPanel,
                                   &AreaGraphPanel::tryGetAreaLeft, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAreaGraphAreaRight, "Editor.AreaGraphAreaRight", "Right edge X of the area selected in the Area Graph Editor window", AreaGraphPanel,
                                   &AreaGraphPanel::tryGetAreaRight, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAreaGraphValidation, "Editor.AreaGraphValidation", "CatalogValidationState name of the last game-loader check of the Area Graph Editor window",
                                   AreaGraphPanel, &AreaGraphPanel::getValidationState, Simulation );

    AreaGraphPanel::AreaGraphPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "areaGraph", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _mapState{}
        , _selectedArea{ 0 }
        , _bLinking{ SW_FALSE }
    {
    }

    bool AreaGraphPanel::tryGetAreaLeft( float32& outValue ) const
    {
        const AreaGraphEditModel::Row* pArea = findSelectedArea();
        if ( pArea == nullptr )
            return false;
        outValue = pArea->_min._x;
        return true;
    }

    bool AreaGraphPanel::tryGetAreaRight( float32& outValue ) const
    {
        const AreaGraphEditModel::Row* pArea = findSelectedArea();
        if ( pArea == nullptr )
            return false;
        outValue = pArea->_max._x;
        return true;
    }

    void AreaGraphPanel::onDomainDocumentLoaded()
    {
        _selectedArea = 0;
        _bLinking     = SW_FALSE;
    }

    const AreaGraphEditModel::Row* AreaGraphPanel::findSelectedArea() const
    {
        return _selectedArea < _model.getAreaRows().size() ? &_model.getAreaRows()[_selectedArea] : nullptr;
    }

    void AreaGraphPanel::pressArea( uint32 area )
    {
        if ( _bLinking == SW_FALSE )
        {
            _selectedArea = area; // 보기만 바꾼다 — 기록하지 않는다
            return;
        }
        _bLinking = SW_FALSE;
        if ( area != _selectedArea ) // 자기 방을 누르면 잇기를 그만둔다
            reportEdit( _model.addLink( _selectedArea, area ) );
    }

    void AreaGraphPanel::drawCatalogList()
    {
        const vector<AreaGraphEditModel::Row>& listArea = _model.getAreaRows();
        optional<uint32>                       pressed;
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##areaList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            for ( uint32 area = 0; area < static_cast<uint32>( listArea.size() ); ++area )
            {
                const ScopedEditorID idScope( static_cast<int32>( area ) );
                if ( EditorWidgets::drawSelectable( { listArea[area]._id.c_str(), area == _selectedArea } ) )
                    pressed = area;
                EditorAutomationTags::recordFormat( "areaGraph.item.%#", listArea[area]._id ); // 시나리오가 방을 고른다(editor/area_graph_edit)
            }
        }
        if ( pressed.has_value() )
            pressArea( *pressed );
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( hasFile() == false || _model.isRuntimeLoaded() == false );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdAreaGraph", "AddArea" ) } ) )
        {
            const optional<uint32> added = _model.addArea( _selectedArea );
            reportEdit( added.has_value() );
            _selectedArea = added.value_or( _selectedArea );
            _bLinking     = SW_FALSE;
        }
        EditorAutomationTags::record( "areaGraph.addArea" );
    }

    void AreaGraphPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        // 편집 명령은 행을 다시 지어 주소를 바꾼다 — 구역마다 방을 번호로 다시 찾고, 명령을 부른 구역은 그 뒤에 행을 읽지 않는다.
        drawMap();
        if ( findSelectedArea() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdAreaGraph", "PickAreaHint" ) );
            return;
        }
        if ( drawAreaDetail() )
            drawLinkDetail();
    }

    void AreaGraphPanel::drawMap()
    {
        const vector<AreaGraphEditModel::Row>& listArea = _model.getAreaRows();
        // 지도는 방 좌표 그대로(x 가 가로, y 가 세로)이고 모든 방을 담는다.
        float2 viewMin{};
        float2 viewMax{ kMapMinExtent, kMapMinExtent };
        if ( listArea.empty() == false )
        {
            viewMin = listArea.front()._min;
            viewMax = listArea.front()._max;
        }
        for ( const AreaGraphEditModel::Row& area : listArea )
        {
            viewMin = float2{ MathUtil::min( viewMin._x, area._min._x ), MathUtil::min( viewMin._y, area._min._y ) };
            viewMax = float2{ MathUtil::max( viewMax._x, area._max._x ), MathUtil::max( viewMax._y, area._max._y ) };
        }
        const float32 pad = MathUtil::max( MathUtil::max( viewMax._x - viewMin._x, viewMax._y - viewMin._y ), kMapMinExtent ) * kMapPadRatio;
        viewMin           = float2{ viewMin._x - pad, viewMin._y - pad };
        viewMax           = float2{ viewMax._x + pad, viewMax._y + pad };

        optional<uint32> pressed;
        optional<uint32> moved;
        float2           movedCorner{};
        optional<float2> resizedCorner;
        {
            EditorPlaneCanvas canvas( "##areaMap", EditorHeight::lines( kMapLines ), viewMin, viewMax, _mapState );
            canvas.drawGrid( "areaGraph.map" );
            vector<float2> listCenter; // 끄는 방은 놓일 자리의 가운데다 — 연결 선이 따라간다
            listCenter.reserve( listArea.size() );
            for ( uint32 area = 0; area < static_cast<uint32>( listArea.size() ); ++area )
            {
                const AreaGraphEditModel::Row&        row       = listArea[area];
                const bool                            bSelected = area == _selectedArea;
                const float2                          center    = row.getCenter();
                const EditorPlaneCanvas::HandleResult handle    = canvas.drawHandle( static_cast<int32>( area ), center, bSelected );
                EditorAutomationTags::recordFormat( "areaGraph.area.%#", row._id ); // 시나리오가 방을 끈다(editor/area_graph_edit)
                EditorWidgets::drawTooltip( row._id.c_str() );
                if ( handle._bPressed )
                    pressed = area;
                const float2 shift  = handle._position - center;
                float2       corner = row._max + shift;
                if ( bSelected )
                {
                    const EditorPlaneCanvas::HandleResult cornerHandle = canvas.drawHandle( static_cast<int32>( listArea.size() ), corner, true );
                    EditorAutomationTags::record( "areaGraph.corner" );
                    corner = cornerHandle._position;
                    if ( cornerHandle._bReleased )
                        resizedCorner = corner;
                }
                canvas.drawRectangle( row._min + shift, corner, ImGui::GetColorU32( bSelected ? ImGuiCol_CheckMark : ImGuiCol_Text ) );
                const float2 labelAt = canvas.toScreen( float2{ row._min._x + shift._x, corner._y } );
                ImGui::GetWindowDrawList()->AddText( ImVec2( labelAt._x + ImGui::GetStyle().FramePadding.x, labelAt._y + ImGui::GetStyle().FramePadding.y ), ImGui::GetColorU32( ImGuiCol_Text ), row._id.c_str() );
                if ( handle._bReleased )
                {
                    moved       = area;
                    movedCorner = row._min + shift;
                }
                listCenter.push_back( handle._position );
            }
            for ( const AreaGraphEditModel::LinkRow& link : _model.getLinkRows() )
            {
                // 잠긴 연결(조건이 있다)은 강조색, 늘 열린 연결은 흐린 색
                const uint32 color = ImGui::GetColorU32( link._requires.empty() ? ImGuiCol_TextDisabled : ImGuiCol_PlotHistogram );
                canvas.drawLine( listCenter[link._from], listCenter[link._to], color, kLinkThickness );
            }
        }
        if ( moved.has_value() )
            reportEdit( _model.moveArea( *moved, movedCorner ) );
        else if ( resizedCorner.has_value() )
            reportEdit( _model.resizeArea( _selectedArea, *resizedCorner ) );
        else if ( pressed.has_value() )
            pressArea( *pressed );
    }

    bool AreaGraphPanel::drawAreaDetail()
    {
        const AreaGraphEditModel::Row& area = _model.getAreaRows()[_selectedArea];
        ImGui::Text( "%s  (%.2f, %.2f)  %.2f x %.2f", area._id.c_str(), static_cast<float64>( area._min._x ), static_cast<float64>( area._min._y ),
                     static_cast<float64>( area._max._x - area._min._x ), static_cast<float64>( area._max._y - area._min._y ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdAreaGraph", "LinkTo" ) } ) )
            _bLinking = SW_TRUE;
        EditorAutomationTags::record( "areaGraph.linkTo" );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
        EditorAutomationTags::record( "areaGraph.removeArea" );
        if ( bRemove )
        {
            const bool bRemoved = _model.removeArea( _selectedArea );
            reportEdit( bRemoved );
            if ( bRemoved )
                onDomainDocumentLoaded(); // 번호가 밀렸다 — 첫 방을 고른다
            return false;
        }
        if ( _bLinking == SW_TRUE )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdAreaGraph", "LinkToHint" ) );

        // 이름표는 데이터의 속성 이름이라 번역하지 않는다. Enter 로 확정한다.
        string name = area._name;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &AreaDef::_name ).c_str() );
        EditorChrome::setNextItemWidthColumns( kTextColumns );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##areaName" ), name, ImGuiInputTextFlags_EnterReturnsTrue ) && name != area._name )
        {
            reportEdit( _model.setAreaName( _selectedArea, name ) );
            return false;
        }
        string region = area._region;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &AreaDef::_region ).c_str() );
        EditorChrome::setNextItemWidthColumns( kTextColumns );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##areaRegion" ), region, ImGuiInputTextFlags_EnterReturnsTrue ) && region != area._region )
        {
            reportEdit( _model.setAreaRegion( _selectedArea, region ) );
            return false;
        }
        return true;
    }

    void AreaGraphPanel::drawLinkDetail()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdAreaGraph", "Links" ) );
        const vector<AreaGraphEditModel::Row>&     listArea = _model.getAreaRows();
        const vector<AreaGraphEditModel::LinkRow>& listLink = _model.getLinkRows();
        bool                                       bAny     = false;
        for ( uint32 index = 0; index < static_cast<uint32>( listLink.size() ); ++index )
        {
            const AreaGraphEditModel::LinkRow& link = listLink[index];
            if ( link._from != _selectedArea && link._to != _selectedArea )
                continue;
            bAny = true;
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            ImGui::Text( "%s %s %s", listArea[link._from]._id.c_str(), link._bOneWay ? "->" : "<->", listArea[link._to]._id.c_str() );
            const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
            EditorAutomationTags::recordFormat( "areaGraph.removeLink.%#", index );
            if ( bRemove )
            {
                reportEdit( _model.removeLink( index ) );
                return;
            }
            if ( _model.isTouching( link ) == false )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdAreaGraph", "NotTouchingHint" ) );

            string type = link._type;
            EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &AreaLinkParams::_type ).c_str() );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            if ( EditorWidgets::inputText( SW_WIDGET_ID( "##linkType" ), type, ImGuiInputTextFlags_EnterReturnsTrue ) && type != link._type )
            {
                reportEdit( _model.setLinkType( index, type ) );
                return;
            }
            string condition = link._requires;
            EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &AreaLinkParams::_requires ).c_str() );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            if ( EditorWidgets::inputText( SW_WIDGET_ID( "##linkRequires" ), condition, ImGuiInputTextFlags_EnterReturnsTrue ) && condition != link._requires )
            {
                reportEdit( _model.setLinkCondition( index, condition ) );
                return;
            }
            bool bOneWay = link._bOneWay;
            EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &AreaLinkParams::_bOneWay ).c_str() );
            const bool bToggled = EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##linkOneWay", &bOneWay } );
            EditorAutomationTags::recordFormat( "areaGraph.oneWay.%#", index );
            if ( bToggled )
            {
                reportEdit( _model.setLinkOneWay( index, bOneWay ) );
                return;
            }
        }
        if ( bAny == false )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdAreaGraph", "NoLinkHint" ) );
    }
} // namespace sw::editor
