/**
 * @file EditorPreferences.cpp
 * @brief 기본 환경설정 섹션의 등록 줄입니다. 테마 섹션(Appearance)은 `EditorThemeUtil.cpp` 에 있습니다.
 */
#include "pch.h"

#include "Editor/Base/Config/EditorPreferences.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"

namespace sw::editor
{
    static const EditorPreferencesAutoRegister<EditorGeneralPreferences>  s_editorGeneralPreferences{ "general", "Editor/General", 100, nullptr };
    static const EditorPreferencesAutoRegister<EditorViewportPreferences> s_editorViewportPreferences{ "viewport", "Editor/Viewport", 300, nullptr };
    static const EditorPreferencesAutoRegister<EditorPlayPreferences>     s_editorPlayPreferences{ "play", "Editor/Play", 350, nullptr };
} // namespace sw::editor
