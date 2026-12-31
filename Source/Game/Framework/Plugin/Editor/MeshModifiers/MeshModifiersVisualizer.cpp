/**
 * @file MeshModifiersVisualizer.cpp
 * @brief 메시 변형 모드(`MeshModifierHandleCommand::kModeID`)의 화면 도구 View 입니다 — 고른 모디파이어의 범위 · 기즈모 손잡이 · 격자 제어점 값을 그리고 마우스를 명령으로 냅니다.
 * @details 값 모으기 · 집기 판정 · 명령 순서 · 적용(끌기 하나가 되돌리기 하나)은 Model `MeshModifierHandle.h`(파일 머리말 참고). 변형 결과 선은 시각화 meshmodifiers.preview(툴바 "Modifiers")의 모으기(`MeshModifierPreviewGatherer`)가
 *          도형 값으로 내고 `EditorViewportVisualizer::drawAll` 이 그린다(실시간 GPU 미리보기는 2 단계 — 컴퓨트 셰이더).
 *          meshmodifiers.stage(툴바 "Stage")는 고른 모디파이어까지만 건 결과를 다른 색으로 겹쳐 그린다(변형 영향 미리보기).
 *          뷰포트는 시각화를 그린 뒤에 클릭 선택을 처리하므로 잡기 명령이 같은 프레임에 마우스를 가져가 첫 클릭도 새지 않는다(`EditorViewportMouseCapture` 헤더의 프레임 순서 계약).
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierHandle.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct MeshModifiersVisualizerInternal
        {
            static constexpr float32 kMinArrowPixels           = 4.0f; ///< 이보다 짧은 화살표는 그리지 않는다(화면 px)
            static constexpr float32 kMaxArrowHeadPixels       = 10.0f;
            static constexpr float32 kArrowHeadRatio           = 0.3f; ///< 화살촉 길이(화살표 길이 대비)
            static constexpr float32 kCrossHalfPixels          = 6.0f; ///< 십자 표시의 반 길이
            static constexpr float32 kCircleThickness          = 1.5f;
            static constexpr float32 kHighlightCircleThickness = 2.5f;
            static constexpr float32 kHighlightArrowThickness  = 3.0f;
            static constexpr float32 kHandleTipRatio           = 0.9f; ///< 손잡이 화살표에서 집는 점의 자리(끝 가까이)
            static constexpr float32 kSelectedPointRadius      = 6.0f;
            static constexpr float32 kSelectedRingRadius       = 8.0f;
            static constexpr float32 kSelectedRingThickness    = 1.5f;
            static constexpr float32 kHoveredPointRadius       = 5.0f;
            static constexpr float32 kPointRadius              = 3.5f;
            static constexpr float32 kCenterRingRadius         = 6.0f;
            static constexpr float32 kHelperAxisSwitchDot      = 0.9f;

            static constexpr float32 kMarkHalfSize = 4.0f;

            /** @brief 손잡이 축(0 X · 1 Y · 2 Z)의 색입니다. */
            static ImU32 getAxisColor( uint32 axis )
            {
                switch ( axis )
                {
                    case 0:
                        return EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisX" ) );
                    case 1:
                        return EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisY" ) );
                    default:
                        return EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisZ" ) );
                }
            }

            static void drawSegment( const EditorViewportVisualizerArgs& args, const float3& from, const float3& to, ImU32 color, float32 thickness )
            {
                (void)EditorViewportProjectionUtil::drawSegment( args._pDrawList, *args._pViewProj, from, to, args._canvasPosition, args._canvasSize, color, thickness ); // 카메라 뒤면 그릴 것이 없다
            }

            /** @brief 화살표(선 + 화면 공간 머리)를 그립니다. */
            static void drawArrow( const EditorViewportVisualizerArgs& args, const float3& from, const float3& to, ImU32 color, float32 thickness )
            {
                ImVec2 screenFrom;
                ImVec2 screenTo;
                if ( EditorViewportProjectionUtil::projectSegment( *args._pViewProj, from, to, args._canvasPosition, args._canvasSize, screenFrom, screenTo ) == false )
                    return;
                args._pDrawList->AddLine( screenFrom, screenTo, color, thickness );
                const float32 dx     = screenTo.x - screenFrom.x;
                const float32 dy     = screenTo.y - screenFrom.y;
                const float32 length = MathUtil::sqrt( dx * dx + dy * dy );
                if ( length < kMinArrowPixels )
                    return;
                const float32 unitX = dx / length;
                const float32 unitY = dy / length;
                const float32 head  = MathUtil::min( kMaxArrowHeadPixels, length * kArrowHeadRatio );
                const ImVec2  left{ screenTo.x - unitX * head - unitY * head * 0.5f, screenTo.y - unitY * head + unitX * head * 0.5f };
                const ImVec2  right{ screenTo.x - unitX * head + unitY * head * 0.5f, screenTo.y - unitY * head - unitX * head * 0.5f };
                args._pDrawList->AddTriangleFilled( screenTo, left, right, color );
            }

            /** @brief @p center 둘레 원을 @p axisU · @p axisV(단위, 서로 수직) 평면에 그립니다. */
            static void drawCircle( const EditorViewportVisualizerArgs& args, const float3& center, const float3& axisU, const float3& axisV, float32 radius, ImU32 color,
                                    float32 thickness )
            {
                float3 previous = center + axisU * radius;
                for ( uint32 segment = 1; segment <= MeshModifierHandle::kRingSegmentCount; ++segment )
                {
                    const float3 next = MeshModifierHandle::computeRingPoint( center, axisU, axisV, radius, segment );
                    drawSegment( args, previous, next, color, thickness );
                    previous = next;
                }
            }

            static void drawMarker( const EditorViewportVisualizerArgs& args, const float3& point, ImU32 color, float32 thickness )
            {
                ImVec2 screen;
                if ( EditorViewportProjectionUtil::projectPoint( *args._pViewProj, point, args._canvasPosition, args._canvasSize, screen ) == false )
                    return;
                args._pDrawList->AddLine( ImVec2{ screen.x - kCrossHalfPixels, screen.y }, ImVec2{ screen.x + kCrossHalfPixels, screen.y }, color, thickness );
                args._pDrawList->AddLine( ImVec2{ screen.x, screen.y - kCrossHalfPixels }, ImVec2{ screen.x, screen.y + kCrossHalfPixels }, color, thickness );
            }

            /** @brief 범위 도형을 그립니다. */
            static void drawRanges( const EditorViewportVisualizerArgs& args, const vector<MeshModifierHandleCommand::ViewState::RangeShape>& listRange )
            {
                const ImU32 color = EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierRange" ) );
                for ( const MeshModifierHandleCommand::ViewState::RangeShape& shape : listRange )
                {
                    switch ( shape._type )
                    {
                        case MeshModifierRangeShapeType::Segment:
                            drawSegment( args, shape._from, shape._to, color, shape._thickness );
                            break;
                        case MeshModifierRangeShapeType::Arrow:
                            drawArrow( args, shape._from, shape._to, color, shape._thickness );
                            break;
                        case MeshModifierRangeShapeType::Marker:
                            drawMarker( args, shape._from, color, shape._thickness );
                            break;
                    }
                }
            }

            /** @brief 손잡이를 그립니다(이동은 화살표, 회전은 고리). */
            static void drawHandle( const EditorViewportVisualizerArgs& args, const MeshModifierHandle& handle, bool bHighlight )
            {
                const ImU32 color = bHighlight ? EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierHover" ) ) : getAxisColor( handle._axis );
                if ( handle._type == MeshModifierHandleType::GizmoRotate )
                {
                    // 고리 평면의 두 방향을 법선에서 만든다
                    const float3 helper = MathUtil::abs( handle._direction._y ) < kHelperAxisSwitchDot ? float3{ 0.0f, 1.0f, 0.0f } : float3{ 1.0f, 0.0f, 0.0f };
                    const float3 axisU  = handle._direction.cross( helper ).normalized();
                    const float3 axisV  = handle._direction.cross( axisU ).normalized();
                    drawCircle( args, handle._origin, axisU, axisV, handle._radius, color, bHighlight ? kHighlightCircleThickness : kCircleThickness );
                    return;
                }
                drawArrow( args, handle._origin, handle._origin + handle._direction, color, bHighlight ? kHighlightArrowThickness : 2.0f );
            }

            /**
             * @brief 자동화가 켜졌으면 이동 화살표마다 화면 사각형 이름(`meshmodifiers.handle.move.<축>`)를 남깁니다 — 시나리오가 손잡이를 끌어 양보를 검증한다.
             * @details 화살표 끝 쪽(길이의 90 %)을 고른다. 가운데 쪽은 다른 축 회전 고리(반경 80 %)와 겹친다.
             */
            static void recordMarks( const EditorViewportVisualizerArgs& args, const vector<MeshModifierHandle>& listHandle )
            {
                if ( EditorAutomationTags::isEnabled() == false )
                    return;
                for ( const MeshModifierHandle& handle : listHandle )
                {
                    ImVec2 screen;
                    if ( handle._type != MeshModifierHandleType::GizmoMove )
                        continue;
                    if ( EditorViewportProjectionUtil::projectPoint( *args._pViewProj, handle._origin + handle._direction * kHandleTipRatio, args._canvasPosition, args._canvasSize, screen ) == false )
                        continue;
                    EditorAutomationTags::recordRectFormat( float2{ screen.x - kMarkHalfSize, screen.y - kMarkHalfSize }, float2{ screen.x + kMarkHalfSize, screen.y + kMarkHalfSize },
                                                            "meshmodifiers.handle.move.%#", handle._axis );
                }
            }

            /** @brief 격자 선과 제어점을 그립니다(고른 점 · 호버 점은 강조). */
            static void drawPoints( const EditorViewportVisualizerArgs& args, const MeshModifierHandleCommand::ViewState& state, int32 selectedPoint, const optional<int32> hoveredPoint )
            {
                const vector<float3>& listWorld = state._listPoint;
                const ImU32           lineColor = EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "LatticeLine" ) );
                for ( int32 indexZ = 0; indexZ < state._countZ; ++indexZ )
                {
                    for ( int32 indexY = 0; indexY < state._countY; ++indexY )
                    {
                        for ( int32 indexX = 0; indexX < state._countX; ++indexX )
                        {
                            const int32 index = indexX + state._countX * ( indexY + state._countY * indexZ );
                            if ( static_cast<size_t>( index ) >= listWorld.size() )
                                continue;
                            const float3& point = listWorld[static_cast<size_t>( index )];
                            if ( indexX + 1 < state._countX )
                                drawSegment( args, point, listWorld[static_cast<size_t>( index ) + 1], lineColor, 1.0f );
                            if ( indexY + 1 < state._countY )
                                drawSegment( args, point, listWorld[static_cast<size_t>( index ) + static_cast<size_t>( state._countX )], lineColor, 1.0f );
                            if ( indexZ + 1 < state._countZ )
                                drawSegment( args, point, listWorld[static_cast<size_t>( index ) + MathUtil::multiplySize( state._countX, state._countY )], lineColor, 1.0f );
                            ImVec2 screen;
                            if ( EditorViewportProjectionUtil::projectPoint( *args._pViewProj, point, args._canvasPosition, args._canvasSize, screen ) == false )
                                continue;
                            if ( index == selectedPoint )
                            {
                                args._pDrawList->AddCircleFilled( screen, kSelectedPointRadius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "LatticeSelected" ) ) );
                                args._pDrawList->AddCircle( screen, kSelectedRingRadius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierHover" ) ), 0, kSelectedRingThickness );
                            }
                            else
                            {
                                const bool bHovered = hoveredPoint == index;
                                args._pDrawList->AddCircleFilled( screen, bHovered ? kHoveredPointRadius : kPointRadius,
                                                                  bHovered ? EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierHover" ) ) : EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "LatticePoint" ) ) );
                            }
                        }
                    }
                }
            }

            /** @brief 모으기 → 끄는 중의 명령 → 적용 → 집기 · 누름 명령 → 적용 → 범위 · 손잡이 · 제어점 그리기(메시 변형 모드의 화면 도구). */
            static void process( const EditorViewportVisualizerArgs& args )
            {
                MeshModifierHandleCommand::ViewState state;
                MeshModifierHandleCommand::ViewState::gather( state );
                vector<MeshModifierHandleCommand> listCommand; // 잡기 · 끄는 중에만 찬다(빈 벡터는 할당하지 않는다)

                const ImVec2 mouse        = ImGui::GetMousePos();
                const bool   bMouseInside = mouse.x >= args._canvasPosition._x && mouse.y >= args._canvasPosition._y && mouse.x <= args._canvasPosition._x + args._canvasSize._x &&
                                            mouse.y <= args._canvasPosition._y + args._canvasSize._y && ImGui::IsWindowHovered();
                Ray          ray{};
                const bool   bHasRay   = state._bAvailable && EditorViewportProjectionUtil::tryMakeMouseRay( args._pViewProj->inverse(), args._canvasPosition, args._canvasSize, ray );
                const bool   bDragging = MeshModifierHandleCommand::step( state, ImGui::IsMouseDown( ImGuiMouseButton_Left ), bHasRay ? &ray : nullptr, listCommand );
                if ( listCommand.empty() == false )
                    MeshModifierHandleCommand::apply( listCommand );
                if ( state._bAvailable == false )
                    return;

                optional<int32> hoveredHandle;
                optional<int32> hoveredPoint;
                int32           selectedPoint = state._selectedPoint;
                const bool      bCanHover     = bDragging == false && bMouseInside && bHasRay && args._bGizmoDragging == false;
                if ( bCanHover )
                {
                    state.pick( ray, hoveredHandle, hoveredPoint );
                    if ( EditorInputGUI::getPointerState().wasPressed( MouseButton::Left ) )
                    {
                        listCommand.clear();
                        MeshModifierHandleCommand::press( state, hoveredHandle, hoveredPoint, ray, listCommand );
                        if ( listCommand.empty() == false )
                            MeshModifierHandleCommand::apply( listCommand );
                        if ( hoveredHandle.has_value() == false && hoveredPoint.has_value() )
                            selectedPoint = *hoveredPoint;
                    }
                }

                drawSegment( args, state._axisFrom, state._axisTo, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierAxis" ) ), 1.0f );
                drawRanges( args, state._listRange );
                if ( state._bPointSet )
                    drawPoints( args, state, selectedPoint, hoveredPoint );
                for ( size_t index = 0; index < state._listHandle.size(); ++index )
                {
                    const MeshModifierHandle& handle  = state._listHandle[index];
                    const bool                bActive = bDragging && state._active.isSameAs( handle );
                    drawHandle( args, handle, bActive || static_cast<int32>( index ) == hoveredHandle );
                }
                recordMarks( args, state._listHandle );
                ImVec2 centerScreen;
                if ( EditorViewportProjectionUtil::projectPoint( *args._pViewProj, state._centerWorld, args._canvasPosition, args._canvasSize, centerScreen ) )
                    args._pDrawList->AddCircle( centerScreen, kCenterRingRadius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierAxis" ) ), 0, 2.0f );
            }
        };
    } // namespace

    SW_EDITOR_TOOL_MODE( MeshModifierHandleCommand, "Mesh Modifiers", "Moves and turns the gizmo and the control points of the selected mesh modifier", 300, &MeshModifiersVisualizerInternal::process,
                         EditorCommandInfo( "Viewport", SW_EDITOR_ICON_NAME( "Fracture" ) ).inScope( EditorKeyScope::panel( editorpanel::kSceneView ) ).withKey( Key::Digit3, ModifierKey::Shift ) );
    SW_EDITOR_REGISTER( EditorVisualizerRegistration, MeshModifiers, { "meshmodifiers.preview", 910 }, SW_EDITOR_ICON_NAME( "Cube" ), true,
                        SW_LOCKEYREF( "EdPluginVisualizer", "MeshModifiersLabel" ), SW_LOCKEYREF( "EdPluginVisualizer", "MeshModifiersTip" ), &MeshModifierPreviewGatherer::gatherPreview );
    SW_EDITOR_REGISTER( EditorVisualizerRegistration, MeshModifiersStage, { "meshmodifiers.stage", 911 }, ::sw::editor::EditorIconName{}, false,
                        SW_LOCKEYREF( "EdPluginVisualizer", "MeshModifiersStageLabel" ), SW_LOCKEYREF( "EdPluginVisualizer", "MeshModifiersStageTip" ), &MeshModifierPreviewGatherer::gatherStage );
} // namespace sw::editor
