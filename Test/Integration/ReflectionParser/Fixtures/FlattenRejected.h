// EXPECT-ERROR: PROPERTY( Flatten ) on 'sw::fixture::FlattenOutsideStruct::_part' - the member must be a value of a REFLECT() struct declared inside
// EXPECT-ERROR: PROPERTY( Flatten ) on 'sw::fixture::FlattenHiddenMember::_part' - struct 'sw::fixture::FlattenHiddenMember::Part' has a base
// EXPECT-ERROR: PROPERTY( FlattenAfter = "_missing" ) on 'sw::fixture::FlattenMissingPlace::_part._value'
// EXPECT-ERROR: PROPERTY( FlattenAfter = "_count" ) on 'sw::fixture::FlattenSharedPlace::_part._second'
// EXPECT-ERROR: 'sw::fixture::FlattenTakenName' has two members named '_value' after PROPERTY( Flatten )
// EXPECT-ERROR: PROPERTY( FlattenAfter = "_count" ) on 'sw::fixture::FlattenAfterOnPlainType::_value' - only a member of a struct that another type flattens takes it
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 다른 헤더의 구조체를 펼치면 그 헤더가 바뀌어도 이 산출물이 다시 나오지 않는다. 바깥 형식 안에 선언한 것만 받는다.
    REFLECT()
    struct FlattenSeparatePart
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _value{ 0 };
    };

    REFLECT()
    struct FlattenOutsideStruct
    {
        REFLECT_BODY();
        PROPERTY( Flatten )
        FlattenSeparatePart _part{};
    };

    // 생성 코드는 바깥 형식의 자리에서 읽어 비공개 칸에 닿지 못한다.
    REFLECT()
    struct FlattenHiddenMember
    {
        REFLECT_BODY();

        REFLECT()
        struct Part
        {
            REFLECT_BODY();

        private:
            PROPERTY()
            int32 _value{ 0 };
        };

        PROPERTY( Flatten )
        Part _part{};
    };

    REFLECT()
    struct FlattenMissingPlace
    {
        REFLECT_BODY();

        REFLECT()
        struct Part
        {
            REFLECT_BODY();
            PROPERTY( FlattenAfter = "_missing" )
            int32 _value{ 0 };
        };

        PROPERTY( Flatten )
        Part _part{};
    };

    // 한 칸 뒤에 둘이 서면 순서가 둘이다.
    REFLECT()
    struct FlattenSharedPlace
    {
        REFLECT_BODY();

        REFLECT()
        struct Part
        {
            REFLECT_BODY();
            PROPERTY( FlattenAfter = "_count" )
            int32 _first{ 0 };
            PROPERTY( FlattenAfter = "_count" )
            int32 _second{ 0 };
        };

        PROPERTY()
        int32 _count{ 0 };
        PROPERTY( Flatten )
        Part _part{};
    };

    REFLECT()
    struct FlattenTakenName
    {
        REFLECT_BODY();

        REFLECT()
        struct Part
        {
            REFLECT_BODY();
            PROPERTY()
            int32 _value{ 0 };
        };

        PROPERTY()
        int32 _value{ 0 };
        PROPERTY( Flatten )
        Part _part{};
    };

    REFLECT()
    struct FlattenAfterOnPlainType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _count{ 0 };
        PROPERTY( FlattenAfter = "_count" )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
