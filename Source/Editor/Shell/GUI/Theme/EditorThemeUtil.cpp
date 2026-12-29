#include "pch.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Config/EditorAppearanceConfig.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/Config/EditorThemeTokens.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorFontSetup.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorThemeUtilInternal
        {
            static constexpr float32 kPopupBgBrightness              = 1.15f; ///< 아래는 바탕 토큰에서 상태 색을 만드는 밝기 배율 · 알파 · 상태 톤이다(칸 이름이 ImGuiCol 과 같다)
            static constexpr float32 kPopupBgAlpha                   = 0.98f;
            static constexpr float32 kMenuBarBgBrightness            = 0.85f;
            static constexpr float32 kHoveredTone                    = 0.25f; ///< 입력 칸 · 머리 줄의 호버 · 활성
            static constexpr float32 kActiveTone                     = 0.45f;
            static constexpr float32 kTitleBgBrightness              = 0.9f;
            static constexpr float32 kTitleBgCollapsedAlpha          = 0.75f;
            static constexpr float32 kScrollbarGrabBrightness        = 1.1f;
            static constexpr float32 kScrollbarGrabAlpha             = 0.8f;
            static constexpr float32 kScrollbarGrabHoveredBrightness = 1.4f;
            static constexpr float32 kScrollbarGrabActiveAlpha       = 0.9f;
            static constexpr float32 kButtonTone                     = 0.1f;
            static constexpr float32 kButtonHoveredTone              = 0.4f;
            static constexpr float32 kButtonActiveTone               = 0.65f;
            static constexpr float32 kTabBrightness                  = 0.95f;
            static constexpr float32 kTabHoveredTone                 = 0.3f;
            static constexpr float32 kInactiveTabBrightness          = 0.80f;
            static constexpr float32 kInactiveSelectedTabBrightness  = 0.90f;
            static constexpr float32 kDockingPreviewAlpha            = 0.45f;
            static constexpr float32 kLineAlpha                      = 0.85f; ///< 구분선 · 슬라이더 손잡이 · 포커스 테두리
            static constexpr float32 kResizeGripHoveredAlpha         = 0.60f;
            static constexpr float32 kResizeGripActiveAlpha          = 0.90f;
            static constexpr float32 kSliderGrabActiveBrightness     = 1.2f;
            static constexpr float32 kTextSelectedBgAlpha            = 0.35f;
            static constexpr float32 kLightThemeStateDamping         = 0.25f; ///< 밝은 바탕에서는 상태 색을 덜 어둡게 한다
            static constexpr float32 kThemeWindowColumns             = 61.0f;
            static constexpr float32 kThemeWindowLines               = 20.0f;
            static constexpr float32 kMaxWindowRounding              = 12.0f;
            static constexpr float32 kMaxFrameRounding               = 8.0f;
            static constexpr float32 kMaxTabRounding                 = 8.0f;

            /**
             * @brief 환경설정 섹션 Appearance 의 값을 고칠 수 있게 돌려줍니다. 값은 등록 줄(`SW_EDITOR_PREFERENCES`)이 가리키는 그 인스턴스 하나다 —
             *        테마를 저장할 때(`saveToConfig`)만 쓴다. 읽기는 `EditorPreferencesFile::get<EditorAppearanceConfig>()` 다.
             */
            static EditorAppearanceConfig& editAppearance() { return EditorSubsystem::getInEditorScope<EditorPreferencesFile>().edit<EditorAppearanceConfig>(); }

            /**
             * @brief 환경설정 섹션 Appearance 의 값이 바뀌었을 때(창에서 고침 · 파일을 다시 읽음 · 섹션 되돌림) 테마를 다시 적용합니다.
             * @details 환경설정 파일은 ImGui 컨텍스트보다 먼저 읽는다 — 그때는 적용할 UI 가 없고, 컨텍스트를 만든 뒤 `ImGuiEditor` 가 적용하며 실패하면 기동을 멈춘다.
             *          실행 중에 없는 벌 이름을 적으면 오류를 남기고 지금 테마를 그대로 둔다.
             */
            static void onAppearanceChanged( const EditorPreferencesRegistration& /*registration*/ )
            {
                if ( ImGui::GetCurrentContext() != nullptr && EditorThemeUtil::loadFromConfig() == false )
                    SW_LOG_ERROR_ID( "EditorThemeUtil.EditorAppearanceNamesTheme", "Editor/Appearance names a theme that cannot be applied - the current theme stays until it is fixed" );
            }

            /** @brief 테마를 교체합니다. */
            static void setActiveTheme( const EditorThemeConfig& config ) { EditorSubsystem::getInEditorScope<EditorThemeSubsystem>().getConfig() = config; }

            /** @brief 폴더에 있는 토큰 벌을 모두 읽어 둡니다. 읽지 못한 벌은 이유와 함께 로그로 남기고 뺀다. */
            static void loadAvailableThemes( vector<EditorThemeConfig>& outListTheme )
            {
                outListTheme.clear();
                vector<string> listName;
                EditorThemeTokens::listThemeNames( listName );
                for ( const string& name : listName )
                {
                    expected<EditorThemeConfig> loaded = EditorThemeTokens::loadTheme( name );
                    string                      mismatchKey;
                    if ( loaded.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "EditorThemeUtil.ThemeTokensNotLoaded", "Theme tokens '%#' were not loaded: %#", name.c_str(), loaded.error() );
                    }
                    else if ( outListTheme.empty() == false && EditorThemeTokens::tryGetKeyMismatch( outListTheme.front(), *loaded, mismatchKey ) )
                    {
                        SW_LOG_ERROR_ID( "EditorThemeUtil.ThemeTokensNotLoaded2", "Theme tokens '%#' were not loaded: key '%#' is in only one of '%#' and '%#' - every theme needs the same keys", name.c_str(),
                                         mismatchKey.c_str(), outListTheme.front()._name.c_str(), name.c_str() );
                    }
                    else
                    {
                        outListTheme.push_back( std::move( *loaded ) );
                    }
                }
                if ( outListTheme.empty() )
                    SW_LOG_ERROR_ID( "EditorThemeUtil.NoEditorThemeToken", "No editor theme token file under %# - no theme can be applied", EditorThemeTokens::getFolderPath().c_str() );
            }

            /** @brief 읽어 둔 벌 목록입니다. 비었으면 지금 읽습니다. */
            static vector<EditorThemeConfig>& getAvailableThemes()
            {
                EditorThemeSubsystem& theme = EditorSubsystem::getInEditorScope<EditorThemeSubsystem>();
                if ( theme.getAvailable().empty() )
                    loadAvailableThemes( theme.getAvailable() );
                return theme.getAvailable();
            }

            /** @brief 뷰포트 호버 색이 강조색에서 흰색 쪽으로 가는 비율과 알파입니다. */
            static constexpr float32 kHoverWhiten = 0.45f;
            static constexpr float32 kHoverAlpha  = 0.75f;

            static ImVec4 toImVec4( const Color& color, float32 alphaMultiplier = 1.0f )
            {
                return EditorColorUtil::toImVec4( color.scaleAlpha( alphaMultiplier ) );
            }

            static ImVec4 adjustBrightness( const Color& color, float32 factor, float32 alpha = 1.0f )
            {
                return EditorColorUtil::toImVec4( color.scaleBrightness( factor ).saturate().withAlpha( alpha ) );
            }

            /**
             * @brief 호버 · 누름 상태의 한 단계입니다 — 어두운 바탕은 밝게, 밝은 바탕은 어둡게 옮긴다(흰 프레임을 밝히면 그대로라 상태가 보이지 않는다).
             * @details 상태는 밝기로 보인다. 강조색으로 칠하지 않는다(앱 화면 규칙: 색은 데이터와 선택에만 — 언리얼 5 · Godot 4 의 다크 테마도 호버가 회색 단계다).
             */
            static ImVec4 makeStateTone( const Color& color, float32 amount, float32 alpha = 1.0f )
            {
                const float32 luminance = color.getLuminance();
                return adjustBrightness( color, luminance < 0.5f ? 1.0f + amount : 1.0f - amount * kLightThemeStateDamping, alpha );
            }

            /**
             * @brief 스타일의 크기 항목을 ImGui 기본(96 DPI)으로 되돌립니다. 색과 글꼴 크기, 배율은 그대로 둡니다.
             * @details `ScaleAllSizes` 는 테마가 기록하지 않는 크기(도킹 구분선, 창 테두리 호버 여백, 창 최소 크기 등)까지 곱한다. 기본값에서 다시
             *          시작하지 않으면 테마를 적용할 때마다 배율이 거듭 곱해져, 150 % 모니터에서 몇 번만 반복해도 구분선의 호버 여백이 옆 패널의 클릭을 가로챈다.
             */
            static void resetSizesToDefault( ImGuiStyle& outStyle )
            {
                ImGuiStyle fresh;
                for ( int32 colorIndex = 0; colorIndex < ImGuiCol_COUNT; ++colorIndex )
                {
                    fresh.Colors[colorIndex] = outStyle.Colors[colorIndex];
                }
                fresh.FontSizeBase           = outStyle.FontSizeBase;
                fresh.FontScaleMain          = outStyle.FontScaleMain;
                fresh.FontScaleDpi           = outStyle.FontScaleDpi;
                fresh._NextFrameFontSizeBase = outStyle._NextFrameFontSizeBase;
                outStyle                     = fresh;
            }

            /** @brief 1 단계: 지오메트리와 레이아웃 메트릭(토큰)을 스타일에 씁니다. 여백 · 간격에는 밀도를, 크기에는 모니터 배율을 곱합니다. 지금 테마(`applyTheme` 이 먼저 바꿔 둔다)를 키로 읽는다. */
            static void applyMetrics( ImGuiStyle& style )
            {
                const float32 density   = SW_THEME_METRIC( "Layout", "Density" );
                style.WindowRounding    = SW_THEME_METRIC( "Radius", "Window" );
                style.ChildRounding     = SW_THEME_METRIC( "Radius", "Frame" );
                style.FrameRounding     = SW_THEME_METRIC( "Radius", "Frame" );
                style.PopupRounding     = SW_THEME_METRIC( "Radius", "Popup" );
                style.ScrollbarRounding = SW_THEME_METRIC( "Radius", "Scrollbar" );
                style.GrabRounding      = SW_THEME_METRIC( "Radius", "Grab" );
                style.TabRounding       = SW_THEME_METRIC( "Radius", "Tab" );

                style.WindowBorderSize = SW_THEME_METRIC( "Stroke", "Window" );
                style.ChildBorderSize  = SW_THEME_METRIC( "Stroke", "Child" );
                style.PopupBorderSize  = SW_THEME_METRIC( "Stroke", "Popup" );
                style.FrameBorderSize  = SW_THEME_METRIC( "Stroke", "Frame" );
                style.TabBorderSize    = SW_THEME_METRIC( "Stroke", "Tab" );

                style.WindowPadding    = ImVec2( SW_THEME_METRIC( "Spacing", "WindowPaddingX" ) * density, SW_THEME_METRIC( "Spacing", "WindowPaddingY" ) * density );
                style.FramePadding     = ImVec2( SW_THEME_METRIC( "Spacing", "FramePaddingX" ) * density, SW_THEME_METRIC( "Spacing", "FramePaddingY" ) * density );
                style.ItemSpacing      = ImVec2( SW_THEME_METRIC( "Spacing", "ItemSpacingX" ) * density, SW_THEME_METRIC( "Spacing", "ItemSpacingY" ) * density );
                style.ItemInnerSpacing = ImVec2( SW_THEME_METRIC( "Spacing", "ItemInnerSpacingX" ) * density, SW_THEME_METRIC( "Spacing", "ItemInnerSpacingY" ) * density );
                style.IndentSpacing    = SW_THEME_METRIC( "Spacing", "Indent" ) * density;
                style.ScrollbarSize    = SW_THEME_METRIC( "Spacing", "ScrollbarSize" );
                style.GrabMinSize      = SW_THEME_METRIC( "Spacing", "GrabMinSize" );
                // 떠 있는 창 제목줄의 접기 단추(▼)를 뺀다 — 접힌 창은 쓸 일이 없고 제목 앞 빈 단추로만 보였다.
                style.WindowMenuButtonPosition = ImGuiDir_None;
                // 위 크기는 96 DPI 기준이다. 모니터 배율을 곱한다(`setDPIScale`).
                const float32 dpiScale = EditorSubsystem::getInEditorScope<EditorThemeSubsystem>().getDPIScale();
                if ( dpiScale != 1.0f )
                    style.ScaleAllSizes( dpiScale );
                // 글자 크기도 토큰이다(em px). ImGui 1.92 동적 글꼴이라 다음 프레임부터 그 크기로 래스터한다(배율은 `FontScaleDpi` 가 따로 곱한다).
                style.FontSizeBase = EditorSubsystem::getInEditorScope<const EditorFontSetup>().toBaseFontSize( SW_THEME_METRIC( "Typography", "FontSize" ) );
            }

            /** @brief 2 단계: 컬러 팔레트를 스타일에 씁니다. 상태(호버 · 활성)는 토큰에서 밝기와 알파로 만듭니다. */
            static void applyPalette( ImGuiStyle& style )
            {
                ImVec4* pColors = style.Colors;

                const Color& accent   = SW_THEME_COLOR( "Base", "Accent" );
                const Color& winBg    = SW_THEME_COLOR( "Base", "WindowBg" );
                const Color& panBg    = SW_THEME_COLOR( "Base", "PanelBg" );
                const Color& headerBg = SW_THEME_COLOR( "Base", "HeaderBg" );
                const Color& frmBg    = SW_THEME_COLOR( "Base", "FrameBg" );
                const Color& border   = SW_THEME_COLOR( "Base", "Border" );

                // 텍스트
                pColors[ImGuiCol_Text]         = EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "Text" ) );
                pColors[ImGuiCol_TextDisabled] = EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "TextMuted" ), 1.0f );

                // 창 및 배경
                pColors[ImGuiCol_WindowBg]     = EditorThemeUtilInternal::toImVec4( winBg, 1.0f );
                pColors[ImGuiCol_ChildBg]      = EditorThemeUtilInternal::toImVec4( panBg, 1.0f );
                pColors[ImGuiCol_PopupBg]      = EditorThemeUtilInternal::adjustBrightness( winBg, EditorThemeUtilInternal::kPopupBgBrightness, EditorThemeUtilInternal::kPopupBgAlpha );
                pColors[ImGuiCol_Border]       = EditorThemeUtilInternal::toImVec4( border, 1.0f );
                pColors[ImGuiCol_BorderShadow] = EditorThemeUtilInternal::toImVec4( border, 0.0f );
                pColors[ImGuiCol_MenuBarBg]    = EditorThemeUtilInternal::adjustBrightness( winBg, EditorThemeUtilInternal::kMenuBarBgBrightness, 1.0f );

                // 입력 프레임
                pColors[ImGuiCol_FrameBg]        = EditorThemeUtilInternal::toImVec4( frmBg, 1.0f );
                pColors[ImGuiCol_FrameBgHovered] = EditorThemeUtilInternal::makeStateTone( frmBg, EditorThemeUtilInternal::kHoveredTone );
                pColors[ImGuiCol_FrameBgActive]  = EditorThemeUtilInternal::makeStateTone( frmBg, EditorThemeUtilInternal::kActiveTone );

                // 타이틀바
                pColors[ImGuiCol_TitleBg]          = EditorThemeUtilInternal::adjustBrightness( winBg, EditorThemeUtilInternal::kTitleBgBrightness, 1.0f );
                pColors[ImGuiCol_TitleBgActive]    = EditorThemeUtilInternal::toImVec4( headerBg, 1.0f );
                pColors[ImGuiCol_TitleBgCollapsed] = EditorThemeUtilInternal::toImVec4( winBg, EditorThemeUtilInternal::kTitleBgCollapsedAlpha );

                // 스크롤바
                pColors[ImGuiCol_ScrollbarBg]          = EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "ScrollbarBg" ) );
                pColors[ImGuiCol_ScrollbarGrab]        = EditorThemeUtilInternal::adjustBrightness( border, EditorThemeUtilInternal::kScrollbarGrabBrightness, EditorThemeUtilInternal::kScrollbarGrabAlpha );
                pColors[ImGuiCol_ScrollbarGrabHovered] = EditorThemeUtilInternal::adjustBrightness( border, EditorThemeUtilInternal::kScrollbarGrabHoveredBrightness, 1.0f );
                pColors[ImGuiCol_ScrollbarGrabActive]  = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kScrollbarGrabActiveAlpha );

                // 버튼
                pColors[ImGuiCol_Button]        = EditorThemeUtilInternal::makeStateTone( frmBg, EditorThemeUtilInternal::kButtonTone );
                pColors[ImGuiCol_ButtonHovered] = EditorThemeUtilInternal::makeStateTone( frmBg, EditorThemeUtilInternal::kButtonHoveredTone );
                pColors[ImGuiCol_ButtonActive]  = EditorThemeUtilInternal::makeStateTone( frmBg, EditorThemeUtilInternal::kButtonActiveTone );

                // 헤더
                pColors[ImGuiCol_Header]        = EditorThemeUtilInternal::toImVec4( headerBg, 1.0f );
                pColors[ImGuiCol_HeaderHovered] = EditorThemeUtilInternal::makeStateTone( headerBg, EditorThemeUtilInternal::kHoveredTone );
                pColors[ImGuiCol_HeaderActive]  = EditorThemeUtilInternal::makeStateTone( headerBg, EditorThemeUtilInternal::kActiveTone );

                // 탭 & 도킹
                pColors[ImGuiCol_Tab]               = EditorThemeUtilInternal::adjustBrightness( winBg, EditorThemeUtilInternal::kTabBrightness, 1.0f );
                pColors[ImGuiCol_TabHovered]        = EditorThemeUtilInternal::makeStateTone( panBg, EditorThemeUtilInternal::kTabHoveredTone );
                pColors[ImGuiCol_TabSelected]       = EditorThemeUtilInternal::toImVec4( panBg, 1.0f );
                pColors[ImGuiCol_TabDimmed]         = EditorThemeUtilInternal::adjustBrightness( winBg, EditorThemeUtilInternal::kInactiveTabBrightness, 1.0f );
                pColors[ImGuiCol_TabDimmedSelected] = EditorThemeUtilInternal::adjustBrightness( panBg, EditorThemeUtilInternal::kInactiveSelectedTabBrightness, 1.0f );
                pColors[ImGuiCol_DockingPreview]    = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kDockingPreviewAlpha );
                pColors[ImGuiCol_DockingEmptyBg]    = EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "DockingEmptyBg" ) );

                // 구분선 & 기타
                pColors[ImGuiCol_Separator]         = EditorThemeUtilInternal::toImVec4( border, EditorThemeUtilInternal::kLineAlpha );
                pColors[ImGuiCol_SeparatorHovered]  = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kLineAlpha );
                pColors[ImGuiCol_SeparatorActive]   = EditorThemeUtilInternal::toImVec4( accent, 1.0f );
                pColors[ImGuiCol_ResizeGrip]        = EditorThemeUtilInternal::toImVec4( accent, 0.0f );
                pColors[ImGuiCol_ResizeGripHovered] = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kResizeGripHoveredAlpha );
                pColors[ImGuiCol_ResizeGripActive]  = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kResizeGripActiveAlpha );
                pColors[ImGuiCol_CheckMark]         = EditorThemeUtilInternal::toImVec4( accent, 1.0f );
                pColors[ImGuiCol_SliderGrab]        = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kLineAlpha );
                pColors[ImGuiCol_SliderGrabActive]  = EditorThemeUtilInternal::adjustBrightness( accent, EditorThemeUtilInternal::kSliderGrabActiveBrightness, 1.0f );
                pColors[ImGuiCol_TextSelectedBg]    = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kTextSelectedBgAlpha );
                pColors[ImGuiCol_NavHighlight]      = EditorThemeUtilInternal::toImVec4( accent, EditorThemeUtilInternal::kLineAlpha );

                // 테이블
                pColors[ImGuiCol_TableHeaderBg]     = EditorThemeUtilInternal::toImVec4( headerBg, 1.0f );
                pColors[ImGuiCol_TableBorderStrong] = EditorThemeUtilInternal::toImVec4( border, 1.0f );
                pColors[ImGuiCol_TableBorderLight]  = EditorThemeUtilInternal::toImVec4( border, 0.5f );
                pColors[ImGuiCol_TableRowBg]        = EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "TableRowBgAlt" ), 0.0f );
                pColors[ImGuiCol_TableRowBgAlt]     = EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "TableRowBgAlt" ) );
            }

            /** @brief 액센트 색을 바꾸고 테마를 다시 적용합니다. 저장은 하지 않는다 — 피커를 끄는 동안 프레임마다 부르므로 놓을 때 `saveToConfig` 를 한 번 부른다. */
            static void setAccentColor( const Color& accentColor )
            {
                EditorThemeConfig editorConfig = EditorThemeUtil::getActiveTheme();
                EditorThemeConfig::overrideAccent( accentColor, editorConfig );
                EditorThemeUtil::applyTheme( editorConfig );
            }
        };
    } // namespace

    const EditorThemeConfig& EditorThemeUtil::getActiveTheme()
    {
        // 테마는 에디터 범위 안에서만 뜻이 있다. 범위 밖에서 색을 물으면 지어낸 빈 테마로 답하지 않고 멈춘다.
        return EditorSubsystem::getInEditorScope<EditorThemeSubsystem>().getConfig();
    }

    bool EditorThemeUtil::applyThemeByName( string_view name )
    {
        const EditorThemeConfig* pTheme = EditorThemeConfig::findByName( EditorThemeUtilInternal::getAvailableThemes(), name );
        if ( pTheme == nullptr )
            return false;
        applyTheme( *pTheme );
        return true;
    }

    void EditorThemeUtil::listThemes( vector<string>& outListName )
    {
        outListName.clear();
        for ( const EditorThemeConfig& theme : EditorThemeUtilInternal::getAvailableThemes() )
        {
            outListName.push_back( theme._name );
        }
    }

    void EditorThemeUtil::reloadThemes()
    {
        EditorThemeSubsystem& theme = EditorSubsystem::getInEditorScope<EditorThemeSubsystem>();
        EditorThemeUtilInternal::loadAvailableThemes( theme.getAvailable() );
        // 지금 벌을 새 값으로 다시 적용하고, 사용자가 덮어쓴 강조색 · 둥글기는 설정에서 다시 적용한다. 못 하면 오류를 남기고 지금 테마를 둔다.
        if ( loadFromConfig() )
            SW_LOG_INFO_ID( "EditorThemeUtil.EditorThemeTokensReloaded", "Editor theme tokens reloaded (%# set(s))", theme.getAvailable().size() );
    }

    void EditorThemeUtil::applyTheme( const EditorThemeConfig& config )
    {
        EditorThemeUtilInternal::setActiveTheme( config );

        ImGuiStyle& style = ImGui::GetStyle();
        EditorThemeUtilInternal::resetSizesToDefault( style );

        EditorThemeUtilInternal::applyMetrics( style );
        EditorThemeUtilInternal::applyPalette( style );
    }

    void EditorThemeUtil::setDPIScale( float32 dpiScale )
    {
        const float32         scale = ( dpiScale > 0.0f ) ? dpiScale : 1.0f;
        EditorThemeSubsystem& theme = EditorSubsystem::getInEditorScope<EditorThemeSubsystem>();
        if ( theme.getDPIScale() == scale )
            return;
        // 테마는 96 DPI 기준 값을 보관하고 있으므로 새 배율로 다시 적용하면 된다.
        theme.setDPIScale( scale );
        applyTheme( getActiveTheme() );
        ImGui::GetStyle().FontScaleDpi = scale;
    }

    float32 EditorThemeUtil::getDPIScale()
    {
        return EditorSubsystem::getInEditorScope<EditorThemeSubsystem>().getDPIScale();
    }

    EditorThemeUtil::UIScaleChoice EditorThemeUtil::chooseUIScale( float32 switchScale, float32 preferenceScale, float32 monitorScale, bool bFollowingMonitor, float32 currentScale )
    {
        const float32 fixedScale = switchScale > 0.0f ? switchScale : preferenceScale;
        UIScaleChoice choice;
        choice._bFixed          = fixedScale > 0.0f;
        choice._scale           = choice._bFixed ? fixedScale : monitorScale;
        const bool bModeChanged = bFollowingMonitor == choice._bFixed;
        const bool bFixedMoved  = choice._bFixed && MathUtil::abs( choice._scale - currentScale ) > MathUtil::kCoarseEpsilon;
        choice._bChanged        = bModeChanged || bFixedMoved;
        return choice;
    }

    bool EditorThemeUtil::loadFromConfig()
    {
        // 테마 이름의 원본은 설정(`EditorAppearanceConfig::_themeName`)이다. 그 벌이 없으면 다른 벌로 바꿔 끼우지 않는다 — 고친 이름이 무시된 것을 아무도 모른다.
        const EditorAppearanceConfig& editorConfig = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorAppearanceConfig>();
        EditorThemeConfig             themeConfig{};
        if ( EditorThemeConfig::tryMakeFromSaved( EditorThemeUtilInternal::getAvailableThemes(), editorConfig, themeConfig ) == false )
        {
            SW_LOG_ERROR_ID( "EditorThemeUtil.EditorThemeEditorAppearance", "Editor theme '%#' (Editor/Appearance) has no token file under %#", editorConfig._themeName.c_str(), EditorThemeTokens::getFolderPath().c_str() );
            return false;
        }

        applyTheme( themeConfig );
        return true;
    }

    void EditorThemeUtil::saveToConfig()
    {
        EditorThemeConfig::writeSaved( getActiveTheme(), EditorThemeUtilInternal::editAppearance() );
        EditorAppearanceConfig::saveToPreferences();
    }

    Color EditorThemeUtil::getViewportHoverColor()
    {
        return Color::lerp( SW_THEME_COLOR( "Base", "Accent" ), SW_THEME_COLOR( "Base", "Text" ), EditorThemeUtilInternal::kHoverWhiten ).withAlpha( EditorThemeUtilInternal::kHoverAlpha );
    }

    const Color& EditorThemeUtil::findColor( const hashed_string& key )
    {
        return EditorSubsystem::getInEditorScope<EditorThemeSubsystem>().findColor( key );
    }

    float32 EditorThemeUtil::findMetric( const hashed_string& key )
    {
        return EditorSubsystem::getInEditorScope<EditorThemeSubsystem>().findMetric( key );
    }

    void EditorThemeUtil::textAccent( const utf8* pText )
    {
        if ( pText != nullptr )
            ImGui::TextColored( EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "Accent" ) ), "%s", pText );
    }

    void EditorThemeUtil::textSuccess( const utf8* pText )
    {
        if ( pText != nullptr )
            ImGui::TextColored( EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "%s", pText );
    }

    void EditorThemeUtil::textInfo( const utf8* pText )
    {
        if ( pText != nullptr )
            ImGui::TextColored( EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ), "%s", pText );
    }

    void EditorThemeUtil::textWarning( const utf8* pText )
    {
        if ( pText != nullptr )
            ImGui::TextColored( EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", pText );
    }

    void EditorThemeUtil::textError( const utf8* pText )
    {
        if ( pText != nullptr )
            ImGui::TextColored( EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", pText );
    }

    void EditorThemeUtil::textMuted( const utf8* pText )
    {
        if ( pText != nullptr )
            ImGui::TextColored( EditorThemeUtilInternal::toImVec4( SW_THEME_COLOR( "Base", "TextMuted" ) ), "%s", pText );
    }

    ScopedEditorStyle EditorThemeUtil::pushAccentButton( float32 alpha )
    {
        const Color& accent = SW_THEME_COLOR( "Base", "Accent" );
        return ScopedEditorStyle{
            {       ImGuiCol_Button, accent.scaleAlpha( 0.70f * alpha )},
            {ImGuiCol_ButtonHovered, accent.scaleAlpha( 0.90f * alpha )},
            { ImGuiCol_ButtonActive,         accent.scaleAlpha( alpha )}
        };
    }

    ScopedEditorStyle EditorThemeUtil::pushAccentHeader( float32 alpha )
    {
        const Color& accent = SW_THEME_COLOR( "Base", "Accent" );
        return ScopedEditorStyle{
            {       ImGuiCol_Header, accent.scaleAlpha( 0.70f * alpha )},
            {ImGuiCol_HeaderHovered, accent.scaleAlpha( 0.85f * alpha )},
            { ImGuiCol_HeaderActive,         accent.scaleAlpha( alpha )}
        };
    }

    void EditorThemeUtil::drawThemePreferencesDialog( bool* pOpen )
    {
        if ( pOpen != nullptr && *pOpen == false )
            return;

        EditorChrome::setNextWindowExtent( EditorTextExtent::ofText( EditorThemeUtilInternal::kThemeWindowColumns, EditorThemeUtilInternal::kThemeWindowLines ), EditorSizeCond::FirstUse );
        if ( ImGui::Begin( makeIconLabel( SW_EDITOR_ICON( "Palette" ), SW_LOCKEY( "EdButton", "ThemeLookAndFeel" ), "Theme & Look and Feel" ), pOpen, ImGuiWindowFlags_NoCollapse ) )
        {
            EditorThemeConfig editorConfig = getActiveTheme();

            // 1) 테마(토큰 벌) 선택. 목록은 `Content/editor/resource/theme/*.tokens.json` 이다.
            if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Theme" ), "Theme" ), editorConfig._displayName.c_str() ) )
            {
                for ( const EditorThemeConfig& theme : EditorThemeUtilInternal::getAvailableThemes() )
                {
                    const bool bSelected = theme._name == editorConfig._name;
                    if ( EditorWidgets::drawSelectable( { theme._displayName.c_str(), bSelected } ) )
                    {
                        applyTheme( theme );
                        saveToConfig();
                        editorConfig = getActiveTheme();
                    }
                    if ( bSelected )
                        ImGui::SetItemDefaultFocus();
                }
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemePreset" ) );

            ImGui::Separator();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "ColorPaletteCustomization" ) );

            // 2) 액센트 컬러 피커
            const Color& accent          = SW_THEME_COLOR( "Base", "Accent" );
            float32      arrAccentRaw[4] = { accent._r, accent._g, accent._b, accent._a };
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "AccentColor" ) );
            // 끄는 동안은 적용만 하고 환경설정 파일은 놓을 때 한 번 쓴다 — 프레임마다 쓰면 끄는 내내 디스크에 썼다.
            bool bSaveEdit = false;
            if ( EditorWidgets::colorEdit4( SW_WIDGET_ID( "##AccentColor" ), arrAccentRaw, ImGuiColorEditFlags_NoAlpha ) )
                EditorThemeUtilInternal::setAccentColor( Color{ arrAccentRaw[0], arrAccentRaw[1], arrAccentRaw[2], arrAccentRaw[3] } );
            bSaveEdit = bSaveEdit || ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemeAccentColor" ) );

            // 3) 빠른 액센트 팔레트 스와치 — 색은 테마 토큰(`AccentSwatch.*`, 기본 테마가 정하고 다른 테마가 물려받는다), 여기는 놓는 순서만 든다
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "AccentSwatches" ) );
            ImGui::SameLine();
            static constexpr EditorThemeColorKey kArrSwatchKey[] = { SW_THEME_COLOR_KEY( "AccentSwatch", "ElectricBlue" ), SW_THEME_COLOR_KEY( "AccentSwatch", "EmeraldCyan" ),
                                                                     SW_THEME_COLOR_KEY( "AccentSwatch", "NeonViolet" ), SW_THEME_COLOR_KEY( "AccentSwatch", "AmberGold" ),
                                                                     SW_THEME_COLOR_KEY( "AccentSwatch", "Crimson" ) };
            const float32                        swatchSize      = ImGui::GetFrameHeight();
            for ( int32 index = 0; index < static_cast<int32>( SW_COUNT_OF( kArrSwatchKey ) ); ++index )
            {
                if ( index > 0 )
                    ImGui::SameLine();
                const ScopedEditorID idScope( index );
                const Color          swatch = findColor( kArrSwatchKey[index] );
                if ( ImGui::ColorButton( "##swatch", EditorThemeUtilInternal::toImVec4( swatch ), ImGuiColorEditFlags_NoAlpha, ImVec2( swatchSize, swatchSize ) ) )
                {
                    EditorThemeUtilInternal::setAccentColor( swatch );
                    editorConfig = getActiveTheme();
                    bSaveEdit    = true; // 누르기 한 번이다
                }
                if ( index == 2 )
                    EditorAutomationTags::record( "theme.swatch.violet" ); // 에디터 자체 테스트(input.themeSwatch)가 누른다
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemeAccentSwatch" ) );
            }

            ImGui::Separator();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "GeometryRounding" ) );

            // 4) 라운딩 슬라이더
            float32 windowRadius    = SW_THEME_METRIC( "Radius", "Window" );
            float32 frameRadius     = SW_THEME_METRIC( "Radius", "Frame" );
            float32 tabRadius       = SW_THEME_METRIC( "Radius", "Tab" );
            bool    bMetricsChanged = false;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "WindowRounding" ) );
            bMetricsChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##WindowRounding" ), &windowRadius, 0.0f, EditorThemeUtilInternal::kMaxWindowRounding, "%.0f px" );
            bSaveEdit = bSaveEdit || ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemeWindowRounding" ) );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "FrameRounding" ) );
            bMetricsChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##FrameRounding" ), &frameRadius, 0.0f, EditorThemeUtilInternal::kMaxFrameRounding, "%.0f px" );
            bSaveEdit = bSaveEdit || ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemeFrameRounding" ) );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "TabRounding" ) );
            bMetricsChanged |= EditorWidgets::sliderFloat( SW_WIDGET_ID( "##TabRounding" ), &tabRadius, 0.0f, EditorThemeUtilInternal::kMaxTabRounding, "%.0f px" );
            bSaveEdit = bSaveEdit || ImGui::IsItemDeactivatedAfterEdit();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemeTabRounding" ) );

            if ( bMetricsChanged )
            {
                EditorThemeConfig::overrideRadius( windowRadius, frameRadius, tabRadius, editorConfig );
                applyTheme( editorConfig );
            }
            if ( bSaveEdit )
                saveToConfig();

            ImGui::Separator();

            // 5) 덮어쓴 강조색 · 둥글기를 버리고 토큰 값으로 되돌린다.
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, makeIconLabel( SW_EDITOR_ICON( "Undo" ), SW_LOCKEY( "EdButton", "ResetToThemeDefaults" ), "Reset to Theme Defaults" ) } ) )
            {
                (void)applyThemeByName( editorConfig._name ); // 목록에 있는 벌이다(콤보가 고른 것)
                saveToConfig();
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "ThemeReset" ) );
        }
        ImGui::End();
    }

    Color EditorThemeUtil::getFolderColor()
    {
        // 폴더 색은 테마 액센트 색을 그대로 쓴다. UE5 와 Rider 처럼 액센트와 같은 파란 계열이다
        return SW_THEME_COLOR( "Base", "Accent" );
    }

    const utf8* EditorThemeUtil::getFolderIcon( bool bOpened )
    {
        return bOpened ? SW_EDITOR_ICON( "FolderOpen" ) : SW_EDITOR_ICON( "Folder" );
    }

    const utf8* EditorThemeUtil::getAssetTypeIcon( const EditorAssetType& type )
    {
        return getAssetTypeIcon( EditorAssetTypeRegistry::findTypeInfo( type ) );
    }

    Color EditorThemeUtil::getAssetTypeColor( const EditorAssetType& type )
    {
        return getAssetTypeColor( EditorAssetTypeRegistry::findTypeInfo( type ) );
    }

    const utf8* EditorThemeUtil::getAssetTypeIcon( const EditorAssetTypeRegistration* pRegistration )
    {
        return pRegistration != nullptr ? EditorIconGlyphTable::findGlyphByName( pRegistration->_pIconName ) : SW_EDITOR_ICON( "File" );
    }

    Color EditorThemeUtil::getAssetTypeColor( const EditorAssetTypeRegistration* pRegistration )
    {
        return pRegistration != nullptr ? findColor( pRegistration->_colorKey ) : SW_THEME_COLOR( "Base", "TextMuted" );
    }

    const utf8* EditorThemeUtil::getAssetIconForPath( string_view path, bool bIsFolder )
    {
        if ( bIsFolder )
            return SW_EDITOR_ICON( "Folder" );
        return getAssetTypeIcon( EditorAssetTypeRegistry::findTypeInfoForPath( path ) );
    }

    void EditorThemeUtil::drawCenteredGlyph( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition, const utf8* pGlyph, const Color& color, float32 sizeRatio )
    {
        const bool bNothingToDraw = pDrawList == nullptr || pGlyph == nullptr || pGlyph[0] == '\0';
        if ( bNothingToDraw )
            return;
        ImFont*       pFont    = ImGui::GetFont();
        const float32 boxSize  = MathUtil::min( maxPosition._x - minPosition._x, maxPosition._y - minPosition._y );
        const float32 fontSize = boxSize * sizeRatio;
        if ( pFont == nullptr || fontSize <= 0.0f )
            return;
        const ImVec2 glyphSize = pFont->CalcTextSizeA( fontSize, MathUtil::kMaxFloat, 0.0f, pGlyph );
        const ImVec2 position{ ( minPosition._x + maxPosition._x - glyphSize.x ) * 0.5f, ( minPosition._y + maxPosition._y - glyphSize.y ) * 0.5f };
        pDrawList->AddText( pFont, fontSize, position, EditorColorUtil::toImU32( color ), pGlyph );
    }

    EditorIconLabel::EditorIconLabel( const utf8* pIcon, const utf8* pLabel )
        : _arrText{}
    {
        formatstring( _arrText, constant::buffer::kMax256, "%#  %#", pIcon, pLabel );
    }

    EditorIconLabel::EditorIconLabel( const utf8* pIcon, const utf8* pLabel, const utf8* pStableID )
        : _arrText{}
    {
        // `###` 뒤는 ImGui ID 다. 잘리면 다른 위젯과 ID 가 겹친다.
        if ( formatstring( _arrText, constant::buffer::kMax256, "%#  %####%#", pIcon, pLabel, pStableID ).isTruncated() )
            SW_LOW_LEVEL_FATAL( "icon label with stable ID '%s' does not fit %u bytes", pStableID, constant::buffer::kMax256 );
    }

    EditorIconLabel::EditorIconLabel( Plain, const utf8* pLabel, const utf8* pStableID )
        : _arrText{}
    {
        if ( formatstring( _arrText, constant::buffer::kMax256, "%####%#", pLabel, pStableID ).isTruncated() )
            SW_LOW_LEVEL_FATAL( "label with stable ID '%s' does not fit %u bytes", pStableID, constant::buffer::kMax256 );
    }

    EditorIconLabel EditorThemeUtil::makeIconLabel( const utf8* pIcon, const utf8* pLabel )
    {
        return EditorIconLabel{ pIcon, pLabel };
    }

    EditorIconLabel EditorThemeUtil::makeIconLabel( const utf8* pIcon, const utf8* pLabel, const utf8* pStableID )
    {
        return EditorIconLabel{ pIcon, pLabel, pStableID };
    }

    EditorIconLabel EditorThemeUtil::makeStableLabel( const utf8* pLabel, const utf8* pStableID )
    {
        return EditorIconLabel{ EditorIconLabel::Plain{}, pLabel, pStableID };
    }

    // 테마는 환경설정 섹션 "Editor/Appearance" 다. 저장은 EditorPreferences.json 하나에 하고, 값을 고치면(창에서 편집하거나 파일을 다시 읽으면) 테마를 다시 적용한다.
    SW_EDITOR_PREFERENCES( EditorAppearanceConfig, "appearance", "Editor/Appearance", 200, &EditorThemeUtilInternal::onAppearanceChanged );

    ImVec4 EditorColorUtil::toImVec4( const Color& color )
    {
        return ImVec4{ color._r, color._g, color._b, color._a };
    }

    uint32 EditorColorUtil::toImU32( const Color& color )
    {
        return color.toAbgr();
    }

    Color EditorColorUtil::fromImVec4( const ImVec4& value )
    {
        return Color{ value.x, value.y, value.z, value.w };
    }
} // namespace sw::editor
