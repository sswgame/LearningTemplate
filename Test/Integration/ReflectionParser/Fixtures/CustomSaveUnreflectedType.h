// EXPECT-ERROR: 'sw::fixture::CustomSaveUnreflectedType::_listEntry' holds 'sw::fixture::UnreflectedEntry'
// EXPECT-ERROR: 'sw::fixture::CustomSaveUnreflectedType::_pEntry' holds 'sw::fixture::UnreflectedEntry'
// EXPECT-ERROR: 'sw::fixture::CustomSaveUnreflectedType::_entry' holds 'sw::fixture::UnreflectedEntry'
// EXPECT-ERROR: 'sw::fixture::CustomSaveUnreflectedType::_mode' holds 'sw::fixture::UnreflectedMode'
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
    struct UnreflectedEntry
    {
        int32 _value{ 0 };
    };

    enum class UnreflectedMode : uint8
    {
        First,
        Second,
    };

    // 손으로 싣는 값의 형식에 표지가 없으면 개발 화면에서 조용히 빠진다 — 담는 형식 셋과 열거 모두 생성 오류다.
    REFLECT()
    struct CustomSaveUnreflectedType
    {
        REFLECT_BODY();
        void serializeState( ::sw::StateIO& io );

        PROPERTY( RuntimeState )
        int32 _count{ 0 };
        PROPERTY( CustomSave )
        vector<UnreflectedEntry> _listEntry{};
        PROPERTY( CustomSave )
        unique_ptr<UnreflectedEntry> _pEntry{};
        PROPERTY( CustomSave )
        optional<UnreflectedEntry> _entry{};
        PROPERTY( CustomSave )
        UnreflectedMode _mode{ UnreflectedMode::First };
    };
} // namespace sw::fixture
