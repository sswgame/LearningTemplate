// EXPECT-GEN: #if !defined( SW_SHIPPING )
// EXPECT-GEN: static constexpr PropertyDesc kArrDevProperty[] =
// EXPECT-GEN: { "_stamina", "float32", offsetof( Self, _stamina )
// EXPECT-GEN: .withDevProperties( kArrDevProperty )
// EXPECT-NOT-GEN: .withProperties( kArrProperty )
// EXPECT-NOT-GEN: isEveryPropertyValueAllowed
// EXPECT-GEN: offsetof( Self, _pScratch )
// EXPECT-TYPE: sw::fixture::DevOnlyStateComponent
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 일반 칸 없이 상태 선언만 있는 컴포넌트 — 개발 구성 칸 표(`kArrDevProperty`)만 있고 일반 칸 표 · `withProperties` 는 없다(배포에서 빈 배열이 되지 않게).
    REFLECT()
    class DevOnlyStateComponent : public Component
    {
    public:
        REFLECT_BODY();
        explicit DevOnlyStateComponent( GameObject& owner )
            : Component{ owner }
        {
        }

    private:
        PROPERTY( Transient )
        float32 _stamina{ 1.0f };
        PROPERTY( Transient )
        unique_ptr<int32> _pScratch{};
    };
} // namespace sw::fixture
