// EXPECT-GEN: offsetof( Self, _swing._reach )
// EXPECT-GEN: offsetof( Self, _swing._elapsed )
// EXPECT-GEN: static_cast<Self*>( pInstance )->_swing._bActive =
// EXPECT-GEN: offsetof( Self, _swing._listScratch )
// EXPECT-NOT-GEN: { "_swing",
// EXPECT-TYPE: sw::fixture::FlattenOwner
// EXPECT-TYPE: sw::fixture::FlattenOwner::Swing
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 안쪽 구조체의 칸이 바깥 칸으로 펼쳐진다 — 이름은 그대로이고 값 자리만 경로다. `NoSave` 하나만 적은 칸은 바깥의 개발 구성 칸이 된다. 순서는 `StateIOReflectedTest.FlattenedStructKeepsTheBytes` 가 본다.
    REFLECT()
    struct FlattenOwner
    {
        REFLECT_BODY();

        REFLECT()
        struct Swing
        {
            REFLECT_BODY();
            PROPERTY( Min = 0.0 )
            float32 _reach{ 1.0f };
            PROPERTY( FlattenAfter = "_count" )
            float32 _elapsed{ 0.0f };
            PROPERTY( NoSave )
            vector<int32> _listScratch{};
            PROPERTY()
            uint8                  _bActive  : 1;
            [[maybe_unused]] uint8 _reserved : 7;

            Swing()
                : _bActive{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        PROPERTY( Flatten )
        Swing _swing{};
        PROPERTY()
        int32 _count{ 0 };
        PROPERTY()
        uint8                  _bOpen    : 1;
        [[maybe_unused]] uint8 _reserved : 7;

        FlattenOwner()
            : _bOpen{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };
} // namespace sw::fixture
