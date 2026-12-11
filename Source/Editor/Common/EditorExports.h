/**
 * @file EditorExports.h
 * @brief EditorModule SHARED DLL 의 `SW_EDITOR_API` 자리입니다(Dev 전용 — 확장 모듈 `Game_EditorPlugin_*` · `SWGameEditor` 가 링크합니다).
 * @details 값은 CMake 가 준다. EditorModule 과 그 이미지에 드는 코어 오브젝트는 내보내기, 링크한 확장 모듈은 가져오기다(`sw_configure_dll_exports( … EDITOR )`).
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_EDITOR_API )
    #error "Editor headers are only for EditorModule and the editor extension modules that link it"
#endif
