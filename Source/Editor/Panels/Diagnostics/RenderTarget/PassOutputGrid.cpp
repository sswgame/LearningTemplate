#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/PassOutputGrid.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kPassComboColumns = 30.0f; ///< 패스 고르기 폭(글자 칸 수)
        constexpr float32 kMinTileColumns   = 28.0f; ///< 그림 한 장의 가장 좁은 폭(글자 칸 수). 창이 넓으면 칸이 는다

        struct PassOutputGridInternal
        {
            static void drawValues( const vector<PassOutputValue>& listValue )
            {
                for ( const PassOutputValue& value : listValue )
                {
                    const float4& v = value._value;
                    switch ( value._componentCount )
                    {
                        case 1:
                            ImGui::Text( "%s %.4f", value._name.c_str(), static_cast<float64>( v._x ) );
                            break;
                        case 2:
                            ImGui::Text( "%s (%.4f, %.4f)", value._name.c_str(), static_cast<float64>( v._x ), static_cast<float64>( v._y ) );
                            break;
                        case 3:
                            ImGui::Text( "%s (%.4f, %.4f, %.4f)", value._name.c_str(), static_cast<float64>( v._x ), static_cast<float64>( v._y ), static_cast<float64>( v._z ) );
                            break;
                        default:
                            ImGui::Text( "%s (%.4f, %.4f, %.4f, %.4f)", value._name.c_str(), static_cast<float64>( v._x ), static_cast<float64>( v._y ), static_cast<float64>( v._z ), static_cast<float64>( v._w ) );
                            break;
                    }
                }
            }

            static float2 computeMouseUV( const float2& imageMin, const float2& imageSize )
            {
                const float2 mouse = EditorInputGUI::getPointerState()._position;
                return float2{ ( mouse._x - imageMin._x ) / MathUtil::max( imageSize._x, 1.0f ), ( mouse._y - imageMin._y ) / MathUtil::max( imageSize._y, 1.0f ) };
            }

            static void drawCrosshair( const float2& imageMin, const float2& imageSize, const float2& uv )
            {
                const ImU32       color     = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) );
                ImDrawList* const pDrawList = ImGui::GetWindowDrawList();
                const float2      point{ imageMin._x + uv._x * imageSize._x, imageMin._y + uv._y * imageSize._y };
                pDrawList->AddLine( ImVec2{ point._x, imageMin._y }, ImVec2{ point._x, imageMin._y + imageSize._y }, color );
                pDrawList->AddLine( ImVec2{ imageMin._x, point._y }, ImVec2{ imageMin._x + imageSize._x, point._y }, color );
            }
        };
    } // namespace

    optional<string> PassOutputGrid::draw()
    {
        using Internal = PassOutputGridInternal;
        optional<string>        clickedTarget;
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##passOutputs", EditorSize::inherit(), ImGuiChildFlags_Borders );

        const float32 spacing     = ImGui::GetStyle().ItemSpacing.x;
        const float32 available   = ImGui::GetContentRegionAvail().x;
        const float32 minimum     = EditorWidth::columns( kMinTileColumns ).toImGui();
        const uint32  columnCount = MathUtil::max( static_cast<uint32>( ( available + spacing ) / ( minimum + spacing ) ), 1u );
        const float32 tileWidth   = ( available - spacing * static_cast<float32>( columnCount - 1u ) ) / static_cast<float32>( columnCount );
        _viewState._tileWidth     = static_cast<uint32>( MathUtil::max( tileWidth, 1.0f ) );
        _viewModel.gather( _viewState );

        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EditorRenderTarget", "PassLabel" ) );
        EditorChrome::setNextItemWidthColumns( kPassComboColumns );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##CapturedPass", _viewState._passName.c_str() ) )
        {
            for ( const string& passName : _viewState._listPass )
            {
                if ( EditorWidgets::drawSelectable( { passName.c_str(), passName == _viewState._passName } ) )
                    PassOutputViewModel::selectPass( passName );
                EditorAutomationTags::recordFormat( "renderTargets.pass.%#", passName );
            }
        }
        EditorAutomationTags::record( "renderTargets.pass" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "PassTip" ) );
        if ( _viewState._listTile.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "NoPassOutput" ) );
            return clickedTarget;
        }

        optional<float2> hoveredUV;
        for ( uint32 index = 0; index < static_cast<uint32>( _viewState._listTile.size() ); ++index )
        {
            const PassOutputTile& tile = _viewState._listTile[index];
            if ( index % columnCount != 0 )
                ImGui::SameLine();
            const ScopedEditorID     idScope( static_cast<int32>( index ) );
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
            ImGui::TextUnformatted( tile._label.c_str() );
            const ImVec2 cursor = ImGui::GetCursorScreenPos();
            const float2 imageMin{ cursor.x, cursor.y };
            const float2 imageSize{ static_cast<float32>( _viewState._tileWidth ), static_cast<float32>( _viewState._tileWidth ) / tile._aspect };
            if ( tile._pTextureID != nullptr )
                EditorWidgets::image( tile._pTextureID, EditorSize::measured( imageSize._x, imageSize._y ) );
            else
                EditorWidgets::dummy( EditorSize::measured( imageSize._x, imageSize._y ) );
            EditorAutomationTags::recordFormat( "renderTargets.tile.%#", tile._label );
            if ( _hoveredUV.has_value() )
                Internal::drawCrosshair( imageMin, imageSize, *_hoveredUV );
            if ( ImGui::IsItemHovered() )
                hoveredUV = Internal::computeMouseUV( imageMin, imageSize );
            if ( EditorInputGUI::wasItemClicked() )
                clickedTarget = tile._targetName;
        }
        _hoveredUV = hoveredUV;
        if ( _hoveredUV.has_value() && _viewModel.readValues( *_hoveredUV, _listValue ) )
        {
            if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
                Internal::drawValues( _listValue );
        }
        return clickedTarget;
    }

    void PassOutputPixelProbe::drawToggle( const utf8* pAutomationTag )
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##pixelProbe", _bEnabled != SW_FALSE, SW_EDITOR_ICON( "Locate" ), SW_LOCKEY( "EditorRenderTarget", "PixelProbeTip" ) } ) )
            _bEnabled = _bEnabled != SW_FALSE ? SW_FALSE : SW_TRUE;
        EditorAutomationTags::record( pAutomationTag );
    }

    void PassOutputPixelProbe::draw( const float2& imageMin, const float2& imageSize, bool bHovered, bool bMainView )
    {
        if ( _bEnabled == SW_FALSE )
            return;
        if ( bMainView )
            _viewModel.gatherValues();
        if ( bHovered == false )
            return;
        const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip();
        if ( tooltip.isOpen() == false )
            return;
        if ( bMainView == false )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EditorRenderTarget", "PixelProbeMainViewOnly" ) );
            return;
        }
        if ( _viewModel.readValues( PassOutputGridInternal::computeMouseUV( imageMin, imageSize ), _listValue ) )
            PassOutputGridInternal::drawValues( _listValue );
        else
            ImGui::TextUnformatted( SW_LOCKEY( "EditorRenderTarget", "ReadingTarget" ) );
    }
} // namespace sw::editor
