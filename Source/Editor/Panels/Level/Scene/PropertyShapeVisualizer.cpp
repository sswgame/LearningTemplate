/**
 * @file PropertyShapeVisualizer.cpp
 * @brief 선언형 모양 손잡이 도구(MVVM View)입니다 — 값(`PropertyShapeHandleViewModel::gather`)으로 손잡이를 그리고 마우스를 명령(잡기 · 끌기 · 놓기)으로 냅니다.
 * @details 모양 선은 Model 의 모으기(`PropertyShapeGatherer`), 적용 · 되돌리기는 Model `PropertyShapeHandleViewModel`.
 *          ezEngine 조작기 · 언리얼 `MakeEditWidget` · 유니티 Handles 처럼 컴포넌트는 손잡이 코드를 쓰지 않고 프로퍼티 메타만 적는다(강체 셰이프 크기도 이 도구다).
 */
#include "pch.h"

#include "Core/Math/MatrixMath.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Panels/Level/Scene/Model/PropertyShapeHandleViewModel.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct PropertyShapeVisualizerInternal
        {
            /** @brief 손잡이 사각형의 반 변(픽셀)입니다. 마우스가 올라오면 키운다. */
            static constexpr float32 kHandleHalfSize = 4.0f;
            /** @brief 강조한 손잡이가 키우는 픽셀입니다. */
            static constexpr float32 kHighlightGrow = 2.0f;
            /** @brief 손잡이를 집을 수 있는 마우스 거리(픽셀)입니다. */
            static constexpr float32 kPickRadius = 9.0f;
            /** @brief 시각화 토글의 툴바 순서입니다(물리 셰이프 110 곁). */
            static constexpr int32 kVisualizerOrder = 115;

            /**
             * @brief 시나리오가 손잡이를 누를 수 있도록 화면 사각형을 기록합니다(`propertyshape.handle.<프로퍼티>.<축><부호>`, 점 목록은 `propertyshape.handle.<프로퍼티>.<자리>`).
             * @details 시퀀스 원소의 필드면 프로퍼티 앞에 `<시퀀스>.<원소 자리>.` 가 붙는다(`propertyshape.handle._listShape.0._halfExtents.x+`).
             */
            static void recordHandle( const PropertyShapeHandle& handle, const ImVec2& screen )
            {
                if ( EditorAutomationTags::isEnabled() == false )
                    return;
                static const utf8* const                 arrAxisName[3] = { "x", "y", "z" };
                StringBuilder<constant::buffer::kMax256> keyBuilder;
                if ( handle._listProperty.empty() == false )
                {
                    keyBuilder.appendFormat( "propertyshape.handle.%#.%#.%#.%#%#", handle._listProperty.c_str(), handle._listIndex, handle._property.c_str(), arrAxisName[handle._axis],
                                             ( handle._sign > 0.0f ? "+" : "-" ) );
                }
                else if ( handle._type == PropertyShapeHandleType::Point )
                {
                    keyBuilder.appendFormat( "propertyshape.handle.%#.%#", handle._property.c_str(), handle._elementIndex );
                }
                else
                {
                    keyBuilder.appendFormat( "propertyshape.handle.%#.%#%#", handle._property.c_str(), arrAxisName[handle._axis], ( handle._sign > 0.0f ? "+" : "-" ) );
                }
                EditorAutomationTags::recordRect( keyBuilder.c_str(), float2{ screen.x - kHandleHalfSize, screen.y - kHandleHalfSize }, float2{ screen.x + kHandleHalfSize, screen.y + kHandleHalfSize } );
            }

            /** @brief 손잡이 오른쪽 아래에 값 글(이름 · 값 · 단위 · 범위)을 그립니다. 빈 글이면 그리지 않습니다. */
            static void drawValueLabel( ImDrawList& drawList, const string& text, const ImVec2& anchor )
            {
                if ( text.empty() )
                    return;
                const ImVec2 padding = ImGui::GetStyle().FramePadding;
                const ImVec2 size    = ImGui::CalcTextSize( text.c_str() );
                const ImVec2 min{ anchor.x + kPickRadius, anchor.y + kPickRadius };
                drawList.AddRectFilled( min, ImVec2{ min.x + size.x + padding.x * 2.0f, min.y + size.y + padding.y * 2.0f }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBg" ) ) );
                drawList.AddText( ImVec2{ min.x + padding.x, min.y + padding.y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) ), text.c_str() );
            }

            /** @brief 모으기 → 끄는 중의 명령 → 적용 → 손잡이 그리기 · 집기 → 잡기 적용. 끌기가 값을 바꾸면 다시 모아 이번 프레임의 손잡이를 새 자리에 그린다. */
            static void update( const EditorViewportVisualizerArgs& args )
            {
                PropertyShapeHandleSession& session = EditorSubsystem::getInEditorScope<SceneViewSubsystem>().getPropertyShapeSession();
                session._drawnHandleCount           = 0;
                session._listCommand.clear();

                PropertyShapeHandleDragTracker& tracker = session._tracker;
                PropertyShapeHandleViewModel::gather( session, tracker.isDragging() ? tracker.getObject() : GameObjectHandle{}, session._state );
                const bool bAvailable = session._state._listHandle.empty() == false && args._pViewProj != nullptr && args._pDrawList != nullptr;
                Ray        ray{};
                const bool bRay   = bAvailable && EditorViewportProjectionUtil::tryMakeMouseRay( args._pViewProj->inverse(), args._canvasPosition, args._canvasSize, ray );
                const bool bDrawn = tracker.step( bAvailable, ImGui::IsMouseDown( ImGuiMouseButton_Left ), bRay ? &ray : nullptr, session._listCommand );
                if ( session._listCommand.empty() == false )
                {
                    session._viewModel.apply( session._listCommand );
                    if ( bDrawn )
                        PropertyShapeHandleViewModel::gather( session, tracker.getObject(), session._state );
                }
                if ( bDrawn == false )
                {
                    args._pTools->getMouseCapture().release( &session );
                    return;
                }
                if ( tracker.isDragging() )
                    args._pTools->getMouseCapture().acquire( &session );

                const ImVec2               mouse           = ImGui::GetMousePos();
                const bool                 bMouseInside    = mouse.x >= args._canvasPosition._x && mouse.y >= args._canvasPosition._y && mouse.x <= args._canvasPosition._x + args._canvasSize._x &&
                                                             mouse.y <= args._canvasPosition._y + args._canvasSize._y && ImGui::IsWindowHovered();
                const PropertyShapeHandle& active          = tracker.getActive();
                const PropertyShapeHandle* pHovered        = nullptr;
                float32                    hoveredDistance = kPickRadius;
                const PropertyShapeHandle* pLabeled        = nullptr;
                ImVec2                     labelAnchor{};
                for ( const PropertyShapeHandle& handle : session._state._listHandle )
                {
                    ImVec2 screen;
                    if ( EditorViewportProjectionUtil::projectHandle( *args._pViewProj, handle._center, handle._direction, handle._position, args._canvasPosition, args._canvasSize, screen ) == false )
                        continue;
                    ++session._drawnHandleCount;
                    recordHandle( handle, screen );
                    const bool    bActive                = tracker.isDragging() && handle.isSameHandle( active );
                    const float32 dx                     = mouse.x - screen.x;
                    const float32 dy                     = mouse.y - screen.y;
                    const float32 distance               = MathUtil::sqrt( dx * dx + dy * dy );
                    const bool    bNearestHoverCandidate = tracker.isDragging() == false && bMouseInside && args._bGizmoDragging == false && distance <= hoveredDistance;
                    if ( bNearestHoverCandidate )
                    {
                        hoveredDistance = distance;
                        pHovered        = &handle;
                    }
                    const bool bHighlight = bActive || pHovered == &handle;
                    if ( bHighlight )
                    {
                        pLabeled    = &handle;
                        labelAnchor = screen;
                    }
                    const float32 half = kHandleHalfSize + ( bHighlight ? kHighlightGrow : 0.0f );
                    const ImVec2  min{ screen.x - half, screen.y - half };
                    const ImVec2  max{ screen.x + half, screen.y + half };
                    args._pDrawList->AddRectFilled( min, max, EditorColorUtil::toImU32( bHighlight ? SW_THEME_COLOR( "Viewport", "SelectionOutline" ) : SW_THEME_COLOR( "Base", "Text" ) ) );
                    args._pDrawList->AddRect( min, max, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "HandleOutline" ) ) );
                }
                if ( pLabeled != nullptr )
                    drawValueLabel( *args._pDrawList, PropertyShapeHandleViewModel::describeHandle( session._state._object, *pLabeled ), labelAnchor );

                if ( tracker.isDragging() )
                    return;
                if ( pHovered == nullptr )
                {
                    args._pTools->getMouseCapture().release( &session );
                    return;
                }
                args._pTools->getMouseCapture().acquire( &session ); // 손잡이 위에서는 클릭 선택 · 변환 기즈모가 물러난다
                if ( EditorInputGUI::getPointerState().wasPressed( MouseButton::Left ) == false )
                    return;
                session._listCommand.clear();
                tracker.press( session._state._object, *pHovered, session._listCommand );
                session._viewModel.apply( session._listCommand );
            }
        };
    } // namespace

    // 모양 선은 Model 의 모으기(`PropertyShapeGatherer`), 손잡이는 이 화면 도구 — 같은 토글이다.
    SW_EDITOR_VISUALIZER_TOOL( PropertyShapes, "property_shapes", PropertyShapeVisualizerInternal::kVisualizerOrder, SW_EDITOR_ICON_NAME( "Cube" ), SW_LOCKEYREF( "EdVisualizer", "PropertyShapesLabel" ),
                               SW_LOCKEYREF( "EdVisualizer", "PropertyShapesTip" ), true, &PropertyShapeVisualizerInternal::update, &PropertyShapeGatherer::gather );
} // namespace sw::editor
