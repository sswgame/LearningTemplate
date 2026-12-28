// EXPECT-GEN: struct DescProviderKey_sw_fixture_HiddenOwner_HiddenRecord
// EXPECT-GEN: struct DescProvider<DescProviderKey_sw_fixture_HiddenOwner_HiddenRecord>
// EXPECT-GEN: s_sw_fixture_HiddenOwner_HiddenRecord_autoRegister{ &DescProvider<DescProviderKey_sw_fixture_HiddenOwner_HiddenRecord>::getDesc }
// EXPECT-GEN: struct DescProviderKey_sw_fixture_HiddenOwner_HiddenMode
// EXPECT-GEN: &DescProvider<DescProviderKey_sw_fixture_HiddenOwner_HiddenMode>::getDesc
// EXPECT-GEN: using Self = sw::fixture::HiddenOwner::HiddenRecord
// EXPECT-GEN: offsetof( Self, _count )
// EXPECT-GEN: struct DescProvider<sw::fixture::HiddenOwner>
// EXPECT-GEN: struct DescProvider<sw::fixture::HiddenOwner::PublicRecord>
// EXPECT-NOT-GEN: ReflectTypeTraits
// EXPECT-NOT-GEN: DescProvider<sw::fixture::HiddenOwner::HiddenRecord>
// EXPECT-NOT-GEN: DescProvider<sw::fixture::HiddenOwner::HiddenMode>
// EXPECT-TYPE: sw::fixture::HiddenOwner::HiddenRecord
// 바깥 형식(REFLECT)의 private 중첩 REFLECT · ENUM 은 등록기 특수화를 열쇠 구조체로 낸다 — 숨은 이름은 이름공간 범위에 나오지 않는다. public 중첩은 그대로 정규 이름이다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    class HiddenOwner
    {
    public:
        REFLECT_BODY();

        REFLECT()
        struct PublicRecord
        {
            REFLECT_BODY();
            PROPERTY()
            int32 _value{ 0 };
        };

    private:
        ENUM()
        enum class HiddenMode : uint8
        {
            First = 0,
            Second
        };

        REFLECT()
        struct HiddenRecord
        {
            REFLECT_BODY();
            PROPERTY()
            int32 _count{ 0 };
            PROPERTY()
            HiddenMode _mode{ HiddenMode::First };
        };

        PROPERTY()
        HiddenRecord _record{};
    };
} // namespace sw::fixture
