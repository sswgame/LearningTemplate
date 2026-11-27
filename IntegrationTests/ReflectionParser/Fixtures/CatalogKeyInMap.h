// EXPECT-ERROR: holds a catalog key
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Reference/CatalogKey.h"

namespace sw::fixture
{
    struct FixtureMapEntryDef
    {
    };

    /** @brief 맵 값이 다시 목록이면 쿠커가 `<entry>` 글 하나로 읽을 수 없어 생성 오류다. 한 겹 맵 · EnumArray 의 값은 받는다. */
    REFLECT()
    struct CatalogKeyInMapType
    {
        REFLECT_BODY();
        PROPERTY()
        unordered_map<int32, vector<CatalogKey<FixtureMapEntryDef>>> _mapKey;
    };
} // namespace sw::fixture
