/**
 * @file GimmickNodeRegistryTestAccess.h
 * @brief 테스트가 `GimmickNodeRegistry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GimmickNodeRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GimmickNodeRegistryTestAccess @brief `GimmickNodeRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickNodeRegistryTestAccess
    {
        static constexpr const utf8* kRegisterType = "registerType";

        static bool registerType( GimmickNodeRegistry& self, const GimmickNodeType& type ) { return test::ReflectedMethod<bool( const GimmickNodeType& )>::call( self, kRegisterType, type ); }
    };
} // namespace sw
