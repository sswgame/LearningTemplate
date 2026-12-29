/**
 * @file EditorThemeTokens.h
 * @brief 에디터 테마의 디자인 토큰입니다. 원본은 `Content/editor/resource/theme/<이름>.tokens.json` 이고 이 파일은 그 형식(리플렉션)과 읽기 · 해석을 맡습니다.
 * @details 토큰은 색 · 모서리 · 간격 · 테두리 · 글꼴 크기 · 아이콘 크기 · 밀도이고, 파일에는 키(`Namespace.Key`) → 값 표 둘(`_color` · `_metric`)로 적는다.
 *          ImGui 스타일은 토큰에서만 만든다(`EditorThemeUtil::applyTheme`). 패널 코드는 색이나 간격을 숫자로 적지 않고 키로 가리킨다(`SW_THEME_COLOR` · `SW_THEME_METRIC`).
 *          언리얼의 에디터 테마 JSON(`EditorThemes` 폴더, `FStyleColors`) · Slate 스타일셋의 이름 키, 유니티 UI Toolkit 의 USS 변수, Godot 의 Theme 리소스(형식 · 이름 키)에 해당한다.
 *
 *          색은 sRGB 16진 글자(`#RRGGBB` · `#RRGGBBAA`)다. ImGui 가 색을 그대로 출력 값으로 쓰므로 선형 변환은 하지 않는다.
 *          주의: 키 모양이 틀렸거나 색 글자가 틀리면 읽기 오류다. 벌끼리 키 묶음이 다르면 그 벌을 쓰지 않는다(한 벌만 고친 오타가 다른 벌에서 빈 색으로 보이지 않게).
 *          주의: `Typography.IconScale` 은 글꼴 아틀라스를 만들 때만 읽는다(아이콘 글꼴을 본문 글꼴에 합칠 때의 크기 비율). 바꾸면 에디터를 다시 띄워야 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineFwd.h"

namespace sw
{
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    struct EditorThemeConfig;
    struct EditorThemeDef;

    /**
     * @struct EditorThemeTokens
     * @brief 토큰 파일을 찾고, 읽고, 실행 값(`EditorThemeConfig`)으로 해석합니다.
     */
    struct SW_EDITOR_API EditorThemeTokens
    {
        static constexpr const utf8* kFolderName = "theme";        ///< 에디터 팩(`editor`) 아래 폴더
        static constexpr const utf8* kExtension  = ".tokens.json"; ///< 토큰 파일 접미사

        /** @brief 토큰 폴더의 절대 경로입니다. 콘텐츠 루트가 없으면 빈 문자열입니다. */
        static DiskPath getFolderPath();
        /** @brief 폴더에 있는 벌의 이름(접미사를 뺀 파일 이름)을 이름순으로 씁니다. */
        static void listThemeNames( vector<string>& outListName );
        /** @brief @p name 벌을 읽고 해석합니다 — 코드가 쓰는 키(`EditorThemeColorKey.h`)가 모두 있어야 한다. 실패하면 그 이유입니다(대상은 파일 경로 · 키). */
        [[nodiscard]] static expected<EditorThemeConfig> loadTheme( string_view name );
        /** @brief 에셋 id(`editor/theme/dark.tokens.json`)의 벌을 읽고 해석합니다(에셋 데이터 종류 `editortheme` 의 로더). */
        [[nodiscard]] static bool loadThemeAsset( const AssetID& id, EditorThemeConfig& outConfig );
        /** @brief 파일 하나를 바탕(`_base`) 사슬까지 합쳐 읽어 해석합니다(테스트 · 핫 리로드). `_name` 이 파일 이름과 다르면 오류입니다. */
        [[nodiscard]] static expected<EditorThemeConfig> loadThemeFile( const DiskPath& absolutePath );
        /** @brief 읽은 토큰을 실행 값으로 해석합니다. 키가 `Namespace.Key` 모양이 아니거나 색 글자가 형식에 맞지 않거나 필수 수치가 양수가 아니면 그 키가 대상인 오류입니다. */
        [[nodiscard]] static expected<EditorThemeConfig> resolve( const EditorThemeDef& def );
        /** @brief 두 벌의 키 묶음이 다르면 true 와 한쪽에만 있는 키 하나입니다(모든 벌은 같은 키를 가져야 한다). */
        [[nodiscard]] static bool tryGetKeyMismatch( const EditorThemeConfig& reference, const EditorThemeConfig& other, string& outKey );
    };
} // namespace sw::editor
