/**
 * @file ShaderCacheSubsystemTestAccess.h
 * @brief 테스트가 `ShaderCacheSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ShaderCacheSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShaderCacheSubsystemTestAccess @brief `ShaderCacheSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderCacheSubsystemTestAccess
    {
        static constexpr const utf8* kMemoryHitCountField = "_memoryHitCount";
        static constexpr const utf8* kProviderLoadCountField = "_providerLoadCount";
        static constexpr const utf8* kLiveDebugCodegenField = "_bLiveDebugCodegen";
        static constexpr const utf8* kInitializeWithProvider = "initializeWithProvider";

        static const DevCounter& getMemoryHitCount( const ShaderCacheSubsystem& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kMemoryHitCountField ); }
        static const DevCounter& getProviderLoadCount( const ShaderCacheSubsystem& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kProviderLoadCountField ); }
        /** @brief 기동이 진단 정책에서 뜨는 디버그 코드젠을 정합니다. */
        static void setLiveDebugCodegen( ShaderCacheSubsystem& self, bool bEnabled ) { test::ReflectedFieldRead::edit<uint8>( self, kLiveDebugCodegenField ) = bEnabled ? SW_TRUE : SW_FALSE; }
        static bool initializeWithProvider( ShaderCacheSubsystem& self, unique_ptr<IShaderBytecodeProvider> pProvider ) { return test::ReflectedMethod<bool( unique_ptr<IShaderBytecodeProvider>&& )>::call( self, kInitializeWithProvider, std::move( pProvider ) ); }
    };
} // namespace sw
