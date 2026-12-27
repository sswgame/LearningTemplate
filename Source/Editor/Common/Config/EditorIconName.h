/**
 * @file EditorIconName.h
 * @brief 에디터 아이콘 이름 형(`EditorIconName`)과 `SW_EDITOR_ICON_NAME` 입니다. 등록 줄 · 상수 표가 아이콘 표(`EditorIconGlyphTable.h`)를 끌어오지 않고 이름을 든다.
 */
#pragma once
#include "Editor/Common/Config/EditorCheckedName.h"

#include "sw/config/EditorIconNames.gen.h"

namespace sw::editor
{
    /**
     * @brief 아이콘 이름입니다(글리프가 아니다 — 그릴 때 `EditorIconGlyphTable::findGlyphByName` 으로 바꾼다). `SW_EDITOR_ICON_NAME` 만 만든다.
     * @details 목록 `EditorIconNameList` 는 configure 때 아이콘 표(`sw_editor_icons.glyphs.xml`)에서 만든다(`Scripts/generators/editor_checked_names_header.py`).
     *          아이콘을 더하는 곳은 그 표 한 줄이다. 실행 때 읽은 표가 목록과 다르면 `EditorIconGlyphTable::loadFromAsset` 이 멈춘다.
     */
    using EditorIconName = EditorCheckedName<EditorIconNameList>;
} // namespace sw::editor

/**
 * @brief 아이콘 이름 리터럴입니다(`EditorIconName`). 등록 줄 · 상수 표처럼 나중에 찾는 자리가 쓴다. 목록(`EditorIconNameList`)에 없는 이름은 컴파일되지 않는다.
 * @details 글이 아니라 형이라 단추 글로 넘길 수 없다. 그리는 쪽은 `EditorIconGlyphTable::findGlyphByName` 으로 글리프를 받는다.
 */
#define SW_EDITOR_ICON_NAME( NameLiteral ) ::sw::editor::EditorIconName::makeAt<::sw::editor::EditorIconName::findIndex( NameLiteral )>()
