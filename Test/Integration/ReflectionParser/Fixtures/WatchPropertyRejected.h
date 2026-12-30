// EXPECT-ERROR: PROPERTY( Watch ) 'sw::fixture::WatchPropertyType::_silentCount' 에 Tooltip 이 없다
// EXPECT-ERROR: PROPERTY( Watch ) 'sw::fixture::WatchPropertyType::_label'
// EXPECT-ERROR: PROPERTY( Watch ) 'sw::fixture::WatchPropertyType::_listScore'
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 필드 감시 값은 도움말이 있는 수 · bool 하나다.
    REFLECT()
    struct WatchPropertyType
    {
        REFLECT_BODY();

        PROPERTY( Watch = "Fixture.SilentCount" )
        int32 _silentCount{ 0 };

        PROPERTY( Watch = "Fixture.Label", Tooltip = "text" )
        string _label{};

        PROPERTY( Watch = "Fixture.Scores", Tooltip = "list" )
        vector<int32> _listScore{};
    };
} // namespace sw::fixture
