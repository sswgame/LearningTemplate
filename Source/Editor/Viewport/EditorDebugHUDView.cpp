#include "pch.h"

#include "Editor/Viewport/EditorDebugHUDView.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Viewport/Model/EditorDebugHUDViewModel.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorDebugHUDViewInternal
        {
            static constexpr float32 kBoxCornerRadius = 6.0f;
            static constexpr float32 kMinGraphMax     = 0.001f;

            /** @brief 상자 여백 · 열 간격 · 바깥 여백입니다. */
            static constexpr EditorPx kPadding{ 8.0f };
            static constexpr EditorPx kColumnGap{ 12.0f };
            static constexpr EditorPx kMargin{ 12.0f };
            /** @brief 그래프 높이입니다. */
            static constexpr EditorPx kGraphHeight{ 24.0f };
        };
    } // namespace

    float32 EditorDebugHUDView::draw( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float2& topRightInset, const EditorDebugHUDViewModel& model )
    {
        using SectionSlot  = EditorDebugHUDViewModel::SectionSlot;
        _drawnSectionCount = 0;
        if ( pDrawList == nullptr )
            return 0.0f;
        const vector<SectionSlot>& listSlot                    = model.getSlots();
        const uint32               skippedProfilerSectionCount = model.getSkippedProfilerSectionCount();

        // 크기를 먼저 측정한다 — 제목 줄 · 이름 열 · 값 열 · 그래프.
        const float32                          lineHeight = ImGui::GetTextLineHeight();
        const float32                          padding    = EditorDebugHUDViewInternal::kPadding.toScreen();
        fixed_string<constant::buffer::kMax64> viewLine;
        formatstring( viewLine, "%# x %#", Fmt( static_cast<float64>( canvasSize._x ), Format().precision( 0 ) ),
                      Fmt( static_cast<float64>( canvasSize._y ), Format().precision( 0 ) ) );
        float32 labelWidth = ImGui::CalcTextSize( "view" ).x;
        float32 valueWidth = ImGui::CalcTextSize( viewLine.c_str() ).x;
        float32 height     = lineHeight;
        for ( const SectionSlot& slot : listSlot )
        {
            const DebugHUDSectionWriter& writer = *slot._pWriter;
            if ( writer.getLineCount() == 0 && writer.hasGraph() == false )
                continue;
            ++_drawnSectionCount;
            valueWidth = MathUtil::max( valueWidth, ImGui::CalcTextSize( slot._pRegistration->_pTitle ).x - labelWidth );
            height += lineHeight;
            for ( uint32 index = 0; index < writer.getLineCount(); ++index )
            {
                labelWidth = MathUtil::max( labelWidth, ImGui::CalcTextSize( writer.getLineAt( index )._label.c_str() ).x );
                valueWidth = MathUtil::max( valueWidth, ImGui::CalcTextSize( writer.getLineAt( index )._value.c_str() ).x );
                height += lineHeight;
            }
            height += writer.hasGraph() ? EditorDebugHUDViewInternal::kGraphHeight.toScreen() : 0.0f;
        }
        if ( skippedProfilerSectionCount > 0 )
            height += lineHeight;
        const float32 width = padding * 2.0f + labelWidth + EditorDebugHUDViewInternal::kColumnGap.toScreen() + valueWidth;
        const float32 x0    = canvasPosition._x + canvasSize._x - topRightInset._x - width - EditorDebugHUDViewInternal::kMargin.toScreen();
        const float32 y0    = canvasPosition._y + topRightInset._y + EditorDebugHUDViewInternal::kMargin.toScreen();
        const float32 boxH  = height + padding * 2.0f;
        pDrawList->AddRectFilled( ImVec2{ x0, y0 }, ImVec2{ x0 + width, y0 + boxH }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBg" ) ), EditorDebugHUDViewInternal::kBoxCornerRadius );
        pDrawList->AddRect( ImVec2{ x0, y0 }, ImVec2{ x0 + width, y0 + boxH }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBorder" ) ), EditorDebugHUDViewInternal::kBoxCornerRadius );

        const float32 valueX = x0 + padding + labelWidth + EditorDebugHUDViewInternal::kColumnGap.toScreen();
        float32       y      = y0 + padding;
        pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), "view" );
        pDrawList->AddText( ImVec2{ valueX, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), viewLine.c_str() );
        y += lineHeight;
        for ( const SectionSlot& slot : listSlot )
        {
            const DebugHUDSectionWriter& writer = *slot._pWriter;
            if ( writer.getLineCount() == 0 && writer.hasGraph() == false )
                continue;
            pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Success" ) ), slot._pRegistration->_pTitle );
            y += lineHeight;
            for ( uint32 index = 0; index < writer.getLineCount(); ++index )
            {
                const DebugHUDLine& line = writer.getLineAt( index );
                pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Info" ) ), line._label.c_str() );
                pDrawList->AddText( ImVec2{ valueX, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ), line._value.c_str() );
                y += lineHeight;
            }
            if ( writer.hasGraph() )
            {
                // 막대 그래프 — 값이 끝(getGraphMax)을 넘으면 꽉 찬 막대다.
                const vector<float32>& listValue = writer.getGraph();
                const float32          graphH    = EditorDebugHUDViewInternal::kGraphHeight.toScreen();
                const float32          barWidth  = ( width - padding * 2.0f ) / static_cast<float32>( MathUtil::max( listValue.size(), size_t{ 1 } ) );
                const float32          maxValue  = MathUtil::max( writer.getGraphMax(), EditorDebugHUDViewInternal::kMinGraphMax );
                for ( size_t index = 0; index < listValue.size(); ++index )
                {
                    const float32 ratio = MathUtil::clamp( listValue[index] / maxValue, 0.0f, 1.0f );
                    const float32 bx    = x0 + padding + barWidth * static_cast<float32>( index );
                    pDrawList->AddRectFilled( ImVec2{ bx, y + graphH * ( 1.0f - ratio ) }, ImVec2{ bx + MathUtil::max( barWidth - 0.5f, 1.0f ), y + graphH },
                                              EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Success" ) ) );
                }
                y += graphH;
            }
        }
        if ( skippedProfilerSectionCount > 0 )
        {
            fixed_string<constant::buffer::kMax64> note;
            formatstring( note, "%# section(s) need the profiler", skippedProfilerSectionCount );
            pDrawList->AddText( ImVec2{ x0 + padding, y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) ), note.c_str() );
        }
        return topRightInset._y + boxH + EditorDebugHUDViewInternal::kMargin.toScreen();
    }
} // namespace sw::editor
