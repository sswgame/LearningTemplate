// EXPECT-GEN: _count
// EXPECT-GEN: _shown
// EXPECT-GEN: .withProperties( kArrProperty )
// EXPECT-GEN: #if !defined( SW_SHIPPING )
// EXPECT-GEN: PropertyMetadataDesc kMeta2{ PropertyMetadataFlag::Transient }
// EXPECT-GEN: static constexpr PropertyDesc kArrDevProperty[] =
// EXPECT-GEN: { "_listEntry",
// EXPECT-GEN: { "_listScratch",
// EXPECT-GEN: { "_bDirty",
// EXPECT-GEN: offsetof( Self, _pOwned )
// EXPECT-GEN: .withDevProperties( kArrDevProperty )
// EXPECT-NOT-GEN: "_arrScratch"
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
    // `Transient` · `CustomState` 하나만 적은 멤버는 개발 구성에만 있는 따로 든 칸 표(`kArrDevProperty`)에 든다(`#if !defined( SW_SHIPPING )`). 평범한 값은 형식 정보까지,
    // 그 밖(unique_ptr)은 자리만 든다. C 배열은 표지로만 남는다. 쓰임을 함께 적은 `Transient` 는 모든 구성의 칸이다.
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
        unique_ptr<int32> _pOwned{};
        PROPERTY( Transient )
        int32 _arrScratch[4]{};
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
