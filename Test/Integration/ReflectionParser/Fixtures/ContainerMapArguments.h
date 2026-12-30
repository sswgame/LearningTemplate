// EXPECT-ERROR: needs 2 type argument(s) the parser can read
// 맵 컨테이너는 키 · 값 두 형식 인자를 clang 형식에서 읽는다 — 하나뿐이면 예전에는 키 · 값이 빈 채로 이어 갔다.
// 컨테이너 표는 바깥 템플릿 이름으로 찾으므로, 이름이 같고 인자가 하나인 템플릿이 그 꼴이다.
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    template <typename T>
    class unordered_map
    {
    public:
        vector<T> _list;
    };

    REFLECT()
    struct ContainerMapArgumentsOwner
    {
        REFLECT_BODY();
        PROPERTY()
        unordered_map<int32> _map{};
    };
} // namespace sw::fixture
