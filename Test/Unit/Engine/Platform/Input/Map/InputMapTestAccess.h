/**
 * @file InputMapTestAccess.h
 * @brief 테스트가 `InputMap` 의 비공개 함수를 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "InputMapTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InputMapTestAccess @brief `InputMap` 의 비공개 함수를 테스트에 엽니다. */
    struct InputMapTestAccess
    {
        static constexpr const utf8* kIsActionHandleDown = "isActionHandleDown";

        static bool isActionDown( const InputMap& self, ActionHandle handle ) { return test::ReflectedMethod<bool( ActionHandle )>::call( self, kIsActionHandleDown, handle ); }
    };
} // namespace sw
