/**
 * @file EditorViewportVisualizer.cpp
 * @brief 등록된 시각화 가운데 켜진 것과 활성 모드의 도구를 그립니다(모으기는 `Viewport/Model/Visualizer/` 의 각 파일, 화면 도구는 `Viewport/` 의 그 도구 파일)
 */
#include "pch.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"

#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerToggles.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorViewportVisualizerInternal
        {
            /** @brief 아이콘 배지 지름(픽셀, 배율 1)입니다. */
            static constexpr EditorPx kBillboardDiameter{ 26.0f };
            static constexpr float32  kBillboardRimAlpha     = 0.9f;  ///< 배지 테두리 알파
            static constexpr float32  kBillboardRimThickness = 1.5f;  ///< 배지 테두리 굵기(픽셀)
            static constexpr float32  kBillboardGlyphScale   = 1.15f; ///< 글리프 크기 ÷ 배지 반지름

            /** @brief 색 역할을 이번 테마의 색으로 풉니다(값에는 테마가 없다). 역할 색에는 값의 알파를 곱한다. */
            static ImU32 resolveColor( EditorVisualizerColorRole role, EditorThemeColorKey themeKey, const float4& color )
            {
                if ( role == EditorVisualizerColorRole::Explicit )
                    return EditorColorUtil::toImU32( Color::fromFloat4( color ) );
                if ( role == EditorVisualizerColorRole::ThemeToken )
                    return withAlpha( EditorThemeUtil::findColor( themeKey ), color );
                if ( role == EditorVisualizerColorRole::Hover )
                    return withAlpha( EditorThemeUtil::getViewportHoverColor(), color );
                return withAlpha( EditorThemeUtil::findEnumColor( role ), color ); // 토큰 하나로 정해지는 역할(열거자의 `Color`)
            }

            static ImU32 withAlpha( const Color& theme, const float4& color )
            {
                float4 value = theme.toFloat4();
                value._w *= color._w;
                return EditorColorUtil::toImU32( Color::fromFloat4( value ) );
            }

            /**
             * @brief 바로 앞에 푼 선과 색 입력이 같으면 그 색을 다시 씁니다. 목록을 한 번 도는 동안만 듭니다(선의 주소를 쥔다).
             * @details 잇따른 선은 대개 한 시각화의 것이라 색이 같다. 선마다 풀면 수천 개짜리 와이어(변형 미리보기 · 내비메시)에서 테마 표 찾기가 긋기만큼 든다.
             */
            struct LineColorMemo
            {
                const EditorVisualizerLine* _pResolved{ nullptr };
                ImU32                       _color{ 0 };

                ImU32 resolve( const EditorVisualizerLine& line )
                {
                    const bool bSameRole = _pResolved != nullptr && _pResolved->_colorRole == line._colorRole && _pResolved->_themeKey.c_str() == line._themeKey.c_str();
                    if ( bSameRole && _pResolved->_color == line._color )
                        return _color;
                    _pResolved = &line;
                    _color     = resolveColor( line._colorRole, line._themeKey, line._color );
                    return _color;
                }
            };

            /** @brief 선분 하나를 근평면에서 잘라 긋습니다. 다 잘렸으면 false 입니다. */
            static bool drawLine( ImDrawList* pDrawList, const float4x4& viewProj, const float2& canvasPosition, const float2& canvasSize, const EditorVisualizerLine& line, LineColorMemo& inoutColor )
            {
                return EditorViewportProjectionUtil::drawSegment( pDrawList, viewProj, line._from, line._to, canvasPosition, canvasSize, inoutColor.resolve( line ), line._thickness );
            }

            /** @brief 그린 선 · 글자 하나를 그 통계 칸에 셉니다. */
            static void count( EditorVisualizerStats& stats, EditorVisualizerStatSlot slot, bool bText )
            {
                ++stats._arrDrawnCount[slot];
                if ( slot == EditorVisualizerStatSlot::DebugDraw )
                    ++( bText ? stats._debugDraw._textCount : stats._debugDraw._segmentCount );
            }

            /** @brief 모은 선분은 근평면에서 잘라, 글자는 점으로 투영해 그립니다. */
            static void drawShapes( const EditorViewportVisualizerArgs& args, const EditorVisualizerDrawList& drawList )
            {
                EditorVisualizerStats& stats = *args._pStats;
                stats._arrDrawnCount.fill( 0 );
                stats._debugDraw._segmentCount = 0;
                stats._debugDraw._textCount    = 0;
                if ( drawList._bDebugDrawGathered )
                    stats._debugDraw._frame = ImGui::GetFrameCount();

                LineColorMemo lineColor;
                for ( const EditorVisualizerLine& line : drawList._listLine )
                {
                    if ( drawLine( args._pDrawList, *args._pViewProj, args._canvasPosition, args._canvasSize, line, lineColor ) )
                        count( stats, line._statSlot, false );
                }
                for ( const EditorVisualizerDrawList::Text& text : drawList._listText )
                {
                    ImVec2 screen;
                    if ( EditorViewportProjectionUtil::projectPoint( *args._pViewProj, text._position, args._canvasPosition, args._canvasSize, screen ) == false )
                        continue;
                    // 글자 그림자를 먼저 깔아 밝은 배경에서도 읽히게 한다.
                    if ( text._bShadow )
                        args._pDrawList->AddText( ImVec2( screen.x + 1.0f, screen.y + 1.0f ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Shadow" ) ), text._text.c_str() );
                    args._pDrawList->AddText( screen, resolveColor( text._colorRole, text._themeKey, text._color ), text._text.c_str() );
                    count( stats, text._statSlot, true );
                }
            }

            /** @brief 한 글자짜리 UTF-8 글의 코드 포인트입니다. 두 글자 이상이면 0 입니다. */
            static uint32 decodeSingleGlyph( const utf8* pGlyph )
            {
                const uint32 codePoint = EditorComponentIconRow::decodeGlyph( pGlyph );
                if ( codePoint == 0 )
                    return 0;
                uint32 wholeCodePoint = 0;
                return StringUtil::tryDecodeSingleCodepoint( string_view( pGlyph ), wholeCodePoint ) ? codePoint : 0u;
            }

            /** @brief 아이콘 배지(원 + 글리프, 셀프테스트 이름 `viewport.billboard.<오브젝트 이름>`)를 긋고 그 화면 자리를 남깁니다. */
            static void drawBillboardList( const EditorViewportVisualizerArgs& args, const EditorVisualizerDrawList& drawList, vector<EditorVisualizerScreenBillboard>& outListScreenBillboard )
            {
                if ( drawList._listBillboard.empty() )
                    return;
                const float32 radius   = kBillboardDiameter.toScreen() * 0.5f;
                ImFont*       pFont    = ImGui::GetFont();
                const float32 fontSize = radius * kBillboardGlyphScale;
                for ( const EditorVisualizerDrawList::Billboard& badge : drawList._listBillboard )
                {
                    ImVec2 center{};
                    if ( EditorViewportProjectionUtil::projectPoint( *args._pViewProj, badge._position, args._canvasPosition, args._canvasSize, center ) == false )
                        continue;
                    outListScreenBillboard.push_back( EditorVisualizerScreenBillboard{
                        badge._objectID, badge._componentID, float2{ center.x, center.y },
                        radius, decodeSingleGlyph( badge._row._pGlyph )
                    } );
                    const Color& color = badge._row._color;
                    args._pDrawList->AddCircleFilled( center, radius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBg" ) ) );
                    args._pDrawList->AddCircle( center, radius, EditorColorUtil::toImU32( color.withAlpha( kBillboardRimAlpha ) ), 0, kBillboardRimThickness );
                    const ImVec2 glyphSize = pFont->CalcTextSizeA( fontSize, FLT_MAX, 0.0f, badge._row._pGlyph );
                    args._pDrawList->AddText( pFont, fontSize, ImVec2{ center.x - glyphSize.x * 0.5f, center.y - glyphSize.y * 0.5f }, EditorColorUtil::toImU32( color.withAlpha( 1.0f ) ),
                                              badge._row._pGlyph );
                    if ( EditorAutomationTags::isEnabled() )
                    {
                        // 상호작용 없는 항목으로 공간만 남긴다 — 캔버스의 누름(피킹)을 뺏지 않는다.
                        ImGui::ItemAdd( ImRect{
                                            ImVec2{center.x - radius, center.y - radius},
                                            ImVec2{center.x + radius, center.y + radius}
                        },
                                        0, nullptr, ImGuiItemFlags_NoNav );
                        EditorAutomationTags::recordFormat( "viewport.billboard.%#", badge._name.c_str() );
                    }
                }
            }
        };
    } // namespace

    uint32 EditorViewportVisualizer::drawLines( ImDrawList* pDrawList, const float4x4& viewProj, const float2& canvasPosition, const float2& canvasSize, const vector<EditorVisualizerLine>& listLine )
    {
        uint32                                          drawnCount = 0;
        EditorViewportVisualizerInternal::LineColorMemo lineColor;
        for ( const EditorVisualizerLine& line : listLine )
        {
            if ( EditorViewportVisualizerInternal::drawLine( pDrawList, viewProj, canvasPosition, canvasSize, line, lineColor ) )
                ++drawnCount;
        }
        return drawnCount;
    }

    uint32 EditorViewportVisualizer::getCount()
    {
        return NamedEntryRegistry<EditorVisualizerRegistration>::getCount();
    }

    const EditorVisualizerRegistration& EditorViewportVisualizer::getAt( uint32 index )
    {
        return NamedEntryRegistry<EditorVisualizerRegistration>::getAt( index );
    }

    void EditorViewportVisualizer::drawAll( const EditorViewportVisualizerArgs& args, const EditorVisualizerToggles& toggles, const EditorVisualizerDrawList& drawList,
                                            vector<EditorVisualizerScreenBillboard>& outListScreenBillboard )
    {
        outListScreenBillboard.clear();
        const bool bMissingDrawInputs = args._pDrawList == nullptr || args._pViewProj == nullptr;
        if ( bMissingDrawInputs )
            return;
        EditorViewportVisualizerInternal::drawShapes( args, drawList );
        EditorViewportVisualizerInternal::drawBillboardList( args, drawList, outListScreenBillboard );

        // 고른 것의 손잡이는 선택 모드의 것이다 — 붓을 쓰는 동안 같은 클릭을 나눠 받지 않는다.
        const uint32 handleCount = args._pTools->isModeActive( EditorGizmoViewModel::kModeID ) ? getCount() : 0;
        for ( uint32 index = 0; index < handleCount; ++index )
        {
            const EditorVisualizerRegistration& registration = getAt( index );
            if ( registration._pTool != nullptr && toggles.isOn( registration ) )
                registration._pTool( args );
        }
        const EditorToolModeRegistration* pMode = args._pTools->findActiveMode();
        if ( pMode != nullptr && pMode->_pTool != nullptr )
            pMode->_pTool( args );
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorVisualizerRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
