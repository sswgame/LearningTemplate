/**
 * @file EditorComponentTypeItem.h
 * @brief "Add Component" 목록 한 줄(컴포넌트 종류와 그 표시 값)과 그 목록 한 벌입니다. ImGui 를 모른다. 그리기는 `EditorComponentMenu` 가 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

namespace sw::editor
{
    /**
     * @struct EditorComponentTypeItem
     * @brief 씬에 더할 수 있는 컴포넌트 종류 하나입니다. 글은 리플렉션 표가 쥔 것이라 그 표(타입 표 세대)가 바뀌기 전까지만 든다.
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

    /**
     * @struct EditorComponentTypeMenu
     * @brief `collectVisible` 결과와 분류 표입니다. 메뉴가 열린 프레임마다 읽으므로 에디터 범위 상태에 두고, 타입 표 세대(모듈 로드 · 해제)가 바뀔 때만 다시 모읍니다.
     */
    struct EditorComponentTypeMenu
    {
        uint32                          _generation{ 0 }; ///< 모은 때의 타입 표 세대(`TypeRegistry::getGeneration`)
        vector<EditorComponentTypeItem> _listItem{};
        map<string, vector<size_t>>     _mapCategorized{}; ///< 분류 이름 → `_listItem` 번호(분류 없음은 "General")

        /** @brief 지금 타입 표 세대의 메뉴입니다. 반환한 참조는 세대가 바뀐 뒤의 다음 호출까지만 유효하다. 에디터 범위가 있어야 한다. */
        [[nodiscard]] static const EditorComponentTypeMenu& get();
    };
} // namespace sw::editor
