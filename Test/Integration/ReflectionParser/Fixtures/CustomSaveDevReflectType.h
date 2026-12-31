// EXPECT-GEN: #include "Foundation/Reflection/DevValueType.h"
// EXPECT-GEN: struct DescProvider<sw::fixture::DevReflectEntry>
// EXPECT-GEN: { "_undeclared",
// EXPECT-GEN: &::sw::DevValueTypeOf<decltype( Self::_undeclared )>::kType
// EXPECT-GEN: &::sw::DevValueTypeOf<decltype( Self::_listEntry )>::kType
// EXPECT-GEN: &::sw::DevValueTypeOf<decltype( Self::_pEntry )>::kType
// EXPECT-GEN: &::sw::DevValueTypeOf<decltype( Self::_entry )>::kType
// EXPECT-GEN: offsetof( Self, _pBorrowed )
// EXPECT-NOT-GEN: decltype( Self::_pBorrowed )
// EXPECT-NOT-GEN: { "_spare",
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StateIO;
} // namespace sw

namespace sw::fixture
{
    // 개발 전용 형식은 선언 없는 멤버도 개발 구성 칸이 된다. 남의 값을 가리키는 포인터는 자리만 들고 값 형식 묶음이 없다.
    REFLECT( DevReflect )
    struct DevReflectEntry
    {
        REFLECT_BODY( DevReflect );

        int32                  _undeclared{ 0 };
        int32*                 _pBorrowed{ nullptr };
        [[maybe_unused]] uint8 _spare : 7;
    };

    // 표지를 단 형식은 담는 형식 안에서도 손으로 싣는 값으로 받아들인다.
    REFLECT()
    struct CustomSaveDevReflectType
    {
        REFLECT_BODY();
        void serializeState( ::sw::StateIO& io );

        PROPERTY( RuntimeState )
        int32 _count{ 0 };
        PROPERTY( CustomSave )
        vector<DevReflectEntry> _listEntry{};
        PROPERTY( CustomSave )
        unique_ptr<DevReflectEntry> _pEntry{};
        PROPERTY( CustomSave )
        optional<DevReflectEntry> _entry{};
    };
} // namespace sw::fixture
