#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Editor/Shell/Backend/IImGuiPlatformBackend.h"
#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/Scene/EditorViewportPreview.h"
#include "Editor/Base/Config/EditorAppearanceConfig.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/Model/EditorSearchItem.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Unit/Editor/Shell/GUI/Popup/QuickSearchPopupTestAccess.h"
#include "Unit/Editor/Shell/GUI/Theme/EditorThemeUtilTestAccess.h"
#include "Unit/Editor/Shell/Widget/EditorStyleVarTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( EditorGUISelfTests )

    namespace
    {
        struct EditorGUISelfTestsInternal
        {
            static bool isSameColor( const Color& left, const Color& right )
            {
                return EditorSelfTestUtil::isNear( left._r, right._r, MathUtil::kLooseEpsilon ) && EditorSelfTestUtil::isNear( left._g, right._g, MathUtil::kLooseEpsilon ) && EditorSelfTestUtil::isNear( left._b, right._b, MathUtil::kLooseEpsilon ) &&
                       EditorSelfTestUtil::isNear( left._a, right._a, MathUtil::kLooseEpsilon );
            }

            static bool isSameRGB( const ImVec4& left, const Color& right )
            {
                return EditorSelfTestUtil::isNear( left.x, right._r, MathUtil::kLooseEpsilon ) && EditorSelfTestUtil::isNear( left.y, right._g, MathUtil::kLooseEpsilon ) && EditorSelfTestUtil::isNear( left.z, right._b, MathUtil::kLooseEpsilon );
            }

            // ------------------------------------------------------------------------------
            // theme.palette: 아직 쓰는 곳이 없는 팔레트 아홉 개를 확인한다. 창, 패널, 테두리 색, 액센트와 흐린 글자 색, 액센트 버튼과 헤더 색이다
            // ------------------------------------------------------------------------------
            static test::TestStep runPaletteFollowsTheTheme( test::TestStepContext& context )
            {
                const EditorThemeConfig savedTheme = EditorThemeUtil::getActiveTheme();
                bool                    bAnyPresetDiffers{ false };
                vector<string>          listThemeName;
                EditorThemeUtil::listThemes( listThemeName );
                (void)context.expect( listThemeName.size() >= 3, "fewer than three theme token sets were loaded (dark, light, high_contrast)" );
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
                    const bool   bBothFound     = pWindowBg != nullptr && pSavedWindowBg != nullptr;
                    if ( bBothFound && isSameColor( *pWindowBg, *pSavedWindowBg ) == false )
                        bAnyPresetDiffers = true;
                }
                (void)context.expect( bAnyPresetDiffers, "every preset has the same window colour - the palette getters prove nothing" );

                EditorSelfTestUtil::beginProbeWindow();
                const ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
                const int32         colorDepth   = imguiContext.ColorStack.Size;

                {
                    const ScopedEditorStyle accentButton = sw::editor::EditorThemeUtilTestAccess::pushAccentButton();
                    (void)context.expect( isSameRGB( ImGui::GetStyleColorVec4( ImGuiCol_Button ), SW_THEME_COLOR( "Base", "Accent" ) ), "pushAccentButton does not use the accent colour" );
                }
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "pushAccentButton scope does not balance" );

                {
                    const ScopedEditorStyle accentHeader = sw::editor::EditorThemeUtilTestAccess::pushAccentHeader();
                    (void)context.expect( isSameRGB( ImGui::GetStyleColorVec4( ImGuiCol_Header ), SW_THEME_COLOR( "Base", "Accent" ) ), "pushAccentHeader does not use the accent colour" );
                }
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "pushAccentHeader scope does not balance" );

                {
                    // 조건부로 넣은 값 · 범위 없이 넣은 값도 넣은 개수만큼 되돌린다
                    ScopedEditorStyle mixed;
                    mixed.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "Accent" ) } );
                    mixed.push( EditorStyleVar{ ImGuiStyleVar_ItemSpacing, EditorPx{ 1.0f }, EditorPx{ 1.0f } } );
                    // px 값은 DPI 배율을 곱해 넣고, 비율 값은 그대로 넣는다
                    constexpr float32 kHalfAlpha = 0.5f;
                    (void)context.expect( EditorSelfTestUtil::isNear( ImGui::GetStyle().ItemSpacing.x, EditorPx{ 1.0f }.toScreen(), MathUtil::kLooseEpsilon ), "EditorStyleVar does not apply the DPI scale to a px value" );
                    const ScopedEditorStyle::Pushed pushed = ScopedEditorStyle::pushDetached( {
                                                                                                { ImGuiCol_Border, SW_THEME_COLOR( "Base", "Accent" ) }
                    },
                                                                                              { { ImGuiStyleVar_FrameRounding, EditorPx{ 2.0f } }, sw::editor::EditorStyleVarTestAccess::ratio( ImGuiStyleVar_Alpha, kHalfAlpha ) } );
                    (void)context.expect( EditorSelfTestUtil::isNear( ImGui::GetStyle().Alpha, kHalfAlpha, MathUtil::kLooseEpsilon ), "EditorStyleVar::ratio scales a unitless value" );
                    ScopedEditorStyle::popDetached( pushed );
                }
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "ScopedEditorStyle push / pushDetached do not balance" );

                EditorThemeUtil::textAccent( "accent" );
                (void)context.expect( ImGui::GetItemRectSize().x > 0.0f, "textAccent drew nothing" );
                EditorThemeUtil::textMuted( "muted" );
                (void)context.expect( ImGui::GetItemRectSize().x > 0.0f, "textMuted drew nothing" );
                (void)context.expect( imguiContext.ColorStack.Size == colorDepth, "textAccent/textMuted leave a colour pushed" );
                ImGui::End();

                EditorThemeUtil::applyTheme( savedTheme );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // theme.reapplyKeepsSizes: 1 이 아닌 DPI 에서 테마를 거듭 적용해도, 테마가 적지 않는 크기(도킹 구분선, 테두리 호버 여백)는 기본값에 배율을 한 번만 곱한 값이다
            // ------------------------------------------------------------------------------
            static test::TestStep runThemeReapplyKeepsSizes( test::TestStepContext& context )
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
                return test::TestStep::Done;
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

            static test::TestStep runIconFontHasGlyphs( test::TestStepContext& context )
            {
                ImFont* pFont = ImGui::GetFont();
                (void)context.expect( hasGlyph( pFont, decodeFirstCodepoint( SW_EDITOR_ICON( "Save" ) ) ), "editor icon font glyph kSave is missing" );
                (void)context.expect( hasGlyph( pFont, decodeFirstCodepoint( SW_EDITOR_ICON( "Missing" ) ) ), "editor icon font glyph kMissing is missing" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // quickOpen.columnIgnoresTheIndex: Quick Open 의 이름 열은 파일 색인이 오기 전과 뒤가 같다 — 늦게 온 에셋 배지로 다시 재면 칠 때 열이 밀렸다(두 번 재발)
            // ------------------------------------------------------------------------------
            static test::TestStep runQuickOpenColumnIgnoresTheIndex( test::TestStepContext& context )
            {
                vector<EditorSearchItem> listTail;
                EditorSearchItem::appendCommands( listTail );
                EditorSearchItem::appendPanels( listTail );
                vector<EditorAssetIndexEntry> listEntry;
                for ( uint32 typeIndex = 0; typeIndex < EditorAssetTypeRegistry::getTypeCount(); ++typeIndex )
                {
                    const EditorAssetTypeRegistration& type  = EditorAssetTypeRegistry::getTypeAt( typeIndex );
                    EditorAssetIndexEntry&             entry = listEntry.emplace_back();
                    entry._type                              = type.getType();
                    entry._category                          = type._pDisplayName;
                    entry._title                             = "probe";
                }
                vector<EditorSearchItem> listIndexed;
                EditorSearchItem::appendAssets( listEntry, listIndexed );
                const float32 beforeIndex = sw::editor::QuickSearchPopupTestAccess::measureBadgeColumn( vector<EditorSearchItem>{}, listTail );
                const float32 afterIndex  = sw::editor::QuickSearchPopupTestAccess::measureBadgeColumn( listIndexed, listTail );
                (void)context.expect( beforeIndex > 0.0f, "the Quick Open badge column has no width" );
                (void)context.expect( beforeIndex == afterIndex, "the Quick Open name column moves when the asset index arrives" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // widgets.*: 도움말 마커와 프로퍼티 행 라벨
            // ------------------------------------------------------------------------------
            static test::TestStep runHelpMarkerDrawsTheMarker( test::TestStepContext& context )
            {
                EditorSelfTestUtil::beginProbeWindow();
                EditorWidgets::drawHelpMarker( "help text" );
                const float32 markerWidth = ImGui::GetItemRectSize().x;
                (void)context.expect( markerWidth > 0.0f && EditorSelfTestUtil::isNear( markerWidth, ImGui::CalcTextSize( SW_EDITOR_ICON( "Help" ) ).x, 0.5f ), "drawHelpMarker does not draw the Help icon marker" );
                ImGui::End();
                return test::TestStep::Done;
            }

            // 위 32 비트만 다른 64 비트 id(오브젝트 · 컴포넌트 id)는 다른 위젯 id 다 — `int32` 로 줄여 넣으면 두 줄이 같은 id 가 되어 한쪽 클릭 · 펼침이 다른 쪽에 간다.
            static test::TestStep runIDScopeKeepsUpperBits( test::TestStepContext& context )
            {
                EditorSelfTestUtil::beginProbeWindow();
                ImGuiID lowID  = 0;
                ImGuiID highID = 0;
                {
                    const ScopedEditorID idScope( uint64{ 7 } );
                    lowID = ImGui::GetID( "row" );
                }
                {
                    const ScopedEditorID idScope( ( uint64{ 1 } << 32 ) | uint64{ 7 } );
                    highID = ImGui::GetID( "row" );
                }
                (void)context.expect( lowID != highID, "64-bit ids that differ only in the upper 32 bits get the same widget id" );
                ImGui::End();
                return test::TestStep::Done;
            }

            static test::TestStep runPropertyRowPlacesTheValueColumn( test::TestStepContext& context )
            {
                const float32 labelWidth = SW_THEME_METRIC( "Layout", "PropertyLabelWidth" ) * EditorThemeUtil::getDPIScale(); // 라벨 열은 테마 토큰이다
                EditorSelfTestUtil::beginProbeWindow();
                // 테스트 소스는 글 수집이 건너뛰므로 배포 코드가 표에 올린 키를 빌려 쓴다
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Name" ) );
                (void)context.expect( EditorSelfTestUtil::isNear( ImGui::GetCursorPosX(), labelWidth, 0.5f ), "the value column does not start at the label width" );
                const float32 expectedWidth = ImGui::GetContentRegionAvail().x - 1.0f;
                (void)context.expect( EditorSelfTestUtil::isNear( ImGui::CalcItemWidth(), expectedWidth, 1.0f ), "the value does not fill the rest of the row" );
                ImGui::TextUnformatted( "value" );
                ImGui::End();
                return test::TestStep::Done;
            }

            // 경로 칸의 아이콘 기록(감시 값 `Editor.AssetTypeIconShown`)은 아는 종류만 센다 — 빈 칸의 일반 파일 아이콘도 세던 때는 빈 Startup Scene 칸만 보고 ui_audit 이 통과했다.
            static test::TestStep runAssetTypeIconCountsKnownTypes( test::TestStepContext& context )
            {
                EditorSelfTestUtil::beginProbeWindow();
                const bool bDrawnElsewhere = EditorWidgets::wasAssetTypeIconDrawnRecently(); // 열려 있는 다른 패널의 경로 칸
                EditorWidgets::drawAssetTypeIcon( {} );
                ImGui::NewLine();
                EditorWidgets::drawAssetTypeIcon( "common/a.no_such_extension" );
                ImGui::NewLine();
                (void)context.expect( EditorWidgets::wasAssetTypeIconDrawnRecently() == bDrawnElsewhere, "an empty path or an unknown type counts as a drawn asset type icon" );
                EditorWidgets::drawAssetTypeIcon( "engine/materials/default/bench_textured.material" );
                ImGui::NewLine();
                (void)context.expect( EditorWidgets::wasAssetTypeIconDrawnRecently(), "the icon of a known asset type was not recorded" );
                ImGui::End();
                return test::TestStep::Done;
            }

            // 빈 상태 그림의 기록(감시 값 `Editor.EmptyStateIconShown`)은 그린 창에만 남는다 — 자식 창 안에 그려도 그 패널 창이고, 다른 창은 아니다.
            static test::TestStep runEmptyStateIconBelongsToItsWindow( test::TestStepContext& context )
            {
                EditorSelfTestUtil::beginProbeWindow();
                const uint32 windowID = EditorChrome::getCurrentWindowID();
                (void)context.expect( EditorWidgets::wasEmptyStateIconDrawnRecently( windowID ) == false, "the probe window already has an empty-state icon" );
                {
                    const float32           side  = ImGui::GetTextLineHeightWithSpacing() * 16.0f; // 그림을 두는 넉넉한 영역 — 프로브 창은 px 고정이라 UI 배율이 크면 모자란다
                    const ScopedEditorChild child = EditorWidgets::beginChild( "##emptyStateProbe", EditorSize::measured( side, side ) );
                    (void)EditorWidgets::drawEmptyState( SW_EDITOR_ICON( "File" ), "empty", nullptr );
                }
                (void)context.expect( EditorWidgets::wasEmptyStateIconDrawnRecently( windowID ), "the empty-state icon inside a child window was not recorded for its panel window" );
                (void)context.expect( EditorWidgets::wasEmptyStateIconDrawnRecently( windowID + 1 ) == false, "the empty-state icon counts for another window" );
                ImGui::End();
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // panels.everyPanelDraws: 등록된 패널(에디터 확장 · 키트 패널 포함)을 하나씩 앞으로 꺼내 그 프레임에 창이 그려지는지 본다. 시나리오도 자체 테스트도 없는
            // 패널이 생겨도 한 번은 열려 그려진다 — 빈 상태로 열 때의 오류 로그 · 크래시를 시나리오 로그 게이트가 잡는다(언리얼 자동화의 "모든 에디터 열기" 연기 검사).
            // 열려 있지 않던 패널은 다시 닫는다. 단계 하나가 앞 패널을 확인 · 닫고 다음 패널의 꺼내기를 요청한 뒤 정지를 기다린다(패널마다 정지 대기 한 번).
            // 확인과 다음 꺼내기를 다른 단계로 나누면 패널마다 프레임 하나가 더 들고, 패널이 수십 개라 케이스가 체인 시한의 큰 몫을 먹었다.
            // 앞으로 꺼낸 탭이 다른 탭을 가리므로 순번을 맨 끝에 둔다 — 뒤에 도는 자체 테스트(콘솔 줄이 보이는지 보는 console.*)가 가려진 탭을 보지 않게.
            // ------------------------------------------------------------------------------
            struct EveryPanelTestState
            {
                static test::TestStep runEveryPanelDraws( test::TestStepContext& context )
                {
                    EditorPanelCollectionSubsystem& panels    = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>();
                    EveryPanelTestState&          testState     = context.getTestState<EveryPanelTestState>();
                    const uint32                  stepIndex = context.getStepIndex();
                    if ( stepIndex > testState._listItem.size() )
                        return test::TestStep::Done;
                    if ( stepIndex == 0 )
                    {
                        for ( const EditorPanelCollectionSubsystem::Entry& entry : panels.getPanels() )
                        {
                            if ( entry._pInstance != nullptr )
                                testState._listItem.push_back( EveryPanelTestState::Item{ entry._id, entry._title, entry._pInstance->isOpen() } );
                        }
                        if ( context.expect( testState._listItem.empty() == false, "no editor panel is registered" ) == false )
                            return test::TestStep::Done;
                    }
                    else
                    {
                        // 앞으로 꺼낸 뒤 정지한 화면에 그 창이 그려졌다(지난 프레임에 살아 있고 그린 정점이 있다) — 탭 뒤에 숨거나 바인더가 틀려 다른 ImGui 컨텍스트로 가면 없다.
                        const EveryPanelTestState::Item& shown   = testState._listItem[stepIndex - 1];
                        const ImGuiWindow*               pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( shown._title.c_str() ).c_str() );
                        const bool                       bDrew   = pWindow != nullptr && pWindow->LastFrameActive >= ImGui::GetFrameCount() - 1 && pWindow->DrawList->VtxBuffer.Size > 0;
                        if ( bDrew == false )
                        {
                            // 실패 글은 진 패널에서만 짓는다 - 통과하는 패널마다(수십 개) 서식 · 문자열 할당을 하지 않는다
                            StringBuilder<constant::buffer::kMax256> whatBuilder;
                            whatBuilder.appendFormat( "panel did not draw when brought to the front: %#", shown._id );
                            (void)context.expect( false, whatBuilder.toString().c_str() );
                        }
                        if ( shown._bWasOpen == false )
                            (void)panels.setPanelOpen( shown._id, false ); // 닫히지 않으면(닫기 확인) 다음 테스트가 그 창을 본다 — 빈 상태로 연 패널은 미저장 편집이 없다
                    }
                    if ( stepIndex == testState._listItem.size() )
                        return test::TestStep::Continue; // 마지막 패널을 닫은 프레임을 그린 뒤 끝낸다
                    editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().requestOpenPanelByID( testState._listItem[stepIndex]._id );
                    return test::TestStep::WaitStable; // 도킹 · 첫 그리기 · 패널이 부른 에셋까지 — 프레임 수를 어림하지 않는다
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
            static test::TestStep runCorePanelsAreDocked( test::TestStepContext& context )
            {

                uint32 checkedCount{ 0 };
                for ( const EditorPanelCollectionSubsystem::Entry& entry : editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().getPanels() )
                {
                    const bool bSkipPanel = entry._pInstance == nullptr || entry._pInstance->isOpen() == false || entry._pInstance->getDefaultDockSlot() == EditorDockSlot::Floating;
                    if ( bSkipPanel )
                        continue;
                    const ImGuiWindow* pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( entry._title.c_str() ).c_str() );
                    if ( pWindow == nullptr || pWindow->DockId == 0 )
                    {
                        string what{ "panel is not docked by the default layout: " };
                        what += entry._title;
                        (void)context.expect( false, what.c_str() );
                    }
                    ++checkedCount;
                }
                (void)context.expect( checkedCount > 0, "no docked panel was open" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // preview.materialHoldsOneReference: 머티리얼 미리보기는 머티리얼 하나에 참조 하나만 가진다. acquire 와 release 가 짝이 맞아야 한다
            // ------------------------------------------------------------------------------
            static test::TestStep runMaterialPreviewHoldsOneReference( test::TestStepContext& context )
            {
                constexpr const utf8* kFirstPath  = "engine/materials/default/bench_textured.material";
                constexpr const utf8* kSecondPath = "engine/materials/sprite/sprite_2d.material";

                MaterialCache& cache = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
                (void)cache.collectUnused( 0 ); // 놓인 채 유예 중인 항목은 쥔 쪽이 없는 것이다
                if ( context.expect( cache.isCached( kFirstPath ) == false, "the first probe material is already held by something else" ) == false )
                    return test::TestStep::Done;

                EditorViewportPreview::applyMaterial( nullptr, kFirstPath );
                EditorViewportPreview::applyMaterial( nullptr, kFirstPath );
                (void)context.expect( cache.isCached( kFirstPath ), "the preview did not acquire the material" );
                EditorViewportPreview::applyMaterial( nullptr, kSecondPath );
                (void)cache.collectUnused( 0 );
                (void)context.expect( cache.isCached( kFirstPath ) == false, "switching the preview left a reference on the previous material" );
                (void)context.expect( cache.isCached( kSecondPath ), "the preview did not acquire the second material" );
                return test::TestStep::Done;
            }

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
                    test::TestStepContext* pContext = test::TestStepContext::findRunningStepContext();
                    const DPITestState*    pTestState   = pContext != nullptr ? pContext->findTestState<DPITestState>() : nullptr;
                    return ::sw::internal::LowLevelReportUtil::requireNonNull( pTestState, SW_FUNCTION_SIGNATURE )._fakeScale; // 프로브가 사라지면 소멸자가 콜백을 되돌리므로, 걸려 있는 동안에는 항상 있다
                }
                static test::TestStep runDPIMonitorScaleFollows( test::TestStepContext& context )
                {
                    // 단계: 가짜 DPI 걸기 → 배율 확인 · 창 메시지 → 창 크기 확인 · 되돌리기 → 되돌아온 배율 확인. 사이마다 정지를 기다린다 — NewFrame 이 DPI 를 읽고 테마가 따르고
                    // 창 메시지가 리사이즈를 거치는 데 드는 프레임을 세지 않는다.
                    constexpr uint32 kCheckScaleStep  = 1;
                    constexpr uint32 kCheckWindowStep = 2;

                    DPITestState&    testState      = context.getTestState<DPITestState>();
                    ImGuiPlatformIO& platformIO = ImGui::GetPlatformIO();
                    const uint32     stepIndex  = context.getStepIndex();
                    if ( stepIndex == 0 )
                    {
                        if ( ImGui::GetIO().ConfigDpiScaleFonts == false )
                            return test::TestStep::Done; // 배율을 직접 정한 실행(gv_editorUiScale)은 모니터를 따르지 않으므로 확인할 것이 없다
                        testState._baseScale = EditorThemeUtil::getDPIScale();
                        testState._fakeScale = testState._baseScale + 0.5f;
                        testState.installFake( platformIO, &fakeWindowDPIScale );
                        return test::TestStep::WaitStable; // NewFrame 이 뷰포트 DPI 를 다시 읽고, 다음 프레임에 테마가 따른다
                    }
                    if ( stepIndex == kCheckScaleStep )
                    {
                        // ScaleAllSizes 가 자르므로(ImTrunc) 비례식이 아니라 같은 규칙으로 잰다 - 배율이 1.04 인 화면(Xvfb)에서 6 은 그대로 6 이고 1.54 에서 9 다.
                        ImGuiStyle scaledStyle{};
                        scaledStyle.FramePadding.x = SW_THEME_METRIC( "Spacing", "FramePaddingX" ) * SW_THEME_METRIC( "Layout", "Density" );
                        scaledStyle.ScaleAllSizes( testState._fakeScale );
                        const float32 expectedPadding = scaledStyle.FramePadding.x;
                        (void)context.expect( EditorSelfTestUtil::isNear( ImGui::GetMainViewport()->DpiScale, testState._fakeScale, 0.001f ), "the main viewport did not take the window DPI" );
                        (void)context.expect( EditorSelfTestUtil::isNear( ImGui::GetStyle().FontScaleDpi, testState._fakeScale, 0.001f ), "fonts did not follow the window DPI" );
                        (void)context.expect( EditorSelfTestUtil::isNear( EditorThemeUtil::getDPIScale(), testState._fakeScale, 0.001f ), "the theme scale did not follow the window DPI" );
                        fixed_string<constant::buffer::kMax256> text;
                        formatstring( text, "%# - padding %# (expected %#)", "frame padding stayed at the old DPI while fonts grew", ImGui::GetStyle().FramePadding.x, expectedPadding );
                        (void)context.expect( EditorSelfTestUtil::isNear( ImGui::GetStyle().FramePadding.x, expectedPadding, 0.01f ), text.c_str() );
                        testState.restorePlatformCallback();
#if defined( SW_PLATFORM_WINDOWS )
                        // 창 쪽에는 OS 가 보내는 것과 같은 메시지(새 DPI 와 그 비율만큼 큰 권장 사각형)를 보낸다. SendMessage 로 보내야 하며, PostMessage 로 게시한 WM_DPICHANGED 는 창 프로시저에 닿지 않는다.
                        HWND hWnd = static_cast<HWND>( IImGuiPlatformBackend::tryGetViewportWin32Handle( ImGui::GetMainViewport() ) );
                        (void)context.expect( hWnd != nullptr, "the main viewport has no Win32 window handle" );
                        if ( hWnd != nullptr && GetWindowRect( hWnd, &testState._originalRect ) )
                        {
                            testState._suggestedRect        = testState._originalRect;
                            testState._suggestedRect.right  = testState._originalRect.left + static_cast<LONG>( static_cast<float32>( testState._originalRect.right - testState._originalRect.left ) * testState._fakeScale / testState._baseScale );
                            testState._suggestedRect.bottom = testState._originalRect.top + static_cast<LONG>( static_cast<float32>( testState._originalRect.bottom - testState._originalRect.top ) * testState._fakeScale / testState._baseScale );
                            SendMessageW( hWnd, WM_DPICHANGED, MAKEWPARAM( static_cast<WORD>( 96.0f * testState._fakeScale ), static_cast<WORD>( 96.0f * testState._fakeScale ) ), reinterpret_cast<LPARAM>( &testState._suggestedRect ) );
                        }
#endif
                        return test::TestStep::WaitStable;
                    }
                    if ( stepIndex == kCheckWindowStep )
                    {
#if defined( SW_PLATFORM_WINDOWS )
                        HWND       hWnd = static_cast<HWND>( IImGuiPlatformBackend::tryGetViewportWin32Handle( ImGui::GetMainViewport() ) );
                        RECT       client{};
                        const bool bCanProbeWindowGrowth = hWnd != nullptr && GetClientRect( hWnd, &client ) && editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice() != nullptr;
                        if ( bCanProbeWindowGrowth )
                        {
                            const IRHIDevice* pDevice    = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
                            const bool        bGrew      = ( testState._suggestedRect.right - testState._suggestedRect.left ) > ( testState._originalRect.right - testState._originalRect.left );
                            const bool        bMatchesBb = pDevice->getBackBufferExtent() == RHILogicalExtent{ static_cast<uint32>( client.right ), static_cast<uint32>( client.bottom ) };
                            RECT              windowRect{};
                            (void)GetWindowRect( hWnd, &windowRect );
                            (void)context.expect( bGrew == false || ( windowRect.right - windowRect.left ) == ( testState._suggestedRect.right - testState._suggestedRect.left ),
                                                  "WM_DPICHANGED did not move the window to the suggested rectangle" );
                            (void)context.expect( bMatchesBb, "after WM_DPICHANGED the back buffer does not match the window client area" );
                            // 원래 창 크기와 DPI 로 되돌린다. 다음 테스트가 커진 창에서 실행되지 않게 하기 위해서다.
                            SendMessageW( hWnd, WM_DPICHANGED, MAKEWPARAM( static_cast<WORD>( 96.0f * testState._baseScale ), static_cast<WORD>( 96.0f * testState._baseScale ) ), reinterpret_cast<LPARAM>( &testState._originalRect ) );
                        }
#endif
                        return test::TestStep::WaitStable;
                    }
                    // 실제 DPI 로 돌아왔으므로 테마도 따라 돌아와야 한다. 모니터를 옮겼다가 돌아오는 것과 같다.
                    (void)context.expect( EditorSelfTestUtil::isNear( EditorThemeUtil::getDPIScale(), testState._baseScale, 0.001f ), "the theme scale did not follow the DPI back" );
                    return test::TestStep::Done;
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
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( EditorGUISelfTests )

    SW_EDITOR_SELF_TEST( theme, palette, &EditorGUISelfTestsInternal::runPaletteFollowsTheTheme )
    SW_EDITOR_SELF_TEST( theme, reapplyKeepsSizes, &EditorGUISelfTestsInternal::runThemeReapplyKeepsSizes )
    SW_EDITOR_SELF_TEST( font, iconGlyphs, &EditorGUISelfTestsInternal::runIconFontHasGlyphs )
    SW_EDITOR_SELF_TEST( quickOpen, columnIgnoresTheIndex, &EditorGUISelfTestsInternal::runQuickOpenColumnIgnoresTheIndex )
    SW_EDITOR_SELF_TEST( widgets, helpMarker, &EditorGUISelfTestsInternal::runHelpMarkerDrawsTheMarker )
    SW_EDITOR_SELF_TEST( widgets, propertyRow, &EditorGUISelfTestsInternal::runPropertyRowPlacesTheValueColumn )
    SW_EDITOR_SELF_TEST( widgets, idScopeKeepsUpperBits, &EditorGUISelfTestsInternal::runIDScopeKeepsUpperBits )
    SW_EDITOR_SELF_TEST( widgets, assetTypeIconCountsKnownTypes, &EditorGUISelfTestsInternal::runAssetTypeIconCountsKnownTypes )
    SW_EDITOR_SELF_TEST( widgets, emptyStateIconBelongsToItsWindow, &EditorGUISelfTestsInternal::runEmptyStateIconBelongsToItsWindow )
    SW_EDITOR_SELF_TEST( dock, corePanelsAreDocked, &EditorGUISelfTestsInternal::runCorePanelsAreDocked )
    SW_EDITOR_SELF_TEST( panels, everyPanelDraws, &EditorGUISelfTestsInternal::EveryPanelTestState::runEveryPanelDraws )
    SW_EDITOR_SELF_TEST( preview, materialHoldsOneReference, &EditorGUISelfTestsInternal::runMaterialPreviewHoldsOneReference )
    SW_EDITOR_SELF_TEST( dpi, monitorScaleFollows, &EditorGUISelfTestsInternal::DPITestState::runDPIMonitorScaleFollows )

    SW_TEST_FILE_END()
} // namespace sw::editor
