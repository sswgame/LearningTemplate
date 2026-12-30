// EXPECT-ERROR: 짝 클래스 'sw::fixture::FieldWatchDevEntries' 에 PROPERTY( Watch ) 가 있다
// TARGET-DEFINE: SW_DEV_TOOLS_API=
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct FieldWatchTargetType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _count{ 0 };
    };

    // 짝 객체는 부를 때마다 새로 만들어 칸에 읽을 값이 없다.
    REFLECT()
    struct FieldWatchDevEntries final : DevEntryExtension<FieldWatchDevEntries, FieldWatchTargetType>
    {
        REFLECT_BODY();
        PROPERTY( NoSave, ReadOnly, Watch = "Fixture.LostCount", Tooltip = "count nobody fills" )
        int32 _lostCount{ 0 };
    };
} // namespace sw::fixture
