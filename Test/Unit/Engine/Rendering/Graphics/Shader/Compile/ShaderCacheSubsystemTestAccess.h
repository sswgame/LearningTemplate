/**
 * @file ShaderCacheSubsystemTestAccess.h
 * @brief 테스트가 `ShaderCacheSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

#if defined( SW_SHIPPING )
    #error "ShaderCacheSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShaderCacheSubsystemTestAccess @brief `ShaderCacheSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderCacheSubsystemTestAccess
    {
        static const DevCounter& getMemoryHitCount( const ShaderCacheSubsystem& self ) { return self._memoryHitCount; }
        static const DevCounter& getProviderLoadCount( const ShaderCacheSubsystem& self ) { return self._providerLoadCount; }
        static bool              initializeWithProvider( ShaderCacheSubsystem& self, unique_ptr<IShaderBytecodeProvider> pProvider ) { return self.initializeWithProvider( std::move( pProvider ) ); }
    };
} // namespace sw
