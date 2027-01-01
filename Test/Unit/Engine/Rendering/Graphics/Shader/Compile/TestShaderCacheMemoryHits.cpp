// 셰이더 메모리 캐시 — 쿠킹본 정책은 같은 요청의 둘째 로드부터 공급자(팩)를 다시 읽지 않고, 깨진 편집은 마지막 성공 판을 쓴다(nogpu · 팩 없음).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompileSession.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ContentHashCacheSubsystemTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystemTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ShaderCookerTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Reflection/SPIRVTestBuilder.h"

SW_TEST_FILE_BEGIN( TestShaderCacheMemoryHits )

using namespace sw;

namespace
{
    /**
     * @brief 쿠킹본 공급자의 지문 규칙(`CookedShaderBytecodeProvider::isCurrent` — 팩은 실행 중 바뀌지 않아 상수)을 그대로 쓰고, 읽기만 팩 대신 고정 바이트로 답하는 공급자입니다.
     * @details 지문 규칙은 진짜 쿠킹본 공급자에 맡긴다 — 테스트가 규칙을 따로 적으면 그 규칙이 지문 0(늘 빗나감)으로 돌아가도 모른다(예전 결함).
     */
    class CookedRuleFakeProvider final : public IShaderBytecodeProvider
    {
    public:
        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            ShaderCompileResult result;
            result._bytecode = { 0x44, 0x58, 0x42, 0x43 };
            result._bSuccess = true;
            (void)desc;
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

    ShaderCompileDesc makeDesc( const utf8* pEntryPoint )
    {
        ShaderCompileDesc desc;
        desc._source       = ShaderSourceID{ "engine/shaders/surface/forward_lit.hlsl" };
        desc._entryPoint   = pEntryPoint;
        desc._stage        = ShaderStage::Pixel;
        desc._targetFormat = RHIBackend::Vulkan;
        return desc;
    }

    /**
     * @brief 편집 중인 소스를 흉내 내는 공급자입니다 — 지문은 판 번호, 읽기는 판 번호를 바이트로 내거나(`_bBroken` 이면) 컴파일 오류로 답합니다.
     */
    class EditableFakeProvider final : public IShaderBytecodeProvider
    {
    public:
        uint64 _revision;
        uint8  _bBroken : 1;

        EditableFakeProvider()
            : _revision{ 1 }
            , _bBroken{ SW_FALSE }
        {
        }

        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            (void)desc;
            ShaderCompileResult result;
            if ( _bBroken )
            {
                result._bSuccess     = false;
                result._errorMessage = "syntax error";
                return result;
            }
            result._bytecode = { static_cast<uint8>( _revision ) };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override
        {
            (void)desc;
            return result._bytecode == vector<uint8>{ static_cast<uint8>( _revision ) };
        }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const override
        {
            (void)cache;
            (void)desc;
            return nullptr;
        }
    };

    /**
     * @brief 읽는 도중에 재컴파일이 끝나는 공급자입니다 — 첫 읽기가 옛 바이트를 들고 있는 사이 `replaceCompiled` 가 새 바이트를 넣는다(핫 리로드와 워커 로드의 겹침).
     */
    class ReplacedWhileLoadingProvider final : public IShaderBytecodeProvider
    {
    public:
        ShaderCacheSubsystem* _pCache{ nullptr };
        mutable size_t        _collectedWhileLoading{ 0 };
        mutable bool          _bReplaced{ false };

        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            vector<ShaderCompileDesc> listDesc;
            _pCache->collectCompiledDescs( listDesc );
            _collectedWhileLoading = listDesc.size();

            ShaderCompileResult replaced;
            replaced._bytecode = { 2 };
            replaced._bSuccess = true;
            _bReplaced         = _pCache->replaceCompiled( desc, replaced );

            ShaderCompileResult stale;
            stale._bytecode = { 1 };
            stale._bSuccess = true;
            return stale;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& ) const override { return nullptr; }
    };

    /**
     * @brief 이전 성공 판이 없는 컴파일 실패를 흉내 내는 공급자입니다. `PSMain` 은 첫 읽기만 지고(사람이 고친 뒤 다시 컴파일한 흉내), `PSBroken` 은 늘 진다.
     */
    class FixedOnRetryProvider final : public IShaderBytecodeProvider
    {
    public:
        mutable uint32 _fixableLoadCount{ 0 };
        mutable uint32 _brokenLoadCount{ 0 };

        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            ShaderCompileResult result;
            if ( desc._entryPoint == string( "PSBroken" ) )
            {
                ++_brokenLoadCount;
                result._errorMessage = _brokenLoadCount == 1 ? "broken" : "broken again";
                return result;
            }
            ++_fixableLoadCount;
            if ( _fixableLoadCount == 1 )
            {
                result._errorMessage = "fixable";
                return result;
            }
            result._bytecode = { 7 };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& ) const override { return nullptr; }
    };

    /**
     * @brief 가짜 다시 컴파일 창입니다. 함수 포인터 칸이라 상태를 들지 않고 오류 글만 보고 고른다 — "fixable" 은 다시 컴파일, "broken" 은 건너뛰기.
     * @details "broken again" 에도 다시 컴파일을 고른다. 건너뛴 요청을 또 물으면 공급자 읽기가 하나 늘어 테스트가 진다.
     */
    ShaderCompileRetryAction fakeRetryDialog( const ShaderCompileDesc& desc, const string& errorMessage )
    {
        (void)desc;
        return errorMessage == string( "broken" ) ? ShaderCompileRetryAction::Skip : ShaderCompileRetryAction::Retry;
    }

    /**
     * @brief 손으로 지은 SPIR-V(cbuffer 하나)를 내고 바이트코드 해시(`CookRecord::_outputHash`)를 `_outputHash` 로 적는 공급자입니다.
     * @details 해시가 바뀌면 메모리 캐시 항목이 낡는다(소스를 고쳐 다시 컴파일한 흉내). 실시간 공급자의 리플렉션 기억을 컴파일러 없이 시험한다.
     */
    class HashedSPIRVProvider final : public IShaderBytecodeProvider
    {
    public:
        uint64 _outputHash{ 1 };

        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            (void)desc;
            ShaderCompileResult result;
            result._bytecode           = test::SPIRVTestBuilder::makeConstantBufferModule().toBytes();
            result._record._outputHash = _outputHash;
            result._bSuccess           = true;
            return result;
        }
        [[nodiscard]] bool isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override
        {
            (void)desc;
            return result._record._outputHash == _outputHash;
        }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& ) const override { return nullptr; }
    };

    /** @brief 요청이 엔진 설정 사본을 실어 왔는지를 기록의 키로 적고 판정하는 공급자입니다 — 적중 판정이 설정에 달린 실시간 공급자의 꼴이다. */
    class PolicyKeyedProvider final : public IShaderBytecodeProvider
    {
    public:
        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            ShaderCompileResult result;
            result._bytecode    = { 1 };
            result._record._key = desc._enginePolicy.has_value() ? 1 : 0;
            result._bSuccess    = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override { return result._record._key == ( desc._enginePolicy.has_value() ? 1u : 0u ); }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& ) const override { return nullptr; }
    };

    /** @brief 구워 둔 것이 하나도 없는 소스 정책 공급자입니다. 컴파일을 부른 수만 센다. */
    class NothingBakedProvider final : public IShaderBytecodeProvider
    {
    public:
        mutable uint32 _compileCount{ 0 };

        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& ) const override
        {
            ShaderCompileResult result;
            result._bNotBaked    = true;
            result._errorMessage = "not baked";
            return result;
        }
        [[nodiscard]] ShaderCompileResult compile( const ShaderCompileKey&, const ShaderCompileDesc& ) const override
        {
            ++_compileCount;
            ShaderCompileResult result;
            result._bytecode = { 1 };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& ) const override { return nullptr; }
    };
} // namespace

/**
 * @brief [ShaderCacheTest] 쿠킹본 정책은 같은 요청을 두 번째부터 메모리 캐시로 답한다 — 적중 수가 오르고 공급자 읽기는 요청 종류마다 한 번이다
 * @details 예전에는 쿠킹본 항목의 지문이 늘 0 이라 한 번도 맞지 않아 매번 팩을 다시 읽었다(`IShaderBytecodeProvider.h` 머리말).
 */
SW_TEST_CASE( ShaderCacheTest, CookedPolicyAnswersRepeatsFromMemory )
{
    ShaderCacheSubsystem cache;
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, make_unique<CookedRuleFakeProvider>() ) );

    const ShaderCompileDesc                     first  = makeDesc( "PSMain" );
    const ShaderCompileDesc                     second = makeDesc( "PSOther" );
    const shared_ptr<const ShaderCompileResult> pFirst = cache.getOrCompile( first );
    SW_REQUIRE_TRUE( pFirst->_bSuccess );
    SW_EXPECT_EQUAL( uint64( 0 ), ShaderCacheSubsystemTestAccess::getMemoryHitCount( cache ).get() );
    SW_EXPECT_EQUAL( uint64( 1 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );

    // 적중은 캐시가 든 한 벌을 그대로 준다 — 바이트코드를 베끼지 않는다(변이: 항목을 값으로 꺼내면 다른 포인터라 진다).
    for ( int32 repeat = 0; repeat < 3; ++repeat )
    {
        SW_EXPECT_TRUE( cache.getOrCompile( first ) == pFirst );
    }
    SW_EXPECT_EQUAL( uint64( 3 ), ShaderCacheSubsystemTestAccess::getMemoryHitCount( cache ).get() );
    SW_EXPECT_EQUAL( uint64( 1 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );

    // 다른 요청(진입점)은 다른 항목이다 — 공급자를 한 번 더 부른다.
    SW_REQUIRE_TRUE( cache.getOrCompile( second )->_bSuccess );
    SW_EXPECT_EQUAL( uint64( 3 ), ShaderCacheSubsystemTestAccess::getMemoryHitCount( cache ).get() );
    SW_EXPECT_EQUAL( uint64( 2 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );

    // 비우면 다시 공급자다.
    cache.clearCache();
    SW_REQUIRE_TRUE( cache.getOrCompile( first )->_bSuccess );
    SW_EXPECT_EQUAL( uint64( 3 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );
}

/**
 * @brief [ShaderCacheTest] 소스가 깨지면 마지막 성공 판을 돌려주고, 재컴파일 결과는 그 항목 하나만 바꾼다
 * @details 예전에는 재컴파일 묶음이 하나라도 바꾸면 `clearCache` 로 캐시를 통째로 비워, 같은 묶음에서 깨진 셰이더의 다음 요청이 깨진 소스를 다시 컴파일하다 졌다(이전 판이 없다).
 */
SW_TEST_CASE( ShaderCacheTest, BrokenEditKeepsLastGoodVersion )
{
    ShaderCacheSubsystem             cache;
    unique_ptr<EditableFakeProvider> pOwnedProvider = make_unique<EditableFakeProvider>();
    EditableFakeProvider* const      pProvider      = pOwnedProvider.get();
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );

    const ShaderCompileDesc first  = makeDesc( "PSMain" );
    const ShaderCompileDesc second = makeDesc( "PSOther" );
    SW_REQUIRE_TRUE( cache.getOrCompile( first )->_bSuccess );
    SW_REQUIRE_TRUE( cache.getOrCompile( second )->_bSuccess );

    // 편집이 소스를 깨뜨렸다 — 지문이 달라져 다시 읽지만 실패하니 판 1 을 그대로 쓴다.
    pProvider->_revision = 2;
    pProvider->_bBroken  = SW_TRUE;
    SW_EXPECT_LOG( "ShaderCacheSubsystem.KeptLastGoodShader" );
    const shared_ptr<const ShaderCompileResult> pKept = cache.getOrCompile( first );
    const ShaderCompileResult&                  kept  = *pKept;
    SW_REQUIRE_TRUE( kept._bSuccess );
    SW_EXPECT_TRUE( kept._bytecode == vector<uint8>{ 1 } );

    // 재컴파일기가 다른 셰이더 하나만 새로 냈다 — 그 항목만 바뀌고 깨진 셰이더의 판 1 은 남는다.
    ShaderCompileResult recompiled;
    recompiled._bytecode = { 2 };
    recompiled._bSuccess = true;
    SW_REQUIRE_TRUE( cache.replaceCompiled( second, recompiled ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( cache.tryGetCachedBytecode( second, bytes ) );
    SW_EXPECT_TRUE( bytes == vector<uint8>{ 2 } );
    SW_REQUIRE_TRUE( cache.tryGetCachedBytecode( first, bytes ) );
    SW_EXPECT_TRUE( bytes == vector<uint8>{ 1 } );

    // 실패한 결과로는 항목을 바꾸지 않는다.
    ShaderCompileResult failed;
    failed._bSuccess = false;
    SW_EXPECT_LOG( "ShaderCacheSubsystem.ReplaceWithFailedResult" );
    SW_EXPECT_FALSE( cache.replaceCompiled( first, failed ) );

    // 고친 소스는 새 판으로 바뀐다.
    pProvider->_bBroken                                = SW_FALSE;
    const shared_ptr<const ShaderCompileResult> pFixed = cache.getOrCompile( first );
    const ShaderCompileResult&                  fixed  = *pFixed;
    SW_REQUIRE_TRUE( fixed._bSuccess );
    SW_EXPECT_TRUE( fixed._bytecode == vector<uint8>{ 2 } );
}

/**
 * @brief [ShaderCacheTest] 처음부터 진 셰이더도 수동 리로드 목록에 남고, 새 바이트를 받으면 항목 하나가 된다
 * @details 예전에는 목록이 캐시 항목과 진행 중인 로드뿐이라, 처음부터 틀린 셰이더는 고친 뒤 Ctrl+F8 을 눌러도 다시 컴파일되지 않았다.
 */
SW_TEST_CASE( ShaderCacheTest, FailedFirstLoadStaysInReloadList )
{
    ShaderCacheSubsystem             cache;
    unique_ptr<EditableFakeProvider> pOwnedProvider = make_unique<EditableFakeProvider>();
    pOwnedProvider->_bBroken                        = SW_TRUE;
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );

    const ShaderCompileDesc desc = makeDesc( "PSMain" );
    SW_EXPECT_FALSE( cache.getOrCompile( desc )->_bSuccess );
    vector<ShaderCompileDesc> listDesc;
    cache.collectCompiledDescs( listDesc );
    SW_REQUIRE_TRUE( listDesc.size() == 1 );
    SW_EXPECT_TRUE( listDesc[0]._entryPoint == desc._entryPoint );
    SW_EXPECT_EQUAL( string( "syntax error" ), cache.findCompileFailure( desc._source.str() ).value_or( string{} ) );

    ShaderCompileResult recompiled;
    recompiled._bytecode = { 2 };
    recompiled._bSuccess = true;
    SW_REQUIRE_TRUE( cache.replaceCompiled( listDesc[0], recompiled ) );
    cache.collectCompiledDescs( listDesc );
    SW_EXPECT_EQUAL( size_t{ 1 }, listDesc.size() );
    SW_EXPECT_FALSE( cache.findCompileFailure( desc._source.str() ).has_value() );
}

/**
 * @brief [ShaderCacheTest] define 차례만 다른 같은 조합은 같은 캐시 항목이다 — 둘째 요청이 메모리 캐시에 맞고 정본 목록 · 퍼뮤테이션 해시가 같다
 * @details 예전에는 메모리 캐시 키와 셰이더 DDC 키가 define 을 받은 차례로 적어, 같은 조합이 차례만 달라 헛 미스가 나고 DDC 에 두 벌이 쌓였다(쿠킹 파일 이름의 해시만 정렬했다).
 */
SW_TEST_CASE( ShaderCacheTest, DefineOrderDoesNotSplitEntries )
{
    ShaderCacheSubsystem cache;
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, make_unique<CookedRuleFakeProvider>() ) );

    ShaderCompileDesc forward = makeDesc( "PSMain" );
    forward._listDefine.push_back( ShaderMacroDefine::parse( "MATERIAL_WET" ) );
    forward._listDefine.push_back( ShaderMacroDefine::parse( "SW_FORWARD=1" ) );
    ShaderCompileDesc reversed = makeDesc( "PSMain" );
    reversed._listDefine.push_back( ShaderMacroDefine::parse( "SW_FORWARD=1" ) );
    reversed._listDefine.push_back( ShaderMacroDefine::parse( "MATERIAL_WET=1" ) );

    const vector<string> listCanonical = ShaderCooker::makeCanonicalDefines( forward._listDefine );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCanonical.size() );
    SW_EXPECT_EQUAL( string( "MATERIAL_WET=1" ), listCanonical[0] );
    SW_EXPECT_EQUAL( string( "SW_FORWARD=1" ), listCanonical[1] );
    SW_EXPECT_TRUE( listCanonical == ShaderCooker::makeCanonicalDefines( reversed._listDefine ) );
    SW_EXPECT_EQUAL( ShaderCookerTestAccess::computePermutationHash( forward._listDefine ), ShaderCookerTestAccess::computePermutationHash( reversed._listDefine ) );

    SW_REQUIRE_TRUE( cache.getOrCompile( forward )->_bSuccess );
    SW_REQUIRE_TRUE( cache.getOrCompile( reversed )->_bSuccess );
    SW_EXPECT_EQUAL( uint64( 1 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );
    SW_EXPECT_EQUAL( uint64( 1 ), ShaderCacheSubsystemTestAccess::getMemoryHitCount( cache ).get() );
}

/**
 * @brief [ShaderCacheTest] 로드 중에 재컴파일이 항목을 바꾸면 그 로드는 새 항목을 답으로 주고 덮지 않는다. 컴파일 중인 요청도 리로드 목록에 든다
 * @details 예전에는 늦게 끝난 옛 로드가 새 바이트코드를 덮어 핫 리로드한 셰이더가 옛 그림으로 남았다.
 */
SW_TEST_CASE( ShaderCacheTest, LoadInFlightDoesNotOverwriteReplacedEntry )
{
    unique_ptr<ReplacedWhileLoadingProvider> pProvider       = make_unique<ReplacedWhileLoadingProvider>();
    ReplacedWhileLoadingProvider* const      pProviderBorrow = pProvider.get();
    ShaderCacheSubsystem                     cache;
    pProviderBorrow->_pCache = &cache;
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pProvider ) ) );

    const ShaderCompileDesc                     desc    = makeDesc( "PSMain" );
    const shared_ptr<const ShaderCompileResult> pResult = cache.getOrCompile( desc );
    const ShaderCompileResult&                  result  = *pResult;
    SW_EXPECT_TRUE( pProviderBorrow->_bReplaced );
    SW_EXPECT_EQUAL( size_t{ 1 }, pProviderBorrow->_collectedWhileLoading );
    SW_REQUIRE_TRUE( result._bSuccess );
    SW_EXPECT_TRUE( result._bytecode == vector<uint8>{ 2 } );
    vector<uint8> cachedBytecode;
    SW_REQUIRE_TRUE( cache.tryGetCachedBytecode( desc, cachedBytecode ) );
    SW_EXPECT_TRUE( cachedBytecode == vector<uint8>{ 2 } );
}

/**
 * @brief [ShaderCacheTest] 창이 걸렸으면 이전 성공 판이 없는 실패를 묻고, 다시 컴파일을 고르면 공급자를 다시 불러 그 결과로 잇는다. 건너뛴 요청은 다시 묻지 않는다
 * @details 변이: 다시 컴파일 경로를 빼면 `PSMain` 이 지고, 건너뛴 키를 기억하지 않으면 `PSBroken` 의 읽기가 셋이 된다.
 */
SW_TEST_CASE( ShaderCacheTest, RetryDialogRecompilesFailedShader )
{
    ShaderCacheSubsystem             cache;
    unique_ptr<FixedOnRetryProvider> pOwnedProvider = make_unique<FixedOnRetryProvider>();
    FixedOnRetryProvider* const      pProvider      = pOwnedProvider.get();
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );
    const Subscription registration = cache.subscribeCompileRetryDialog( &fakeRetryDialog );
    SW_REQUIRE_TRUE( registration.isActive() );

    // 첫 컴파일이 지고 창이 다시 컴파일을 골랐다 — 둘째 읽기의 성공으로 잇고 캐시에 넣는다.
    const shared_ptr<const ShaderCompileResult> pFixed = cache.getOrCompile( makeDesc( "PSMain" ) );
    const ShaderCompileResult&                  fixed  = *pFixed;
    SW_REQUIRE_TRUE( fixed._bSuccess );
    SW_EXPECT_TRUE( fixed._bytecode == vector<uint8>{ 7 } );
    SW_EXPECT_EQUAL( 2u, pProvider->_fixableLoadCount );
    SW_EXPECT_TRUE( cache.getOrCompile( makeDesc( "PSMain" ) )->_bSuccess );
    SW_EXPECT_EQUAL( 2u, pProvider->_fixableLoadCount );

    // 건너뛰면 실패를 그대로 돌려주고, 같은 요청의 다음 실패는 묻지 않는다.
    SW_EXPECT_FALSE( cache.getOrCompile( makeDesc( "PSBroken" ) )->_bSuccess );
    SW_EXPECT_EQUAL( 1u, pProvider->_brokenLoadCount );
    SW_EXPECT_FALSE( cache.getOrCompile( makeDesc( "PSBroken" ) )->_bSuccess );
    SW_EXPECT_EQUAL( 2u, pProvider->_brokenLoadCount );
}

/** @brief [ShaderCacheTest] 배포 모양의 창 자리는 저장이 없고, 창을 걸어도 묻지 않고 `Skip` 이다 */
SW_TEST_CASE( ShaderCacheTest, ShippingShapedRetryPromptNeverAsks )
{
    using Prompt = ShaderCompileRetryPrompt<build::AbsentInShipping<ShaderCompileRetryDelegate>>;
    static_assert( std::is_empty_v<Prompt> );
    Prompt                               prompt;
    const Subscription registration = prompt.bind( +[]( const ShaderCompileDesc&, const string& ) -> ShaderCompileRetryAction { return ShaderCompileRetryAction::Retry; } );
    SW_EXPECT_TRUE( prompt.ask( makeDesc( "PSMain" ), "key", "error" ) == ShaderCompileRetryAction::Skip );
}

/** @brief [ShaderCacheTest] 작업 도메인 소스(그래프 창의 미리보기)의 실패는 창이 걸려 있어도 묻지 않는다 — 본문을 치는 글자마다 창이 뜨지 않게 */
SW_TEST_CASE( ShaderCacheTest, RetryDialogSkipsScratchSources )
{
    ShaderCacheSubsystem             cache;
    unique_ptr<FixedOnRetryProvider> pOwnedProvider = make_unique<FixedOnRetryProvider>();
    FixedOnRetryProvider* const      pProvider      = pOwnedProvider.get();
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );
    const Subscription registration = cache.subscribeCompileRetryDialog( &fakeRetryDialog );
    SW_REQUIRE_TRUE( registration.isActive() );

    ShaderCompileDesc preview = makeDesc( "PSMain" );
    preview._source           = ShaderSourceID{ "scratch/shaders/material_graph/preview.hlsl" };
    SW_EXPECT_FALSE( cache.getOrCompile( preview )->_bSuccess );
    SW_EXPECT_EQUAL( 1u, pProvider->_fixableLoadCount );
}

/**
 * @brief [ShaderCacheTest] 실시간 공급자는 같은 바이트코드의 리플렉션을 한 벌만 만들어 나눠 주고, 바이트코드 해시가 바뀌면 새로 만든다. 해시가 없는 결과는 기억하지 않는다
 * @details 변이: 기억 표를 빼면 둘째 조회가 다른 포인터라 진다. 키를 요청(진입점)으로 바꾸면 `PSOther` 가, 해시를 보지 않으면 다시 컴파일한 뒤의 조회가 진다.
 */
SW_TEST_CASE( ShaderCacheTest, LiveProviderReflectsEachBytecodeOnce )
{
    ShaderCacheSubsystem            cache;
    unique_ptr<HashedSPIRVProvider> pOwnedProvider = make_unique<HashedSPIRVProvider>();
    HashedSPIRVProvider* const      pProvider      = pOwnedProvider.get();
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );
    const RuntimeShaderBytecodeProvider live{};

    // 공급자 몫(컴파일)은 인자로 받은 캐시가 맡는다 — 리플렉션과 기억 표만 실시간 공급자의 것이다.
    const shared_ptr<const ShaderReflectionData> pFirst = live.loadReflection( cache, makeDesc( "PSMain" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    SW_EXPECT_EQUAL( size_t( 1 ), pFirst->_listConstantBuffer.size() );
    SW_EXPECT_TRUE( live.loadReflection( cache, makeDesc( "PSMain" ) ) == pFirst );
    SW_EXPECT_TRUE( live.loadReflection( cache, makeDesc( "PSOther" ) ) == pFirst ); // 요청이 달라도 바이트가 같으면 같은 칸이다

    pProvider->_outputHash                                   = 2;
    const shared_ptr<const ShaderReflectionData> pRecompiled = live.loadReflection( cache, makeDesc( "PSMain" ) );
    SW_REQUIRE_TRUE( pRecompiled != nullptr );
    SW_EXPECT_TRUE( pRecompiled != pFirst );
    SW_EXPECT_TRUE( live.loadReflection( cache, makeDesc( "PSMain" ) ) == pRecompiled );

    pProvider->_outputHash                                 = 0;
    const shared_ptr<const ShaderReflectionData> pUnhashed = live.loadReflection( cache, makeDesc( "PSMain" ) );
    SW_REQUIRE_TRUE( pUnhashed != nullptr );
    SW_EXPECT_TRUE( live.loadReflection( cache, makeDesc( "PSMain" ) ) != pUnhashed );
}

/**
 * @brief [ShaderCacheTest] 실시간 공급자의 적중 판정은 기록의 입력 해시를 세션 안에서 한 번만 구하고, 이 프로세스가 셰이더 소스를 쓰거나 수동 리로드가 캐시를 비우면 세션을 새로 지어 다시 구한다
 * @details 입력 파일이 방금 쓴 것이라 내용 해시 캐시(도장)가 남기지 않는다 — 읽은 바이트 수(`ContentHashCacheSubsystem::_hashedByteCount`)가 세션의 기억을 그대로 보인다.
 *          기록의 키는 일부러 어긋나 있어 판정은 늘 false 다(키 비교 전에 입력을 보는 차례만 센다). 변이: 세션을 판정마다 새로 지으면 둘째 판정에서, 쓰기 횟수를 보지 않으면 소스를 쓴 뒤의 판정에서, 모든 쓰기를 세면(예전 결함 — 로그 · 보고 파일마다 include 수십 개를 다시 봤다) 로그를 쓴 뒤의 판정에서 진다.
 */
SW_TEST_CASE( ShaderCacheTest, LiveProviderHashesEachInputOncePerSession )
{
    const AbsolutePath inputPath = test::TestRunner::makeScratchPath( "LiveSessionInput.hlsli" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( inputPath, "aaaa" ).has_value() );
    CookInput input;
    input._type        = CookInputType::DiskFile;
    input._source      = inputPath.str();
    input._contentHash = ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( "aaaa" ), 4 } );
    ShaderCompileResult result;
    result._bSuccess = true;
    result._record._listInput.push_back( input );
    ShaderCompileDesc desc = makeDesc( "PSMain" );
    desc._enginePolicy     = ShaderEnginePolicy{};

    const ContentHashCacheSubsystem&    hashCache = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>();
    const RuntimeShaderBytecodeProvider sessionProvider{};
    const uint64                        base = ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache );
    SW_EXPECT_FALSE( sessionProvider.isCurrent( result, desc ) );
    SW_EXPECT_EQUAL( base + 4, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );
    SW_EXPECT_FALSE( sessionProvider.isCurrent( result, desc ) );
    SW_EXPECT_EQUAL( base + 4, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) ); // 같은 세션 — 파일을 다시 읽지 않는다

    // 셰이더 입력이 아닌 쓰기(로그 · 보고 · 세이브)는 세션을 버리지 않는다
    SW_REQUIRE_TRUE( FileUtil::writeFile( test::TestRunner::makeScratchPath( "LiveSessionReport.json" ), "{}" ).has_value() );
    SW_EXPECT_FALSE( sessionProvider.isCurrent( result, desc ) );
    SW_EXPECT_EQUAL( base + 4, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );

    const uint64 serialBefore = ContentHash::getWriteSerial( ".hlsli" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( inputPath, "bbbb" ).has_value() );
    SW_REQUIRE_TRUE( ContentHash::getWriteSerial( ".hlsli" ) != serialBefore );
    SW_EXPECT_FALSE( sessionProvider.isCurrent( result, desc ) );
    SW_EXPECT_EQUAL( base + 8, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) ); // 쓰기 뒤 새 세션 — 바뀐 내용을 읽는다

    // C++ 와 함께 여는 선언 헤더(`.h`)도 셰이더 소스다
    SW_REQUIRE_TRUE( FileUtil::writeFile( test::TestRunner::makeScratchPath( "LiveSessionShared.h" ), "cccc" ).has_value() );
    SW_EXPECT_FALSE( sessionProvider.isCurrent( result, desc ) );
    SW_EXPECT_EQUAL( base + 12, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );

    // 수동 리로드(Ctrl+F8 이 부르는 `clearCache`)도 세션을 버린다 — 바깥 편집기가 고친 헤더는 이때 보인다
    ContentHash::clearCache();
    SW_EXPECT_FALSE( sessionProvider.isCurrent( result, desc ) );
    SW_EXPECT_EQUAL( base + 16,ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );
}

/**
 * @brief [ShaderCacheTest] 세션은 표에 없는 입력 여럿을 함께 구해도 하나씩 본 것과 같은 답이고(없던 입력은 없는 대로 맞다), 둘째 물음은 파일을 읽지 않는다
 * @details 변이: 구한 해시를 표에 넣지 않으면 둘째 물음의 바이트 수가, 하나라도 바뀐 입력을 놓치면 마지막 단언이 진다.
 */
SW_TEST_CASE( ShaderCacheTest, SessionChecksManyInputsTogether )
{
    constexpr uint32     kInputCount = 32;
    vector<CookInput>    listInput;
    vector<AbsolutePath> listPath;
    for ( uint32 inputIndex = 0; inputIndex < kInputCount; ++inputIndex )
    {
        StringBuilder<constant::buffer::kMax256> name;
        name.appendFormat( "SessionInput%#.hlsli", inputIndex );
        listPath.push_back( test::TestRunner::makeScratchPath( name.view() ) );
        SW_REQUIRE_TRUE( FileUtil::writeFile( listPath.back(), "aaaa" ).has_value() );
        CookInput input;
        input._type        = CookInputType::DiskFile;
        input._source      = listPath.back().str();
        input._contentHash = ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( "aaaa" ), 4 } );
        listInput.push_back( input );
    }
    CookInput absent;
    absent._type   = CookInputType::DiskFile;
    absent._source = test::TestRunner::makeScratchPath( "SessionInputAbsent.hlsli" ).str();
    listInput.push_back( absent );

    const AssetPaths&                assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
    const ContentHashCacheSubsystem& hashCache  = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>();
    const uint64                     base       = ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache );
    const ShaderCompileSession       session{ assetPaths };
    SW_EXPECT_TRUE( session.isEveryInputFresh( listInput ) );
    SW_EXPECT_EQUAL( base + 4 * kInputCount, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );
    SW_EXPECT_TRUE( session.isEveryInputFresh( listInput ) );
    SW_EXPECT_EQUAL( base + 4 * kInputCount, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( listPath.back(), "bbbb" ).has_value() );
    const ShaderCompileSession later{ assetPaths };
    SW_EXPECT_FALSE( later.isEveryInputFresh( listInput ) );
}

/**
 * @brief [ShaderCacheTest] 요청이 실어 온 엔진 설정 사본은 무시하고 캐시의 사본으로 로드하고 판정한다 — 설정만 다른 같은 요청이 한 항목을 번갈아 낡게 하지 않는다
 * @details 메모리 키에는 설정이 없다. 요청의 사본을 그대로 쓰면 같은 키가 두 설정을 보고, 적중 판정이 모두 낡음이 되어 요청마다 공급자를 다시 부른다. 변이: 실린 값을 그대로 두면 공급자 읽기가 둘이 된다.
 */
SW_TEST_CASE( ShaderCacheTest, RequestPolicyDoesNotSplitEntries )
{
    ShaderCacheSubsystem cache;
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, make_unique<PolicyKeyedProvider>() ) );

    ShaderCompileDesc withPolicy          = makeDesc( "PSMain" );
    withPolicy._enginePolicy              = ShaderEnginePolicy{};
    const ShaderCompileDesc withoutPolicy = makeDesc( "PSMain" );
    SW_REQUIRE_TRUE( cache.getOrCompile( withPolicy )->_bSuccess );
    SW_REQUIRE_TRUE( cache.getOrCompile( withoutPolicy )->_bSuccess );
    SW_REQUIRE_TRUE( cache.getOrCompile( withPolicy )->_bSuccess );
    SW_EXPECT_EQUAL( uint64( 1 ), ShaderCacheSubsystemTestAccess::getProviderLoadCount( cache ).get() );
    SW_EXPECT_EQUAL( uint64( 2 ), ShaderCacheSubsystemTestAccess::getMemoryHitCount( cache ).get() );
}

/**
 * @brief [ShaderCacheTest] 굽지 않은 셰이더는 컴파일하지 않고 오류다. 사용자가 고친 소스와 작업 도메인만 컴파일하고, 시나리오가 막으면 그것도 컴파일하지 않는다
 * @details 사용자 결정(2026-12-27). 변이: `loadOrCompile` 이 증표를 고친 소스로 거르지 않으면 첫 단언이, `setEditCompileAllowed` 를 보지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( ShaderCacheTest, MissIsAnErrorUnlessTheSourceWasEdited )
{
    ShaderCacheSubsystem             cache;
    unique_ptr<NothingBakedProvider> pOwnedProvider = make_unique<NothingBakedProvider>();
    NothingBakedProvider* const      pProvider      = pOwnedProvider.get();
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );

    const ShaderCompileDesc desc = makeDesc( "PSMain" );
    {
        SW_EXPECT_LOG( "ShaderCacheSubsystem.ShaderNotBaked" );
        const shared_ptr<const ShaderCompileResult> pMissed = cache.getOrCompile( desc );
        SW_EXPECT_FALSE( pMissed->_bSuccess );
        SW_EXPECT_TRUE( pMissed->_bNotBaked );
    }
    SW_EXPECT_EQUAL( 0u, pProvider->_compileCount );

    const ShaderCompileKey* const pKey = cache.findEditCompileKey();
    SW_REQUIRE_TRUE( pKey != nullptr );
    cache.allowCompile( *pKey, desc._source );
    SW_EXPECT_TRUE( cache.getOrCompile( desc )->_bSuccess );
    SW_EXPECT_EQUAL( 1u, pProvider->_compileCount );

    ShaderCompileDesc preview = makeDesc( "PSMain" );
    preview._source           = ShaderSourceID{ "scratch/shaders/material_graph/preview.hlsl" };
    SW_EXPECT_TRUE( cache.getOrCompile( preview )->_bSuccess );
    SW_EXPECT_EQUAL( 2u, pProvider->_compileCount );

    cache.setEditCompileAllowed( false );
    SW_EXPECT_TRUE( cache.findEditCompileKey() == nullptr );
    SW_EXPECT_LOG( "ShaderCacheSubsystem.ShaderNotBaked" );
    SW_EXPECT_FALSE( cache.getOrCompile( makeDesc( "PSOther" ) )->_bSuccess ); // 고친 소스의 새 변형도 막힌다
    SW_EXPECT_EQUAL( 2u, pProvider->_compileCount );
}

SW_TEST_FILE_END()
