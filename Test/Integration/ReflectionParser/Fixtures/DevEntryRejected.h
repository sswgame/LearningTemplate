// EXPECT-ERROR: FUNCTION( DevCommand | Watch | WallWatch ) 'sw::fixture::DevEntrySignatureType::openSilently' 에 Tooltip 이 없다
// EXPECT-ERROR: FUNCTION( Watch | WallWatch ) 'sw::fixture::DevEntrySignatureType::readNothing'
// EXPECT-ERROR: FUNCTION( Watch | WallWatch ) 'sw::fixture::DevEntrySignatureType::readPair'
// EXPECT-ERROR: FUNCTION( DevCommand ) 'sw::fixture::DevEntrySignatureType::spawnCount'
// EXPECT-ERROR: FUNCTION( Watch, WallWatch ) 'sw::fixture::DevEntrySignatureType::readClock'
// EXPECT-ERROR: 를 단 'sw::fixture::DevEntrySignatureType' 가 Component 도 Subsystem 도 DevEntryExtension 도 아니다
// EXPECT-ERROR: 'sw::fixture::RenamedDevEntrySubsystem' 의 kSubsystemName 이 형식 이름과 다르다(읽은 값 'OldDevEntrySubsystem')
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Subsystem/Subsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 개발 도구가 부를 수 없는 서명과, 인스턴스를 찾을 수 없는 형식을 함께 적었다.
    REFLECT()
    struct DevEntrySignatureType
    {
        REFLECT_BODY();

        FUNCTION( DevCommand = "fixture.open" )
        void openSilently() {}

        FUNCTION( Watch = "Fixture.Nothing", Tooltip = "nothing" )
        void readNothing() const {}

        FUNCTION( Watch = "Fixture.Pair", Tooltip = "two keys" )
        int32 readPair( int32 first, int32 second ) const { return first + second; }

        FUNCTION( DevCommand = "fixture.spawn", Tooltip = "spawn" )
        expected<int32> spawnCount() { return 1; }

        FUNCTION( Watch = "Fixture.Clock", WallWatch = "Fixture.WallClock", Tooltip = "two clocks" )
        int32 readClock() const { return 0; }
    };

    // 개발 도구는 형식 이름으로 서브시스템을 찾는다.
    REFLECT()
    class RenamedDevEntrySubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY();
        SW_SUBSYSTEM_NAME( "OldDevEntrySubsystem", MemoryTag::Game );

        FUNCTION( Watch = "Fixture.Count", Tooltip = "count" )
        int32 readCount() const { return 0; }
    };
} // namespace sw::fixture
