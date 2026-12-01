/**
 * @file EditorComponentTypeItem.h
 * @brief "Add Component" 목록 한 줄(컴포넌트 종류와 그 표시 값)입니다. ImGui 를 모른다. 그리기는 `EditorComponentMenu` 가 한다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

namespace sw::editor
{
    /**
     * @struct EditorComponentTypeItem
     * @brief 씬에 더할 수 있는 컴포넌트 종류 하나입니다. 글은 리플렉션 표가 쥔 것이라 그 표보다 오래 들지 않는다.
     * @details View(`EditorComponentMenu`)가 씬 헤더 없이 값만 그리게 종류 찾기 · 숨김 판정을 `collectVisible` 에 둔다.
     */
    struct EditorComponentTypeItem
    {
        hashed_string _typeName;
        const utf8*   _pDisplayName = nullptr;
        string_view   _tooltip;
        string_view   _category; ///< 비면 "General" 묶음이다

        /**
         * @brief 메뉴에 올릴 종류를 등록 순서대로 모읍니다(`GameObjectManager::getRegisteredComponentTypeNames` 에서 `HideInMenu` 종류를 뺀다).
         * @return 엔진 서브시스템이 없으면(테스트 호스트) 빈 목록입니다.
         */
        [[nodiscard]] static vector<EditorComponentTypeItem> collectVisible();
    };
} // namespace sw::editor
