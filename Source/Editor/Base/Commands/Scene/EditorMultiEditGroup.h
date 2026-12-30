/**
 * @file EditorMultiEditGroup.h
 * @brief 여러 오브젝트를 한 번에 고치는 판단입니다(ImGui 없음 — EditorTest 가 테스트합니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    struct TypeInfo;

    class Component;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    /** @brief 다중 편집의 공통 컴포넌트 하나입니다. 오브젝트마다 그 타입의 첫 컴포넌트를 선택 순서로 담습니다. */
    struct SW_EDITOR_API EditorMultiEditGroup
    {
        const TypeInfo*    _pType{ nullptr };
        vector<Component*> _listComponent; ///< 선택 순서 — 첫 원소가 주 선택의 것

        // 언리얼 · 유니티의 다중 선택 편집 판단입니다. 공통 컴포넌트만 그리고, 다른 값은 혼합으로 보입니다. 고친 값 자리를 나머지에 쓰는 것은 속성 그리드의 편집 요청(`PropertyEditRequest`)입니다.
        /** @brief 모든 오브젝트가 가진 컴포넌트 타입을 주 선택의 컴포넌트 순서대로 모읍니다(먼저 비운다). 오브젝트가 하나면 그 오브젝트의 컴포넌트 전부입니다. */
        static void collectCommonComponents( const vector<GameObject*>& listObject, vector<EditorMultiEditGroup>& outListCommon );
    };
} // namespace sw::editor
