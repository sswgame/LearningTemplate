// EXPECT-ERROR: are both written as 'glide'
/**
 * @file PropertyMemberKeyTwice.h
 * @brief 두 칸의 C++ 이름이 같은 속성 이름(`_bGlide` · `_glide` → `glide`)이 되면 파서가 멈추는지 봅니다. 속성으로 읽는 문서(`XMLFields`)에서
 *        `glide="..."` 하나가 두 칸에 걸려 앞의 칸은 말없이 초기값으로 남습니다.
 */

#pragma once

#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct PropertyMemberKeyTwiceRecord
    {
        REFLECT_BODY();

        PROPERTY()
        bool _bGlide{ false };

        PROPERTY()
        float32 _glide{ 0.0f };
    };
} // namespace sw::fixture
