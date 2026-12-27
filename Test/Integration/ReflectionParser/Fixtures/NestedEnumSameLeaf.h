// EXPECT-TYPE: sw::fixture::LampFixture::Type
// EXPECT-TYPE: sw::fixture::GateFixture::Type
// EXPECT-GEN: "LampFixture::Type"
// 클래스 안 열거의 등록 이름은 `바깥::Type` 다 — 잎 이름이 같아도 짧은 이름 충돌이 아니다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    struct LampFixture
    {
        ENUM()
        enum class Type : uint8
        {
            Off,
            On,
        };
    };

    struct GateFixture
    {
        ENUM()
        enum class Type : uint8
        {
            Shut,
            Open,
        };
    };
} // namespace sw::fixture
