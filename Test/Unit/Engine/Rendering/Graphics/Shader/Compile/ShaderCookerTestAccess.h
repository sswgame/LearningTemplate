/**
 * @file ShaderCookerTestAccess.h
 * @brief 테스트가 `ShaderCooker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#if defined( SW_SHIPPING )
    #error "ShaderCookerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShaderCookerTestAccess @brief `ShaderCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderCookerTestAccess
    {
        static uint64                    computePermutationHash( const vector<ShaderMacroDefine>& defines ) { return ShaderCooker::computePermutationHash( defines ); }
        static vector<ShaderMacroDefine> makeCompileDefines( const vector<string>& permutations ) { return ShaderCooker::makeCompileDefines( permutations ); }
        static vector<string>            makeCanonicalDefines( const vector<string>& permutations ) { return ShaderCooker::makeCanonicalDefines( permutations ); }
    };
} // namespace sw
