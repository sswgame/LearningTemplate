// EXPECT-GEN: _count
// EXPECT-GEN: _shown
// EXPECT-NOT-GEN: _listScratch
// EXPECT-NOT-GEN: _listEntry
// EXPECT-TYPE: sw::fixture::StateDeclaredType
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StateIO;
} // namespace sw

namespace sw::fixture
{
    // 받아들여지는 꼴 — 손 직렬화가 싣는 멤버, 되살리지 않는 멤버, 선언이 필요 없는 멤버(포인터 · const · 공유 const · 남는 비트), 상태를 싣지 않는 형식의 멤버.
    // `Transient` · `CustomState` 하나만 적은 멤버는 리플렉션 칸이 되지 않고, 쓰임을 함께 적은 `Transient` 는 칸이 된다.
    REFLECT()
    struct StateDeclaredType
    {
        REFLECT_BODY();
        void serializeState( ::sw::StateIO& io );

        PROPERTY( RuntimeState )
        int32 _count{ 0 };
        PROPERTY( Transient, ReadOnly )
        int32 _shown{ 0 };
        PROPERTY( CustomState )
        vector<int32> _listEntry{};
        PROPERTY( Transient )
        vector<int32> _listScratch{};
        PROPERTY( Transient )
        uint8                   _bDirty   : 1;
        [[maybe_unused]] uint8  _spare    : 7; // 남는 비트는 이름이 아니라 `[[maybe_unused]]` 비트 필드로 가른다
        const int32*            _pTable{ nullptr };
        const int32             _limit{ 4 };
        shared_ptr<const int32> _pShared{};
        const int32*            _arrTable[2]{};
    };

    REFLECT()
    struct StatePlainType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _value{ 0 };
        int32 _cache{ 0 };
    };
} // namespace sw::fixture
