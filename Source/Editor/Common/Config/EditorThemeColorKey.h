/**
 * @file EditorThemeColorKey.h
 * @brief 테마 토큰의 키 형(`EditorThemeColorKey` · `EditorThemeMetricKey`)과 리터럴 매크로입니다. 값은 `Content/editor/resource/theme/<이름>.tokens.json` 에만 있습니다.
 */
#pragma once
#include "Editor/Common/Config/EditorCheckedName.h"

#include "sw/config/EditorThemeKeys.gen.h"

namespace sw::editor
{
    /**
     * @brief 테마 색 키(`_color`)와 수치 키(`_metric`)입니다.
     * @details 목록 `EditorThemeColorKeyList` · `EditorThemeMetricKeyList` 는 configure 때 바탕 벌(`_base` 가 없는 토큰 파일 — `dark.tokens.json`)에서 만든다
     *          (`Scripts/generators/editor_checked_names_header.py`). 토큰을 더하는 곳은 바탕 벌 한 줄이고 다른 벌은 물려받는다.
     *          실행 때 읽은 벌이 목록과 다르면 `EditorThemeTokens::loadTheme` 이 멈춘다.
     */
    using EditorThemeColorKey  = EditorCheckedName<EditorThemeColorKeyList>;
    using EditorThemeMetricKey = EditorCheckedName<EditorThemeMetricKeyList>;
} // namespace sw::editor

/**
 * @brief 테마 색 키 `Ns.Key` 입니다(`EditorThemeColorKey`). 등록 줄 · 값 목록처럼 색을 나중에 찾는 자리가 든다(찾기는 `EditorThemeUtil::findColor`).
 * @details 두 인자 모두 문자열 리터럴이어야 한다. 목록(`EditorThemeColorKeyList`)에 없는 키는 컴파일되지 않는다.
 */
#define SW_THEME_COLOR_KEY( NamespaceLiteral, KeyLiteral ) ::sw::editor::EditorThemeColorKey::makeAt<::sw::editor::EditorThemeColorKey::findIndex( NamespaceLiteral "." KeyLiteral )>()
/** @brief 테마 수치 키 `Ns.Key` 입니다(`EditorThemeMetricKey`). 규칙은 `SW_THEME_COLOR_KEY` 와 같다. */
#define SW_THEME_METRIC_KEY( NamespaceLiteral, KeyLiteral ) ::sw::editor::EditorThemeMetricKey::makeAt<::sw::editor::EditorThemeMetricKey::findIndex( NamespaceLiteral "." KeyLiteral )>()
