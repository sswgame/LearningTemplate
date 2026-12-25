#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPreviewViewportView.h"

#include "Editor/Common/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorPreviewViewportViewInternal
        {
            static constexpr float32 kAxisLengthLines   = 1.6f; ///< 축 길이(글자 줄 높이의 배)
            static constexpr float32 kAxisInsetRatio    = 1.5f; ///< 이미지 모서리에서 원점까지(축 길이의 배)
            static constexpr float32 kAxisLineThickness = 2.0f;
            static constexpr float32 kAxisLabelGap      = 2.0f; ///< 축 끝에서 글자까지(픽셀)
        };
    } // namespace

    void EditorPreviewViewportView::draw( EditorPreviewViewport& viewport, const float2& size, bool bInputActive )
    {
        const ImVec2 cursor     = ImGui::GetCursorScreenPos();
        void* const  pTextureID = viewport.beginImage( float2{ cursor.x, cursor.y }, size );
        if ( pTextureID == nullptr )
            return;
        ImGui::Image( reinterpret_cast<ImTextureID>( pTextureID ), ImVec2{ size._x, size._y } );
        if ( bInputActive && ImGui::IsItemHovered() )
            viewport.processPointerInput( EditorInputGUI::getPointerState() );
        viewport.submitView();
        viewport.requestScreenshotIfAsked();
    }

    void EditorPreviewViewportView::drawAxisIndicator( const EditorPreviewViewport& viewport )
    {
        using Internal              = EditorPreviewViewportViewInternal;
        const float2& imagePosition = viewport.getImagePosition();
        const float2& imageSize     = viewport.getImageSize();
        if ( imageSize._x <= 1.0f || imageSize._y <= 1.0f )
            return;
        // 월드 축 a 의 화면 방향은 ( a·r, -a·u ) 다.
        float3 forward{};
        float3 right{};
        float3 up{};
        viewport.computeViewBasis( forward, right, up );
        const float32 length = ImGui::GetTextLineHeight() * Internal::kAxisLengthLines;
        const float32 inset  = length * Internal::kAxisInsetRatio;
        const ImVec2  origin{ imagePosition._x + inset, imagePosition._y + imageSize._y - inset };
        struct Axis
        {
            float3      _direction;
            const utf8* _pLabel{};
            ImU32       _color{};
        };
        // 테마 색 매크로는 토큰 이름을 글자 그대로 받는다(빌드 때 토큰 표와 맞춘다) — 축마다 따로 적는다.
        const Axis arrAxis[] = {
            {float3{ 1.0f, 0.0f, 0.0f }, "X", EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisX" ) )},
            {float3{ 0.0f, 1.0f, 0.0f }, "Y", EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisY" ) )},
            {float3{ 0.0f, 0.0f, 1.0f }, "Z", EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisZ" ) )},
        };
        ImDrawList* pDrawList = ImGui::GetWindowDrawList();
        for ( const Axis& axis : arrAxis )
        {
            const float32 screenX = axis._direction._x * right._x + axis._direction._y * right._y + axis._direction._z * right._z;
            const float32 screenY = -( axis._direction._x * up._x + axis._direction._y * up._y + axis._direction._z * up._z );
            const ImVec2  tip{ origin.x + screenX * length, origin.y + screenY * length };
            const ImU32   color = axis._color;
            pDrawList->AddLine( origin, tip, color, Internal::kAxisLineThickness );
            pDrawList->AddText( ImVec2{ tip.x + Internal::kAxisLabelGap, tip.y - ImGui::GetTextLineHeight() * 0.5f }, color, axis._pLabel );
        }
    }
} // namespace sw::editor
