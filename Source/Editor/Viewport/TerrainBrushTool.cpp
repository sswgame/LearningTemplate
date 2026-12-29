/**
 * @file TerrainBrushTool.cpp
 * @brief 지형 칠하기 도구 모드("Terrain" 시각화 토글)입니다. 브러시 원을 그리고, 왼쪽 단추 드래그로 높이 · 레이어 가중치 · 구멍을 고치고, 드래그 하나를 되돌리기 하나로 남깁니다.
 *        설정 창의 해상도 줄(`terrain.resize`)은 지형을 다시 표본화하고 전후 전체를 되돌리기 하나(`Resize Terrain`)로 남깁니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/EditorProjectedLineRenderer.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrush.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /**
         * @struct TerrainBrushTool
         * @brief 지형 칠하기 도구 View 입니다 — 브러시 원 · 설정 창을 그리고 마우스를 명령으로 냅니다. 레이 맞추기 · 붓질 · 되돌리기 · 저장은 `TerrainBrushViewModel`(Model), 계산은 `TerrainBrush`.
         * @details 마우스 레이가 지형에 닿는 동안 씬 뷰 마우스를 가져가(`EditorViewportMouseCapture`) 클릭 선택 · 기즈모가 물러난다. 드래그 하나가 되돌리기 하나로 남는다(언리얼 Landscape Mode 의 Sculpt/Paint).
         *          플레이 중에는 편집하지 않는다.
         */
        struct TerrainBrushTool
        {
        };

        struct TerrainBrushToolInternal
        {
            static constexpr float32 kResolutionComboColumns = 16.0f;
            static constexpr float32 kWindowOffsetX          = 12.0f;
            static constexpr float32 kWindowOffsetY          = 48.0f;
            static constexpr float32 kMaxBrushRadius         = 64.0f;
            static constexpr float32 kMinBrushStrength       = 0.05f;
            static constexpr float32 kMaxBrushStrength       = 60.0f;

            /** @brief 마우스를 가져가는 소유자 표시입니다(주소만 비교한다 — `EditorViewportMouseCapture`). */
            static constexpr utf8 kClaimOwner = 0;
            /** @brief 안쪽 원(감쇠 시작)의 알파입니다. */
            static constexpr float32 kInnerCircleAlpha = 0.5f;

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
            static void drawResizeControls( TerrainBrushViewModel& viewModel, const TerrainBrushViewModel::DrawState& state, vector<TerrainBrushViewModel::Command>& outListCommand )
            {
                const uint32 current = state._currentResolution;
                {
                    const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( current == 0 || state._bStroking );
                    const string             preview       = state._resizeResolution > 0 ? to_string( state._resizeResolution ) : string{ "-" };
                    EditorChrome::setNextItemWidthColumns( kResolutionComboColumns );
                    if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Resolution" ), "Resolution" ), preview.c_str() ) )
                    {
                        vector<uint32> listResolution;
                        viewModel.collectUsableResolutions( listResolution );
                        for ( const uint32 resolution : listResolution )
                        {
                            fixed_string<constant::buffer::kMax32> label;
                            formatstring( label, "%#%#", resolution, resolution == current ? " (current)" : "" );
                            if ( EditorWidgets::drawSelectable( { label.c_str(), resolution == state._resizeResolution } ) )
                                viewModel.setResizeResolution( resolution );
                        }
                    }
                    ImGui::SameLine();
                    {
                        const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( state._resizeResolution == current );
                        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Resize" ) } ) && current != 0 )
                            outListCommand.push_back( TerrainBrushViewModel::Command{ TerrainBrushCommandType::Resize, float3{}, state._resizeResolution } );
                    }
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainResample" ) );
            }

            /**
             * @brief 폴리지 고르기입니다 — 고른 폴리지 레이어의 밀도 지형 레이어를 브러시 레이어로 둔다. 칠하면 심기고 Erase Layer 로 지운다.
             * @details 밀도 레이어가 없는 폴리지는 고를 수 없고 까닭을 보인다(Inspector 의 Density Layer 로 정한다).
             */
            static void drawFoliageCombo( TerrainBrushParams& params )
            {
                vector<TerrainBrushViewModel::FoliageLayer> listFoliage;
                TerrainBrushViewModel::collectFoliageLayers( listFoliage );
                if ( listFoliage.empty() )
                    return;
                const utf8* pPreview = SW_LOCKEY( "EdWidget", "NoFoliageOnLayer" );
                for ( const TerrainBrushViewModel::FoliageLayer& foliage : listFoliage )
                {
                    if ( foliage._densityLayerIndex == params._layerIndex )
                        pPreview = foliage._label.c_str();
                }
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Foliage" ) );
                const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##Foliage", pPreview );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainFoliage" ) );
                if ( combo.isOpen() == false )
                    return;
                for ( const TerrainBrushViewModel::FoliageLayer& foliage : listFoliage )
                {
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( foliage._densityLayerIndex.has_value() == false );
                        if ( EditorWidgets::drawSelectable( { foliage._label.c_str(), foliage._densityLayerIndex == params._layerIndex } ) && foliage._densityLayerIndex.has_value() )
                            params._layerIndex = *foliage._densityLayerIndex;
                    }
                    if ( foliage._densityLayerIndex.has_value() == false )
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainFoliageNoDensity" ) );
                }
            }

            /** @brief 브러시 설정 창입니다(모드 · 반경 · 세기 · 감쇠 · 레이어 · 해상도 · 저장). 설정 값은 Model 의 것을 바로 고친다(`TerrainBrushViewModel::getParams`). */
            static void drawParamsWindow( const EditorViewportVisualizerArgs& args, const TerrainBrushViewModel::DrawState& state, vector<TerrainBrushViewModel::Command>& outListCommand )
            {
                TerrainBrushViewModel& viewModel = args._pTools->getTerrainBrush();
                TerrainBrushParams&    params    = viewModel.getParams();
                ImGui::SetNextWindowPos( ImVec2{ args._canvasPosition._x + kWindowOffsetX, args._canvasPosition._y + kWindowOffsetY }, ImGuiCond_FirstUseEver );
                if ( ImGui::Begin( "Terrain Brush###TerrainBrushTool", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Mode" ) );
                    EditorWidgets::comboEnum( SW_WIDGET_ID( "##Mode" ), params._mode );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Radius" ) );
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Radius" ), &params._radius, 0.5f, kMaxBrushRadius, "%.1f m" );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Strength" ) );
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Strength" ), &params._strength, kMinBrushStrength, kMaxBrushStrength, "%.2f /s", ImGuiSliderFlags_Logarithmic );
                    EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Falloff" ) );
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Falloff" ), &params._falloff, 0.0f, 1.0f, "%.2f" );
                    if ( TerrainBrush::getTarget( params._mode ) == TerrainBrushTarget::LayerWeight )
                    {
                        drawFoliageCombo( params );
                        int32 layer = static_cast<int32>( params._layerIndex );
                        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Layer" ) );
                        if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##Layer" ), &layer, 0, static_cast<int32>( SurfaceLayerWeights::kLayerCount ) - 1 ) )
                            params._layerIndex = static_cast<uint32>( layer );
                    }
                    drawResizeControls( viewModel, state, outListCommand );
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( state._bCanSave == false );
                        if ( EditorWidgets::drawButton( { EditorButtonType::Text, state._bUnsaved ? "Save Terrain *" : "Save Terrain" } ) )
                            outListCommand.push_back( TerrainBrushViewModel::Command{ TerrainBrushCommandType::Save, float3{}, 0 } );
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TerrainWriteAssets" ) );
                }
                ImGui::End();
            }

            [[nodiscard]] static bool tryGetToolActive( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                EditorViewportToolSubsystem* const pTools = EditorSubsystem::findInEditorScope<EditorViewportToolSubsystem>();
                if ( pTools == nullptr )
                    return false;
                outValue = EditorWidgets::isCurrentOrPreviousFrame( pTools->getTerrainBrush().getLastActiveFrame() ) ? 1.0 : 0.0;
                return true;
            }

            /** @brief 브러시 원 · 설정 창을 그리고 드래그를 처리합니다. 시각화 토글이 켜져 있으면 프레임마다 부릅니다. */
            /** @brief 모으기(Model) → 원 그리기 · 마우스 양보 → 붓질 명령 → 설정 창 → 적용(Model). */
            static void process( const EditorViewportVisualizerArgs& args )
            {
                TerrainBrushViewModel& viewModel = args._pTools->getTerrainBrush();
                viewModel.markActive( ImGui::GetFrameCount() );
                vector<TerrainBrushViewModel::Command> listCommand;
                TerrainBrushViewModel::DrawState       state{};
                const bool                             bUsable = args._pObjectManager != nullptr && args._pViewProj != nullptr && args._cameraDimension == ViewDimension::Scene3D;
                Ray                                    ray{};
                const bool                             bRay = bUsable && EditorViewportProjectionUtil::tryMakeMouseRay( args._pViewProj->inverse(), args._canvasPosition, args._canvasSize, ray );
                viewModel.gather( bRay ? &ray : nullptr, state );

                TerrainBrushViewModel::StrokeInput input{};
                input._bUsable   = bUsable;
                input._bStroking = state._bStroking;
                if ( bUsable == false )
                {
                    TerrainBrushViewModel::stepStroke( input, listCommand );
                    viewModel.apply( listCommand );
                    return;
                }

                if ( state._bHit )
                {
                    EditorProjectedLineRenderer renderer{ args._pDrawList, *args._pViewProj, args._canvasPosition, args._canvasSize };
                    const float4                color = SW_THEME_COLOR( "Base", "Highlight" ).toFloat4();
                    TerrainBrushToolInternal::drawCircle( renderer, state._listCircle, color );
                    TerrainBrushToolInternal::drawCircle( renderer, state._listInnerCircle, float4{ color._x, color._y, color._z, TerrainBrushToolInternal::kInnerCircleAlpha } );
                }

                // 지형 위에 있거나 칠하는 중이면 마우스를 가져간다 — 클릭 선택과 기즈모가 물러난다.
                const ImVec2 mouse        = ImGui::GetMousePos();
                const bool   bMouseInside = EditorViewportProjection::isInsideCanvas( float2{ mouse.x, mouse.y }, args._canvasPosition, args._canvasSize ) && ImGui::IsWindowHovered();
                const bool   bClaim       = state._bEditable && ( state._bStroking || ( bMouseInside && state._bHit && args._bGizmoDragging == false ) );
                if ( bClaim )
                    args._pTools->getMouseCapture().acquire( &TerrainBrushToolInternal::kClaimOwner );
                else
                    args._pTools->getMouseCapture().release( &TerrainBrushToolInternal::kClaimOwner );

                input._hit        = state._hit;
                input._bHit       = state._bHit;
                input._bStillDown = ImGui::IsMouseDown( ImGuiMouseButton_Left ) && state._bEditable && state._bStrokeTargetAlive;
                input._bPressed   = bClaim && EditorInputGUI::getPointerState().wasPressed( MouseButton::Left );
                TerrainBrushViewModel::stepStroke( input, listCommand );

                TerrainBrushToolInternal::drawParamsWindow( args, state, listCommand );
                viewModel.apply( listCommand );
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorTerrainBrushToolActive, "Editor.TerrainBrushToolActive", "1 when the terrain tool (scene view Terrain toggle) ran this or the last frame",
                         &TerrainBrushToolInternal::tryGetToolActive, Simulation );

    /** @brief 지형 칠하기 도구 모드("Terrain") 토글입니다. 켜면 `process` 가 브러시 원 · 설정 창을 그리고 드래그로 높이 · 레이어 가중치를 고칩니다. */
    SW_EDITOR_VISUALIZER_TOOL( TerrainBrush, "terrainbrush", 140, SW_EDITOR_ICON_NAME( "Heightfield" ), SW_LOCKEYREF( "EdVisualizer", "TerrainBrushLabel" ),
                               SW_LOCKEYREF( "EdVisualizer", "TerrainBrushTip" ), false,
                               &TerrainBrushToolInternal::process, nullptr );
} // namespace sw::editor
