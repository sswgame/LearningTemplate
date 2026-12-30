// EXPECT-GEN: struct DescProvider<sw::fixture::FixtureDevEntries>
// EXPECT-META: "Fixture.TargetCount"
// EXPECT-META: "fixture.reset"
// TARGET-DEFINE: SW_DEV_TOOLS_API=
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct ExtendedFixtureType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _count{ 0 };
    };

    // 짝 클래스는 컴포넌트도 서브시스템도 아니지만 대상의 인스턴스를 얹어 부르므로 개발 명령 · 감시 값을 단다.
    REFLECT()
    struct FixtureDevEntries final : DevEntryExtension<FixtureDevEntries, ExtendedFixtureType>
    {
        REFLECT_BODY();
        FUNCTION( Watch = "Fixture.TargetCount", Tooltip = "count of the target" )
        int32 getCount() const { return getTarget()._count; }
        FUNCTION( DevCommand = "fixture.reset", Tooltip = "clear the count of the target" )
        void resetCount() { getTarget()._count = 0; }
    };
} // namespace sw::fixture
