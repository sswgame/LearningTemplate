/**
 * @file EditorFontSetup.h
 * @brief 에디터 ImGui 폰트(본문 · 한글 · 아이콘)를 구성합니다.
 *
 * @details 폰트 구성만 ImGui 를 필요로 하므로 UI 없는 도구와 따로 둡니다. 프로젝트 경로 해석이나 애셋 종류 판별 같은 UI 와
 *          무관한 유틸이 UI 라이브러리를 끌고 다니지 않아야 단위 테스트가 그 도구를 링크할 수 있습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"

struct ImFontAtlas;  // imgui.h
struct ImFontLoader; // imgui_internal.h

namespace sw
{
    class DiskPath;
    class FontSubsystem;
} // namespace sw

namespace sw::editor
{
    struct EditorIconGlyphTable;
    struct EditorStyleFont; // Shell/Widget/EditorWidgets.h

    /**
     * @class EditorFontSetup
     * @brief 에디터 ImGui 폰트 구성과 그 결과(고정폭 글꼴 · em 비)입니다. ImGui 컨텍스트의 주인(`ImGuiEditor`)이 멤버로 든다.
     * @details 셸이 에디터 범위에 빌려 건다(`EditorSubsystem::getInEditorScope<const EditorFontSetup>()`). 테마 크기 바꾸기와 고정폭 글꼴을 쓰는 패널이 읽는다.
     */
    class EditorFontSetup
    {
    public:
        EditorFontSetup();

        /**
         * @brief `SystemFontLocator` 의 후보 표로 ImGui 본문 · 한글 · 아이콘 폰트를 구성합니다. 아이콘 글리프 범위는 @p iconTable(읽은 표)이 주고, OS 글꼴 찾기 · 글꼴 치수 읽기는 @p fonts 가 하며, 글자 크기는 테마 @p themeName(환경설정 Appearance)의 토큰이다.
         * @details 에디터 범위가 서기 전(ImGui 컨텍스트 기동 단계)에 불리므로 표 · 글꼴 서비스 · 테마 이름을 범위에서 찾지 않고 인자로 받는다(셸이 넘긴다).
         *          @p fontLoader 는 글자를 굽는 FreeType 로더다. 아틀라스가 가리키므로 ImGui 컨텍스트보다 오래 살아야 한다.
         * @return 테마 글자 크기를 읽고 본문 · 한글 · 아이콘 글꼴을 모두 찾았으면 true. 하나라도 없으면 무엇이 없는지 오류로 남기고 false 다 —
         *         ImGui 기본 글꼴로 대신하지 않는다(고칠 곳은 `SystemFontLocator` 의 후보 표다).
         */
        [[nodiscard]] bool apply( const EditorIconGlyphTable& iconTable, FontSubsystem& fonts, const string& themeName, const ImFontLoader& fontLoader );
        /**
         * @brief 테마 글자 크기(em px — CSS 와 같은 뜻)를 본문 글꼴의 ImGui 크기로 바꿉니다.
         * @details ImGui 의 FreeType 로더는 "어센더 - 디센더 = 크기" 로 맞춘다(`FT_SIZE_REQUEST_TYPE_REAL_DIM`). 그 비가 글꼴마다 달라(Segoe UI 1.33,
         *          Consolas 1.0) 같은 14 가 em 10.5 px 와 14 px 로 그려졌다 — 토큰을 em 으로 두고 글꼴마다 그 비를 곱한다. `apply` 전이면 단언한다.
         */
        float32 toBaseFontSize( float32 emSize ) const;
        /**
         * @brief 본문과 같은 em 크기의 고정폭 글꼴(한글 · 아이콘 병합)입니다. 로그 · 콘솔 줄처럼 열이 맞아야 읽히는 글에만 쓴다.
         * @details 거는 것은 범위다: `const ScopedEditorStyle mono( EditorSubsystem::getInEditorScope<const EditorFontSetup>().getMonoFont() );`.
         *          앱 화면 규칙: 글꼴은 하나, 둘째 글꼴은 한 가지 일만(언리얼 · VS Code 도 UI 는 산세리프, 출력 로그만 고정폭).
         */
        [[nodiscard]] EditorStyleFont getMonoFont() const;

    private:
        /** @brief 후보 이름 가운데 에디터 글꼴 폴더 · OS 글꼴 폴더에 처음 있는 파일의 절대 경로입니다. 없으면 빈 글입니다. */
        static DiskPath findFontFile( FontSubsystem& fonts, vector_reference<const string_view> listFileName );
        /** @brief 글꼴 파일의 (어센더 - 디센더) / em 입니다 — ImGui FreeType 로더가 크기를 맞추는 높이다. 읽지 못하면 오류를 남기고 false 다. */
        [[nodiscard]] static bool readEmRatio( FontSubsystem& fonts, const DiskPath& path, float32& outRatio );
        /**
         * @brief 글꼴 소스마다 대표 글자를 읽어 FreeType 자동 힌터의 분석을 기동 단계에서 끝냅니다. 아틀라스에는 아무것도 굽지 않습니다.
         * @details 힌터는 글꼴마다 첫 글자에서 문자표 전체를 훑는다(소스 하나에 0.15 ~ 0.4 ms, 그 뒤 글자는 0.02 ms 아래). 두면 한글 · 고정폭을 처음 그리는 프레임이 소스 여럿의 값을 한꺼번에 치른다.
         */
        static void analyzeFontSources( ImFontAtlas& atlas );

    private:
        int32   _monoFontIndex; ///< 고정폭 글꼴의 아틀라스 번호(`ImFontAtlas::Fonts` 의 색인 형식 — 글꼴은 아틀라스가 소유한다)
        float32 _baseEmRatio;   ///< 본문 글꼴의 (어센더 - 디센더) / em
        float32 _monoEmRatio;   ///< 고정폭 글꼴의 (어센더 - 디센더) / em
    };
} // namespace sw::editor
