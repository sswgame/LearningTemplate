#include "pch.h"

#include "Core/Foundation/PlatformOSHeaders.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Backend/IImGuiPlatformBackend.h"
#include "Editor/Common/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Common/Commands/Scene/EditorViewportPreview.h"
#include "Editor/Common/Config/EditorAppearanceConfig.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelTitles.h"
#include "Editor/Common/GUI/Popup/QuickLauncherPopup.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorSearchItem.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Common/Workspace/Asset/EditorAssetType.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Panels/Inspector/InspectorPanel.h"
#include "Editor/Panels/Profiler/ProfilerPanel.h"
#include "Editor/Panels/Scene/HierarchyPanel.h"
#include "Editor/Panels/Scene/SceneViewPanel.h"
#include "Editor/Panels/UserSettings/UserSettingsPanel.h"
#include "Editor/SelfTest/EditorSelfTest.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorSelfTestCasesInternal
        {
            /** @brief 테스트가 위젯을 그리는 창 이름입니다. 위젯은 창 안에서만 그릴 수 있습니다. */
            static constexpr const utf8* kProbeWindowName = "##EditorSelfTestProbe";

            static bool isNear( float32 left, float32 right, float32 tolerance ) { return ( left - right ) <= tolerance && ( right - left ) <= tolerance; }

            static bool isSameColor( const Color& left, const Color& right )
            {
                constexpr float32 kTolerance = 0.0001f;
                return isNear( left._r, right._r, kTolerance ) && isNear( left._g, right._g, kTolerance ) && isNear( left._b, right._b, kTolerance ) &&
                       isNear( left._a, right._a, kTolerance );
            }

            static bool isSameRGB( const ImVec4& left, const Color& right )
            {
                constexpr float32 kTolerance = 0.0001f;
                return isNear( left.x, right._r, kTolerance ) && isNear( left.y, right._g, kTolerance ) && isNear( left.z, right._b, kTolerance );
            }

            static void beginProbeWindow()
            {
                // 주 뷰포트 안에 둔다 - 데스크톱 좌표 (40, 40) 은 에디터 창 밖이라 프로브가 자기 OS 창(뷰포트)으로 떠 화면 왼쪽 위에서 깜박였다(`input.tooltipOnHover` 와 같다).
                const ImGuiViewport* pMainViewport = ImGui::GetMainViewport();
                ImGui::SetNextWindowViewport( pMainViewport->ID );
                ImGui::SetNextWindowPos( ImVec2( pMainViewport->WorkPos.x + 40.0f, pMainViewport->WorkPos.y + 40.0f ), ImGuiCond_Always );
                ImGui::SetNextWindowSize( ImVec2( 480.0f, 240.0f ), ImGuiCond_Always );
                ImGui::Begin( kProbeWindowName, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking );
            }

            static GameObjectManager* getActiveManager( EditorSelfTestContext& context )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                (void)context.expect( pManager != nullptr, "the editor has no active scene" );
                return pManager;
            }

            /** @brief 테스트가 만든 오브젝트를 지우고 선택을 비웁니다. */
            static void destroyProbeObject( uint64 objectID )
            {
                EditorContext&     editorContext = editor::getSubsystem<EditorContext>();
                GameObjectManager* pManager      = editor::getActiveObjectManager();
                editorContext.getSubsystem<EditorWorkspaceSubsystem>().clearSelection();
                GameObject* pObj = ( pManager != nullptr ) ? pManager->findGameObjectByID( objectID ) : nullptr;
                if ( pObj != nullptr )
                    pManager->destroyGameObject( pObj );
            }

            // ------------------------------------------------------------------------------
            // theme.palette: 아직 쓰는 곳이 없는 팔레트 아홉 개를 확인한다. 창, 패널, 테두리 색, 액센트와 흐린 글자 색, 액센트 버튼과 헤더 색이다
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runPaletteFollowsTheTheme( EditorSelfTestContext& context )
            {
                const EditorThemeConfig savedTheme = EditorThemeUtil::getActiveTheme();
                bool                    bAnyPresetDiffers{ false };
                vector<string>          listThemeName;
                EditorThemeUtil::listThemes( listThemeName );
                (void)context.expect( listThemeName.size() >= 3, "fewer than three theme token sets were loaded (dark, light, highcontrast)" );
                for ( const string& themeName : listThemeName )
                {
                    (void)context.expect( EditorThemeUtil::applyThemeByName( themeName ), "a listed theme could not be applied" );
                    const EditorThemeConfig& active = EditorThemeUtil::getActiveTheme();
                    for ( const utf8* pKey : { "Base.WindowBg", "Base.PanelBg", "Base.Border" } )
                    {
                        const Color* pColor = active.findColor( hashed_string( pKey ) );
                        (void)context.expect( pColor != nullptr && isSameColor( EditorThemeUtil::findColor( hashed_string( pKey ) ), *pColor ), "a theme colour key does not follow the preset" );
                    }
                    const Color* pWindowBg      = active.findColor( hashed_string( "Base.WindowBg" ) );
                    const Color* pSavedWindowBg = savedTheme.findColor( hashed_string( "Base.WindowBg" ) );
                    if ( pWindowBg != nullptr && pSavedWindowBg != nullptr && isSameColor( *pWindowBg, *pSavedWindowBg ) == false )
                        bAnyPresetDiffers = true;
                }
                (void)context.expect( bAnyPresetDiffers, "every preset has the same window colour - the palette getters prove nothing" );

                beginProbeWindow();
                const ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
                const int32         colorDepth   = imguiContext.ColorStack.Size;

                EditorThemeUtil::pushAccentButton();
                (void)context.expect( isSameRGB( ImGui::GetStyleColorVec4( ImGuiCol_Button ), SW_THEME_COLOR( "Base", "Accent" ) ), "pushAccentButton does not use the accent colour" );
                EditorThemeUtil::popAccentButton();
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "pushAccentButton/popAccentButton do not balance" );

                EditorThemeUtil::pushAccentHeader();
                (void)context.expect( isSameRGB( ImGui::GetStyleColorVec4( ImGuiCol_Header ), SW_THEME_COLOR( "Base", "Accent" ) ), "pushAccentHeader does not use the accent colour" );
                EditorThemeUtil::popAccentHeader();
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "pushAccentHeader/popAccentHeader do not balance" );

                EditorThemeUtil::textAccent( "accent" );
                (void)context.expect( ImGui::GetItemRectSize().x > 0.0f, "textAccent drew nothing" );
                EditorThemeUtil::textMuted( "muted" );
                (void)context.expect( ImGui::GetItemRectSize().x > 0.0f, "textMuted drew nothing" );
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "textAccent/textMuted leave a colour pushed" );
                ImGui::End();

                EditorThemeUtil::applyTheme( savedTheme );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // theme.reapplyKeepsSizes: 1 이 아닌 DPI 에서 테마를 거듭 적용해도, 테마가 적지 않는 크기(도킹 구분선, 테두리 호버 여백)는 기본값에 배율을 한 번만 곱한 값이다
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runThemeReapplyKeepsSizes( EditorSelfTestContext& context )
            {
                const EditorThemeConfig savedTheme = EditorThemeUtil::getActiveTheme();
                const float32           savedScale = EditorThemeUtil::getDPIScale();
                const float32           probeScale = savedScale + 0.5f; // 배율 1 은 ScaleAllSizes 를 건너뛰어 거듭 곱해지는지 볼 수 없다. 그래서 모니터 배율과 무관하게 1 이 아닌 값을 쓴다
                (void)context.expect( EditorThemeUtil::applyThemeByName( EditorAppearanceConfig{}._themeName ), "the default theme token set is missing" );
                EditorThemeUtil::setDPIScale( probeScale );
                const EditorThemeConfig probeTheme = EditorThemeUtil::getActiveTheme();
                for ( uint32 applyIndex = 0; applyIndex < 3; ++applyIndex )
                {
                    EditorThemeUtil::applyTheme( probeTheme );
                }

                const ImGuiStyle  defaults;
                const ImGuiStyle& style = ImGui::GetStyle();
                (void)context.expect( style.DockingSeparatorSize == ImTrunc( defaults.DockingSeparatorSize * probeScale ),
                                      "re-applying the theme compounds the DPI scale into the docking separator size" );
                (void)context.expect( style.WindowBorderHoverPadding == ImTrunc( defaults.WindowBorderHoverPadding * probeScale ),
                                      "re-applying the theme compounds the DPI scale into the window border hover padding" );

                EditorThemeUtil::setDPIScale( savedScale );
                EditorThemeUtil::applyTheme( savedTheme );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // font.iconGlyphs: 아이콘 폰트가 본문 폰트에 합쳐졌는지 확인한다. 글리프를 찾지 못하면 ImGui 는 빈 상자를 그리고 로그 한 줄만 남긴다
            // ------------------------------------------------------------------------------
            /** @brief 글꼴 자료(합친 소스들)에 글리프가 있는지 — 구운 캐시(`ImFontBaked`)는 처음 그릴 때 채워지므로 그것을 보면 그리는 순서 · 속도에 따라 흔들린다(ImGui 1.92 동적 글꼴). */
            static bool hasGlyph( ImFont* pFont, uint32 codepoint )
            {
                return pFont != nullptr && pFont->IsGlyphInFont( static_cast<ImWchar>( codepoint ) );
            }

            static uint32 decodeFirstCodepoint( const utf8* pText )
            {
                uint32 codepoint{ 0 }; // ImTextCharFromUtf8 은 unsigned int* 를 받는다(uint32 와 같은 타입)
                ImTextCharFromUtf8( &codepoint, pText, nullptr );
                return codepoint;
            }

            static EditorSelfTestStep runIconFontHasGlyphs( EditorSelfTestContext& context )
            {
                ImFont* pFont = ImGui::GetFont();
                (void)context.expect( hasGlyph( pFont, decodeFirstCodepoint( SW_EDITOR_ICON( "Save" ) ) ), "editor icon font glyph kSave is missing" );
                (void)context.expect( hasGlyph( pFont, decodeFirstCodepoint( SW_EDITOR_ICON( "Missing" ) ) ), "editor icon font glyph kMissing is missing" );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // quickOpen.columnIgnoresTheIndex: Quick Open 의 이름 열은 파일 색인이 오기 전과 뒤가 같다 — 늦게 온 에셋 배지로 다시 재면 칠 때 열이 밀렸다(두 번 재발)
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runQuickOpenColumnIgnoresTheIndex( EditorSelfTestContext& context )
            {
                vector<EditorSearchItem> listTail;
                EditorSearchItem::appendCommands( listTail );
                EditorSearchItem::appendPanels( listTail );
                vector<EditorAssetIndexEntry> listEntry;
                for ( uint32 kindIndex = 0; kindIndex < EditorAssetTypeRegistry::getKindCount(); ++kindIndex )
                {
                    const EditorAssetTypeRegistration& kind  = EditorAssetTypeRegistry::getKindAt( kindIndex );
                    EditorAssetIndexEntry&             entry = listEntry.emplace_back();
                    entry._kind                              = kind.getType();
                    entry._category                          = kind._pDisplayName;
                    entry._title                             = "probe";
                }
                vector<EditorSearchItem> listIndexed;
                EditorSearchItem::appendAssets( listEntry, listIndexed );
                const float32 beforeIndex = QuickLauncherPopup::measureBadgeColumn( vector<EditorSearchItem>{}, listTail );
                const float32 afterIndex  = QuickLauncherPopup::measureBadgeColumn( listIndexed, listTail );
                (void)context.expect( beforeIndex > 0.0f, "the Quick Open badge column has no width" );
                (void)context.expect( beforeIndex == afterIndex, "the Quick Open name column moves when the asset index arrives" );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // widgets.*: 도움말 마커와 프로퍼티 행 라벨
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runHelpMarkerDrawsTheMarker( EditorSelfTestContext& context )
            {
                beginProbeWindow();
                EditorWidgets::drawHelpMarker( "help text" );
                const float32 markerWidth = ImGui::GetItemRectSize().x;
                (void)context.expect( markerWidth > 0.0f && isNear( markerWidth, ImGui::CalcTextSize( "(?)" ).x, 0.5f ), "drawHelpMarker does not draw the (?) marker" );
                ImGui::End();
                return EditorSelfTestStep::Done;
            }

            static EditorSelfTestStep runPropertyRowPlacesTheValueColumn( EditorSelfTestContext& context )
            {
                const float32 labelWidth = SW_THEME_METRIC( "Layout", "PropertyLabelWidth" ) * EditorThemeUtil::getDPIScale(); // 라벨 열은 테마 토큰이다
                beginProbeWindow();
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Label" ) );
                (void)context.expect( isNear( ImGui::GetCursorPosX(), labelWidth, 0.5f ), "the value column does not start at the label width" );
                const float32 expectedWidth = ImGui::GetContentRegionAvail().x - 1.0f;
                (void)context.expect( isNear( ImGui::CalcItemWidth(), expectedWidth, 1.0f ), "the value does not fill the rest of the row" );
                ImGui::TextUnformatted( "value" );
                ImGui::End();
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // panels.everyPanelDraws: 등록된 패널(에디터 확장 · 키트 패널 포함)을 하나씩 앞으로 꺼내 그 프레임에 창이 그려지는지 본다. 시나리오도 자체 테스트도 없는
            // 패널이 생겨도 한 번은 열려 그려진다 — 빈 상태로 열 때의 오류 로그 · 크래시를 시나리오 로그 게이트가 잡는다(언리얼 자동화의 "모든 에디터 열기" 연기 검사).
            // 열려 있지 않던 패널은 다시 닫는다. 패널마다 kStepsPerPanel 단계다(꺼내기 요청 → 정지 대기 → 확인). 앞으로 꺼낸 탭이 다른 탭을 가리므로
            // 순번을 맨 끝에 둔다 — 뒤에 도는 자체 테스트(콘솔 줄이 보이는지 보는 console.*)가 가려진 탭을 보지 않게.
            // ------------------------------------------------------------------------------
            struct EveryPanelTestState
            {
                static EditorSelfTestStep runEveryPanelDraws( EditorSelfTestContext& context )
                {
                    static constexpr uint32       kStepsPerPanel = 2; // 꺼내기 요청(뒤에 정지 대기) → 확인
                    EditorContext&                editorContext  = editor::getSubsystem<EditorContext>();
                    EditorPanelRegistrySubsystem& panels         = editorContext.getSubsystem<EditorPanelRegistrySubsystem>();
                    EveryPanelTestState&          probe          = context.getTestState<EveryPanelTestState>();
                    if ( context.getStepIndex() == 0 )
                    {
                        for ( const EditorPanelEntry& entry : panels.getPanels() )
                        {
                            if ( entry._pInstance != nullptr )
                                probe._listItem.push_back( EveryPanelTestState::Item{ entry._id, entry._title, entry._pInstance->isOpen() } );
                        }
                        if ( context.expect( probe._listItem.empty() == false, "no editor panel is registered" ) == false )
                            return EditorSelfTestStep::Done;
                    }
                    const uint32 itemIndex = context.getStepIndex() / kStepsPerPanel;
                    if ( itemIndex >= probe._listItem.size() )
                        return EditorSelfTestStep::Done;
                    const EveryPanelTestState::Item& item  = probe._listItem[itemIndex];
                    const uint32                     phase = context.getStepIndex() % kStepsPerPanel;
                    if ( phase == 0 )
                    {
                        editorContext.getSubsystem<EditorWorkspaceSubsystem>().requestOpenPanelByID( item._id );
                        return EditorSelfTestStep::WaitStable; // 도킹 · 첫 그리기 · 패널이 부른 에셋까지 — 프레임 수를 어림하지 않는다
                    }
                    // 앞으로 꺼낸 뒤 정지한 화면에 그 창이 그려졌다(지난 프레임에 살아 있고 그린 정점이 있다) — 탭 뒤에 숨거나 바인더가 틀려 다른 ImGui 컨텍스트로 가면 없다.
                    const ImGuiWindow*                       pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( item._title.c_str() ).c_str() );
                    const bool                               bDrew   = pWindow != nullptr && pWindow->LastFrameActive >= ImGui::GetFrameCount() - 1 && pWindow->DrawList->VtxBuffer.Size > 0;
                    StringBuilder<constant::buffer::kMax256> whatBuilder;
                    whatBuilder.appendFormat( "panel did not draw when brought to the front: %#", item._id );
                    const string what( whatBuilder.view() );
                    (void)context.expect( bDrew, what.c_str() );
                    if ( item._bWasOpen == false )
                        (void)panels.setPanelOpen( item._id, false ); // 닫히지 않으면(닫기 확인) 다음 테스트가 그 창을 본다 — 빈 상태로 연 패널은 미저장 편집이 없다
                    return EditorSelfTestStep::Continue;
                }

            private:
                struct Item
                {
                    string _id;
                    string _title;
                    bool   _bWasOpen{ false };
                };
                vector<Item> _listItem;
            };

            // ------------------------------------------------------------------------------
            // dock.corePanelsAreDocked: 영역을 밝힌 열린 패널(`EditorPanel::getDefaultDockSlot`)이 기본 배치에서 실제로 도킹됐는지 확인한다(열린 채 시작하는 도구 패널 포함)
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runCorePanelsAreDocked( EditorSelfTestContext& context )
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();

                uint32 checkedCount{ 0 };
                for ( const EditorPanelEntry& entry : editorContext.getSubsystem<EditorPanelRegistrySubsystem>().getPanels() )
                {
                    const bool bSkipPanel = entry._pInstance == nullptr || entry._pInstance->isOpen() == false || entry._pInstance->getDefaultDockSlot() == EditorDockSlot::Floating;
                    if ( bSkipPanel )
                        continue;
                    const ImGuiWindow* pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( entry._title.c_str() ).c_str() );
                    string             what{ "panel is not docked by the default layout: " };
                    what += entry._title;
                    (void)context.expect( pWindow != nullptr && pWindow->DockId != 0, what.c_str() );
                    ++checkedCount;
                }
                (void)context.expect( checkedCount > 0, "no docked panel was open" );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // dock.followsWindowSize: 창을 키우고 줄여도 메인 뷰포트가 클라이언트 크기를 따르고, 도크 노드가 화면 안에서 창에 대한 비율을 유지하는지 확인한다.
            // ImGui 는 중앙 노드 옆 노드에 마지막 픽셀 크기(SizeRef)를 그대로 준다. 맞추지 않으면 창을 줄일 때 옆 노드는 그대로이고 게임 뷰 쪽이 32 px 로 눌린다.
            // 게임 뷰 위의 Transform 바는 게임 뷰의 뷰포트 안에 남아야 한다. 넘치면 멀티 뷰포트가 OS 창으로 분리한다. 에디터 창은 최소 크기 밑으로 줄지 않는다.
            // ------------------------------------------------------------------------------
            struct DockResizeTestState
            {
                /**
                 * @brief 이번 프레임의 메인 뷰포트와 도크 노드를 검사합니다.
                 * @param bCompareShare false 이면 노드마다 창에 대한 비율을 기준으로 기록하고, true 이면 기록해 둔 기준과 비교합니다.
                 */
                static void expectDockFitsViewport( EditorSelfTestContext& context, const GenericWindow& window, bool bCompareShare )
                {
                    constexpr float32 kPixelTolerance = 1.0f;
                    constexpr float32 kShareTolerance = 0.03f;

                    const ImGuiViewport* pMain = ImGui::GetMainViewport();
                    (void)context.expect( isNear( pMain->Size.x, static_cast<float32>( window.getWidth() ), kPixelTolerance ) &&
                                              isNear( pMain->Size.y, static_cast<float32>( window.getHeight() ), kPixelTolerance ),
                                          "the main viewport does not match the window client size" );

                    const ImGuiDockNode* pRoot = EditorDockLayout::findMainDockspace();
                    if ( context.expect( pRoot != nullptr && pRoot->Size.x > 0.0f && pRoot->Size.y > 0.0f, "no main dockspace" ) == false )
                        return;

                    vector<const ImGuiDockNode*> listLeaf;
                    EditorDockLayout::collectVisibleLeaves( pRoot, listLeaf );
                    DockResizeTestState& probe = context.getTestState<DockResizeTestState>();
                    const ImVec2         workMax{ pMain->WorkPos.x + pMain->WorkSize.x, pMain->WorkPos.y + pMain->WorkSize.y };
                    for ( const ImGuiDockNode* pLeaf : listLeaf )
                    {
                        const bool bInside = pLeaf->Pos.x >= pMain->WorkPos.x - kPixelTolerance && pLeaf->Pos.y >= pMain->WorkPos.y - kPixelTolerance &&
                                             pLeaf->Pos.x + pLeaf->Size.x <= workMax.x + kPixelTolerance && pLeaf->Pos.y + pLeaf->Size.y <= workMax.y + kPixelTolerance;
                        (void)context.expect( bInside, "a dock node lies outside the main viewport" );

                        const float32 shareX = pLeaf->Size.x / pRoot->Size.x;
                        const float32 shareY = pLeaf->Size.y / pRoot->Size.y;
                        if ( bCompareShare == false )
                        {
                            probe._listShare.push_back( DockResizeTestState::NodeShare{ pLeaf->ID, shareX, shareY } );
                            continue;
                        }
                        for ( const DockResizeTestState::NodeShare& share : probe._listShare )
                        {
                            if ( share._id != pLeaf->ID )
                                continue;
                            (void)context.expect( isNear( share._shareX, shareX, kShareTolerance ) && isNear( share._shareY, shareY, kShareTolerance ),
                                                  "a dock node did not keep its share of the window - side panels kept their pixel size" );
                        }
                    }
                }
                static EditorSelfTestStep runDockFollowsWindowSize( EditorSelfTestContext& context )
                {
                    constexpr uint32 kMaxStabilitySteps = 60; // 크기 바꾸기가 닿기를 기다리는 시한(단계)
                    constexpr uint32 kWideWidth         = 1600;
                    constexpr uint32 kWideHeight        = 900;
                    constexpr uint32 kNarrowWidth       = 640; // 에디터 최소 크기보다 작다. 창은 최소 크기에서 멈춰야 한다
                    constexpr uint32 kNarrowHeight      = 360;

                    GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
                    if ( context.expect( pWindow != nullptr, "no active window" ) == false )
                        return EditorSelfTestStep::Done;

                    DockResizeTestState& probe     = context.getTestState<DockResizeTestState>();
                    const uint32         stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        probe._originalWidth  = pWindow->getWidth();
                        probe._originalHeight = pWindow->getHeight();
                        (void)context.expect( pWindow->setDisplayMode( WindowDisplayMode::Windowed, kWideWidth, kWideHeight ), "this platform cannot resize the window" );
                        return EditorSelfTestStep::Continue;
                    }
                    // 단계마다 크기 바꾸기가 다 닿을 때까지 기다린다(프레임 수를 어림하지 않는다). 시한을 넘기면 실패로 적고 다음 단계로 간다.
                    if ( isWindowSizeApplied( *pWindow ) == false && stepIndex - probe._phaseStartStep < kMaxStabilitySteps )
                        return EditorSelfTestStep::Continue;
                    (void)context.expect( isWindowSizeApplied( *pWindow ), "the window size did not reach the editor viewport and dockspace" );
                    probe._phaseStartStep = stepIndex;
                    ++probe._phase;
                    if ( probe._phase == 1 )
                    {
                        expectDockFitsViewport( context, *pWindow, false );
                        (void)pWindow->setDisplayMode( WindowDisplayMode::Windowed, kNarrowWidth, kNarrowHeight );
                        return EditorSelfTestStep::Continue;
                    }
                    if ( probe._phase == 2 )
                    {
                        expectDockFitsViewport( context, *pWindow, true );
                        expectTransformBarStaysInSceneView( context );
                        const uint32 minWidth  = pWindow->getMinimumClientWidth();
                        const uint32 minHeight = pWindow->getMinimumClientHeight();
                        (void)context.expect( minWidth > 0 && minHeight > 0, "the editor window has no minimum size" );
                        (void)context.expect( pWindow->getWidth() >= minWidth && pWindow->getHeight() >= minHeight, "the window shrank below the editor minimum size" );
                        (void)pWindow->setDisplayMode( WindowDisplayMode::Windowed, probe._originalWidth, probe._originalHeight );
                        return EditorSelfTestStep::Continue;
                    }

                    expectDockFitsViewport( context, *pWindow, true ); // 원래 크기로 돌려도 비율이 그대로여야 한다
                    return EditorSelfTestStep::Done;
                }

            private:
                struct NodeShare
                {
                    ImGuiID _id{ 0 };
                    float32 _shareX{ 0.0f };
                    float32 _shareY{ 0.0f };
                };
                vector<NodeShare> _listShare;
                uint32            _originalWidth{ 0 };
                uint32            _originalHeight{ 0 };
                uint32            _phase{ 0 };          ///< 0 = 넓게 요청, 1 = 넓은 크기 확인 뒤 좁게, 2 = 좁은 크기 확인 뒤 되돌림, 3 = 원래 크기 확인
                uint32            _phaseStartStep{ 0 }; ///< 지금 단계를 시작한 단계 번호(자리 잡기 시한을 센다)
            };

            /**
             * @brief 창 크기 바꾸기가 에디터에 다 닿았으면 true 입니다 — 주 뷰포트 크기가 창 클라이언트 크기와 같고 주 도크스페이스가 그 크기로 갱신됐다.
             * @details 크기 통보 → 다음 NewFrame 의 DisplaySize → 도크 갱신 순서로 반영된다. 예전에는 단계마다 3 프레임을 어림해 기다렸다.
             */
            static bool isWindowSizeApplied( const GenericWindow& window )
            {
                const ImGuiViewport* pMain  = ImGui::GetMainViewport();
                const ImGuiDockNode* pRoot  = EditorDockLayout::findMainDockspace();
                const float32        width  = static_cast<float32>( window.getWidth() );
                const float32        height = static_cast<float32>( window.getHeight() );
                return pRoot != nullptr && isNear( pMain->Size.x, width, 1.0f ) && isNear( pMain->Size.y, height, 1.0f ) && isNear( pRoot->Size.x, pMain->WorkSize.x, 1.0f ) &&
                       isNear( pRoot->Size.y, pMain->WorkSize.y, 1.0f );
            }

            static void expectTransformBarStaysInSceneView( EditorSelfTestContext& context )
            {
                constexpr float32  kPixelTolerance       = 1.0f;
                const ImGuiWindow* pSceneView            = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( SceneViewPanel::kPanelTitle ).c_str() );
                const ImGuiWindow* pBar                  = ImGui::FindWindowByName( "##EditorTransformBar" );
                const bool         bTransformBarNotDrawn = pSceneView == nullptr || pBar == nullptr || pBar->Active == false;
                if ( bTransformBarNotDrawn )
                    return; // 이번 프레임에 바를 그리지 않았다. 씬 뷰가 가려졌기 때문이다
                (void)context.expect( pBar->Viewport == pSceneView->Viewport, "the transform bar left the scene view's viewport (it became its own OS window)" );
                (void)context.expect( pBar->Pos.x >= pSceneView->Pos.x - kPixelTolerance &&
                                          pBar->Pos.x + pBar->Size.x <= pSceneView->Pos.x + pSceneView->Size.x + kPixelTolerance,
                                      "the transform bar is wider than the scene view" );
            }

            // ------------------------------------------------------------------------------
            // inspector.drawLeavesTheObjectAlone: 좁은 enum(CameraRole : uint8) 바로 뒤의 bool 을 인스펙터가 그리면서 건드리지 않는지 확인한다
            // ------------------------------------------------------------------------------
            struct InspectorTestState
            {
                static EditorSelfTestStep runInspectorDrawLeavesTheObjectAlone( EditorSelfTestContext& context )
                {
                    InspectorTestState& probe         = context.getTestState<InspectorTestState>();
                    EditorContext&      editorContext = editor::getSubsystem<EditorContext>();
                    if ( context.getStepIndex() == 0 )
                    {
                        GameObjectManager* pManager = getActiveManager( context );
                        if ( pManager == nullptr )
                            return EditorSelfTestStep::Done;
                        GameObject* pObj = pManager->createGameObject( hashed_string( "EditorSelfTestCamera" ) );
                        if ( context.expect( pObj != nullptr, "could not create the probe object" ) == false )
                            return EditorSelfTestStep::Done;
                        CameraComponent* pCamera = pObj->addComponent<CameraComponent>();
                        if ( context.expect( pCamera != nullptr, "could not add a camera" ) == false )
                            return EditorSelfTestStep::Done;
                        pCamera->setRole( CameraRole::Custom );
                        pCamera->setOrthographic( true );
                        const expected<string> before = ObjectStateSerializer::saveToXMLString( pObj, ObjectSaveOptions{ SerializePurpose::Snapshot } );
                        if ( context.expect( before.has_value(), "the probe object could not be saved" ) == false )
                            return EditorSelfTestStep::Done;
                        probe._objectID  = pObj->getObjectID();
                        probe._xmlBefore = *before;
                        (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<InspectorPanel>( true );
                        editorContext.getSubsystem<EditorWorkspaceSubsystem>().selectGameObject( pObj );
                        return EditorSelfTestStep::WaitStable; // 정지는 같은 배치를 두 번 연속 본 뒤라 인스펙터가 적어도 두 번 그렸다
                    }

                    GameObjectManager* pManager = editor::getActiveObjectManager();
                    GameObject*        pObj     = ( pManager != nullptr ) ? pManager->findGameObjectByID( probe._objectID ) : nullptr;
                    if ( context.expect( pObj != nullptr, "the probe object disappeared" ) )
                    {
                        const CameraComponent* pCamera = pObj->getComponent<CameraComponent>();
                        (void)context.expect( pCamera != nullptr && pCamera->getRole() == CameraRole::Custom, "the inspector changed the camera role" );
                        (void)context.expect( pCamera != nullptr && pCamera->isOrthographic(), "the inspector cleared the bool next to the enum" );
                        const expected<string> after = ObjectStateSerializer::saveToXMLString( pObj, ObjectSaveOptions{ SerializePurpose::Snapshot } );
                        (void)context.expect( after.has_value() && *after == probe._xmlBefore, "drawing the inspector changed the object" );
                    }
                    const ImGuiWindow* pInspector = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( InspectorPanel::kPanelTitle ).c_str() );
                    (void)context.expect( pInspector != nullptr && pInspector->Hidden == false, "the inspector was not drawn" );
                    destroyProbeObject( probe._objectID );
                    return EditorSelfTestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
                string _xmlBefore;
            };

            // ------------------------------------------------------------------------------
            // inspector.resetToDefault: 값을 기본값에서 바꾸면 행의 "기본값과 다름" 이 켜지고, Reset to Default 한 번(되돌리기 한 단계)이면 값이 돌아가 꺼진다
            // ------------------------------------------------------------------------------
            struct ResetToDefaultTestState
            {
                /** @brief 되돌리기 요청은 게임 단계가 적용한다. 적용될 때까지 프레임마다 보는 최대 단계 수입니다. */
                static constexpr uint32 kMaxWaitSteps = 30;
                /** @brief 실행 순서입니다(인스펙터 테스트 400 바로 뒤). */
                static constexpr uint32 kRunOrder = 410;

                static EditorSelfTestStep runResetToDefaultClearsTheModifiedMark( EditorSelfTestContext& context )
                {
                    ResetToDefaultTestState& probe = context.getTestState<ResetToDefaultTestState>();
                    CommandStack&            stack = editor::getSubsystem<CommandStack>();
                    if ( context.getStepIndex() == 0 )
                    {
                        GameObjectManager* pManager = getActiveManager( context );
                        if ( pManager == nullptr )
                            return EditorSelfTestStep::Done;
                        GameObject*      pObj    = pManager->createGameObject( hashed_string( "EditorSelfTestResetToDefault" ) );
                        CameraComponent* pCamera = pObj != nullptr ? pObj->addComponent<CameraComponent>() : nullptr;
                        if ( context.expect( pCamera != nullptr, "could not create the probe camera" ) == false )
                            return EditorSelfTestStep::Done;
                        probe._objectID              = pObj->getObjectID();
                        probe._componentID           = pCamera->getComponentID();
                        const PropertyValueRow* pRow = probe.gatherRow();
                        if ( context.expect( pRow != nullptr, "the grid has no Orthographic row" ) == false )
                            return probe.finish();
                        (void)context.expect( pRow->_bModified == SW_FALSE, "a freshly added camera is marked as differing from its default" );

                        pCamera->setOrthographic( pCamera->isOrthographic() == false );
                        pRow = probe.gatherRow();
                        if ( context.expect( pRow != nullptr && pRow->_bModified != SW_FALSE && pRow->_bCanReset != SW_FALSE, "changing the value did not mark the row as differing from its default" ) == false )
                            return probe.finish();
                        probe._undoIndexBefore = stack.getCurrentIndex();
                        probe._model.resetToDefault( pRow->_rowID );
                        probe._model.endFrame();
                        probe._model.endTarget();
                        return EditorSelfTestStep::Continue;
                    }

                    GameObjectManager*     pManager = editor::getActiveObjectManager();
                    GameObject*            pObj     = pManager != nullptr ? pManager->findGameObjectByID( probe._objectID ) : nullptr;
                    const CameraComponent* pCamera  = pObj != nullptr ? pObj->getComponent<CameraComponent>() : nullptr;
                    if ( context.expect( pCamera != nullptr, "the probe camera disappeared" ) == false )
                        return probe.finish();
                    const bool bApplied = pCamera->isOrthographic() == false && stack.getCurrentIndex() != probe._undoIndexBefore;
                    if ( bApplied == false && context.getStepIndex() < kMaxWaitSteps )
                        return EditorSelfTestStep::Continue;
                    (void)context.expect( pCamera->isOrthographic() == false, "Reset to Default did not bring the value back" );
                    (void)context.expect( stack.getCurrentIndex() == probe._undoIndexBefore + 1, "Reset to Default did not leave exactly one undo step" );
                    const PropertyValueRow* pRow = probe.gatherRow();
                    (void)context.expect( pRow != nullptr && pRow->_bModified == SW_FALSE, "the row still differs from its default after Reset to Default" );
                    return probe.finish();
                }

            private:
                /** @brief 프로브 카메라를 그리드 모델에 묶어 값 행을 모으고 Orthographic 행을 돌려줍니다. 묶지 못했거나 행이 없으면 nullptr 입니다(묶음은 다음 모음까지 남는다). */
                const PropertyValueRow* gatherRow()
                {
                    _model.endTarget();
                    if ( _model.beginTarget( EditorPropertyGridTarget::makeSceneTarget( EditorPropertyGridScope::MainScene, _objectID, _componentID ) ) == false )
                        return nullptr;
                    PropertyGridGatherParams params{};
                    params._window._bSkipOffscreen = SW_FALSE;
                    _model.gather( params, _state );
                    const hashed_string propName( "_bOrthographic" );
                    for ( uint32 index = 0; index < _state._rowCount; ++index )
                    {
                        const PropertyValueRow& row = _state._listRow[index];
                        if ( row._depth == 0 && row._propName == propName )
                            return &row;
                    }
                    return nullptr;
                }

                /** @brief 모델을 풀고 프로브 오브젝트를 지웁니다. */
                EditorSelfTestStep finish()
                {
                    _model.endTarget();
                    destroyProbeObject( _objectID );
                    return EditorSelfTestStep::Done;
                }

            private:
                PropertyGridViewModel _model; // 인스펙터와 같은 편집 모델 — 표시 · 되돌리기가 같은 길이다
                PropertyGridViewState _state;
                uint64                _objectID{ 0 };
                uint64                _componentID{ 0 };
                size_t                _undoIndexBefore{ 0 };
            };

            // ------------------------------------------------------------------------------
            // preview.materialHoldsOneReference: 머티리얼 미리보기는 머티리얼 하나에 참조 하나만 가진다. acquire 와 release 가 짝이 맞아야 한다
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runMaterialPreviewHoldsOneReference( EditorSelfTestContext& context )
            {
                constexpr const utf8* kFirstPath  = "engine/materials/benchtextured.material";
                constexpr const utf8* kSecondPath = "engine/materials/sprite2d.material";

                const MaterialCache& cache = editor::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
                if ( context.expect( cache.isCached( kFirstPath ) == false, "the first probe material is already held by something else" ) == false )
                    return EditorSelfTestStep::Done;

                EditorViewportPreview::applyMaterial( nullptr, kFirstPath );
                EditorViewportPreview::applyMaterial( nullptr, kFirstPath );
                (void)context.expect( cache.isCached( kFirstPath ), "the preview did not acquire the material" );
                EditorViewportPreview::applyMaterial( nullptr, kSecondPath );
                (void)context.expect( cache.isCached( kFirstPath ) == false, "switching the preview left a reference on the previous material" );
                (void)context.expect( cache.isCached( kSecondPath ), "the preview did not acquire the second material" );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // hierarchy.tagFilter: Hierarchy 의 `tag:` 필터가 태그 계층과 대소문자 규칙을 따라 오브젝트를 찾는지 확인한다
            // ------------------------------------------------------------------------------
            struct HierarchyTestState
            {
                static EditorSelfTestStep runHierarchyTagFilter( EditorSelfTestContext& context )
                {
                    // 단계마다 넣을 필터와, 그 필터를 넣은 앞 단계에서 그린 프레임에 보여야 할 루트 수다.
                    struct FilterCase
                    {
                        const utf8* _pFilter;
                        uint32      _expectedRootCount;
                    };
                    constexpr FilterCase kArrFilterCase[] = {
                        {        "tag:SwSelfTest", 1}, // 부모 태그로 자식 태그를 찾는다
                        {  "tag:swselftest.child", 1}, // 대소문자를 가리지 않는다
                        {"tag:SwSelfTest.Missing", 0}, // 없는 태그
                    };
                    constexpr uint32 kCaseCount = static_cast<uint32>( sizeof( kArrFilterCase ) / sizeof( kArrFilterCase[0] ) );

                    HierarchyTestState& probe         = context.getTestState<HierarchyTestState>();
                    EditorContext&      editorContext = editor::getSubsystem<EditorContext>();
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel* pHierarchy = editorContext.getSubsystem<EditorPanelRegistrySubsystem>().findPanel<HierarchyPanel>();
                    if ( context.expect( pHierarchy != nullptr, "no hierarchy panel" ) == false )
                        return EditorSelfTestStep::Done;

                    const uint32 stepIndex = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        GameObjectManager* pManager = getActiveManager( context );
                        if ( pManager == nullptr )
                            return EditorSelfTestStep::Done;
                        GameObject* pObj = pManager->createGameObject( hashed_string( "EditorSelfTestTagged" ) );
                        if ( context.expect( pObj != nullptr, "could not create the probe object" ) == false )
                            return EditorSelfTestStep::Done;
                        pObj->addTag( TagID::request( "SwSelfTest.Child" ) );
                        probe._objectID = pObj->getObjectID();
                    }
                    else
                    {
                        const FilterCase& previous = kArrFilterCase[stepIndex - 1];
                        string            what{ "unexpected number of roots for " };
                        what += previous._pFilter;
                        (void)context.expect( pHierarchy->getVisibleRootCount() == previous._expectedRootCount, what.c_str() );
                    }

                    if ( stepIndex < kCaseCount )
                    {
                        pHierarchy->setFilterText( kArrFilterCase[stepIndex]._pFilter );
                        return EditorSelfTestStep::Continue;
                    }

                    pHierarchy->setFilterText( "" );
                    destroyProbeObject( probe._objectID );
                    return EditorSelfTestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // ------------------------------------------------------------------------------
            // hierarchy.offscreenRootsKeepTheirPlace: 화면 밖의 접힌 루트를 빈 공간으로 대체해도 스크롤 길이가 같고, 맨 아래로 내리면 마지막 루트가 그려지는지 확인한다
            // ------------------------------------------------------------------------------
            struct OffscreenRowTestState
            {
                static EditorSelfTestStep runHierarchyOffscreenRootsKeepTheirPlace( EditorSelfTestContext& context )
                {
                    constexpr uint32 kRootCount = 300;

                    OffscreenRowTestState& probe         = context.getTestState<OffscreenRowTestState>();
                    EditorContext&         editorContext = editor::getSubsystem<EditorContext>();
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<HierarchyPanel>( true );
                    HierarchyPanel*    pHierarchy = editorContext.getSubsystem<EditorPanelRegistrySubsystem>().findPanel<HierarchyPanel>();
                    GameObjectManager* pManager   = editor::getActiveObjectManager();
                    if ( context.expect( pHierarchy != nullptr && pManager != nullptr, "no hierarchy panel or active scene" ) == false )
                        return EditorSelfTestStep::Done;

                    const uint32 stepIndex = context.getStepIndex();
                    ImGuiWindow* pTree     = findHierarchyTreeWindow();
                    bool         bDone     = false;
                    switch ( stepIndex )
                    {
                        case 0:
                        {
                            pHierarchy->setFilterText( "" );
                            for ( uint32 rowIndex = 0; rowIndex < kRootCount; ++rowIndex )
                            {
                                GameObject* pObj = pManager->createGameObject( hashed_string( "EditorSelfTestRow" ) );
                                if ( pObj != nullptr )
                                    probe._listObjectID.push_back( pObj->getObjectID() );
                            }
                            (void)context.expect( probe._listObjectID.size() == kRootCount, "could not create the probe rows" );
                            return EditorSelfTestStep::Continue;
                        }
                        case 1:
                        {
                            return EditorSelfTestStep::Continue; // 행이 모두 그려진(빈 공간 포함) 크기로 스크롤 길이가 정해지게 한다
                        }
                        case 2:
                        {
                            if ( context.expect( pTree != nullptr, "the hierarchy tree region was not found" ) == false )
                            {
                                bDone = true;
                                break;
                            }
                            (void)context.expect( pHierarchy->getDrawnRootCount() < pHierarchy->getVisibleRootCount(), "offscreen roots were drawn anyway" );
                            probe._scrollMaxWithSkip = pTree->ScrollMax.y;
                            pHierarchy->setOffscreenRowSkipEnabled( false );
                            return EditorSelfTestStep::Continue;
                        }
                        case 3:
                        {
                            return EditorSelfTestStep::Continue;
                        }
                        case 4:
                        {
                            // 빈 공간의 높이가 그린 행의 높이와 같아야 스크롤 길이가 같다. 다르면 스크롤이 튄다.
                            if ( pTree != nullptr )
                                (void)context.expect( isNear( pTree->ScrollMax.y, probe._scrollMaxWithSkip, 0.5f ), "skipped rows changed the scroll length" );
                            pHierarchy->setOffscreenRowSkipEnabled( true );
                            if ( pTree != nullptr )
                                ImGui::SetScrollY( pTree, pTree->ScrollMax.y ); // 맨 아래로 내린다. 다음 프레임에 반영된다
                            return EditorSelfTestStep::Continue;
                        }
                        case 5:
                        {
                            return EditorSelfTestStep::Continue;
                        }
                        default:
                        {
                            (void)context.expect( probe._listObjectID.empty() == false && pHierarchy->getLastDrawnRootID() == probe._listObjectID.back(),
                                                  "scrolled to the bottom, the last root was not drawn" );
                            (void)context.expect( pHierarchy->getDrawnRootCount() < pHierarchy->getVisibleRootCount(), "offscreen roots were drawn at the bottom" );
                            bDone = true;
                            break;
                        }
                    }
                    if ( bDone == false )
                        return EditorSelfTestStep::Continue;
                    pHierarchy->setOffscreenRowSkipEnabled( true );
                    if ( pTree != nullptr )
                        ImGui::SetScrollY( pTree, 0.0f );
                    for ( const uint64 objectID : probe._listObjectID )
                    {
                        destroyProbeObject( objectID );
                    }
                    return EditorSelfTestStep::Done;
                }

            private:
                vector<uint64> _listObjectID;
                float32        _scrollMaxWithSkip{ 0.0f };
            };

            /** @brief Hierarchy 트리 영역(자식 창 "##HierarchyTree")을 찾습니다. 없으면 nullptr 입니다. */
            static ImGuiWindow* findHierarchyTreeWindow()
            {
                const ImGuiContext* pImGui = ImGui::GetCurrentContext();
                if ( pImGui == nullptr )
                    return nullptr;
                for ( ImGuiWindow* pWindow : pImGui->Windows )
                {
                    const bool bHierarchyTreeWindow = pWindow != nullptr && pWindow->Name != nullptr && StringUtil::contains( pWindow->Name, "HierarchyTree" );
                    if ( bHierarchyTreeWindow )
                        return pWindow;
                }
                return nullptr;
            }

            // ------------------------------------------------------------------------------
            // sceneView.resizeEveryFrame: 씬 뷰 렌더 타깃을 프레임마다 다른 크기로 다시 만든다. 패널을 닫아도 두 뷰가 모두 안 보이면 씬 뷰 렌더 타깃에 그린다.
            // 해제한 ImGui 텍스처와 렌더 타깃은 그것을 그렸을 수 있는 마지막 프레임의 GPU 작업이 끝난 뒤에 해제해야 한다. 어기면 Vulkan 검증 레이어가
            // "사용 중인 디스크립터 세트 해제" 를 Error 로 남기고, 시나리오 로그 게이트가 그 줄로 진다(`selftests.scenario.xml` 이 Vulkan 에서도 돈다).
            // ------------------------------------------------------------------------------
            /** @brief 앞 단계가 보낸 씬 뷰 크기입니다(명령은 다음 UI 프레임의 타깃 값에 보인다). */
            struct SentSize
            {
                uint32 _width{ 0 };
                uint32 _height{ 0 };
            };

            static EditorSelfTestStep runSceneViewResizeEveryFrame( EditorSelfTestContext& context )
            {
                constexpr const utf8* kSceneViewPanelID = SceneViewPanel::kPanelID;
                constexpr uint32      kResizeFrameCount = 90;

                EditorContext& editorContext = editor::getSubsystem<EditorContext>();

                // 씬 뷰 패널은 닫아 둔다. 패널은 그리기 전에 자기 크기로 다시 맞추므로, 열어 두면 이 테스트가 바꾼 크기를 되돌리면서 이미 그린 텍스처를
                // 같은 프레임에 해제한다. 패널은 다음 프레임에 닫히므로 첫 단계는 닫기만 한다.
                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kSceneViewPanelID, false );
                    return EditorSelfTestStep::Continue;
                }
                if ( stepIndex > kResizeFrameCount )
                {
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kSceneViewPanelID, true );
                    return EditorSelfTestStep::Done;
                }

                // 패널과 같은 길로 크기를 보낸 뒤(명령 — 게임 스레드가 이 UI 프레임 뒤에 적용한다) 이 프레임이 받은 텍스처를 그린다. 이 프레임에 놓인 텍스처는 앞 프레임의 스냅샷만 그렸다.
                const uint32 width  = 256u + ( stepIndex % 2u ) * 64u;
                const uint32 height = 144u + ( stepIndex % 2u ) * 36u;
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitViewTarget( EditorViewKind::Scene, width, height ) );
                const EditorViewTargetState& view = editorContext.getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewKind::Scene );
                // 렌더 텍스처는 엔진이 렌더 쪽에서 만든다 — 요청한 크기는 다음 UI 프레임의 타깃 값에 보이고, 텍스처는 올라간 프레임부터 그린다(언리얼 `ResizeTarget` 과 같다).
                // 이 테스트가 지키는 것은 그리던 텍스처를 매 프레임 놓아도 안전하다는 것이다(놓기는 그리기 해제 큐가 그 프레임 뒤로 미룬다).
                SentSize& sent = context.getTestState<SentSize>();
                if ( sent._width != 0 )
                    (void)context.expect( view._requestedWidth == sent._width && view._requestedHeight == sent._height, "the scene view target was not requested at the size sent last frame" );
                sent._width  = width;
                sent._height = height;

                beginProbeWindow();
                if ( view._pTextureID != nullptr )
                    ImGui::Image( reinterpret_cast<ImTextureID>( view._pTextureID ), ImVec2{ static_cast<float32>( width ) * 0.5f, static_cast<float32>( height ) * 0.5f } );
                ImGui::End();
                return EditorSelfTestStep::Continue;
            }

            // ------------------------------------------------------------------------------
            // profiler.gpuMemoryTab: 프로파일러의 GPU Memory 탭이 추적기 테이블(항목, 바이트, 비율, 개수, 크기 모름)을 그리는지 확인한다
            // ------------------------------------------------------------------------------
            /** @brief 이 프레임에 그려진 테이블 중 첫 열이 `pFirstColumn` 이고 마지막 열이 `pLastColumn` 인 것을 찾습니다. 없으면 nullptr 입니다. */
            static ImGuiTable* findActiveTable( const utf8* pFirstColumn, const utf8* pLastColumn, int32 columnCount )
            {
                ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
                for ( int32 tableIndex = 0; tableIndex < imguiContext.Tables.GetMapSize(); ++tableIndex )
                {
                    ImGuiTable* pTable            = imguiContext.Tables.TryGetMapData( tableIndex );
                    const bool  bNotMatchingTable = pTable == nullptr || pTable->LastFrameActive != imguiContext.FrameCount || pTable->ColumnsCount != columnCount;
                    if ( bNotMatchingTable )
                        continue;
                    const string_view firstName{ ImGui::TableGetColumnName( pTable, 0 ) };
                    const string_view lastName{ ImGui::TableGetColumnName( pTable, columnCount - 1 ) };
                    if ( firstName == pFirstColumn && lastName == pLastColumn )
                        return pTable;
                }
                return nullptr;
            }

            /** @brief 이름이 `pTabName` 인 탭을 가진 탭 바를 찾아 그 탭을 다음 프레임에 선택하게 합니다. 찾으면 true 입니다. */
            static bool queueTabFocus( const utf8* pTabName )
            {
                ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
                for ( int32 barIndex = 0; barIndex < imguiContext.TabBars.GetMapSize(); ++barIndex )
                {
                    ImGuiTabBar* pTabBar = imguiContext.TabBars.TryGetMapData( barIndex );
                    if ( pTabBar == nullptr )
                        continue;
                    for ( ImGuiTabItem& tab : pTabBar->Tabs )
                    {
                        // 보이는 이름만 견준다 — `Display###display` 처럼 id 를 붙인 탭은 이름표 뒤에 `##` 부분이 붙어 저장된다.
                        const utf8* pName = ImGui::TabBarGetTabName( pTabBar, &tab );
                        if ( string_view( pName, static_cast<size_t>( ImGui::FindRenderedTextEnd( pName ) - pName ) ) != pTabName )
                            continue;
                        ImGui::TabBarQueueFocus( pTabBar, &tab );
                        return true;
                    }
                }
                return false;
            }

            static EditorSelfTestStep runProfilerGPUMemoryTabDrawsTheTracker( EditorSelfTestContext& context )
            {
                constexpr const utf8* kProfilerPanelID = ProfilerPanel::kPanelID;
                constexpr uint32      kMaxStepCount    = 30;

                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                if ( context.expect( editorContext.getSubsystem<EditorRenderViewSubsystem>().getRHIDevice() != nullptr, "no RHI device" ) == false )
                    return EditorSelfTestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kProfilerPanelID, true );
                    return EditorSelfTestStep::Continue;
                }

                // 탭은 선택한 다음 프레임에 그려진다. 테이블이 이 프레임에 그려졌으면 확인하고, 아니면 GPU Memory 탭을 다시 선택한다.
                const ImGuiTable* pTable = findActiveTable( "Kind", "Unknown Size", 5 );
                if ( pTable == nullptr && stepIndex < kMaxStepCount )
                {
                    (void)queueTabFocus( SW_LOCKEY( "EdSection", "GPUMemory" ) ); // 탭 글과 같은 키(문화권이 바뀌어도 같은 탭)
                    return EditorSelfTestStep::Continue;
                }
                (void)context.expect( pTable != nullptr, "the profiler GPU Memory tab never drew its tracker table" );
                const RHIMemoryTracker& tracker = editorContext.getSubsystem<EditorRenderViewSubsystem>().getRHIDevice()->getMemoryTracker();
                (void)context.expect( tracker.getTrackedBytes() > 0, "the GPU memory tracker is empty in a running editor" );
                (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kProfilerPanelID, false );
                return EditorSelfTestStep::Done;
            }

            /**
             * @brief 사용자 설정 창이 카테고리 탭마다 설정 테이블을 그리는지 확인합니다. 탭을 하나씩 선택하고 다음 프레임에 테이블이 그려졌는지 봅니다.
             * @details 창은 게임 메뉴 UI 가 호출할 바인딩 API 만 쓰므로, 모든 종류의 위젯(체크, 슬라이더, 콤보, 키)이 엔진 스키마로 한 번씩 그려진다.
             */
            // ------------------------------------------------------------------------------
            // dpi.monitorScaleFollows: 창 DPI 가 0.5 커지면(100 % 에서 150 %) 글자, 여백, 테마 배율이 함께 따르고, Windows 에서는 WM_DPICHANGED 로 창과 백버퍼가 권장 사각형을 따르는지 확인한다.
            // 실제 150 % 모니터를 대신하는 테스트다(이 PC 는 96 DPI). 글자 래스터의 선명도는 이 테스트로 확인할 수 없다. 끝나면 원래 DPI 와 창 크기로 되돌린다.
            // ------------------------------------------------------------------------------
            struct DPITestState
            {
                DPITestState()
                    : _pfnSavedDPIScale{ nullptr }
                    , _baseScale{ 1.0f }
                    , _fakeScale{ 1.5f }
#if defined( SW_PLATFORM_WINDOWS )
                    , _originalRect{}
                    , _suggestedRect{}
#endif
                    , _bFakeInstalled{ SW_FALSE }
                {
                }
                /** @brief 테스트가 어떻게 끝나든(시간 초과 · 실행 중단 포함) 콜백이 원래대로 돌아오도록 소멸자가 되돌립니다. 콜백은 이 객체가 있는 동안에만 걸려 있다. */
                ~DPITestState() { restorePlatformCallback(); }
                DPITestState( const DPITestState& )            = delete;
                DPITestState& operator=( const DPITestState& ) = delete;

                /** @brief ImGui 의 `Platform_GetWindowDpiScale` 자리에 거는 콜백입니다. 함수 포인터라 상태를 받지 못하므로 지금 도는 테스트의 프로브를 실행기에서 찾습니다. */
                static float32 fakeWindowDPIScale( ImGuiViewport* pViewport )
                {
                    (void)pViewport;
                    EditorSelfTestContext* pContext = EditorSelfTestRunner::findRunningContext();
                    const DPITestState*    pProbe   = pContext != nullptr ? pContext->findTestState<DPITestState>() : nullptr;
                    if ( pProbe == nullptr ) // 프로브가 사라지면 소멸자가 콜백을 되돌리므로, 걸려 있는 동안에는 항상 있다
                        ::sw::internal::reportMissingRequiredSubsystem( SW_FUNCTION_SIGNATURE );
                    return pProbe->_fakeScale;
                }
                static EditorSelfTestStep runDPIMonitorScaleFollows( EditorSelfTestContext& context )
                {
                    // 단계: 가짜 DPI 걸기 → 배율 확인 · 창 메시지 → 창 크기 확인 · 되돌리기 → 되돌아온 배율 확인. 사이마다 정지를 기다린다 — NewFrame 이 DPI 를 읽고 테마가 따르고
                    // 창 메시지가 리사이즈를 거치는 데 드는 프레임을 세지 않는다.
                    constexpr uint32 kCheckScaleStep  = 1;
                    constexpr uint32 kCheckWindowStep = 2;

                    DPITestState&    probe      = context.getTestState<DPITestState>();
                    ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
                    const uint32     stepIndex  = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        if ( ImGui::GetIO().ConfigDpiScaleFonts == false )
                            return EditorSelfTestStep::Done; // 배율을 직접 정한 실행(gv_editorUiScale)은 모니터를 따르지 않으므로 확인할 것이 없다
                        probe._baseScale = EditorThemeUtil::getDPIScale();
                        probe._fakeScale = probe._baseScale + 0.5f;
                        probe.installFake( platformIO, &fakeWindowDPIScale );
                        return EditorSelfTestStep::WaitStable; // NewFrame 이 뷰포트 DPI 를 다시 읽고, 다음 프레임에 테마가 따른다
                    }
                    if ( stepIndex == kCheckScaleStep )
                    {
                        // ScaleAllSizes 가 자르므로(ImTrunc) 비례식이 아니라 같은 규칙으로 잰다 - 배율이 1.04 인 화면(Xvfb)에서 6 은 그대로 6 이고 1.54 에서 9 다.
                        ImGuiStyle scaledStyle{};
                        scaledStyle.FramePadding.x = SW_THEME_METRIC( "Spacing", "FramePaddingX" ) * SW_THEME_METRIC( "Layout", "Density" );
                        scaledStyle.ScaleAllSizes( probe._fakeScale );
                        const float32 expectedPadding = scaledStyle.FramePadding.x;
                        (void)context.expect( isNear( ImGui::GetMainViewport()->DpiScale, probe._fakeScale, 0.001f ), "the main viewport did not take the window DPI" );
                        (void)context.expect( isNear( ImGui::GetStyle().FontScaleDpi, probe._fakeScale, 0.001f ), "fonts did not follow the window DPI" );
                        (void)context.expect( isNear( EditorThemeUtil::getDPIScale(), probe._fakeScale, 0.001f ), "the theme scale did not follow the window DPI" );
                        fixed_string<constant::buffer::kMax256> text;
                        formatstring( text.data(), text.capacity(), "%# - padding %# (expected %#)", "frame padding stayed at the old DPI while fonts grew", ImGui::GetStyle().FramePadding.x, expectedPadding );
                        (void)context.expect( isNear( ImGui::GetStyle().FramePadding.x, expectedPadding, 0.01f ), text.c_str() );
                        probe.restorePlatformCallback();
#if defined( SW_PLATFORM_WINDOWS )
                        // 창 쪽에는 OS 가 보내는 것과 같은 메시지(새 DPI 와 그 비율만큼 큰 권장 사각형)를 보낸다. SendMessage 로 보내야 하며, PostMessage 로 게시한 WM_DPICHANGED 는 창 프로시저에 닿지 않는다.
                        HWND hWnd = static_cast<HWND>( IImGuiPlatformBackend::tryGetViewportWin32Handle( ImGui::GetMainViewport() ) );
                        (void)context.expect( hWnd != nullptr, "the main viewport has no Win32 window handle" );
                        if ( hWnd != nullptr && GetWindowRect( hWnd, &probe._originalRect ) )
                        {
                            probe._suggestedRect        = probe._originalRect;
                            probe._suggestedRect.right  = probe._originalRect.left + static_cast<LONG>( static_cast<float32>( probe._originalRect.right - probe._originalRect.left ) * probe._fakeScale / probe._baseScale );
                            probe._suggestedRect.bottom = probe._originalRect.top + static_cast<LONG>( static_cast<float32>( probe._originalRect.bottom - probe._originalRect.top ) * probe._fakeScale / probe._baseScale );
                            SendMessageW( hWnd, WM_DPICHANGED, MAKEWPARAM( static_cast<WORD>( 96.0f * probe._fakeScale ), static_cast<WORD>( 96.0f * probe._fakeScale ) ), reinterpret_cast<LPARAM>( &probe._suggestedRect ) );
                        }
#endif
                        return EditorSelfTestStep::WaitStable;
                    }
                    if ( stepIndex == kCheckWindowStep )
                    {
#if defined( SW_PLATFORM_WINDOWS )
                        HWND           hWnd = static_cast<HWND>( IImGuiPlatformBackend::tryGetViewportWin32Handle( ImGui::GetMainViewport() ) );
                        RECT           client{};
                        EditorContext& editorContext         = editor::getSubsystem<EditorContext>();
                        const bool     bCanProbeWindowGrowth = hWnd != nullptr && GetClientRect( hWnd, &client ) && editorContext.getSubsystem<EditorRenderViewSubsystem>().getRHIDevice() != nullptr;
                        if ( bCanProbeWindowGrowth )
                        {
                            const IRHIDevice* pDevice    = editorContext.getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
                            const bool        bGrew      = ( probe._suggestedRect.right - probe._suggestedRect.left ) > ( probe._originalRect.right - probe._originalRect.left );
                            const bool        bMatchesBb = pDevice->getBackBufferWidth() == static_cast<uint32>( client.right ) &&
                                                    pDevice->getBackBufferHeight() == static_cast<uint32>( client.bottom );
                            RECT windowRect{};
                            (void)GetWindowRect( hWnd, &windowRect );
                            (void)context.expect( bGrew == false || ( windowRect.right - windowRect.left ) == ( probe._suggestedRect.right - probe._suggestedRect.left ),
                                                  "WM_DPICHANGED did not move the window to the suggested rectangle" );
                            (void)context.expect( bMatchesBb, "after WM_DPICHANGED the back buffer does not match the window client area" );
                            // 원래 창 크기와 DPI 로 되돌린다. 다음 테스트가 커진 창에서 실행되지 않게 하기 위해서다.
                            SendMessageW( hWnd, WM_DPICHANGED, MAKEWPARAM( static_cast<WORD>( 96.0f * probe._baseScale ), static_cast<WORD>( 96.0f * probe._baseScale ) ), reinterpret_cast<LPARAM>( &probe._originalRect ) );
                        }
#endif
                        return EditorSelfTestStep::WaitStable;
                    }
                    // 실제 DPI 로 돌아왔으므로 테마도 따라 돌아와야 한다. 모니터를 옮겼다가 돌아오는 것과 같다.
                    (void)context.expect( isNear( EditorThemeUtil::getDPIScale(), probe._baseScale, 0.001f ), "the theme scale did not follow the DPI back" );
                    return EditorSelfTestStep::Done;
                }

                void installFake( ImGuiPlatformIO& platformIO, float32 ( *pfnFake )( ImGuiViewport* ) )
                {
                    _pfnSavedDPIScale                     = platformIO.Platform_GetWindowDpiScale;
                    platformIO.Platform_GetWindowDpiScale = pfnFake;
                    _bFakeInstalled                       = SW_TRUE;
                }

                void restorePlatformCallback()
                {
                    if ( _bFakeInstalled == SW_FALSE )
                        return;
                    _bFakeInstalled = SW_FALSE;
                    if ( ImGui::GetCurrentContext() != nullptr ) // 에디터가 내려가며 ImGui 컨텍스트가 먼저 사라졌으면 되돌릴 곳도 없다
                        ImGui::GetPlatformIO().Platform_GetWindowDpiScale = _pfnSavedDPIScale;
                }

            private:
                float32 ( *_pfnSavedDPIScale )( ImGuiViewport* );
                float32 _baseScale;
                float32 _fakeScale; ///< 교체한 창 DPI. 현재 배율에 0.5 를 더한 값이며, 이 PC 가 이미 150 % 여도 바뀐다
#if defined( SW_PLATFORM_WINDOWS )
                RECT _originalRect;
                RECT _suggestedRect;
#endif
                uint8 _bFakeInstalled : 1; ///< 플랫폼 콜백을 `fakeWindowDPIScale` 로 바꿔 둔 동안 켜진다
            };

            static EditorSelfTestStep runUserSettingsPanelDrawsEveryTab( EditorSelfTestContext& context )
            {
                constexpr const utf8*  kPanelID      = UserSettingsPanel::kPanelID;
                EditorContext&         editorContext = editor::getSubsystem<EditorContext>();
                UserSettingsSubsystem& userSettings  = editor::getSubsystem<UserSettingsSubsystem>();
                if ( context.expect( userSettings.getCategories().empty() == false, "no user settings categories" ) == false )
                    return EditorSelfTestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, true );
                    return EditorSelfTestStep::WaitStable;
                }

                // 홀수 단계는 탭을 선택하고, 짝수 단계는 그 탭의 테이블이 이 프레임에 그려졌는지 확인한다.
                const vector<UserSettingCategoryDef>& listCategory  = userSettings.getCategories();
                const uint32                          categoryIndex = ( stepIndex - 1 ) / 2;
                if ( categoryIndex >= static_cast<uint32>( listCategory.size() ) )
                {
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, false );
                    return EditorSelfTestStep::Done;
                }
                if ( ( stepIndex % 2 ) == 1 )
                {
                    (void)context.expect( queueTabFocus( UserSettingsPanel::getCategoryLabel( listCategory[categoryIndex] ) ), "a user settings category tab is missing" );
                    return EditorSelfTestStep::Continue;
                }
                (void)context.expect( findActiveTable( "Setting", "Value", 2 ) != nullptr, "a user settings tab did not draw its table" );
                return EditorSelfTestStep::Continue;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_SELF_TEST( Palette, "theme.palette", 100, &EditorSelfTestCasesInternal::runPaletteFollowsTheTheme );
    SW_EDITOR_SELF_TEST( ThemeReapply, "theme.reapplyKeepsSizes", 110, &EditorSelfTestCasesInternal::runThemeReapplyKeepsSizes );
    SW_EDITOR_SELF_TEST( IconFont, "font.iconGlyphs", 140, &EditorSelfTestCasesInternal::runIconFontHasGlyphs );
    SW_EDITOR_SELF_TEST( QuickOpenColumn, "quickOpen.columnIgnoresTheIndex", 190, &EditorSelfTestCasesInternal::runQuickOpenColumnIgnoresTheIndex );
    SW_EDITOR_SELF_TEST( HelpMarker, "widgets.helpMarker", 200, &EditorSelfTestCasesInternal::runHelpMarkerDrawsTheMarker );
    SW_EDITOR_SELF_TEST( PropertyRow, "widgets.propertyRow", 210, &EditorSelfTestCasesInternal::runPropertyRowPlacesTheValueColumn );
    SW_EDITOR_SELF_TEST( CoreDock, "dock.corePanelsAreDocked", 300, &EditorSelfTestCasesInternal::runCorePanelsAreDocked );
    SW_EDITOR_SELF_TEST( EveryPanel, "panels.everyPanelDraws", 99000, &EditorSelfTestCasesInternal::EveryPanelTestState::runEveryPanelDraws );
    SW_EDITOR_SELF_TEST( DockResize, "dock.followsWindowSize", 310, &EditorSelfTestCasesInternal::DockResizeTestState::runDockFollowsWindowSize );
    SW_EDITOR_SELF_TEST( InspectorEnum, "inspector.drawLeavesTheObjectAlone", 400, &EditorSelfTestCasesInternal::InspectorTestState::runInspectorDrawLeavesTheObjectAlone );
    SW_EDITOR_SELF_TEST( InspectorResetToDefault, "inspector.resetToDefault", EditorSelfTestCasesInternal::ResetToDefaultTestState::kRunOrder,
                         &EditorSelfTestCasesInternal::ResetToDefaultTestState::runResetToDefaultClearsTheModifiedMark );
    SW_EDITOR_SELF_TEST( MaterialPreview, "preview.materialHoldsOneReference", 500, &EditorSelfTestCasesInternal::runMaterialPreviewHoldsOneReference );
    SW_EDITOR_SELF_TEST( HierarchyTag, "hierarchy.tagFilter", 600, &EditorSelfTestCasesInternal::HierarchyTestState::runHierarchyTagFilter );
    SW_EDITOR_SELF_TEST( HierarchyOffscreenRows, "hierarchy.offscreenRootsKeepTheirPlace", 610, &EditorSelfTestCasesInternal::OffscreenRowTestState::runHierarchyOffscreenRootsKeepTheirPlace );
    SW_EDITOR_SELF_TEST( SceneViewResize, "sceneView.resizeEveryFrame", 700, &EditorSelfTestCasesInternal::runSceneViewResizeEveryFrame );
    SW_EDITOR_SELF_TEST( ProfilerGPUMemory, "profiler.gpuMemoryTab", 800, &EditorSelfTestCasesInternal::runProfilerGPUMemoryTabDrawsTheTracker );
    SW_EDITOR_SELF_TEST( UserSettingsPanel, "userSettings.panelDrawsEveryTab", 900, &EditorSelfTestCasesInternal::runUserSettingsPanelDrawsEveryTab );
    SW_EDITOR_SELF_TEST( DPIMonitorScale, "dpi.monitorScaleFollows", 950, &EditorSelfTestCasesInternal::DPITestState::runDPIMonitorScaleFollows );
} // namespace sw::editor
