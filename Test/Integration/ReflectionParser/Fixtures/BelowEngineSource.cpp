// BELOW-ENGINE
// EXPECT-TYPE: sw::fixture::BelowEngineRecord
// EXPECT-TYPE: sw::fixture::BelowEngineFlag
// EXPECT-GEN: #include "Foundation/Reflection/GeneratedCodeFoundationIncludes.h"
// EXPECT-GEN: ::sw::TypeDesc::of<Self>( "BelowEngineRecord", "sw::fixture::BelowEngineRecord"
// EXPECT-GEN: .withLayoutSchema( nullptr )
// EXPECT-NOT-GEN: #include "Engine/
// EXPECT-NOT-GEN: GeneratedTypeUtil
// EXPECT-NOT-GEN: s_layoutSchema
// EXPECT-NOT-GEN: StateIO
// EXPECT-FLAG-OPS: namespace sw::fixture { enum class BelowEngineFlag : unsigned char
// EXPECT-FLAG-OPS: template <> struct sw::EnumUtil::IsBitFlagEnum<sw::fixture::BelowEngineFlag> : std::true_type {}
// EXPECT-NOT-FLAG-OPS: BelowEngineLocalFlag
// Engine 아래 층(Foundation)의 .cpp — 생성 코드가 Engine 헤더를 쓰지 않는다(층 가드). ENUM(Flags) 는 .cpp 에 있어도 우산에 오르고,
// 이름 없는 이름공간의 것은 밖에서 다시 선언할 수 없어 오르지 않는다.
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM( Flags )
    enum class BelowEngineFlag : uint8
    {
        None  = 0,
        First = 1,
    };

    namespace
    {
        ENUM( Flags )
        enum class BelowEngineLocalFlag : uint8
        {
            None  = 0,
            First = 1,
        };
    } // namespace

    REFLECT()
    struct BelowEngineRecord
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _count{ 0 };
        PROPERTY()
        BelowEngineFlag _flag{ BelowEngineFlag::None };
    };
} // namespace sw::fixture

#include "BelowEngineSource.cpp.gen.inl"
