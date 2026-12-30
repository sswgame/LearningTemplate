// EXPECT-GEN: using namespace ::sw::fixture
// EXPECT-GEN: using EnumData = ItemTraits
// EXPECT-GEN: #line 26 "
// EXPECT-GEN: static constexpr EnumData kData_First = { makeWeight( 1, 2 ), "a, b", true }
// EXPECT-GEN: static constexpr EnumData kData_Second = { 3, "c", false }
// EXPECT-GEN: static constexpr EnumData kData_Third = makeTraits( 4 )
// EXPECT-GEN: static constexpr auto kArrData = ::sw::EnumArray<E, EnumData>::makeKeyed( {
// EXPECT-GEN: { E::First, kData_First },
// EXPECT-GEN: , nullptr, 0, {}, ::sw::EnumDataDesc::of( kArrData )
// 열거자 값은 C++ 원문 그대로 옮긴다. 괄호 · 따옴표 안의 쉼표에서 나누지 않고, 괄호로 끝나는 식도 자르지 않는다. 형식은 열거 뒤에 선언해도 된다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    constexpr int32 makeWeight( int32 base, int32 scale )
    {
        return base * scale;
    }

    ENUM( Data = "ItemTraits" )
    enum class ItemType : uint8
    {
        First ENUMERATOR( Data = { makeWeight( 1, 2 ), "a, b", true }, DisplayName = "First item" ) = 0,
        Second ENUMERATOR( Data = { 3,
                                    "c", false } ),
        Third ENUMERATOR( Data = makeTraits( 4 ) ),
        Count,
    };

    struct ItemTraits
    {
        int32       _weight;
        const utf8* _pName;
        bool        _bHeavy;
    };

    constexpr ItemTraits makeTraits( int32 weight )
    {
        return { weight, "", false };
    }
} // namespace sw::fixture
