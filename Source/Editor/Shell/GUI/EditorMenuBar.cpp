#include "pch.h"

#include "Editor/Shell/GUI/EditorMenuBar.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"
#include "Editor/Shell/GUI/Model/EditorMenuBarViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/GUI/Status/EditorStatusBarItemRegistration.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorCommandGUI.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Module/IModuleCompiler.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    constexpr float32 kBuiltDurationUnitsPerSec = 10.0f; ///< 빌드 시간 글은 소수 1 자리라 0.1 초 단위가 같으면 글도 같다(캐시 키)

    void EditorMenuBar::draw( EditorDockLayout& dockLayout, EditorMenuBarUIState& uiState )
    {
        const EditorWidgets::ScopedMenu menuBar = EditorWidgets::beginMainMenuBar();
        if ( menuBar.isOpen() == false )
            return;

        // File · Edit · Build 는 커맨드 테이블의 메뉴 경로 · 순서 칸에서 나온다(`EditorCommandGUI.cpp`).
        EditorCommandGUI::drawMainMenus();
        drawAssetsMenu();
        drawPanelMenu( dockLayout, uiState );
        drawStatusArea( uiState );
    }

    void EditorMenuBar::drawAssetsMenu()
    {
        if ( const EditorWidgets::ScopedMenu menu = EditorWidgets::beginMenu( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Assets" ), "Assets" ) ) )
        {
            // 항목은 그 도구 패널의 탭과 같은 글이다(패널의 등록 줄 하나가 정한다).
            const EditorPanelCollectionSubsystem& panels = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>();
            EditorAssetTypeRegistry::forEachToolPanel( [&panels]( EditorAssetType type )
            {
                const EditorPanel* const pPanel = panels.findDocumentPanel( type );
                if ( pPanel == nullptr )
                    return;                          // 종류는 도구 패널이 있다고 적었는데 그 모듈이 내려갔다
                EditorButtonShortcut openShortcut{}; // 창 열기 명령의 id 가 패널 id 다
                for ( const EditorPanelCollectionSubsystem::Entry& entry : panels.getPanels() )
                {
                    if ( entry._pInstance.get() == pPanel )
                        openShortcut = EditorButtonShortcut::ofCommand( entry._id.c_str() );
                }
                if ( EditorWidgets::drawMenuItem( { EditorPanelTitles::makeWindowName( pPanel->getPanelTitle() ).c_str(), false, nullptr, openShortcut } ) )
                    EditorMenuBarViewModel::requestOpenDocumentPanel( type );
                EditorWidgets::drawTooltip( EditorPanelTitles::getTooltip( pPanel->getPanelTitle() ) );
            } );
        }
    }

    void EditorMenuBar::drawPanelMenu( EditorDockLayout& dockLayout, EditorMenuBarUIState& uiState )
    {
        if ( const EditorWidgets::ScopedMenu menu = EditorWidgets::beginMenu( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Panel" ), "Panel" ) ) )
        {
            // 핵심 패널은 바로 놓고 나머지는 묶음마다 하위 메뉴다. 항목은 그 패널의 탭과 같은 글이다("아이콘  이름###등록 이름").
            const vector<EditorPanelCollectionSubsystem::Entry>& listPanel = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getPanels();

            const auto drawPanelToggles = [&listPanel]( EditorPanelCategory category )
            {
                for ( const EditorPanelCollectionSubsystem::Entry& entry : listPanel )
                {
                    if ( entry._pInstance == nullptr || entry._category != category )
                        continue;
                    const bool bOpen = entry._pInstance->isOpen();
                    if ( EditorWidgets::drawMenuItem( { EditorPanelTitles::makeWindowName( entry._title.c_str() ).c_str(), bOpen, nullptr, EditorButtonShortcut::ofCommand( entry._id.c_str() ) } ) )
                        entry._pInstance->setOpen( bOpen == false );
                    EditorWidgets::drawTooltip( EditorPanelTitles::getTooltip( entry._title.c_str() ) );
                }
            };
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Panels" ) );
            drawPanelToggles( EditorPanelCategory::Core );
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Tools" ) );
            for ( const EditorPanelCategory category : EnumRange<EditorPanelCategory>{} )
            {
                const bool bHasPanel = category != EditorPanelCategory::Core && ContainerUtil::containsIf( listPanel, [category]( const EditorPanelCollectionSubsystem::Entry& entry )
                { return entry._category == category; } );
                if ( bHasPanel == false )
                    continue; // 패널이 없는 묶음(키트 모듈이 내려간 Online)은 빈 메뉴를 두지 않는다
                if ( const EditorWidgets::ScopedMenu subMenu = EditorWidgets::beginMenu( EditorThemeUtil::makeStableLabel( LocalizedText::findEnum( category ), EnumNameCache::getEnumName( category ) ) ) )
                    drawPanelToggles( category );
            }

            ImGui::Separator();
            if ( EditorWidgets::drawMenuItem( { EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Layout" ), SW_LOCKEY( "EdButton", "ResetDefaultLayout" ), "Reset Default Layout" ) } ) )
                dockLayout.requestResetDefault();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ResetLayout" ) );
            drawNamedLayoutMenu( dockLayout, uiState );
        }
    }

    void EditorMenuBar::drawNamedLayoutMenu( EditorDockLayout& dockLayout, EditorMenuBarUIState& uiState )
    {
        const EditorWidgets::ScopedMenu menu = EditorWidgets::beginMenu( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Layouts" ), "Layouts" ) );
        if ( menu.isOpen() == false )
            return;

        string& layoutName = uiState._layoutName;
        ImGui::SetNextItemWidth( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "FieldWideEm" ) ) );
        const bool bEnter = EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##LayoutName" ), SW_LOCKEY( "EdCommon", "LayoutNameHint" ), layoutName, ImGuiInputTextFlags_EnterReturnsTrue );
        ImGui::SameLine();
        const bool bSaveRequested = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) || bEnter;
        if ( bSaveRequested && dockLayout.saveNamedLayout( layoutName.c_str() ) )
        {
            layoutName.clear();
            uiState._bLayoutNamesStale = true;
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "SaveLayout" ) );

        // 폴더는 메뉴를 열 때 · 저장 · 지우기 뒤에만 읽는다 — 메뉴가 열린 동안 프레임마다 디스크를 훑지 않는다.
        if ( ImGui::IsWindowAppearing() || uiState._bLayoutNamesStale )
        {
            EditorMenuBarViewModel::collectLayoutNames( uiState._listLayoutName );
            uiState._bLayoutNamesStale = false;
        }
        if ( uiState._listLayoutName.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoSavedLayouts" ) );
        for ( const string& name : uiState._listLayoutName )
        {
            const ScopedEditorID idScope( name.c_str() );
            if ( EditorWidgets::drawMenuItem( { name.c_str() } ) )
                (void)dockLayout.requestLoadNamedLayout( name ); // 파일이 사라졌으면 경고만 남긴다
            ImGui::SameLine( ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "MenuTrailingIconEm" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_EDITOR_ICON( "Close" ) } ) )
            {
                if ( EditorMenuBarViewModel::removeLayout( name ) == false )
                    SW_LOG_WARNING_ID( "Editor.CouldNotDeleteLayout", "Could not delete layout '%#'", name.c_str() );
                uiState._bLayoutNamesStale = true; // 목록은 다음 프레임에 다시 읽는다(지금 도는 목록을 바꾸지 않는다)
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DeleteLayout" ) );
        }
    }

    void EditorMenuBar::drawStatusArea( EditorMenuBarUIState& uiState )
    {
        IModuleCompiler* pCompiler = EditorMenuBarViewModel::findModuleCompiler(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameHostLoop 가 SW_SHIPPING 에서 만들지 않는다)
        if ( pCompiler != nullptr )
            EditorMenuBarViewModel::notifyLiveCodingResult( uiState, *pCompiler );

        // 상태 영역은 지난 프레임에 측정한 너비로 오른쪽 끝에 붙인다. 메뉴와 겹칠 위치면 이번 프레임은 그리지 않는다 — 창을 줄여도 메뉴가
        // 가려지지 않고, 넓히면 다시 나온다. 첫 프레임은 너비를 모르므로 오른쪽 끝에서 그려 측정한다.
        const float32 menuEndX     = ImGui::GetCursorPosX();
        const float32 statusStartX = ImGui::GetWindowWidth() - uiState._statusAreaWidth - ImGui::GetStyle().WindowPadding.x;
        if ( statusStartX < menuEndX )
            return;

        ImGui::SameLine( statusStartX );
        {
            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
            drawStatusContent( uiState, pCompiler );
        }
        uiState._statusAreaWidth = ImGui::GetItemRectSize().x;
    }

    void EditorMenuBar::drawStatusContent( EditorMenuBarUIState& uiState, IModuleCompiler* pCompiler )
    {
        if ( pCompiler != nullptr )
        {
            const bool     bCompiling = pCompiler->isCompiling();
            const RunState state      = pCompiler->getBuildState();

            if ( bCompiling )
            {
                // 컴파일 중은 진짜 상태라 신호색을 쓴다(토큰). 호버는 누르면 취소라 오류색이다.
                const float32           elapsed = pCompiler->getElapsedSeconds();
                const ScopedEditorStyle colors{
                    {       ImGuiCol_Button, SW_THEME_COLOR( "Signal", "Warning" )},
                    {ImGuiCol_ButtonHovered, SW_THEME_COLOR( "Signal",   "Error" )}
                };
                fixed_string<constant::buffer::kMax64> label;
                formatstring( label, "%# Compiling (%.1fs)###statusCompiling", SW_EDITOR_ICON( "Spinner" ), static_cast<float64>( elapsed ) ); // id 를 고정한다 — 글의 시간이 바뀌면 누른 채로 놓칠 때 클릭이 사라진다
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, label.c_str() } ) )
                    EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().queueCommand( EditorCommandIDs::kBuildCancel, EditorCommandTarget::none() );
            }
            else
            {
                EditorWidgets::ButtonDesc compileButton = EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Hammer" ), SW_LOCKEY( "EdButton", "Compile" ), "Compile" ), SW_LOCKEY( "EdCommon", "CompileGame" ) );
                compileButton._shortcut                 = EditorButtonShortcut::ofCommand( EditorCommandIDs::kBuildCompileGame );
                if ( EditorWidgets::drawButton( compileButton ) )
                    EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().queueCommand( EditorCommandIDs::kBuildCompileGame, EditorCommandTarget::none() );
            }

            ImGui::SameLine();
            if ( state == RunState::Running )
            {
                EditorThemeUtil::textWarning( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Spinner" ), SW_LOCKEY( "EdButton", "Compiling" ) ) );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "BuildCompiling" ) );
            }
            else if ( state == RunState::Succeeded )
            {
                {
                    const ScopedEditorStyle textColor{
                        { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Success" ) }
                    };
                    const int64 durationUnits = MathUtil::roundToInt<int64>( pCompiler->getLastElapsedSeconds() * kBuiltDurationUnitsPerSec );
                    ImGui::TextUnformatted( uiState._builtText.getOrCreate( durationUnits, [durationUnits]
                    { return SW_LOCKEYFORMAT( "EdFormat", "BuiltS", TextArgumentList().addText( "sW_EDITORICON", SW_EDITOR_ICON( "Success" ) ).addDecimal( "lastDurationSec", static_cast<float64>( durationUnits ) / kBuiltDurationUnitsPerSec, 1 ) ); } )
                                                .c_str() );
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "BuildSucceeded" ) );
            }
            else if ( state == RunState::Failed )
            {
                EditorThemeUtil::textError( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Error" ), SW_LOCKEY( "EdButton", "BuildFailed" ) ) );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "BuildFailed" ) );
            }
            else
            {
                ImGui::TextDisabled( "%s", uiState._readyText.getOrCreate( 0, []
                { return SW_LOCKEYFORMAT( "EdFormat", "Ready", TextArgumentList().addText( "sW_EDITORICON", SW_EDITOR_ICON( "Check" ) ) ); } )
                                               .c_str() );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "BuildReady" ) );
            }

            EditorWidgets::drawToolbarSeparator(); // 글자 "|" 는 본문 글자색 · 기준선이 달라 구분선처럼 보이지 않았다
        }

        // 패널 · 확장이 더한 상태 항목(맵 검사 수 …) — 메뉴 막대는 무엇인지 모르고 순서대로 그린다.
        const uint32 statusItemCount = NamedEntryRegistry<EditorStatusBarItemRegistration>::getCount();
        for ( uint32 itemIndex = 0; itemIndex < statusItemCount; ++itemIndex )
        {
            NamedEntryRegistry<EditorStatusBarItemRegistration>::getAt( itemIndex )._pfnDraw();
            ImGui::SameLine();
        }

        const utf8*                            pBackend = EditorMenuBarViewModel::getRHIBackendName();
        const int64                            fps      = MathUtil::roundToInt<int64>( ImGui::GetIO().Framerate ); // 소수 0 자리로 보이는 값이라 반올림한 FPS 가 같으면 글도 같다
        fixed_string<constant::buffer::kMax64> backendName;
        backendName.assignTruncated( pBackend );
        ImGui::TextDisabled( "%s", uiState._rhiText.getOrCreate( { backendName, fps }, [pBackend, fps]
        { return SW_LOCKEYFORMAT( "EdFormat", "RHI", TextArgumentList().addText( "backend", pBackend ).addDecimal( "framerate", static_cast<float64>( fps ), 0 ) ); } )
                                       .c_str() );
        if ( ImGui::IsItemHovered() )
        {
            const string backend = SW_LOCKEYFORMAT( "EdCommon", "RHIBackend", TextArgumentList().addText( "backend", pBackend ).addInteger( "fps", fps ) );
            if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
            {
                ImGui::TextUnformatted( backend.c_str() );
                ImGui::Separator();
                ImGui::TextUnformatted( SW_LOCKEY( "EdCommon", "RHISwitch" ) );
            }
        }
    }

    void EditorMenuBar::drawThemeDialog( EditorMenuBarUIState& uiState )
    {
        if ( uiState._bShowThemePreferences )
            EditorThemeUtil::drawThemePreferencesDialog( &uiState._bShowThemePreferences );
    }

    void EditorMenuBar::openThemeDialog()
    {
        EditorSubsystem::getInEditorScope<EditorMainFrameSubsystem>().getMenuBarState()._bShowThemePreferences = true;
    }

    void EditorMenuBar::processOpenPanelRequests()
    {
        vector<EditorPanelOpenRequest> listRequest;
        if ( EditorMenuBarViewModel::takeOpenPanelRequests( listRequest ) == false )
            return;
        const EditorPanelCollectionSubsystem& panelManager = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>();
        for ( const EditorPanelOpenRequest& request : listRequest )
        {
            const bool   bByPath = request._documentPath.empty() == false;
            EditorPanel* pPanel  = nullptr;
            if ( bByPath )
                pPanel = panelManager.findPanelForDocument( request._documentPath );
            else if ( request._documentType.isUnknown() == false )
                pPanel = panelManager.findDocumentPanel( request._documentType );
            else
                pPanel = panelManager.findPanelByID( request._panelID );
            if ( pPanel == nullptr && bByPath )
                continue; // 받는 창이 없는 데이터 파일이다. 고른 것만 남는다
            if ( pPanel == nullptr )
            {
                SW_LOG_ERROR_ID( "Editor.OpenPanelRequestFound", "Open panel request found no panel (id '%#', document type '%#')", request._panelID.c_str(), request._documentType.getID() );
                continue;
            }
            pPanel->setOpen( true );
            const EditorWindowName windowID = EditorPanelTitles::makeWindowID( pPanel->getPanelTitle() ); // 창 이름은 인스턴스의 제목이다(`EditorPanel::draw`)
            ImGui::SetWindowFocus( windowID.c_str() );
            if ( request._bFloat == false )
                continue;
            // 메인 뷰포트 밖의 창은 ImGui 가 제 OS 창으로 띄운다(렌더러가 RHI 스왑체인을 단다). 패널은 앞 프레임에 그려져 있어야 한다.
            ImGuiWindow* const pWindow = ImGui::FindWindowByName( windowID.c_str() );
            if ( pWindow == nullptr )
            {
                SW_LOG_ERROR_ID( "Editor.FloatPanelNotDrawn", "Float panel request: panel '%#' has not been drawn yet - open it a frame earlier", request._panelID.c_str() );
                continue;
            }
            // 도킹을 푸는 일은 다음 프레임의 NewFrame 이 한다. 그때까지 창 위치는 도킹 노드가 정하므로 풀기를 걸고 요청을 다음 프레임 줄에 다시 넣는다.
            if ( pWindow->DockNode != nullptr )
            {
                ImGui::DockContextQueueUndockWindow( ImGui::GetCurrentContext(), pWindow );
                EditorMenuBarViewModel::requestFloatPanelByID( request._panelID );
                continue;
            }
            const ImGuiViewport* const pMain = ImGui::GetMainViewport();
            constexpr EditorPx         kFloatOffset{ 40.0f };                                 ///< 메인 창 오른쪽 위에서 뗀 거리
            constexpr EditorTextExtent kFloatSize = EditorTextExtent::ofText( 69.0f, 22.0f ); ///< 글자 칸 · 줄
            const float32              offset     = kFloatOffset.toScreen();
            ImGui::SetWindowPos( pWindow, ImVec2( pMain->Pos.x + pMain->Size.x + offset, pMain->Pos.y + offset ), ImGuiCond_Always );
            ImGui::SetWindowSize( pWindow, EditorChrome::measureTextExtent( kFloatSize ), ImGuiCond_Always );
        }
    }

    void EditorMenuBar::processSceneSession()
    {
        EditorMenuBarViewModel::processSceneRequests();
        const utf8* pMessage = nullptr;
        switch ( EditorMenuBarViewModel::getPendingSceneAction() )
        {
            case EditorPendingSceneAction::None:
            {
                return;
            }
            case EditorPendingSceneAction::Load:
            {
                pMessage = SW_LOCKEY( "EdText", "SceneHasUnsavedChangesOpenAnyway" );
                break;
            }
            case EditorPendingSceneAction::New:
            {
                pMessage = SW_LOCKEY( "EdText", "SceneHasUnsavedChangesNewAnyway" );
                break;
            }
            case EditorPendingSceneAction::Quit:
            {
                pMessage = SW_LOCKEY( "EdText", "UnsavedChangesExitAnyway" );
                break;
            }
        }

        const EditorUnsavedChoice choice = EditorWidgets::drawUnsavedChangesModal( "##UnsavedSceneAction", pMessage );
        if ( choice != EditorUnsavedChoice::None )
            EditorMenuBarViewModel::requestUnsavedSceneChoice( choice );
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorStatusBarItemRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
