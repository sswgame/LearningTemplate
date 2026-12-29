// EXPECT-ERROR: ListPlaceOnSetOrMapType::_setTag' - the field must be a list. Write ChildElement for one struct
// EXPECT-ERROR: ListPlaceOnSetOrMapType::_setMark' - the field must be a list. Write Required for one value
// EXPECT-ERROR: ListPlaceOnSetOrMapType::_mapValue' - a set, a map or a nested container has no rows
#pragma once
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    /** @brief 집합 · 맵은 줄을 자리 순서로 채울 수 없어 목록 자리 키를 달면 생성 오류다(읽기가 널 시퀀스를 역참조했다). */
    REFLECT()
    struct ListPlaceOnSetOrMapType
    {
        REFLECT_BODY();
        PROPERTY( RepeatedElement )
        set<string> _setTag;
        PROPERTY( NonEmpty )
        set<string> _setMark;
        PROPERTY( ChildElement )
        unordered_map<string, string> _mapValue;
    };
} // namespace sw::fixture
