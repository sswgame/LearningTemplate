#include "pch.h"

#include "Editor/Panels/Level/Scene/SceneViewPanel.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportClient.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( SceneViewPanel, "Scene", "Shows the scene through the editor camera and moves objects with gizmos", EditorPanelCategory::Core, 20, SW_EDITOR_ICON_NAME( "Scene" ) );

    SceneViewPanel::SceneViewPanel()
        : _viewportClient{}
        , _listDebugCategory{}
        , _pixelProbe{}
    {
    }

    void SceneViewPanel::applyRequests()
    {
        SceneViewRequest request;
        while ( SceneViewModel::takeRequest( request ) )
        {
            switch ( request._type )
            {
                case SceneViewRequestType::CameraReset:
                {
                    _viewportClient.resetCameraToDefault();
                    break;
                }
                case SceneViewRequestType::CameraSet:
                {
                    const float32* pPose = request._arrPose;
                    _viewportClient.setCameraPose( float3{ pPose[0], pPose[1], pPose[2] }, float3{ pPose[3], pPose[4], 0.0f } );
                    break;
                }
                case SceneViewRequestType::CameraFocus:
                {
                    const float32* pFocus = request._arrPose;
                    _viewportClient.framePoint( float3{ pFocus[0], pFocus[1], pFocus[2] }, pFocus[3] );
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
            EditorViewSurface::recordFocusedView( EditorViewType::Scene );

        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Camera" ), "##SceneViewScreenshot" ) } ) )
                EditorViewSurface::captureScreenshot( EditorViewType::Scene );
            EditorAutomationTags::record( "sceneView.screenshot" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "SceneViewScreenshot" ) );
            EditorWidgets::drawToolbarSeparator();

            if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Bug" ), SW_LOCKEY( "EdButton", "DebugDraw" ), "Debug Draw" ) } ) ) // 예전 "Dbg Cat" — 줄임말이 무엇을 거르는지 말하지 않았다
                EditorInputGUI::openPopup( "##DebugDrawCategories" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "DebugDrawCategories" ) );
            drawDebugCategoryPopup();
            _pixelProbe.drawToggle( "sceneView.pixelProbe" );
            EditorWidgets::drawToolbarSeparator();
            _viewportClient.drawOverlaysMenu(); // 보기 · 표시 · 도구 · 트랜스폼 바는 씬 뷰 위에 떠 있다(`EditorViewportClient::Overlays`)
        }

        // 크기 규칙은 게임 뷰와 같다(정수 픽셀로 내림) — 같은 도크 영역의 두 탭이 같은 크기의 RT 를 갖는다.
        const ImVec2         available = ImGui::GetContentRegionAvail();
        const EditorViewRect rect      = EditorViewRect::fit( float2{ available.x, available.y }, EditorGameViewAspect::Free );
        const ImVec2         size{ rect._size._x, rect._size._y };
        if ( size.x > 1.0f && size.y > 1.0f )
            EditorViewSurface::fitTargetSize( EditorViewType::Scene, static_cast<uint32>( size.x ), static_cast<uint32>( size.y ) );
        // 이 패널이 보이는 프레임만 씬 뷰를 그린다(접힘 · 닫힘 · 다른 탭이면 drawContent 가 불리지 않는다).
        const ImVec2 imagePosition = ImGui::GetCursorScreenPos();
        EditorViewSurface::markDrawn( EditorViewType::Scene, float2{ imagePosition.x - ImGui::GetMainViewport()->Pos.x, imagePosition.y - ImGui::GetMainViewport()->Pos.y } );

        _viewportClient.draw( EditorViewSurface::getTextureID( EditorViewType::Scene ), float2{ size.x, size.y } );

        // 게임 뷰가 보이지 않을 때만 씬 뷰가 주 시점이다(`FrameViewports::isSceneViewMain`). 오버레이 바 위는 이미지가 아니라 빼려고 바를 그리기 전에 본다.
        const bool bImageHovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect( imagePosition, ImVec2{ imagePosition.x + size.x, imagePosition.y + size.y } );
        _pixelProbe.draw( float2{ imagePosition.x, imagePosition.y }, float2{ size.x, size.y }, bImageHovered, EditorViewSurface::isViewRequested( EditorViewType::Game ) == false );
        _viewportClient.drawOverlays( float2{ imagePosition.x, imagePosition.y }, float2{ size.x, size.y } );
    }

    void SceneViewPanel::drawDebugCategoryPopup()
    {
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##DebugDrawCategories" );
        if ( popupScope.isOpen() == false )
            return;
        SceneViewModel::gatherDebugCategories( _listDebugCategory );
        if ( _listDebugCategory.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoDebugDrawYet" ) );
        for ( const SceneViewDebugCategoryRow& row : _listDebugCategory )
        {
            const ScopedEditorID idScope( row._name.c_str() );
            bool                 bOccluded = row._bOccluded;
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EditorScene", "DebugDrawOcclude" ), &bOccluded } ) )
                SceneViewModel::setDebugCategoryOccluded( row._name, bOccluded );
            EditorAutomationTags::recordFormat( "sceneView.debugDrawOcclude.%#", row._name );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "DebugDrawOccludeTip" ) );
            ImGui::SameLine();
            bool bEnabled = row._bEnabled;
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, row._name.c_str(), &bEnabled } ) )
                SceneViewModel::setDebugCategoryEnabled( row._name, bEnabled );
        }
    }
} // namespace sw::editor
