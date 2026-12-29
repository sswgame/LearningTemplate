// EXPECT-ERROR: holds a catalog key
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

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
