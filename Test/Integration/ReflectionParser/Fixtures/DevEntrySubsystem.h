// EXPECT-GEN: struct DescProvider<sw::fixture::DevEntryFixtureSubsystem>
// EXPECT-NOT-GEN: sizeof( Self ) == 0
// EXPECT-NOT-GEN: kSubsystemName
// EXPECT-META: "Fixture.Remaining"
// EXPECT-META: "Fixture.ReadyFlag"
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Subsystem/Subsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 이름이 형식 이름과 같은 서브시스템은 개발 명령 · 감시 값을 단다. 검사는 파서가 끝내고 생성 코드에는 단언이 남지 않는다.
    REFLECT()
    class DevEntryFixtureSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY();
        SW_SUBSYSTEM_NAME( "DevEntryFixtureSubsystem", MemoryTag::Game );

        FUNCTION( Watch = "Fixture.Remaining", Tooltip = "remaining count of key" )
        optional<int32> readRemaining( int32 key ) const { return key > 0 ? optional<int32>{ key } : optional<int32>{}; }

    private:
        PROPERTY( NoSave, ReadOnly, Watch = "Fixture.ReadyFlag", Tooltip = "1 while ready" )
        uint8 _bReady : 1;
        PROPERTY( NoSave, ReadOnly, Watch = "Fixture.Ratio", Tooltip = "progress ratio" )
        float32 _ratio{ 0.0f };
    };
} // namespace sw::fixture
