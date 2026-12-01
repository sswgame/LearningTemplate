#include "pch.h"

#include "Editor/Viewport/TerrainBrushTool.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Viewport/EditorProjectedLineRenderer.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportMouseCapture.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct TerrainBrushToolInternal
        {
            /** @brief 마우스를 가져가는 소유자 표시입니다(주소만 비교한다 — `EditorViewportMouseCapture`). */
            static constexpr utf8 kClaimOwner = 0;
            /** @brief 안쪽 원(감쇠 시작)의 알파입니다. */
            static constexpr float32 kInnerCircleAlpha = 0.5f;
            static constexpr uint32  kLayerCount       = SurfaceLayerWeights::kLayerCount; ///< 레이어 수의 정본(지형 `kMaxLayerCount` 도 이 값이다)

            /** @brief 원 꺾은선 점(Model 이 지형 높이를 따라 낸 것)을 잇습니다. */
            static void drawCircle( EditorProjectedLineRenderer& renderer, const vector<float3>& listPoint, const float4& color )
            {
                for ( size_t index = 1; index < listPoint.size(); ++index )
                {
                    renderer.drawLine( listPoint[index - 1], listPoint[index], color );
                }
            }

            /**
             * @brief 해상도 줄입니다. 대상 지형(없으면 비활성)의 해상도를 고르고 `Resize` 로 다시 표본화합니다.
             * @details 고를 수 있는 해상도는 Model 이 모은 것(청크 칸의 배수 + 1)뿐이다 — 나뉘지 않는 값을 쓸 수 없다.
             */
            static void drawResizeControls( const TerrainBrushViewState& state, vector<TerrainBrushCommand>& outListCommand )
            {
                const uint32 current = state._currentResolution;
                {
                    const EditorChromeScope disabledScope = EditorChrome::beginDisabled( current == 0 || state._bStroking );
                    const string            preview       = state._resizeResolution > 0 ? to_string( state._resizeResolution ) : string{ "-" };
                    EditorChrome::setNextItemWidthColumns( 16.0f );
                    if ( const EditorMenuScope combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Resolution" ), "Resolution" ), preview.c_str() ) )
                    {
                        vector<uint32> listResolution;
                        TerrainBrushViewModel::collectUsableResolutions( listResolution );
                        for ( const uint32 resolution : listResolution )
                        {
                            fixed_string<constant::buffer::kMax32> label;
                            formatstring( label.data(), label.capacity(), "%#%#", resolution, resolution == current ? " (current)" : "" );
                            if ( EditorWidgets::drawSelectable( { label.c_str(), resolution == state._resizeResolution } ) )
                                TerrainBrushViewModel::setResizeResolution( resolution );
                        }
                    }
                    ImGui::SameLine();
                    {
                        const EditorChromeScope disabledInnerScope = EditorChrome::beginDisabled( state._resizeResolution == current );
                        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Resize" ) } ) && current != 0 )
                            outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::Resize, float3{}, state._resizeResolution } );
                    }
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainResample" ) );
            }

            /**
             * @brief 폴리지 고르기입니다 — 고른 폴리지 레이어의 밀도 지형 레이어를 브러시 레이어로 둔다. 칠하면 심기고 Erase Layer 로 지운다.
             * @details 밀도 레이어가 없는 폴리지는 고를 수 없고 까닭을 보인다(Inspector 의 Density Layer 로 정한다).
             */
            static void drawFoliageCombo( TerrainBrushOptions& options )
            {
                vector<TerrainBrushFoliageLayer> listFoliage;
                TerrainBrushViewModel::collectFoliageLayers( listFoliage );
                if ( listFoliage.empty() )
                    return;
                const utf8* pPreview = SW_LOCKEY( "EdWidget", "NoFoliageOnLayer" );
                for ( const TerrainBrushFoliageLayer& foliage : listFoliage )
                {
                    if ( foliage._densityLayerIndex == options._layerIndex )
                        pPreview = foliage._label.c_str();
                }
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Foliage" ) );
                const EditorMenuScope combo = EditorWidgets::beginCombo( "##Foliage", pPreview );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainFoliage" ) );
                if ( combo.isOpen() == false )
                    return;
                for ( const TerrainBrushFoliageLayer& foliage : listFoliage )
                {
                    {
                        const EditorChromeScope disabledScope = EditorChrome::beginDisabled( foliage._densityLayerIndex.has_value() == false );
                        if ( EditorWidgets::drawSelectable( { foliage._label.c_str(), foliage._densityLayerIndex == options._layerIndex } ) && foliage._densityLayerIndex.has_value() )
                            options._layerIndex = *foliage._densityLayerIndex;
                    }
                    if ( foliage._densityLayerIndex.has_value() == false )
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainFoliageNoDensity" ) );
                }
            }

            /** @brief 브러시 설정 창입니다(모드 · 반경 · 세기 · 감쇠 · 레이어 · 해상도 · 저장). 설정 값은 Model 의 것을 바로 고친다(`TerrainBrushViewModel::getOptions`). */
            static void drawOptionsWindow( const EditorViewportVisualizerArgs& args, const TerrainBrushViewState& state, vector<TerrainBrushCommand>& outListCommand )
            {
                TerrainBrushOptions& options = TerrainBrushViewModel::getOptions();
                ImGui::SetNextWindowPos( ImVec2{ args._canvasPosition._x + 12.0f, args._canvasPosition._y + 48.0f }, ImGuiCond_FirstUseEver );
                if ( ImGui::Begin( "Terrain Brush###TerrainBrushTool", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    static constexpr auto kArrModeName = makeKeyedEnumTable<TerrainBrushMode, const utf8*>( {
                        {     TerrainBrushMode::Raise,       "Raise"},
                        {     TerrainBrushMode::Lower,       "Lower"},
                        {   TerrainBrushMode::Flatten,     "Flatten"},
                        {TerrainBrushMode::PaintLayer, "Paint Layer"},
                        {    TerrainBrushMode::Smooth,      "Smooth"},
                        {   TerrainBrushMode::CutHole,    "Cut Hole"},
                        {  TerrainBrushMode::FillHole,   "Fill Hole"},
                        {TerrainBrushMode::EraseLayer, "Erase Layer"},
                    } );
                    int32                 mode         = static_cast<int32>( options._mode );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Mode" ) );
                    if ( EditorWidgets::combo( SW_WIDGET_ID( "##Mode" ), &mode, kArrModeName.data(), static_cast<int32>( kArrModeName.size() ) ) )
                        options._mode = static_cast<TerrainBrushMode>( mode );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Radius" ) );
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Radius" ), &options._radius, 0.5f, 64.0f, "%.1f m" );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Strength" ) );
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Strength" ), &options._strength, 0.05f, 60.0f, "%.2f /s", ImGuiSliderFlags_Logarithmic );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Falloff" ) );
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Falloff" ), &options._falloff, 0.0f, 1.0f, "%.2f" );
                    if ( TerrainBrush::getTarget( options._mode ) == TerrainBrushTarget::LayerWeight )
                    {
                        drawFoliageCombo( options );
                        int32 layer = static_cast<int32>( options._layerIndex );
                        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Layer" ) );
                        if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##Layer" ), &layer, 0, static_cast<int32>( kLayerCount ) - 1 ) )
                            options._layerIndex = static_cast<uint32>( layer );
                    }
                    drawResizeControls( state, outListCommand );
                    {
                        const EditorChromeScope disabledScope = EditorChrome::beginDisabled( state._bCanSave == false );
                        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, state._bUnsaved ? "Save Terrain *" : "Save Terrain" } ) )
                            outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::Save, float3{}, 0 } );
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainWriteAssets" ) );
                }
                ImGui::End();
            }

            /** @brief 모으기(Model) → 원 그리기 · 마우스 양보 → 붓질 명령 → 설정 창 → 적용(Model). */
            static void process( const EditorViewportVisualizerArgs& args )
            {
                TerrainBrushViewModel::markActive( ImGui::GetFrameCount() );
                vector<TerrainBrushCommand> listCommand;
                TerrainBrushViewState       state{};
                const bool                  bUsable = args._pObjectManager != nullptr && args._pViewProj != nullptr && args._cameraDimension == ViewDimension::Scene3D;
                Ray                         ray{};
                const bool                  bRay = bUsable && EditorViewportProjectionUtil::makeMouseRay( args._pViewProj->invert(), args._canvasPosition, args._canvasSize, ray );
                TerrainBrushViewModel::gather( bRay ? &ray : nullptr, state );

                TerrainBrushStrokeInput input{};
                input._bUsable   = bUsable;
                input._bStroking = state._bStroking;
                if ( bUsable == false )
                {
                    TerrainBrushViewModel::stepStroke( input, listCommand );
                    TerrainBrushViewModel::apply( listCommand );
                    return;
                }

                if ( state._bHit )
                {
                    EditorProjectedLineRenderer renderer{ args._pDrawList, *args._pViewProj, args._canvasPosition, args._canvasSize };
                    const float4                color{ 1.0f, 0.85f, 0.2f, 1.0f };
                    drawCircle( renderer, state._listCircle, color );
                    drawCircle( renderer, state._listInnerCircle, float4{ color._x, color._y, color._z, kInnerCircleAlpha } );
                }

                // 지형 위에 있거나 칠하는 중이면 마우스를 가져간다 — 클릭 선택과 기즈모가 물러난다.
                const ImVec2 mouse        = ImGui::GetMousePos();
                const bool   bInsideX     = mouse.x >= args._canvasPosition._x && mouse.x <= args._canvasPosition._x + args._canvasSize._x;
                const bool   bInsideY     = mouse.y >= args._canvasPosition._y && mouse.y <= args._canvasPosition._y + args._canvasSize._y;
                const bool   bMouseInside = bInsideX && bInsideY && ImGui::IsWindowHovered();
                const bool   bClaim       = state._bEditable && ( state._bStroking || ( bMouseInside && state._bHit && args._bGizmoDragging == false ) );
                if ( bClaim )
                    EditorViewportMouseCapture::acquire( &kClaimOwner );
                else
                    EditorViewportMouseCapture::release( &kClaimOwner );

                input._hit        = state._hit;
                input._bHit       = state._bHit;
                input._bStillDown = ImGui::IsMouseDown( ImGuiMouseButton_Left ) && state._bEditable && state._bStrokeTargetAlive;
                input._bPressed   = bClaim && EditorInputGUI::readPointer().wasPressed( EditorMouseButton::Left );
                TerrainBrushViewModel::stepStroke( input, listCommand );

                drawOptionsWindow( args, state, listCommand );
                TerrainBrushViewModel::apply( listCommand );
            }

            [[nodiscard]] static bool readToolActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const optional<int32> activeFrame = TerrainBrushViewModel::getLastActiveFrame();
                outValue                          = activeFrame.has_value() && *activeFrame + 1 >= ImGui::GetFrameCount() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    void TerrainBrushTool::process( const EditorViewportVisualizerArgs& args )
    {
        TerrainBrushToolInternal::process( args );
    }

    SW_AUTOMATION_WATCH( editorTerrainBrushToolActive, "Editor.TerrainBrushToolActive", "1 when the terrain tool (scene view Terrain toggle) ran this or the last frame",
                         &TerrainBrushToolInternal::readToolActive, Simulation );

    /** @brief 지형 칠하기 도구 모드("Terrain") 토글입니다. 켜면 `process` 가 브러시 원 · 설정 창을 그리고 드래그로 높이 · 레이어 가중치를 고칩니다. */
    SW_EDITOR_VISUALIZER_TOOL( TerrainBrush, "terrainbrush", 140, SW_EDITOR_ICON_NAME( "Heightfield" ), SW_LOCKEYREF( "EdVisualizer", "TerrainBrushLabel" ),
                               SW_LOCKEYREF( "EdVisualizer", "TerrainBrushTip" ), false,
                               &TerrainBrushTool::process, nullptr );
} // namespace sw::editor
