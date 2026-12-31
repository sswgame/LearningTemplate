// EXPECT-GEN: self->restock(args.get<int32>( 0 ))
// EXPECT-NOT-SHIPPING: self->restock(
// EXPECT-NOT-SHIPPING: "amount"
// EXPECT-SHIPPING: self->replayBuy()
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 개발 명령(`DevCommand`)의 메서드 줄은 개발 구성에만 든다. 이름은 적지 않아도 된다(콘솔 `exec` 로만 부른다).
    // 리플레이 명령(`Command`)은 배포가 이름으로 부르므로 함께 적어도 줄이 배포에 남는다.
    REFLECT()
    struct DevCommandRowType
    {
        REFLECT_BODY();

        FUNCTION( DevCommand )
        void restock( int32 amount ) { _stock += amount; }

        FUNCTION( Command, DevCommand )
        void replayBuy() { --_stock; }

        PROPERTY()
        int32 _stock{ 0 };
    };
} // namespace sw::fixture
