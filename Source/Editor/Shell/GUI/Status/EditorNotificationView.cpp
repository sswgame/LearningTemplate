#include "pch.h"

#include "Editor/Shell/GUI/Status/EditorNotificationView.h"

#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Status/Model/EditorStatusViewModel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kToastSlotLines       = 4.0f; ///< 토스트 하나가 쌓이는 세로 간격(글자 줄)
        constexpr float32 kToastBackgroundAlpha = 0.92f;
        constexpr float32 kToastRounding        = 6.0f;
        constexpr float32 kToastBorderSize      = 1.5f;
        constexpr float32 kToastProgressLines   = 0.25f;
        constexpr float32 kToastGap             = 8.0f;
    } // namespace

    void EditorNotificationView::draw( const vector<NotificationItem>& listNotification )
    {
        if ( listNotification.empty() )
            return;

        constexpr float32 kToastColumns   = 40.0f;
        constexpr float32 kToastMargin    = 12.0f;
        const float32     toastSlotHeight = EditorChrome::resolveTextExtent( EditorTextExtent::ofText( 0.0f, kToastSlotLines ) )._y; ///< 토스트 하나가 쌓이는 세로 간격(글자 줄 4 줄)

        // 메인 뷰포트는 ImGui 프레임 안에서 항상 있다 — 없으면 호출 시점이 틀린 것이라 임의 크기로 계속하지 않고 멈춘다
        float2     viewportPosition{};
        float2     viewportSize{};
        const bool bHasViewport = EditorChrome::tryGetMainViewportRect( viewportPosition, viewportSize );
        SW_ASSERT( bHasViewport );
        if ( bHasViewport == false )
            return;
        const float32 screenWidth  = viewportSize._x;
        const float32 screenHeight = viewportSize._y;
        float32       currentY     = viewportPosition._y + screenHeight - kToastMargin;
        string        revealPath; // 명령은 목록을 다 그린 뒤에 부른다 — 실패하면 알림을 쌓아 도는 목록이 다시 할당된다
        string        dismissKey;
        bool          bReloadShaders = false;

        for ( size_t notificationIndex = listNotification.size(); notificationIndex > 0; --notificationIndex )
        {
            const NotificationItem& item = listNotification[notificationIndex - 1];

            const float32 remainingTime = ( item._duration - item._elapsed ).toSecondsFloat32();
            float32       alpha         = 1.0f;
            if ( item._key.empty() && remainingTime < 0.5f )
                alpha = remainingTime / 0.5f;

            const Color bgColor   = SW_THEME_COLOR( "Base", "OverlayBg" ).withAlpha( kToastBackgroundAlpha * alpha );
            const Color typeColor = EditorThemeUtil::findEnumColor( item._type ).withAlpha( alpha );

            float32 positionX = viewportPosition._x + screenWidth - EditorChrome::resolveTextExtent( EditorTextExtent::ofText( kToastColumns, 0.0f ) )._x - kToastMargin;
            currentY -= toastSlotHeight;

            fixed_string<constant::buffer::kMax32> windowID;
            formatstring( windowID, "##Toast_%#", static_cast<uint64>( notificationIndex ) );

            editor::EditorChrome::OverlayDesc toastDesc{};
            toastDesc._pID            = windowID.c_str();
            toastDesc._anchorPosition = float2{ positionX, currentY };
            toastDesc._size           = EditorTextExtent::ofText( kToastColumns, 0.0f );
            toastDesc._rounding       = EditorPx{ kToastRounding };
            toastDesc._borderSize     = EditorPx{ kToastBorderSize };
            toastDesc._bgAlpha        = bgColor._a;
            toastDesc._flags          = editor::EditorOverlayFlags::NoDecoration |
                                        editor::EditorOverlayFlags::NoNav | editor::EditorOverlayFlags::AutoResize |
                                        editor::EditorOverlayFlags::NoSavedSettings | editor::EditorOverlayFlags::NoFocusOnAppearing;
            // 단추가 있는 토스트만 마우스를 받는다. 나머지는 뒤의 패널로 입력을 통과시킨다.
            if ( item._revealPath.empty() && item._key.empty() )
                toastDesc._flags = toastDesc._flags | editor::EditorOverlayFlags::NoInputs;

            {
                const ScopedEditorStyle colors{
                    {ImGuiCol_WindowBg,   bgColor},
                    {  ImGuiCol_Border, typeColor}
                };

                if ( const ScopedEditorChrome overlay = EditorChrome::beginOverlay( toastDesc ) )
                {
                    {
                        const ScopedEditorStyle textColor{
                            { ImGuiCol_Text, typeColor }
                        };
                        ImGui::TextUnformatted( item._title.c_str() );
                    }

                    if ( item._message.empty() == false )
                    {
                        const ScopedEditorStyle textColor{
                            { ImGuiCol_Text, SW_THEME_COLOR( "Base", "Text" ).withAlpha( alpha ) }
                        };
                        ImGui::TextWrapped( "%s", item._message.c_str() );
                    }

                    if ( item._revealPath.empty() == false )
                    {
                        // 콘텐츠 브라우저 메뉴와 같은 글이다(그쪽도 지역화 전 글).
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "ShowInExplorer" ) } ) )
                            revealPath = item._revealPath;
                        EditorAutomationTags::record( "notification.showInExplorer" );
                    }

                    if ( item._bReloadShaders != SW_FALSE )
                    {
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "Compile" ) } ) )
                            bReloadShaders = true;
                        ImGui::SameLine();
                    }
                    if ( item._key.empty() == false && EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Close" ) } ) )
                        dismissKey = item._key;

                    if ( item._progress >= 0.0f )
                        ImGui::ProgressBar( item._progress, ImVec2{ -1.0f, EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, kToastProgressLines ) ).y }, "" );
                }
            }

            currentY -= kToastGap;
        }
        if ( revealPath.empty() == false )
            EditorStatusViewModel::showInFileExplorer( revealPath );
        if ( bReloadShaders )
            EditorStatusViewModel::reloadShaders();
        if ( dismissKey.empty() == false )
            EditorStatusViewModel::dismissNotification( dismissKey );
    }
} // namespace sw::editor
