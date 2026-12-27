/**
 * @file EditorThemeUtil.h
 * @brief 에디터의 Look & Feel 테마 설정과 실시간 스타일 적용을 담당하는 유틸리티입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"

#include "Editor/Common/Config/EditorThemeColorKey.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"

struct ImDrawList;
struct ImVec4;

namespace sw
{
    struct float2;
} // namespace sw

// `sw::Color` 와 ImGui 색 값(`ImVec4` · `ImU32`) 사이의 변환을 한곳에 둡니다. 에디터 코드는 색을 `Color` 로 보관하고, ImGui 에 넘기는 지점에서만 여기를 거칩니다. `toImU32` 는 `IM_COL32` 와 같은 값(`Color::toAbgr`)입니다.
namespace sw::editor
{
    struct EditorThemeConfig;

    /**
     * @struct EditorColorUtil
     * @brief `Color` ↔ ImGui 색 변환입니다.
     */
    struct SW_EDITOR_API EditorColorUtil
    {
        /** @brief `ImVec4`(x=R, y=G, z=B, w=A)로 바꿉니다. 채널은 자르지 않습니다. */
        static ImVec4 toImVec4( const Color& color );
        /** @brief `ImU32`(`IM_COL32` 와 같은 `0xAABBGGRR`)로 패킹합니다. 채널은 0~1 로 자릅니다. */
        static uint32 toImU32( const Color& color );
        /** @brief `ImVec4` 에서 만듭니다(ImGui 스타일 색을 읽을 때). */
        static Color fromImVec4( const ImVec4& value );
    };

    class EditorAssetType;
    class ScopedEditorStyle;

    struct EditorAssetTypeRegistration;

    /**
     * @class EditorIconLabel
     * @brief "아이콘 + 공백 두 개 + 라벨" 문자열 값입니다(`EditorThemeUtil::makeIconLabel` 이 만듭니다). 자기 버퍼를 들고 `const utf8*` 로 바뀝니다.
     * @details 호출마다 따로 만들어지는 값이라 한 호출에 두 개를 넘겨도 서로 덮어쓰지 않고, 호출 스레드마다 정적 버퍼를 둘 필요가 없다.
     *          변환한 포인터는 이 값이 사라질 때(그 식이 끝날 때)까지만 유효하다 - ImGui 호출 인자로 바로 넘기고 변수에 담지 않는다.
     */
    class SW_EDITOR_API EditorIconLabel
    {
    public:
        EditorIconLabel( const utf8* pIcon, const utf8* pLabel );
        /** @brief "아이콘  라벨###고정 ID" 입니다 — 라벨이 언어마다 달라도 ImGui ID 는 @p pStableID 하나다(언리얼 탭의 표시 이름 · 탭 ID 와 같은 나눔). */
        EditorIconLabel( const utf8* pIcon, const utf8* pLabel, const utf8* pStableID );
        /** @brief 아이콘 없는 판의 표시입니다(`makeStableLabel`). */
        struct Plain
        {
        };
        /** @brief "라벨###고정 ID" 입니다. */
        EditorIconLabel( Plain, const utf8* pLabel, const utf8* pStableID );

        // 암시 변환이 이 형식의 일이다 — 만든 값을 `const utf8*` 를 받는 위젯 인자에 그대로 넘긴다(호출 150 곳). explicit 이면 호출마다 변환을 적어야 하고 수명 규칙(위 @details)은 그대로다.
        // NOLINTNEXTLINE(misc-explicit-constructor)
        operator const utf8*() const { return _arrText; }

    private:
        utf8 _arrText[constant::buffer::kMax256];
    };

    /**
     * @class EditorThemeUtil
     * @brief 에디터 전체의 Look & Feel(색상 팔레트, 라운딩, 여백, 경계선)을 일관되게 제어하는 유틸리티입니다.
     */
    class SW_EDITOR_API EditorThemeUtil
    {
    public:
        /** @brief 현재 적용된 테마 설정을 반환합니다. */
        static const EditorThemeConfig& getActiveTheme();

        /** @brief 주어진 테마 설정을 ImGui 스타일에 한 번에 적용합니다. */
        static void applyTheme( const EditorThemeConfig& config );

        /**
         * @brief 모니터 DPI 배율을 정하고 현재 테마를 그 배율로 다시 적용합니다. 여백, 둥글기, 글자가 바뀝니다.
         * @details 테마는 96 DPI 기준의 절대 크기를 기록하므로 배율은 테마를 적용할 때마다 곱한다. 글자는 `style.FontScaleDpi` 로 키운다.
         *          ImGui 1.92 의 동적 폰트이므로 흐려지지 않는다. 모니터를 옮길 때의 글자는 `io.ConfigDpiScaleFonts` 가 따라간다.
         */
        static void setDPIScale( float32 dpiScale );
        /** @brief 현재 DPI 배율을 반환합니다. 96 DPI 가 1 입니다. */
        static float32 getDPIScale();

        /** @brief UI 배율을 고른 결과입니다(`chooseUIScale`). */
        struct UIScaleChoice
        {
            float32 _scale{ 1.0f };
            bool    _bFixed{ false };   ///< 배율을 정했다 — 모니터를 옮겨도 ImGui 가 글자 배율을 덮지 않게 한다(`io.ConfigDpiScaleFonts` 끔)
            bool    _bChanged{ false }; ///< 지금 건 배율 · 따라가기 방식과 달라 다시 걸어야 한다
        };
        /**
         * @brief 에디터 UI 배율을 고릅니다. 차례는 스위치(@p switchScale, `gv_editorUiScale`), 환경설정(@p preferenceScale, General 의 UI 배율), 모니터 DPI(@p monitorScale)이고 0 이면 다음 차례로 넘어간다.
         * @param bFollowingMonitor 지금 모니터 DPI 를 따르는 중인가(`io.ConfigDpiScaleFonts`) @param currentScale 지금 건 배율(`getDPIScale`)
         * @details 기동과 프레임이 이 함수 하나로 고른다. 프레임 쪽이 스위치만 보던 때는 환경설정 배율이 첫 프레임에 모니터 DPI 로 덮였다.
         */
        [[nodiscard]] static UIScaleChoice chooseUIScale( float32 switchScale, float32 preferenceScale, float32 monitorScale, bool bFollowingMonitor, float32 currentScale );

        /** @brief 토큰 벌(`Content/editor/resource/theme/<이름>.tokens.json`, 대소문자 무시)을 적용합니다. 덮어쓴 강조색 · 둥글기는 버립니다. 없는 이름이면 false 입니다. */
        [[nodiscard]] static bool applyThemeByName( string_view name );
        /** @brief 읽어 둔 토큰 벌의 이름을 씁니다(이름순). */
        static void listThemes( vector<string>& outListName );
        /** @brief 토큰 파일을 모두 다시 읽고 지금 테마를 다시 적용합니다(핫 리로드). 사용자가 덮어쓴 값은 설정에서 다시 얹습니다. */
        static void reloadThemes();

        /** @brief EditorAppearanceConfig(JSON)에 저장된 테마 설정을 읽어 적용합니다. 그 이름의 토큰 벌이 없으면 오류를 남기고 false 이며, 다른 벌로 대신하지 않습니다. */
        [[nodiscard]] static bool loadFromConfig();

        /** @brief 현재 테마 설정을 EditorAppearanceConfig(JSON)에 저장합니다. */
        static void saveToConfig();

        /** @brief 테마를 실시간으로 조정하는 모달 대화상자를 그립니다. */
        static void drawThemePreferencesDialog( bool* pOpen );

        /** @brief 액센트 색을 바꾸고 테마를 다시 적용합니다. 저장은 하지 않는다 — 피커를 끄는 동안 프레임마다 부르므로 놓을 때 `saveToConfig` 를 한 번 부른다. */
        static void setAccentColor( const Color& accentColor );

        // ----------------------------------------------------------------------
        // 1) 테마 토큰 조회 — 키로 찾는다(`SW_THEME_COLOR` · `SW_THEME_METRIC`)
        // ----------------------------------------------------------------------
        /**
         * @brief 지금 테마의 색 토큰 @p key(`Namespace.Key`)입니다. 직접 부르지 않고 `SW_THEME_COLOR` 를 쓴다(키를 한 번만 intern 하고, 테스트가 소스에서 키를 모은다).
         * @details 표에 없는 키면 키마다 한 번 오류를 남기고 자홍색이다(빠진 텍스처처럼 화면에서 보인다 — 지역화의 빠진 키가 키 글자로 보이는 것과 같은 자리).
         */
        static const Color& findColor( const hashed_string& key );
        /** @brief 키 형으로 찾습니다(`SW_THEME_COLOR_KEY` — 등록 줄 · 값 목록이 든 키). 빈 키는 없는 색이다(마젠타와 오류). */
        static const Color& findColor( EditorThemeColorKey key ) { return findColor( key.getInterned() ); }
        /** @brief 열거값의 색(`ENUMERATOR( Color = "Signal.Error" )`)입니다. 값마다 색을 고르는 switch 를 두지 않는다. 적지 않은 값은 빈 키라 오류와 자홍색이다(대조: `EditorThemeKeys` 테스트). */
        template <typename E>
        static const Color& findEnumColor( E value )
        {
            return findColor( EnumNameCache::getEnumeratorEditorMetadata( value )._color );
        }
        /** @brief 지금 테마의 수치 토큰 @p key 입니다(96 DPI 픽셀 · 비율, DPI 배율은 곱하지 않은 값). 없으면 키마다 한 번 오류를 남기고 0 입니다. `SW_THEME_METRIC` 을 쓴다. */
        static float32 findMetric( const hashed_string& key );
        /** @brief 씬 뷰 호버 강조 색입니다. 강조색을 밝고 반투명하게 만든 색이며 선택 주황보다 약하고 테마를 따릅니다. */
        static Color getViewportHoverColor();

        // ----------------------------------------------------------------------
        // 2) UI 텍스트와 스타일 헬퍼
        // ----------------------------------------------------------------------
        static void textAccent( const utf8* pText );
        static void textSuccess( const utf8* pText );
        static void textWarning( const utf8* pText );
        static void textError( const utf8* pText );
        static void textMuted( const utf8* pText );
        static void textInfo( const utf8* pText );

        // 서식이 필요한 색 글(`"Frame #%u"`)은 `ScopedEditorStyle{ { ImGuiCol_Text, 색 } }` 범위 안에서 `ImGui::Text` 로 그린다.

        /** @brief 단추 색 셋(바탕 · 호버 · 누름)을 강조색으로 바꾼 범위입니다. */
        [[nodiscard]] static ScopedEditorStyle pushAccentButton( float32 alpha = 1.0f );
        /** @brief 머리 색 셋(바탕 · 호버 · 누름)을 강조색으로 바꾼 범위입니다. */
        [[nodiscard]] static ScopedEditorStyle pushAccentHeader( float32 alpha = 1.0f );

        // ----------------------------------------------------------------------
        // 3) 리소스와 애셋 아이콘, 테마 색상 헬퍼
        // ----------------------------------------------------------------------
        /** @brief 폴더용 테마 색을 반환합니다. */
        static Color getFolderColor();

        /** @brief 열림 · 닫힘 상태에 맞는 폴더 아이콘 문자열을 반환합니다(SW_EDITOR_ICON( "FolderOpen" ) / kFolder). */
        static const utf8* getFolderIcon( bool bOpened = false );

        /** @brief 종류의 에디터 아이콘을 반환합니다. 애셋 종류 등록을 따릅니다. 알 수 없음이면 일반 파일 아이콘입니다. */
        static const utf8* getAssetTypeIcon( const EditorAssetType& kind );
        /** @brief 종류의 색을 반환합니다. 애셋 종류 등록을 따르고, 액센트 종류는 테마 액센트를 씁니다. 알 수 없음이면 흐린 글자색입니다. */
        static Color getAssetTypeColor( const EditorAssetType& kind );

        /** @brief 이미 찾은 종류 등록의 아이콘 · 색입니다(nullptr 이면 알 수 없음). 한 경로의 아이콘 · 색 · 동작을 함께 쓰는 쪽은 등록을 한 번만 찾아 이 판을 부른다 — 찾기는 등록된 종류의 규칙을 모두 훑는다. */
        static const utf8* getAssetTypeIcon( const EditorAssetTypeRegistration* pRegistration );
        static Color       getAssetTypeColor( const EditorAssetTypeRegistration* pRegistration );

        /** @brief 경로(확장자)에 맞는 애셋 아이콘을 반환합니다. */
        static const utf8* getAssetIconForPath( string_view path, bool bIsFolder = false );

        /** @brief 경로(확장자)에 맞는 테마 색을 반환합니다. */
        static Color getAssetColorForPath( string_view path, bool bIsFolder = false );

        /**
         * @brief "아이콘 + 공백 두 개 + 라벨" 문자열을 만듭니다. ImGui 라벨 앞에 아이콘을 붙일 때 씁니다.
         * @details 반환값은 자기 버퍼를 든 값이다(`EditorIconLabel`). ImGui 호출 인자로 바로 넘긴다. 한 호출에 두 번 넘겨도 된다.
         */
        static EditorIconLabel makeIconLabel( const utf8* pIcon, const utf8* pLabel );
        /**
         * @brief 현지화한 @p pLabel 을 보이고 ID 는 @p pStableID(영어 리터럴)로 고정한 라벨입니다. 버튼 · 메뉴 항목처럼 라벨이 ID 인 위젯에 씁니다.
         * @details 번역 글을 ID 로 쓰면 언어를 바꿀 때 ID 가 바뀌어 열린 상태 · 단축 경로가 흔들린다. 글만 그리는 곳은 두 인자 판을 쓴다.
         */
        static EditorIconLabel makeIconLabel( const utf8* pIcon, const utf8* pLabel, const utf8* pStableID );
        /** @brief 아이콘 없이 "라벨###고정 ID" 입니다 — 현지화한 라벨을 보이는 위젯(콤보 · 메뉴 · 라디오 · 체크박스)의 ID 를 언어와 무관하게 고정한다. */
        static EditorIconLabel makeStableLabel( const utf8* pLabel, const utf8* pStableID );

        /**
         * @brief 아이콘 글리프 하나를 사각형 가운데에 그립니다. 글리프 높이는 사각형 짧은 변의 @p sizeRatio 배입니다.
         * @details 콘텐츠 브라우저의 종류 아이콘 썸네일이 쓴다. 글리프 폭과 높이는 그 글꼴 크기로 측정한다. 가운데는 글자 기준선이 아니라 글리프 상자의 가운데다.
         */
        static void drawCenteredGlyph( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition, const utf8* pGlyph, const Color& color, float32 sizeRatio );
    };

    /**
     * @class EditorPx
     * @brief 96 DPI 기준의 논리 px 입니다. ImGui 에는 `toScreen()` 이 배율을 곱한 화면 px 로만 넘어갑니다.
     * @details float 로 저절로 바뀌지 않아 배율을 빠뜨리거나 두 번 곱할 수 없다(언리얼 Slate 의 슬레이트 단위 자리).
     *          글 칸 너비 · 열 자리처럼 글자 크기를 따르는 값은 `EditorChrome::measureColumns`(글자 칸 수)로 재고,
     *          이 형식은 그림 · 점 · 선 굵기처럼 글자와 무관한 크기에 쓴다.
     */
    class EditorPx
    {
    public:
        constexpr explicit EditorPx( float32 logical )
            : _logical( logical ) {}

        /** @brief 지금 DPI 배율을 곱한 화면 px 입니다. */
        [[nodiscard]] float32 toScreen() const { return _logical * EditorThemeUtil::getDPIScale(); }

    private:
        float32 _logical;
    };
} // namespace sw::editor

/**
 * @brief 테마 색 토큰 `Namespace.Key` 입니다(`Content/editor/resource/theme/` 의 `.tokens.json` 파일 `_color`). 두 인자 모두 문자열 리터럴이어야 한다 — 목록(`EditorThemeColorKeyList`)에 없는 키는 컴파일되지 않는다.
 * @details `SW_LOCKEY` 와 같은 모양이다. 키는 이름마다 한 번만 intern 한다(`EditorCheckedName::internAt`).
 */
#define SW_THEME_COLOR( NamespaceLiteral, KeyLiteral ) \
    ::sw::editor::EditorThemeUtil::findColor( ::sw::editor::EditorThemeColorKey::internAt<::sw::editor::EditorThemeColorKey::findIndex( NamespaceLiteral "." KeyLiteral )>() )
/** @brief 테마 수치 토큰 `Namespace.Key` 입니다(`_metric`, 96 DPI 픽셀 · 비율). 규칙은 `SW_THEME_COLOR` 와 같다. */
#define SW_THEME_METRIC( NamespaceLiteral, KeyLiteral ) \
    ::sw::editor::EditorThemeUtil::findMetric( ::sw::editor::EditorThemeMetricKey::internAt<::sw::editor::EditorThemeMetricKey::findIndex( NamespaceLiteral "." KeyLiteral )>() )
