#include "pch.h"

#include "Editor/Panels/Scene/SceneViewPanel.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorViewSurface.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Scene/Model/SceneViewModel.h"
#include "Editor/Viewport/EditorViewportClient.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( SceneViewPanel, SceneViewPanel::kPanelID, EditorPanelCategory::Core, 300 );

    SceneViewPanel::SceneViewPanel()
        : _viewportClient{}
        , _listDebugCategory{}
    {
    }

    void SceneViewPanel::applyRequests()
    {
        SceneViewRequest request;
        while ( SceneViewModel::takeRequest( request ) )
        {
            switch ( request._kind )
            {
                case SceneViewRequestKind::CameraReset:
                {
                    _viewportClient.resetCameraToDefault();
                    break;
                }
                case SceneViewRequestKind::CameraSet:
                {
                    const float32* pPose = request._arrPose;
                    _viewportClient.setCameraPose( float3{ pPose[0], pPose[1], pPose[2] }, float3{ pPose[3], pPose[4], 0.0f } );
                    break;
                }
                case SceneViewRequestKind::CameraFocus:
                {
                    const float32* pFocus = request._arrPose;
                    _viewportClient.focusOnPoint( float3{ pFocus[0], pFocus[1], pFocus[2] }, pFocus[3] );
                    break;
                }
            }
        }
    }

    void SceneViewPanel::drawContent()
    {
        const bool bFocused = ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows );
        const bool bHovered = ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows );
        // 엔진 프레임의 실제 경과(시간 배율 · 정지와 무관) — 고정 프레임 시간(`-gv_fixedFrameDelta`)으로 도는 시나리오에서 카메라 비행이 결정적이다.
        applyRequests(); // 개발 명령(`camera.*`)이 쌓은 요청 — 이번 프레임의 카메라 갱신 앞에서
        const float32 dt = SceneViewModel::getUnscaledDeltaTime();
        _viewportClient.update( dt, bFocused, bHovered );

        if ( bFocused )
            EditorViewSurface::recordFocusedView( EditorViewKind::Scene );

        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##SceneViewToolbar" ) )
        {
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Camera" ), "##SceneViewScreenshot" ) } ) )
                EditorViewSurface::captureScreenshot( EditorViewKind::Scene );
            EditorAutomationMarks::record( "sceneView.screenshot" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "SceneViewScreenshot" ) );
            EditorWidgets::drawToolbarSeparator();

            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Bug" ), SW_LOCKEY( "EdButton", "DebugDraw" ), "Debug Draw" ) } ) ) // 예전 "Dbg Cat" — 줄임말이 무엇을 거르는지 말하지 않았다
                EditorInputGUI::openPopup( "##DebugDrawCategories" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "DebugDrawCategories" ) );
            drawDebugCategoryPopup();
            EditorWidgets::drawToolbarSeparator();
            _viewportClient.drawOverlaysMenu(); // 보기 · 표시 · 도구 · 트랜스폼 바는 씬 뷰 위에 떠 있다(`EditorViewportOverlays`)
        }

        // 크기 규칙은 게임 뷰와 같다(정수 픽셀로 내림) — 같은 도크 영역의 두 탭이 같은 크기의 RT 를 갖는다.
        const ImVec2         available = ImGui::GetContentRegionAvail();
        const EditorViewRect rect      = EditorViewRect::fit( float2{ available.x, available.y }, EditorGameViewAspect::Free );
        const ImVec2         size{ rect._size._x, rect._size._y };
        if ( size.x > 1.0f && size.y > 1.0f )
            EditorViewSurface::fitTargetSize( EditorViewKind::Scene, static_cast<uint32>( size.x ), static_cast<uint32>( size.y ) );
        // 이 패널이 보이는 프레임만 씬 뷰를 그린다(접힘 · 닫힘 · 다른 탭이면 drawContent 가 불리지 않는다).
        const ImVec2 imagePosition = ImGui::GetCursorScreenPos();
        EditorViewSurface::markDrawn( EditorViewKind::Scene, float2{ imagePosition.x - ImGui::GetMainViewport()->Pos.x, imagePosition.y - ImGui::GetMainViewport()->Pos.y } );

        _viewportClient.draw( EditorViewSurface::getTextureID( EditorViewKind::Scene ), float2{ size.x, size.y } );

        _viewportClient.drawOverlays( float2{ imagePosition.x, imagePosition.y }, float2{ size.x, size.y } );
    }

    void SceneViewPanel::drawDebugCategoryPopup()
    {
        const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##DebugDrawCategories" );
        if ( popupScope.isOpen() == false )
            return;
        SceneViewModel::gatherDebugCategories( _listDebugCategory );
        if ( _listDebugCategory.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoDebugDrawYet" ) );
        for ( const SceneViewDebugCategoryRow& row : _listDebugCategory )
        {
            bool bEnabled = row._bEnabled;
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, row._name.c_str(), &bEnabled } ) )
                SceneViewModel::setDebugCategoryEnabled( row._name, bEnabled );
        }
    }
} // namespace sw::editor
