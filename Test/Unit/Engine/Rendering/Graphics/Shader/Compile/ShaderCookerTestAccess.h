/**
 * @file ShaderCookerTestAccess.h
 * @brief 테스트가 `ShaderCooker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ShaderCookerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShaderCookerTestAccess @brief `ShaderCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderCookerTestAccess
    {
        static constexpr const utf8* kComputeDefineHash = "computeDefineHash";
        static constexpr const utf8* kMakeCanonicalPermutation = "makeCanonicalPermutation";

        static constexpr const utf8* kMakeCompileDefines = "makeCompileDefines";

        static uint64                    computePermutationHash( const vector<ShaderMacroDefine>& listDefine ) { return test::ReflectedMethod<uint64( const vector<ShaderMacroDefine>& )>::callStatic<ShaderCooker>( kComputeDefineHash, listDefine ); }
        static vector<ShaderMacroDefine> makeCompileDefines( const vector<string>& listPermutation ) { return test::ReflectedMethod<vector<ShaderMacroDefine>( const vector<string>& )>::callStatic<ShaderCooker>( kMakeCompileDefines, listPermutation ); }
        static vector<string>            makeCanonicalDefines( const vector<string>& listPermutation ) { return test::ReflectedMethod<vector<string>( const vector<string>& )>::callStatic<ShaderCooker>( kMakeCanonicalPermutation, listPermutation ); }
    };
} // namespace sw
