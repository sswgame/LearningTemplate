#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Editor/RTSMapPanel.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw
{
    SW_LOCALIZATION_PROJECT( RealTimeStrategyKit, "editor/localization/plugins/real_time_strategy/real_time_strategy.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        struct RTSMapPanelInternal
        {
            static ImU32 findCellColor( uint8 cell )
            {
                switch ( static_cast<RTSMapCellKind>( cell ) )
                {
                    case RTSMapCellKind::Ground:
                    {
                        return ImGui::GetColorU32( ImGuiCol_FrameBg );
                    }
                    case RTSMapCellKind::Cliff:
                    {
                        return ImGui::GetColorU32( ImGuiCol_TextDisabled );
                    }
                    case RTSMapCellKind::Water:
                    {
                        return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ) );
                    }
                    case RTSMapCellKind::Resource:
                    {
                        return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ) );
                    }
                    case RTSMapCellKind::Player:
                    {
                        return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ) );
                    }
                }
                return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ) ); // 둘째부터의 플레이어
            }
        };
    } // namespace

    RTSMapPanel::RTSMapPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _viewModel{}
        , _viewState{}
    {
    }

    void RTSMapPanel::drawContent()
    {
        _viewModel.gather( _viewState );
        if ( _viewState._width <= 0 )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPluginRTSMap", "NoMapHint" ) );
            drawReload();
            return;
        }
        drawBrush();
        drawGrid();
    }

    void RTSMapPanel::drawReload()
    {
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPluginRTSMap", "Reload" ) } ) )
            _viewModel.reload();
    }

    void RTSMapPanel::drawBrush()
    {
        drawReload();
        const utf8* const arrToolName[] = { SW_LOCKEY( "EdPluginRTSMap", "ToolPlace" ), SW_LOCKEY( "EdPluginRTSMap", "ToolErase" ), SW_LOCKEY( "EdPluginRTSMap", "ToolStart" ) };
        uint32            toolIndex     = static_cast<uint32>( _viewState._tool );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginRTSMap", "Tool" ) );
        if ( EditorWidgets::comboIndex( "##RTSMapTool", arrToolName[toolIndex], static_cast<uint32>( RTSMapTool::Count ), [&arrToolName]( uint32 index )
        { return arrToolName[index]; }, toolIndex ) )
            _viewModel.setTool( static_cast<RTSMapTool>( toolIndex ) );

        uint32       unitIndex = _viewState._unitIndex;
        const uint32 unitCount = static_cast<uint32>( _viewState._listUnitID.size() );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginRTSMap", "Unit" ) );
        if ( unitCount != 0 && EditorWidgets::comboIndex( "##RTSMapUnit", _viewState._listUnitID[unitIndex].c_str(), unitCount, [this]( uint32 index )
        { return _viewState._listUnitID[index].c_str(); }, unitIndex ) )
            _viewModel.setUnitID( hashed_string( _viewState._listUnitID[unitIndex].c_str() ) );

        int32 owner = _viewState._owner;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginRTSMap", "Owner" ) );
        if ( EditorWidgets::inputInt( SW_WIDGET_ID( "##RTSMapOwner" ), &owner ) )
            _viewModel.setOwner( MathUtil::clamp( owner, 0, MathUtil::max( 0, static_cast<int32>( _viewState._listStart.size() ) - 1 ) ) );
    }

    void RTSMapPanel::drawGrid()
    {
        const ImVec2  area   = ImGui::GetContentRegionAvail();
        const float32 cell   = MathUtil::max( 1.0f, MathUtil::min( area.x / static_cast<float32>( _viewState._width ), area.y / static_cast<float32>( _viewState._height ) ) );
        const ImVec2  origin = ImGui::GetCursorScreenPos();
        const ImVec2  size{ cell * static_cast<float32>( _viewState._width ), cell * static_cast<float32>( _viewState._height ) };
        EditorWidgets::invisibleButton( "##RTSMapCanvas", EditorSize::measured( size ), ImGuiButtonFlags_MouseButtonLeft );
        const bool bPressed = EditorInputGUI::wasItemClicked();
        EditorAutomationTags::record( "rts.map.canvas" );

        ImDrawList* pDraw = ImGui::GetWindowDrawList();
        // 화면의 아래가 y 0 이다(월드 Z 가 위로 는다)
        const auto computeCorner = [this, origin, cell]( int32 x, int32 y )
        { return ImVec2{ origin.x + static_cast<float32>( x ) * cell, origin.y + static_cast<float32>( _viewState._height - 1 - y ) * cell }; };
        for ( int32 y = 0; y < _viewState._height; ++y )
        {
            for ( int32 x = 0; x < _viewState._width; ++x )
            {
                const ImVec2 corner = computeCorner( x, y );
                pDraw->AddRectFilled( corner, ImVec2{ corner.x + cell, corner.y + cell }, RTSMapPanelInternal::findCellColor( _viewState._listCell[MathUtil::multiplySize( y, _viewState._width ) + static_cast<size_t>( x )] ) );
            }
        }
        for ( const int2& start : _viewState._listStart )
        {
            const ImVec2 corner = computeCorner( start._x, start._y );
            pDraw->AddRect( corner, ImVec2{ corner.x + cell, corner.y + cell }, ImGui::GetColorU32( ImGuiCol_Text ) );
        }

        if ( bPressed )
        {
            const ImVec2 mouse = ImGui::GetMousePos();
            const int32  x     = static_cast<int32>( ( mouse.x - origin.x ) / cell );
            const int32  y     = _viewState._height - 1 - static_cast<int32>( ( mouse.y - origin.y ) / cell );
            _viewModel.paintCell( int2{ x, y } );
        }
    }

    SW_EDITOR_PANEL( RTSMapPanel, RTSMapPanel::kPanelID, EditorPanelCategory::Custom, Extension );
} // namespace sw::editor
