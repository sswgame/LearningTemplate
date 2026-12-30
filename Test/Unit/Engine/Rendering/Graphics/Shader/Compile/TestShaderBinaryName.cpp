/**
 * @file TestShaderBinaryName.cpp
 * @brief 쿠킹 셰이더 바이너리 이름이 퍼뮤테이션 해시 64 비트를 다 적는가 · 인메모리 캐시 키가 define 경계를 잃지 않는가입니다(nogpu).
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystemTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ShaderCookerTestAccess.h"

SW_TEST_FILE_BEGIN( TestShaderBinaryName )

using namespace sw;

namespace
{
    /** @brief 무엇을 달라 해도 같은 바이트로 답하고 읽은 수만 세는 공급자입니다. */
    class CountingProvider final : public IShaderBytecodeProvider
    {
    public:
        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            (void)desc;
            ShaderCompileResult result;
            result._bytecode = { 0x44, 0x58, 0x42, 0x43 };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override { return _cooked.isCurrent( result, desc ); }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const override
        {
            (void)cache;
            (void)desc;
            return nullptr;
        }

    private:
        CookedShaderBytecodeProvider _cooked;
    };
} // namespace

/**
 * @brief [ShaderBinaryNameTest] 바이너리 이름은 퍼뮤테이션 해시를 16 자리로 다 적는다
 * @details 변이: 옛 32 비트 자르기로 되돌리면 이름 끝이 `_89abcdef` 가 되어 진다.
 */
SW_TEST_CASE( ShaderBinaryNameTest, FileNameCarriesTheFullPermutationHash )
{
    const string fileName = ShaderCooker::computeBinaryFileName( "post_bloom", ShaderStage::Pixel, "", 0x0123456789ABCDEFull, ".spv" );
    SW_EXPECT_TRUE( StringUtil::endsWith( fileName, "_0123456789abcdef.spv" ) );
}

/**
 * @brief [ShaderBinaryNameTest] 빈 값 define(`FOO=`)은 컴파일러에 가는 값과 키가 같다 — 둘 다 `FOO=1` 이고, 글 판 · define 판 해시가 같다
 * @details 변이: `ShaderMacroDefine::parse` 가 빈 값을 그대로 두면 컴파일러에는 빈 정의가 가고 첫 단언이 진다. 정본이 원문 `FOO=` 를 적으면 가운데 단언이 진다.
 */
SW_TEST_CASE( ShaderBinaryNameTest, EmptyDefineValueMatchesCompilerAndKey )
{
    const ShaderMacroDefine define = ShaderMacroDefine::parse( "FOO=" );
    SW_EXPECT_EQUAL( string( "FOO" ), define._name );
    SW_EXPECT_EQUAL( string( "1" ), define._value );

    const vector<string> listText{ "FOO=" };
    const vector<string> listCanonical = ShaderCooker::makeCanonicalDefines( ShaderCookerTestAccess::makeCompileDefines( listText ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listCanonical.size() );
    SW_EXPECT_EQUAL( string( "FOO=1" ), listCanonical[0] );
    SW_EXPECT_EQUAL( ShaderCooker::computePermutationHash( listText ), ShaderCooker::computePermutationHash( vector<string>{ "FOO" } ) );
}

/**
 * @brief [ShaderBinaryNameTest] 인메모리 캐시 키는 define 경계를 잃지 않는다 — 값 `1_B=1` 하나와 define 둘(`A=1`, `B=1`)은 다른 항목이다
 * @details 변이: 키 구분자를 `_` 로 되돌리면 두 요청이 같은 키가 되어 둘째가 메모리에서 답해 공급자 읽기가 1 로 남는다.
 */
SW_TEST_CASE( ShaderBinaryNameTest, CacheKeyKeepsDefineBoundaries )
{
    ShaderCacheSubsystem cache;
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, make_unique<CountingProvider>() ) );

    ShaderCompileDesc joined;
    joined._source          = ShaderSourceID{ "engine/shaders/surface/forward_lit.hlsl" };
    joined._entryPoint      = "PSMain";
    joined._stage           = ShaderStage::Pixel;
    joined._targetFormat    = RHIBackend::Vulkan;
    ShaderCompileDesc split = joined;
    joined._listDefine.push_back( ShaderMacroDefine{ "A", "1_B=1" } );
    split._listDefine.push_back( ShaderMacroDefine{ "A", "1" } );
    split._listDefine.push_back( ShaderMacroDefine{ "B", "1" } );

    SW_REQUIRE_TRUE( cache.getOrCompile( joined )->_bSuccess );
    SW_REQUIRE_TRUE( cache.getOrCompile( split )->_bSuccess );
    SW_EXPECT_EQUAL( uint64( 2 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );
    SW_EXPECT_EQUAL( uint64( 0 ), ShaderCacheSubsystemTestAccess::getMemoryHitCount( cache ).get() );
}

SW_TEST_FILE_END()
