#include "pch.h"

#include "Editor/Panels/Level/Scene/GameViewPanel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawCanvasOverlay.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPreferences.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Shell/Backend/ImGuiCursorShape.h"
#include "Editor/Shell/Backend/ImGuiKeyForward.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorDebugHUDControls.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/ViewportInputOverlay.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( GameViewPanel, "Game", "Shows the game through its own camera", EditorPanelCategory::Core, 30, SW_EDITOR_ICON_NAME( "Controller" ) );

    GameViewPanel::GameViewPanel()
        : _model{}
        , _devOverlayImage{ EditorViewImageUse::Overlay }
        , _pixelProbe{}
    {
    }

    void GameViewPanel::shutdown()
    {
        _devOverlayImage.release();
    }

    void GameViewPanel::drawDevOverlay( const float2& imagePosition, const float2& imageSize )
    {
        // 렌더 텍스처는 겹치기가 처음 실린 뒤 캐시에 남는다(내용이 빈 프레임도 지운 채로 남는다) — 겹치기가 없으면 투명이라 그려도 보이지 않는다.
        _devOverlayImage.sync( GameViewModel::findDevOverlayTexture() );
        const bool bEmptyImage = imageSize._x <= 1.0f || imageSize._y <= 1.0f;
        if ( _devOverlayImage.getTextureID() == nullptr || bEmptyImage )
            return;
        ImGui::GetWindowDrawList()->AddImage( reinterpret_cast<ImTextureID>( _devOverlayImage.getTextureID() ), ImVec2{ imagePosition._x, imagePosition._y },
                                              ImVec2{ imagePosition._x + imageSize._x, imagePosition._y + imageSize._y } );
    }

    void GameViewPanel::forwardDetachedInput()
    {
        const ImGuiViewport* pMainViewport = ImGui::GetMainViewport();
        const bool           bDetached     = ImGui::GetWindowViewport() != pMainViewport;
        // 포인터 상태는 어댑터 한 곳에서 읽는다(패널 층은 ImGui 입력 함수를 부르지 않는다 — 린트 `code-patterns`(imgui_calls)).
        _model.forwardDetachedPointer( bDetached, ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows ), EditorInputGUI::getPointerState(),
                                       float2{ pMainViewport->Pos.x, pMainViewport->Pos.y } );
        const bool            bForwardKeys = bDetached && ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows );
        vector<RawInputEvent> listEvent;
        if ( bForwardKeys )
        {
            ImGuiKeyForward::appendKeyChanges( listEvent );
            ImGuiKeyForward::appendTextInput( listEvent );
        }
        _model.forwardDetachedKeyboard( bForwardKeys, listEvent );
    }

    void GameViewPanel::onPanelCollapsed()
    {
        EditorViewSurface::setGameViewInput( false, false );
    }

    void GameViewPanel::drawContent()
    {
        // Play 중 게임 입력은 이 패널 위에서만 게임으로 간다(`ImGuiEditor::processEvent`). 씬 뷰 위의 입력은 에디터 카메라 담당이다.
        EditorViewSurface::setGameViewInput( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ), ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows ) );
        if ( EditorViewSurface::isGameViewFocused() )
            EditorViewSurface::recordFocusedView( EditorViewType::Game );

        drawToolbar();

        const ImVec2         available = ImGui::GetContentRegionAvail();
        const EditorViewRect rect      = EditorViewRect::fit( float2{ available.x, available.y }, _model.getAspect() );
        const uint32         width     = static_cast<uint32>( rect._size._x );
        const uint32         height    = static_cast<uint32>( rect._size._y );
        if ( width > 1 && height > 1 )
            EditorViewSurface::fitTargetSize( EditorViewType::Game, width, height );
        // 레터박스 — 남는 쪽은 비워 둔다. 이미지는 RT 크기 그대로(늘이지 않는다).
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 imagePosition{ origin.x + rect._offset._x, origin.y + rect._offset._y };
        const ImVec2 imageSize{ rect._size._x, rect._size._y };
        const bool   bImageVisible = imageSize.x > 1.0f && imageSize.y > 1.0f;
        // 이 패널이 보이는 프레임만 게임 뷰를 그린다(접힘 · 닫힘 · 다른 탭이면 drawContent 가 불리지 않는다 — 게임 뷰 RT 요청 0).
        // 이미지 자리도 함께 알린다 — 런타임 UI 가 창 픽셀 포인터를 게임 뷰 픽셀로 옮긴다(`ViewportTarget::_windowX`).
        EditorViewSurface::markDrawn( EditorViewType::Game, float2{ imagePosition.x - ImGui::GetMainViewport()->Pos.x, imagePosition.y - ImGui::GetMainViewport()->Pos.y } );
        forwardDetachedInput();
        ImGui::SetCursorScreenPos( imagePosition );
        const void* pTextureID        = EditorViewSurface::getTextureID( EditorViewType::Game );
        const bool  bCanDrawGameImage = pTextureID != nullptr && bImageVisible;
        if ( bCanDrawGameImage )
        {
            EditorWidgets::image( pTextureID, EditorSize::measured( imageSize ) );
            // 에디터에서는 ImGui 가 OS 커서를 쥐어 엔진이 창에 건 커서가 덮이므로, 게임 UI 가 호버한 위젯의 모양(손 · 글 상자 …)을 ImGui 커서로 낸다.
            CursorShape cursorShape{};
            if ( ImGui::IsItemHovered() && GameViewModel::tryGetGameCursorShape( cursorShape ) )
                ImGui::SetMouseCursor( ImGuiCursorShape::kArrImGuiCursor[cursorShape] );
        }
        else
        {
            EditorWidgets::dummy( EditorSize::measured( MathUtil::max( imageSize.x, 1.0f ), MathUtil::max( imageSize.y, 1.0f ) ) );
        }
        if ( bCanDrawGameImage )
        {
            const bool bImageHovered = ImGui::IsItemHovered();
            drawDevOverlay( float2{ imagePosition.x, imagePosition.y }, float2{ imageSize.x, imageSize.y } );
            _pixelProbe.draw( float2{ imagePosition.x, imagePosition.y }, float2{ imageSize.x, imageSize.y }, bImageHovered, true ); // 보이는 게임 뷰는 늘 주 시점이다
        }
        EditorAutomationTags::record( "gameView.canvas" );

        // 게임 카메라가 없으면(꺼짐 · 지움) 그릴 눈이 없다 — 지난 이미지 위에 안내를 띄운다(유니티 "No cameras rendering").
        _model.refreshNoCameraHint();
        ImDrawList* pDrawList         = ImGui::GetWindowDrawList();
        const bool  bShowNoCameraHint = _model.isNoCameraHintShown() && bImageVisible;
        if ( bShowNoCameraHint )
        {
            constexpr const utf8* kHint    = "No camera rendering";
            const ImVec2          hintSize = ImGui::CalcTextSize( kHint );
            pDrawList->AddRectFilled( imagePosition, ImVec2{ imagePosition.x + imageSize.x, imagePosition.y + imageSize.y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "DockingEmptyBg" ) ) );
            pDrawList->AddText( ImVec2{ imagePosition.x + ( imageSize.x - hintSize.x ) * 0.5f, imagePosition.y + ( imageSize.y - hintSize.y ) * 0.5f },
                                EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ), kHint );
        }

        const ViewportInputOverlayConfig* const pOverlay = GameViewModel::findInputOverlay();
        const ViewportInputOverlayState* const  pState   = pOverlay != nullptr ? _model.gatherInputOverlay( *pOverlay ) : nullptr;
        if ( bImageVisible && pState != nullptr )
            ViewportInputOverlay::draw( pDrawList, *pOverlay, imagePosition, imageSize, *pState );
    }

    void GameViewPanel::drawToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            const utf8* pCurrentLabel = LocalizedText::findEnum( _model.getAspect() );
            EditorWidth::em( SW_THEME_METRIC( "Layout", "FieldComboEm" ) ).applyToNextItem();
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##GameViewAspect", pCurrentLabel ) )
            {
                for ( const EditorGameViewAspect aspect : EnumRange<EditorGameViewAspect>{} )
                {
                    if ( EditorWidgets::drawSelectable( { LocalizedText::findEnum( aspect ), aspect == _model.getAspect() } ) )
                        _model.setAspect( aspect );
                }
            }
            EditorAutomationTags::record( "gameView.aspect" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "GameViewAspect" ) );

            // 유니티 게임 뷰의 Maximize On Play 에 해당 — 값은 환경설정(Editor/Play)이고 바꾸면 바로 저장한다.
            EditorPlayPreferences& playPreferences = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().edit<EditorPlayPreferences>();
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Max" ) ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Max" ), &playPreferences._bMaximizeOnPlay } ) && EditorPreferencesStore::saveOpened() == false )
                SW_LOG_WARNING_ID( "GameViewPanel.EditorPreferencesCouldNot", "Editor preferences could not be saved" );
            EditorAutomationTags::record( "gameView.maximizeOnPlay" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "MaximizeOnPlay" ) );

            ImGui::SameLine();
            // 게임 HUD(`DebugHUDSubsystem`) — 런타임 UI 라 게임 뷰에 그대로 그려진다(멈춤 · 일시정지에는 숨는다). 게임 값(`DebugOverlaySubsystem`)은 HUD 의 overlay 섹션이다.
            EditorDebugHUDControls::drawMasterToggle( "gameView.hud" );

            ImGui::SameLine();
            // 디버그 드로우 겹치기 — 이 에디터의 게임 뷰와, 멀티 프로세스 재생이 띄운 자식 프로세스(클라이언트의 권위 고스트) 모두에 같은 값을 건다.
            const bool bDebugDrawShown = DebugDrawCanvasOverlay::isGameViewOverlayEnabled();
            if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##gameViewDebugDraw", bDebugDrawShown, SW_EDITOR_ICON( "Bug" ),
                                              "Debug draw in the game view - lines, spheres and text from DebugDrawQueueSubsystem (authority ghosts too). Sent to net play children" } ) )
                GameViewModel::setDebugDrawShown( bDebugDrawShown == false );
            EditorAutomationTags::record( "gameView.debugDraw" );

            ImGui::SameLine();
            _pixelProbe.drawToggle( "gameView.pixelProbe" );

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Camera" ), "##GameViewScreenshot" ), SW_LOCKEY( "EditorScene", "GameViewScreenshot" ) ) ) )
                EditorViewSurface::captureScreenshot( EditorViewType::Game );
            EditorAutomationTags::record( "gameView.screenshot" );
        }
    }
} // namespace sw::editor
