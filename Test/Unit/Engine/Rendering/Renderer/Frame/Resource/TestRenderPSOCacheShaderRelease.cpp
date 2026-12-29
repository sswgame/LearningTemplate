/**
 * @file TestRenderPSOCacheShaderRelease.cpp
 * @brief 셰이더 핫 리로드가 그 셰이더를 쓰는 PSO 만 칸에서 빼는가 — 패스 자원 · 다른 셰이더의 PSO 는 그대로다(`RenderPSOCache::invalidatePSOsUsingShader`).
 *        뺀 PSO 는 새 PSO 가 그 칸에 들어올 때 놓고, 새 PSO 를 만들지 못하면 되돌린다(`restore*PSO` · `setMaterialPSO`). 머티리얼 데이터의 구조가 바뀌었으면 되돌리지 않는다.
 * @details 디바이스는 가짜(`test::FakeRHIDevice`)이고 팩토리(`test::FakeRHIDevice`)가 파괴한 PSO 를 적는다. desc 는 레이아웃 없이 적는다(`registerDesc` — 리플렉션이 필요 없다).
 *          마지막 케이스는 만드는 쪽(`FramePSOManager::createPassPSOs`)이 되돌리기를 부르는지 가짜 셰이더(`test::ScopedFakeShaderBytecode`)로 패스 표를 돌려 본다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/atomic.h"
#include "Core/Time/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOBuilder.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/System/Config/OcclusionCullingSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/ShaderTestReflection.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRenderPSOCacheShaderRelease )

using namespace sw;

namespace
{
    /** @struct RenderPSOCacheTestAccess @brief `RenderPSOCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderPSOCacheTestAccess
    {
        static constexpr const utf8* kRegisterDesc = "registerDesc";
        static constexpr const utf8* kGetPendingMaterialPSOBuilds = "getPendingMaterialPSOBuilds";

        static void   registerDesc( RenderPSOCache& self, RHIPipelineStateHandle pso, const RHIPipelineStateDesc& desc ) { test::ReflectedMethod<void( RHIPipelineStateHandle, const RHIPipelineStateDesc& )>::call( self, kRegisterDesc, pso, desc ); }
        static uint32 getPendingMaterialPSOBuilds( const RenderPSOCache& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetPendingMaterialPSOBuilds ); }
    };

    RHIPipelineStateDesc makeGraphicsDesc( const utf8* pShaderPath )
    {
        RHIPipelineStateDesc desc{};
        desc._vertexShaderPath = pShaderPath;
        desc._pixelShaderPath  = pShaderPath;
        return desc;
    }

    /** @brief 받은 되돌림 알림(`RenderPSOCache::subscribeKeptPrevious`)입니다 — 알림마다 이름과 그 PSO 의 픽셀 셰이더 경로를 한 칸씩 적는다. */
    struct KeptNotifications
    {
        vector<string> _listLabel;
        vector<string> _listPixelShader;
    };

    /** @brief @p cache 의 되돌림 알림을 @p outNotifications 에 모읍니다. 돌려준 구독이 사는 동안이다. */
    [[nodiscard]] Subscription collectKeptPrevious( RenderPSOCache& cache, KeptNotifications& outNotifications )
    {
        return cache.subscribeKeptPrevious( SW_DELEGATE_LAMBDA( RenderPSOCache::KeptPreviousDelegate, [&outNotifications]( const RHIPipelineStateDesc& desc, string_view label )
        {
            outNotifications._listLabel.emplace_back( label );
            outNotifications._listPixelShader.push_back( desc._pixelShaderPath );
        } ) );
    }

    /** @brief 핸들 @p handle 을 소유한 PSO 입니다(만들지 않고 값만 넣는다). */
    RHIPipelineState makePSO( RHIPipelineStateHandle handle )
    {
        RHIPipelineState pso;
        pso._handle = handle;
        return pso;
    }

    /** @brief 서로 다른 변형 키입니다(퍼뮤테이션 해시만 다르다). */
    MaterialPSOKey makeVariantKey( uint64 permutationHash )
    {
        MaterialPSOKey key{};
        key._passPSO         = RHIPipelineStateHandle{ 1 };
        key._permutationHash = permutationHash;
        return key;
    }

    /** @brief 미리 만들기 1 · 급한 2 · 미리 만들기 3 · 급한 4 를 부른 스레드 길로 넣습니다(퍼뮤테이션 해시가 넣은 번호다). */
    void submitUrgentAndLowJobs( MaterialPSOBuilder& builder, IRHIDevice& device )
    {
        const Priority arrPriority[] = { Priority::Low, Priority::High, Priority::Low, Priority::High };
        for ( uint64 index = 0; index < SW_COUNT_OF( arrPriority ); ++index )
        {
            builder.submit( &device, MaterialPSOBuilder::Job{ makeVariantKey( index + 1 ), makeGraphicsDesc( "shaders/forward.hlsl" ) }, arrPriority[index], TaskExecutionThread::CallingThread );
        }
    }

    /** @brief 결과의 퍼뮤테이션 해시를 차례대로 덧붙입니다. 실패 결과라 레이아웃이 없어야 합니다. */
    void appendResultOrder( MaterialPSOBuilder& builder, vector<uint64>& inoutListOrder )
    {
        vector<MaterialPSOBuilder::Result> listResult;
        builder.takeResults( listResult );
        for ( const MaterialPSOBuilder::Result& result : listResult )
        {
            SW_EXPECT_TRUE( result._pLayout == nullptr );
            inoutListOrder.push_back( result._key._permutationHash );
        }
    }

    /** @brief 머티리얼 구조 버퍼를 원소 @p elementBytes 바이트로 선언한 셰이더의 리플렉션입니다. */
    ShaderReflectionData makeMaterialReflection( uint32 elementBytes )
    {
        const utf8* const    pMaterials = shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials];
        ShaderReflectionData reflection;
        test::ShaderTestReflection::addResource( reflection, pMaterials, ShaderBindingType::StructuredBuffer, 0, shaderslot::kMaterialBuffer, 1 );
        ShaderVariableInfo roughness{};
        roughness._name   = "_roughness";
        roughness._scalar = ShaderScalarType::Float;
        roughness._size   = 4;
        ShaderBufferInfo element{};
        element._name      = pMaterials;
        element._totalSize = elementBytes;
        element._listVariable.push_back( roughness );
        reflection._listStructuredElement.push_back( element );
        return reflection;
    }

    /** @brief 그 셰이더의 바인딩 레이아웃입니다. */
    ShaderBindingLayout makeMaterialLayout( uint32 elementBytes )
    {
        const ShaderReflectionData                             reflection = makeMaterialReflection( elementBytes );
        vector<pair<ShaderStage, const ShaderReflectionData*>> listStage;
        listStage.push_back( { ShaderStage::Pixel, &reflection } );
        return ShaderBindingLayout::make( listStage );
    }

    /** @brief 정점은 POSITION 입력을, 픽셀은 원소 `_elementBytes` 의 머티리얼 버퍼를 답하는 공급자입니다. 만든 뒤 바뀌지 않아 작업자가 함께 불러도 된다. */
    class MaterialShaderProvider final : public IShaderBytecodeProvider
    {
    public:
        explicit MaterialShaderProvider( uint32 elementBytes )
            : _elementBytes{ elementBytes }
        {
        }
        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& ) const override
        {
            // 작은 끝 단어: 매직 0x07230203 · 판 1.0 · 생성기 0 · id 상한 1 · 스키마 0(명령 없음).
            ShaderCompileResult result;
            result._bytecode = { 0x03, 0x02, 0x23, 0x07, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& desc ) const override
        {
            shared_ptr<ShaderReflectionData> pReflection = sw::make_shared<ShaderReflectionData>();
            if ( desc._stage == ShaderStage::Pixel )
            {
                *pReflection = makeMaterialReflection( _elementBytes );
                return pReflection;
            }
            ShaderReflectionData::VertexInputInfo input{};
            input._semantic = "POSITION";
            pReflection->_listVertexInput.push_back( input );
            return pReflection;
        }

    private:
        uint32 _elementBytes;
    };

    /** @brief 로드(바이트코드 · 리플렉션)를 세고, 래치가 닫혀 있으면 바이트코드 로드를 붙드는 공급자입니다. */
    class LatchShaderProvider final : public test::ScopedFakeShaderBytecode::Provider
    {
    public:
        /** @brief 래치와 센 수입니다. 공급자보다 오래 산다(테스트의 지역 변수). */
        struct Latch
        {
            atomic<bool>   _bOpen{ true };
            atomic<uint32> _loadCount{ 0 };
        };
        explicit LatchShaderProvider( Latch& latch )
            : _latch{ latch }
        {
        }
        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            _latch._loadCount.fetch_add( 1 );
            (void)test::TestRunner::waitUntil( [this]()
            { return _latch._bOpen.load(); } ); // 시한은 멈춘 실행의 안전 그물이다 — 판정은 래치가 닫힌 동안의 단언이 한다
            return Provider::load( desc );
        }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const override
        {
            _latch._loadCount.fetch_add( 1 );
            return Provider::loadReflection( cache, desc );
        }

    private:
        Latch& _latch;
    };

    /** @brief 가짜 장치를 PSO 앞단까지 묶습니다 — 표의 선택 스테이지 패스가 앞단에서 거절되지 않게 한다(그리지 않는 장치다). */
    void bindPassPSODevice( test::FakeRHIDevice& device )
    {
        RHICapabilities startup      = device.getCapabilities();
        startup._bGeometryStage      = SW_TRUE;
        startup._bTessellationStages = SW_TRUE;
        device.bindResourceFront( RHIBackend::Vulkan, startup );
    }
} // namespace

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 바뀐 셰이더의 PSO 만 칸에서 빼 맡아 두고, 새 PSO 가 그 칸에 들어올 때 옛 PSO 를 놓는다. 그 위에 맡아 둔 변형은 새 패스 PSO 의 키로 옮겨 가 변형 생성이 지면 되돌아온다
 * @details 변이: 빈 경로를 일치로 보면(컴퓨트 desc 의 빈 정점 경로) 첫 빼기에서 엔진 PSO 둘이 함께 사라져 첫 단언 묶음이 진다.
 *          뺄 때 바로 놓으면(예전) 새 PSO 를 넣기 전의 파괴 목록이 비지 않아 진다. 패스 PSO 를 바꿀 때 변형까지 놓으면(예전) 변형 PSO(4)가 파괴 목록에 들고, 옛 키에 남겨 두면 새 키의 실패가 되돌아오지 못해 마지막 묶음이 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, InvalidatesOnlyPSOsOfTheChangedShader )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kForwardPSO{ 1 };
    const RHIPipelineStateHandle kShadowPSO{ 2 };
    const RHIPipelineStateHandle kBlurPSO{ 3 };
    const RHIPipelineStateHandle kVariantPSO{ 4 };

    RenderPSOCache cache;
    RenderPSOCacheTestAccess::registerDesc( cache, kForwardPSO, makeGraphicsDesc( "shaders/forward.hlsl" ) );
    cache.setEnginePSO( &device, "ForwardOpaque", makePSO( kForwardPSO ) );
    RenderPSOCacheTestAccess::registerDesc( cache, kShadowPSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setEnginePSO( &device, "Shadow", makePSO( kShadowPSO ) );
    RHIPipelineStateDesc computeDesc{};
    computeDesc._computeShaderPath = "shaders/blur_cs.hlsl";
    RenderPSOCacheTestAccess::registerDesc( cache, kBlurPSO, computeDesc );
    const hashed_string computePassName{ "Blur" };
    cache.setPipelineComputePSO( &device, computePassName, makePSO( kBlurPSO ), ComputeShaderBindings{} );
    // 머티리얼 변형: 만든 것(4 — 그림자 셰이더) · 실패한 것 · 만드는 중인 것.
    RenderPSOCacheTestAccess::registerDesc( cache, kVariantPSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setMaterialPSO( &device, makeVariantKey( 100 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kVariantPSO ) ) );
    cache.setMaterialPSO( &device, makeVariantKey( 101 ), RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr ) );
    cache.setMaterialPSO( &device, makeVariantKey( 102 ), RenderPSOCache::MaterialPSOEntry::makeBuilding() );

    // 컴퓨트 셰이더 하나 — 그 PSO 만 칸에서 빼고(아직 놓지 않는다), 실패한 변형 · 만드는 중인 변형은 다시 만들게 지운다. 패스 PSO · 만든 변형은 그대로다.
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( "engine:shaders/blur_cs.hlsl" ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    ComputePipeline found{};
    SW_EXPECT_FALSE( cache.tryGetPipelineComputePSO( computePassName, found ) );
    SW_EXPECT_EQUAL( kForwardPSO, cache.findEnginePSO( "ForwardOpaque" ) );
    SW_EXPECT_EQUAL( kShadowPSO, cache.findEnginePSO( "Shadow" ) );
    SW_EXPECT_EQUAL( kVariantPSO, cache.findMaterialPSO( makeVariantKey( 100 ) )._pso );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 101 ) )._state == AsyncLoadState::Idle );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 102 ) )._state == AsyncLoadState::Idle );
    // 새 컴퓨트 PSO 가 그 칸에 들어오면 맡아 둔 옛 PSO 를 놓는다 — 그 뒤에는 되돌릴 것이 없다.
    const RHIPipelineStateHandle kNewBlurPSO{ 5 };
    cache.setPipelineComputePSO( &device, computePassName, makePSO( kNewBlurPSO ), ComputeShaderBindings{} );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kBlurPSO } );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.restorePipelineComputePSO( computePassName, nullptr ) );
    SW_REQUIRE_TRUE( cache.tryGetPipelineComputePSO( computePassName, found ) );
    SW_EXPECT_EQUAL( kNewBlurPSO, found._pso );

    // 포워드 셰이더 — 그 패스 PSO 를 빼고, 변형 키에 패스 PSO 핸들이 들어 있으니 그 위의 만든 변형도 뺀다. 그림자 패스 PSO 는 그대로다.
    device._listDestroyedPipelineState.clear();
    SW_EXPECT_EQUAL( 2u, cache.invalidatePSOsUsingShader( "shaders/forward.hlsl" ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findEnginePSO( "ForwardOpaque" ) );
    SW_EXPECT_EQUAL( kShadowPSO, cache.findEnginePSO( "Shadow" ) );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 100 ) )._state == AsyncLoadState::Idle );
    RHIPipelineStateDesc desc{};
    SW_EXPECT_TRUE( cache.tryGetDesc( kForwardPSO, desc ) ); // 맡아 둔 PSO 의 서술은 되돌릴 때까지 남는다
    // 새 포워드 패스 PSO 가 들어오면 옛 패스 PSO 를 놓고 서술도 지운다. 그 위에 맡아 둔 변형은 아직 새 변형이 없어 놓지 않는다.
    const RHIPipelineStateHandle kNewForwardPSO{ 6 };
    cache.setEnginePSO( &device, "ForwardOpaque", makePSO( kNewForwardPSO ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kForwardPSO } );
    SW_EXPECT_EQUAL( kNewForwardPSO, cache.findEnginePSO( "ForwardOpaque" ) );
    SW_EXPECT_FALSE( cache.tryGetDesc( kForwardPSO, desc ) );
    SW_EXPECT_TRUE( cache.tryGetDesc( kVariantPSO, desc ) );
    SW_EXPECT_TRUE( cache.tryGetDesc( kShadowPSO, desc ) );
    // 패스 PSO 는 섰는데 그 위의 변형 생성이 졌다 — 새 패스 PSO 의 키로 옛 변형이 되돌아온다.
    MaterialPSOKey newVariantKey = makeVariantKey( 100 );
    newVariantKey._passPSO       = kNewForwardPSO;
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( newVariantKey ) );
    SW_EXPECT_TRUE( cache.setMaterialPSO( &device, newVariantKey, RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr ) ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( kVariantPSO, cache.findMaterialPSO( newVariantKey )._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kForwardPSO } );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 파이프라인 그래픽스 패스 PSO 는 패스 이름이 열쇠다 — 같은 종류의 두 패스가 PSO 를 따로 가지고, 셰이더가 바뀌면 그 패스 PSO 와 그 위의 변형만 뺀다. 새 패스 PSO 가 서면 변형은 그 키로 옮겨 가고, 새 변형이 설 때 놓인다
 * @details 변이: 패스 PSO 를 바꿀 때 변형까지 놓으면(예전) 변형(23)이 새 변형보다 먼저 파괴 목록에 들어 진다. 옛 키에 남겨 두면 새 변형이 서도 놓이지 않아 마지막 단언이 진다. 열쇠가 종류면 둘째 이름이 첫째를 덮어 21 이 첫 파괴 목록에 들어 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, PipelinePassPSOsAreKeyedByPassName )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kCascadePSO{ 21 };
    const RHIPipelineStateHandle kLocalPSO{ 22 };
    const RHIPipelineStateHandle kVariantPSO{ 23 };
    const hashed_string          cascadeName{ "Shadow" };
    const hashed_string          localName{ "LocalShadow" };
    RenderPSOCache               cache;
    RenderPSOCacheTestAccess::registerDesc( cache, kCascadePSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setPipelinePassPSO( &device, cascadeName, makePSO( kCascadePSO ) );
    RenderPSOCacheTestAccess::registerDesc( cache, kLocalPSO, makeGraphicsDesc( "shaders/local_shadow.hlsl" ) );
    cache.setPipelinePassPSO( &device, localName, makePSO( kLocalPSO ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    RHIPipelineStateHandle found{ 0 };
    SW_REQUIRE_TRUE( cache.tryGetPipelinePassPSO( cascadeName, found ) );
    SW_EXPECT_EQUAL( kCascadePSO, found );
    SW_REQUIRE_TRUE( cache.tryGetPipelinePassPSO( localName, found ) );
    SW_EXPECT_EQUAL( kLocalPSO, found );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findEnginePSO( "Shadow" ) ); // 종류 칸과 섞이지 않는다

    MaterialPSOKey variantKey{};
    variantKey._passPSO         = kLocalPSO;
    variantKey._permutationHash = 7;
    RenderPSOCacheTestAccess::registerDesc( cache, kVariantPSO, makeGraphicsDesc( "shaders/material.hlsl" ) );
    cache.setMaterialPSO( &device, variantKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kVariantPSO ) ) );
    SW_EXPECT_EQUAL( 2u, cache.invalidatePSOsUsingShader( "shaders/local_shadow.hlsl" ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() ); // 새 PSO 가 올 때까지 맡아 둔다
    SW_EXPECT_FALSE( cache.tryGetPipelinePassPSO( localName, found ) );
    SW_EXPECT_TRUE( cache.tryGetPipelinePassPSO( cascadeName, found ) );
    const RHIPipelineStateHandle kNewLocalPSO{ 24 };
    cache.setPipelinePassPSO( &device, localName, makePSO( kNewLocalPSO ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kLocalPSO } );
    SW_REQUIRE_TRUE( cache.tryGetPipelinePassPSO( localName, found ) );
    SW_EXPECT_EQUAL( kNewLocalPSO, found );
    const RHIPipelineStateHandle kNewVariantPSO{ 25 };
    variantKey._passPSO = kNewLocalPSO;
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( variantKey ) );
    cache.setMaterialPSO( &device, variantKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kNewVariantPSO ) ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == ( vector<RHIPipelineStateHandle>{ kLocalPSO, kVariantPSO } ) );
    SW_EXPECT_EQUAL( kNewVariantPSO, cache.findMaterialPSO( variantKey )._pso );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 엔진 · 출력 · 모듈 PSO 를 덮어쓰면 옛 핸들을 장치의 해제 진입점으로 놓는다
 * @details 변이: 덮어쓰기가 옛 핸들을 잊기만 하면(예전) 파괴 목록이 비어 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, OverwriteReleasesThePreviousPSO )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kOld{ 11 };
    const RHIPipelineStateHandle kNew{ 12 };
    constexpr uint64             kProgramDescHash = 0x5052'4F47ull; // 서술체 지문 하나(값은 무엇이든 같은 키)
    RenderPSOCache               cache;
    cache.setEnginePSO( &device, "Shadow", makePSO( kOld ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    cache.setEnginePSO( &device, "Shadow", makePSO( kNew ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kOld } );
    SW_EXPECT_EQUAL( kNew, cache.findEnginePSO( "Shadow" ) );

    device._listDestroyedPipelineState.clear();
    cache.setOutputPSO( &device, "Present", RHIFormat::R8G8B8A8_UNORM, makePSO( kOld ) );
    cache.setOutputPSO( &device, "Present", RHIFormat::R8G8B8A8_UNORM, makePSO( kNew ) );
    cache.setGlobalPSO( &device, kProgramDescHash, makePSO( kOld ) );
    cache.setGlobalPSO( &device, kProgramDescHash, makePSO( RHIPipelineStateHandle{} ) ); // 실패(0)로 덮어도 옛 핸들은 놓는다
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == ( vector<RHIPipelineStateHandle>{ kOld, kOld } ) );
}

/**
 * @brief [RenderPSOCacheTest] 변형 키는 축마다 값으로 견준다 — 축 하나만 달라도 다른 변형이다
 * @details 변이: 비교에서 축 하나(보기 모드 · 정점 형식 · 컬 반전)를 빼면 그 축의 단언이 진다.
 */
SW_TEST_CASE( RenderPSOCacheTest, MaterialVariantKeyComparesEveryAxis )
{
    RenderPSOCache cache;
    SW_EXPECT_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    SW_EXPECT_FALSE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    MaterialPSOKey viewMode  = makeVariantKey( 7 );
    viewMode._viewMode       = RenderViewMode::Wireframe;
    MaterialPSOKey vertex    = makeVariantKey( 7 );
    vertex._vertexFormat     = MeshVertexFormat::HighPrecision;
    MaterialPSOKey culling   = makeVariantKey( 7 );
    culling._bReverseCulling = SW_TRUE;
    MaterialPSOKey passPSO   = makeVariantKey( 7 );
    passPSO._passPSO         = RHIPipelineStateHandle{ 2 };
    SW_EXPECT_TRUE( cache.beginMaterialPSO( viewMode ) );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( vertex ) );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( culling ) );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( passPSO ) );
    for ( const MaterialPSOKey& key : { makeVariantKey( 7 ), viewMode, vertex, culling, passPSO } )
    {
        SW_EXPECT_TRUE( cache.findMaterialPSO( key )._state == AsyncLoadState::Pending );
    }
}

/**
 * @brief [RenderPSOCacheTest] 핸들과 상태를 함께 묻는 조회는 준비된 변형만 핸들로 내고 상태는 항상 돌려준다
 * @details 변이: 만드는 중 · 실패 항목의 핸들을 그대로 내면 셋째 · 다섯째 단언이 진다. 상태를 쓰지 않으면 상태 단언이 진다.
 */
SW_TEST_CASE( RenderPSOCacheTest, FindMaterialPSOReturnsHandleAndStateInOneLookup )
{
    const RHIPipelineStateHandle kReadyPSO{ 9 };
    RenderPSOCache               cache;
    cache.setMaterialPSO( nullptr, makeVariantKey( 3 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kReadyPSO ) ) ); // 놓을 것이 없어 장치가 필요 없다
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( 2 ) ) );
    cache.setMaterialPSO( nullptr, makeVariantKey( 4 ), RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr ) );

    const RenderPSOCache::PSOLookup absent = cache.findMaterialPSO( makeVariantKey( 1 ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, absent._pso );
    SW_EXPECT_TRUE( absent._state == AsyncLoadState::Idle );
    const RenderPSOCache::PSOLookup building = cache.findMaterialPSO( makeVariantKey( 2 ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, building._pso );
    SW_EXPECT_TRUE( building._state == AsyncLoadState::Pending );
    const RenderPSOCache::PSOLookup ready = cache.findMaterialPSO( makeVariantKey( 3 ) );
    SW_EXPECT_EQUAL( kReadyPSO, ready._pso );
    SW_EXPECT_TRUE( ready._state == AsyncLoadState::Ready );
    const RenderPSOCache::PSOLookup failed = cache.findMaterialPSO( makeVariantKey( 4 ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, failed._pso );
    SW_EXPECT_TRUE( failed._state == AsyncLoadState::Failed );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 핫 리로드 앞에 넣은 변형 생성은 받지 않는다 — 줄은 비고, 그 키는 새로 시작할 수 있다
 * @details 변이: 만드는 중인 변형을 남기면(예전) 옛 바이트코드로 만든 PSO 가 그 키의 답이 되고, 패스 PSO 를 놓은 뒤에는 찾는 쪽 없는 옛 키 항목이 쌓인다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, DiscardsVariantsQueuedBeforeReload )
{
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 앞단까지 부른 스레드가 그 자리에서 끝낸다
    test::FakeRHIDevice                      device;

    RenderPSOCache cache;
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    cache.requestMaterialPSO( &device, makeVariantKey( 7 ), makeGraphicsDesc( "shaders/forward.hlsl" ), Priority::High, TaskExecutionThread::CallingThread ); // 줄에만 있다(부른 스레드가 만드는 길)
    SW_EXPECT_EQUAL( 1u, RenderPSOCacheTestAccess::getPendingMaterialPSOBuilds( cache ) );
    SW_EXPECT_EQUAL( 0u, cache.invalidatePSOsUsingShader( "shaders/forward.hlsl" ) );
    SW_EXPECT_EQUAL( 0u, RenderPSOCacheTestAccess::getPendingMaterialPSOBuilds( cache ) );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 7 ) )._state == AsyncLoadState::Idle );
    SW_EXPECT_EQUAL( 0u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 7 ) )._state == AsyncLoadState::Idle );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
}

/**
 * @brief [RenderPSOCacheTest] 결정적 실행에서 부른 스레드의 생성은 급한 줄 → 미리 만들기 줄의 넣은 차례로 한 번에 끝난다
 * @details 가짜 장치는 앞단을 묶지 않아 생성이 실패 결과로 끝난다(차례만 본다). 변이: 미리 만들기 줄을 먼저 꺼내면 차례 단언이 진다.
 *          만드는 중 수를 덜 빼면 남은 수 단언이 진다. 작업 풀이 없는 테스트라 앞단은 직렬로 돈다(병렬 차례는 이 테스트가 보지 않는다).
 */
SW_TEST_CASE( RenderPSOCacheTest, CallerBuildKeepsUrgentThenLowSubmitOrder )
{
    SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    test::FakeRHIDevice                      device;
    ShaderBindingLayoutCache                 layoutCache;
    MaterialPSOBuilder                       builder{ layoutCache };
    const vector<uint64>                     listExpected{ 2, 4, 1, 3 };

    submitUrgentAndLowJobs( builder, device );
    FrameTimeBudget unlimited{};
    SW_EXPECT_EQUAL( 4u, builder.createOnCaller( unlimited ) );
    SW_EXPECT_EQUAL( 0u, builder.getPendingCount() );
    vector<uint64> listOrder;
    appendResultOrder( builder, listOrder );
    SW_EXPECT_TRUE( listOrder == listExpected );
}

/**
 * @brief [RenderPSOCacheTest] 결정적 실행이 아니면 앞단은 빌더 스레드가 짓고 부른 스레드는 앞단이 선 것만 만든다 — 1 us 예산으로 나눠 불러도 넣은 작업이 하나씩 모두 끝난다
 * @details 급한 것 우선은 줄에 함께 있을 때의 차례라, 넣는 사이 빌더 스레드가 먼저 꺼내면 달라진다 — 여기서는 빠짐 · 되풀이가 없는지만 본다.
 *          변이: 예산이 찬 채로 부른 호출이 하나도 만들지 않거나 빌더 스레드가 앞단을 넘기지 않으면 대기가 시한까지 가 진다.
 */
SW_TEST_CASE( RenderPSOCacheTest, CallerBuildFinishesEveryJobAcrossBudgetedCalls )
{
    SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
    const test::ScopedDeterministicRunPolicy deterministic{ false };
    test::FakeRHIDevice                      device;
    ShaderBindingLayoutCache                 layoutCache;
    MaterialPSOBuilder                       builder{ layoutCache };

    submitUrgentAndLowJobs( builder, device );
    vector<uint64> listOrder;
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&builder, &listOrder]()
    {
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( 1 );
        (void)builder.createOnCaller( budget );
        appendResultOrder( builder, listOrder );
        return builder.getPendingCount() == 0;
    } ) );
    VectorUtil::sort( listOrder );
    SW_EXPECT_TRUE( listOrder == ( vector<uint64>{ 1, 2, 3, 4 } ) );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 코드 PSO 요청은 합치기 전까지 `Pending` 이고, 리로드 뒤에는 새 PSO 가 설 때까지 옛 핸들을 함께 낸다. 새 PSO 가 지면 옛것을 되돌리고 서면 놓는다
 * @details 변이: 만드는 중인 요청을 다시 넣으면 남은 수가 2 라 진다. 조회가 맡아 둔 표를 보지 않으면 리로드 뒤의 옛 핸들 단언이 진다(그동안 그림이 사라진다).
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, GlobalRequestKeepsThePreviousPSOUntilTheRebuildIsStored )
{
    SW_EXPECT_LOG( "RenderPSOCache.GlobalPSOKeptPrevious" );
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    test::FakeRHIDevice                      device;
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() );
    const test::ScopedFakeShaderBytecode shaders;
    RHIPipelineStateDesc                 desc     = makeGraphicsDesc( "engine/shaders/surface/toon.hlsl" );
    desc._renderTargetCount                       = 1;
    const uint64                         descHash = desc.computeHash();

    RenderPSOCache     cache;
    KeptNotifications  notifications;
    const Subscription notificationSubscription = collectKeptPrevious( cache, notifications );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Idle );
    cache.requestGlobalPSO( &device, desc, descHash, "test", TaskExecutionThread::CallingThread );
    cache.requestGlobalPSO( &device, desc, descHash, "test", TaskExecutionThread::CallingThread ); // 만드는 중이면 더하지 않는다
    SW_EXPECT_EQUAL( 1u, RenderPSOCacheTestAccess::getPendingMaterialPSOBuilds( cache ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Pending );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findGlobalPSO( descHash )._pso );
    SW_EXPECT_EQUAL( 1u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    const RenderPSOCache::PSOLookup first = cache.findGlobalPSO( descHash );
    SW_EXPECT_TRUE( first._state == AsyncLoadState::Ready );
    SW_REQUIRE_TRUE( first._pso != nullptr );

    // 리로드: 다시 만드는 동안 옛 핸들을 내고, 생성이 지면 그것을 되돌리고 알린다.
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( desc._pixelShaderPath ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Idle );
    SW_EXPECT_EQUAL( first._pso, cache.findGlobalPSO( descHash )._pso );
    device._bFailPipelineState = SW_TRUE;
    cache.requestGlobalPSO( &device, desc, descHash, "test", TaskExecutionThread::CallingThread );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Pending );
    SW_EXPECT_EQUAL( first._pso, cache.findGlobalPSO( descHash )._pso );
    SW_EXPECT_EQUAL( 0u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( first._pso, cache.findGlobalPSO( descHash )._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    SW_REQUIRE_TRUE( notifications._listLabel.size() == 1 );
    SW_EXPECT_TRUE( notifications._listLabel[0] == "test" );

    // 고친 뒤의 리로드: 새 PSO 가 서고 옛 PSO 를 놓는다.
    device._bFailPipelineState = SW_FALSE;
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( desc._pixelShaderPath ) );
    cache.requestGlobalPSO( &device, desc, descHash, "test", TaskExecutionThread::CallingThread );
    SW_EXPECT_EQUAL( 1u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._pso != first._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ first._pso } );
    cache.releaseAll( &device );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 만드는 중인 코드 PSO 는 리로드 · 변형 놓기가 줄을 비워도 다시 들어가 끝난다. 맡아 둔 것이 없는 실패는 `Failed` 이고 다음 리로드가 지운다
 * @details 변이: 줄만 비우고 다시 넣지 않으면 셋업에서 한 번만 청하는 PSO(디퍼드 타일 조명)가 영영 `Pending` 이라 진다. 실패를 적지 않으면 같은 컴파일을 프레임마다 되풀이한다(`Failed` 단언이 진다).
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, PendingGlobalPSOSurvivesDiscardedBuilds )
{
    SW_EXPECT_LOG( "RenderPSOCache.GlobalPSOFailed" );
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    test::FakeRHIDevice                      device;
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() );
    const test::ScopedFakeShaderBytecode shaders;
    RHIPipelineStateDesc                 desc     = makeGraphicsDesc( "engine/shaders/surface/toon.hlsl" );
    desc._renderTargetCount                       = 1;
    const uint64                         descHash = desc.computeHash();

    RenderPSOCache cache;
    cache.requestGlobalPSO( &device, desc, descHash, "test", TaskExecutionThread::CallingThread );
    SW_EXPECT_EQUAL( 0u, cache.invalidatePSOsUsingShader( desc._pixelShaderPath ) );
    SW_EXPECT_EQUAL( 0u, cache.releaseMaterialPSOs( &device ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Pending );
    SW_EXPECT_EQUAL( 1u, RenderPSOCacheTestAccess::getPendingMaterialPSOBuilds( cache ) );
    device._bFailPipelineState = SW_TRUE;
    SW_EXPECT_EQUAL( 0u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Failed );

    device._bFailPipelineState = SW_FALSE;
    SW_EXPECT_EQUAL( 0u, cache.invalidatePSOsUsingShader( desc._pixelShaderPath ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Idle );
    cache.requestGlobalPSO( &device, desc, descHash, "test", TaskExecutionThread::CallingThread );
    SW_EXPECT_EQUAL( 1u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( descHash )._state == AsyncLoadState::Ready );
    cache.releaseAll( &device );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 리로드 뒤에 새 PSO 를 만들지 못한 칸은 맡아 둔 옛 PSO 를 되돌려 받는다 — 엔진 · 파이프라인 패스 · 출력 · 코드 · 컴퓨트 표 모두
 * @details 변이: 뺄 때 바로 놓으면(예전) 되돌릴 것이 없어 첫 묶음이 지고 파괴 목록도 비지 않는다. 되돌린 뒤 맡아 둔 것을 남기면 같은 칸의 둘째 되돌리기가 0 이 아니어서 진다.
 *          되돌린 PSO 의 서술을 지우면 다음 리로드가 그 PSO 를 찾지 못해 마지막 묶음이 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, RestoresThePreviousPSOWhenRebuildFails )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kEnginePSO{ 31 };
    const RHIPipelineStateHandle kPassPSO{ 32 };
    const RHIPipelineStateHandle kOutputPSO{ 33 };
    const RHIPipelineStateHandle kGlobalPSO{ 34 };
    const RHIPipelineStateHandle kComputePSO{ 35 };
    constexpr uint64             kGlobalDescHash = 0x474C'4F42ull; // 서술체 지문 하나(값은 무엇이든 같은 키)
    const hashed_string          passName{ "Lighting" };
    const hashed_string          computeName{ "Blur" };
    RHIPipelineStateDesc         computeDesc{};
    computeDesc._computeShaderPath = "shaders/edited.hlsl";

    RenderPSOCache cache;
    for ( const RHIPipelineStateHandle pso : { kEnginePSO, kPassPSO, kOutputPSO, kGlobalPSO } )
    {
        RenderPSOCacheTestAccess::registerDesc( cache, pso, makeGraphicsDesc( "shaders/edited.hlsl" ) );
    }
    RenderPSOCacheTestAccess::registerDesc( cache, kComputePSO, computeDesc );
    cache.setEnginePSO( &device, "Shadow", makePSO( kEnginePSO ) );
    cache.setPipelinePassPSO( &device, passName, makePSO( kPassPSO ) );
    cache.setOutputPSO( &device, "Present", RHIFormat::R8G8B8A8_UNORM, makePSO( kOutputPSO ) );
    cache.setGlobalPSO( &device, kGlobalDescHash, makePSO( kGlobalPSO ) );
    cache.setPipelineComputePSO( &device, computeName, makePSO( kComputePSO ), ComputeShaderBindings{} );

    // 리로드: 다섯 칸이 모두 비고 아무것도 놓이지 않는다.
    SW_EXPECT_EQUAL( 5u, cache.invalidatePSOsUsingShader( "shaders/edited.hlsl" ) );
    RHIPipelineStateHandle found{ 0 };
    ComputePipeline        foundCompute{};
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findEnginePSO( "Shadow" ) );
    SW_EXPECT_FALSE( cache.tryGetPipelinePassPSO( passName, found ) );
    SW_EXPECT_FALSE( cache.tryGetOutputPSO( "Present", RHIFormat::R8G8B8A8_UNORM, found ) );
    SW_EXPECT_TRUE( cache.findGlobalPSO( kGlobalDescHash )._state == AsyncLoadState::Idle );
    SW_EXPECT_EQUAL( kGlobalPSO, cache.findGlobalPSO( kGlobalDescHash )._pso ); // 새 PSO 가 설 때까지 옛것으로 그린다
    SW_EXPECT_FALSE( cache.tryGetPipelineComputePSO( computeName, foundCompute ) );

    // 새 PSO 를 만들지 못했다 — 칸마다 옛 PSO 를 되돌려 받고, 같은 칸을 다시 되돌리면 0 이다.
    SW_EXPECT_EQUAL( kEnginePSO, cache.restoreEnginePSO( "Shadow", nullptr ) );
    SW_EXPECT_EQUAL( kPassPSO, cache.restorePipelinePassPSO( passName, nullptr ) );
    SW_EXPECT_EQUAL( kOutputPSO, cache.restoreOutputPSO( "Present", RHIFormat::R8G8B8A8_UNORM, nullptr ) );
    SW_EXPECT_EQUAL( kGlobalPSO, cache.restoreGlobalPSO( kGlobalDescHash, nullptr ) );
    SW_EXPECT_EQUAL( kComputePSO, cache.restorePipelineComputePSO( computeName, nullptr ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.restoreEnginePSO( "Shadow", nullptr ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.restoreGlobalPSO( kGlobalDescHash, nullptr ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.restoreOutputPSO( "Present", RHIFormat::B8G8R8A8_UNORM, nullptr ) ); // 다른 포맷의 칸에는 맡아 둔 것이 없다
    SW_EXPECT_EQUAL( kEnginePSO, cache.findEnginePSO( "Shadow" ) );
    SW_REQUIRE_TRUE( cache.tryGetPipelinePassPSO( passName, found ) );
    SW_EXPECT_EQUAL( kPassPSO, found );
    SW_REQUIRE_TRUE( cache.tryGetOutputPSO( "Present", RHIFormat::R8G8B8A8_UNORM, found ) );
    SW_EXPECT_EQUAL( kOutputPSO, found );
    SW_EXPECT_TRUE( cache.findGlobalPSO( kGlobalDescHash )._state == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( kGlobalPSO, cache.findGlobalPSO( kGlobalDescHash )._pso );
    SW_REQUIRE_TRUE( cache.tryGetPipelineComputePSO( computeName, foundCompute ) );
    SW_EXPECT_EQUAL( kComputePSO, foundCompute._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );

    // 고친 셰이더의 다음 리로드: 되돌린 PSO 를 다시 빼고, 이번에는 새 PSO 가 들어와 옛것을 놓는다.
    const RHIPipelineStateHandle kNewEnginePSO{ 36 };
    SW_EXPECT_EQUAL( 5u, cache.invalidatePSOsUsingShader( "shaders/edited.hlsl" ) );
    cache.setEnginePSO( &device, "Shadow", makePSO( kNewEnginePSO ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kEnginePSO } );
    SW_EXPECT_EQUAL( kNewEnginePSO, cache.findEnginePSO( "Shadow" ) );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 리로드 뒤에 새 변형을 만들지 못하면 맡아 둔 옛 변형으로 계속 그리고, 만들면 옛 변형을 놓는다. 맡아 둔 것이 없는 실패는 `Failed` 다
 * @details 변이: 실패를 그대로 적으면(예전) 첫 묶음의 상태가 `Failed` 라 진다. 새 변형을 넣을 때 맡아 둔 것을 놓지 않으면 둘째 묶음의 파괴 목록이 비어 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, RestoresThePreviousVariantWhenRebuildFails )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kPassPSO{ 41 };
    const RHIPipelineStateHandle kVariantPSO{ 42 };
    const RHIPipelineStateHandle kNewVariantPSO{ 43 };
    MaterialPSOKey               variantKey{};
    variantKey._passPSO         = kPassPSO;
    variantKey._permutationHash = 7;
    MaterialPSOKey otherKey     = variantKey;
    otherKey._permutationHash   = 8;

    RenderPSOCache cache;
    RenderPSOCacheTestAccess::registerDesc( cache, kPassPSO, makeGraphicsDesc( "shaders/forward.hlsl" ) );
    cache.setEnginePSO( &device, "ForwardOpaque", makePSO( kPassPSO ) );
    RenderPSOCacheTestAccess::registerDesc( cache, kVariantPSO, makeGraphicsDesc( "shaders/surface/toon.hlsl" ) );
    cache.setMaterialPSO( &device, variantKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kVariantPSO ) ) );

    // 머티리얼 셰이더만 바뀌었다 — 패스 PSO 는 그대로이고 변형만 빠진다.
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( "shaders/surface/toon.hlsl" ) );
    SW_EXPECT_EQUAL( kPassPSO, cache.findEnginePSO( "ForwardOpaque" ) );
    SW_EXPECT_TRUE( cache.findMaterialPSO( variantKey )._state == AsyncLoadState::Idle );
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( variantKey ) );
    SW_EXPECT_TRUE( cache.setMaterialPSO( &device, variantKey, RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr ) ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( kVariantPSO, cache.findMaterialPSO( variantKey )._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    // 맡아 둔 것이 없는 키의 실패는 그대로 실패다.
    SW_EXPECT_TRUE( cache.setMaterialPSO( &device, otherKey, RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr ) ) == AsyncLoadState::Failed );

    // 고친 셰이더의 다음 리로드: 새 변형이 들어오면 옛 변형을 놓는다.
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( "shaders/surface/toon.hlsl" ) );
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( variantKey ) );
    SW_EXPECT_TRUE( cache.setMaterialPSO( &device, variantKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kNewVariantPSO ) ) ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kVariantPSO } );
    SW_EXPECT_EQUAL( kNewVariantPSO, cache.findMaterialPSO( variantKey )._pso );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 패스 셰이더가 바뀌어도 다른 패스 위의 변형은 그대로다 — 다시 만드는 것은 제 셰이더가 바뀌었거나 제 패스 PSO 를 뺀 변형뿐이다
 * @details 변이: 패스 PSO 를 하나라도 빼면 변형을 모두 빼던 옛 규칙이면 다른 패스의 변형(63)이 `Absent` 라 진다. 뺀 패스 위의 변형(64)을 남기면 둘째 단언이 진다.
 *          되돌린 패스 PSO 위의 변형은 그 키로 되돌려 받는다 — 패스를 되돌릴 때 그 위의 맡아 둔 변형을 놓으면 마지막 묶음이 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, KeepsVariantsOfUnaffectedPasses )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kEditedPassPSO{ 61 };
    const RHIPipelineStateHandle kOtherPassPSO{ 62 };
    const RHIPipelineStateHandle kOtherVariantPSO{ 63 };
    const RHIPipelineStateHandle kEditedVariantPSO{ 64 };
    const hashed_string          editedName{ "ForwardOpaque" };
    const hashed_string          otherName{ "Shadow" };
    MaterialPSOKey               otherKey{};
    otherKey._passPSO         = kOtherPassPSO;
    otherKey._permutationHash = 1;
    MaterialPSOKey editedKey{};
    editedKey._passPSO         = kEditedPassPSO;
    editedKey._permutationHash = 1;

    RenderPSOCache cache;
    RenderPSOCacheTestAccess::registerDesc( cache, kEditedPassPSO, makeGraphicsDesc( "shaders/forward.hlsl" ) );
    cache.setPipelinePassPSO( &device, editedName, makePSO( kEditedPassPSO ) );
    RenderPSOCacheTestAccess::registerDesc( cache, kOtherPassPSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setPipelinePassPSO( &device, otherName, makePSO( kOtherPassPSO ) );
    RenderPSOCacheTestAccess::registerDesc( cache, kOtherVariantPSO, makeGraphicsDesc( "shaders/material.hlsl" ) );
    cache.setMaterialPSO( &device, otherKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kOtherVariantPSO ) ) );
    RenderPSOCacheTestAccess::registerDesc( cache, kEditedVariantPSO, makeGraphicsDesc( "shaders/material.hlsl" ) );
    cache.setMaterialPSO( &device, editedKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kEditedVariantPSO ) ) );

    SW_EXPECT_EQUAL( 2u, cache.invalidatePSOsUsingShader( "shaders/forward.hlsl" ) );
    SW_EXPECT_EQUAL( kOtherVariantPSO, cache.findMaterialPSO( otherKey )._pso );
    SW_EXPECT_TRUE( cache.findMaterialPSO( editedKey )._state == AsyncLoadState::Idle );

    // 패스 PSO 를 다시 만들지 못해 되돌렸다 — 그 위의 변형도 같은 키로 되돌려 받는다.
    SW_EXPECT_EQUAL( kEditedPassPSO, cache.restorePipelinePassPSO( editedName, nullptr ) );
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( editedKey ) );
    SW_EXPECT_TRUE( cache.setMaterialPSO( &device, editedKey, RenderPSOCache::MaterialPSOEntry::makeFailed( nullptr ) ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( kEditedVariantPSO, cache.findMaterialPSO( editedKey )._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 빌더가 리로드 뒤의 변형을 만들지 못하면 합칠 때 맡아 둔 옛 변형을 되돌리고 그 사실을 로그와 구독(`subscribeKeptPrevious`)에 알린다
 * @details 가짜 장치는 앞단을 묶지 않아 생성이 실패 결과로 끝난다. 변이: 합치는 쪽이 실패를 그대로 적으면(예전) 상태가 `Failed` 이고 알림 id 가 달라 진다.
 *          되돌린 쪽이 로그만 남기면(예전) 구독이 받은 알림이 없어 마지막 묶음이 진다 — 개발 도구의 리로드 알림은 로그를 읽지 않는다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, FailedVariantBuildKeepsThePreviousVariant )
{
    SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
    SW_EXPECT_LOG( "RenderPSOCache.MaterialPSOVariantKept" );
    const test::ScopedDeterministicRunPolicy deterministic{ true }; // 앞단까지 부른 스레드가 그 자리에서 끝낸다
    test::FakeRHIDevice                      device;

    const RHIPipelineStateHandle kVariantPSO{ 72 };
    RenderPSOCache               cache;
    RenderPSOCacheTestAccess::registerDesc( cache, kVariantPSO, makeGraphicsDesc( "shaders/surface/toon.hlsl" ) );
    cache.setMaterialPSO( &device, makeVariantKey( 7 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kVariantPSO ) ) );
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( "shaders/surface/toon.hlsl" ) );
    KeptNotifications  notifications;
    const Subscription notificationSubscription = collectKeptPrevious( cache, notifications );

    SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    cache.requestMaterialPSO( &device, makeVariantKey( 7 ), makeGraphicsDesc( "shaders/surface/toon.hlsl" ), Priority::High, TaskExecutionThread::CallingThread );
    SW_EXPECT_EQUAL( 0u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    const RenderPSOCache::PSOLookup kept = cache.findMaterialPSO( makeVariantKey( 7 ) );
    SW_EXPECT_TRUE( kept._state == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( kVariantPSO, kept._pso );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    SW_REQUIRE_TRUE( notifications._listLabel.size() == 1 );
    SW_EXPECT_TRUE( notifications._listLabel[0] == "material variant" );
    SW_EXPECT_TRUE( notifications._listPixelShader[0] == "shaders/surface/toon.hlsl" );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 머티리얼 데이터의 구조가 바뀐 셰이더가 PSO 생성에서 지면 옛 PSO 로 되돌리지 않고 맡아 둔다. 구조가 같거나 새 레이아웃을 모르면 되돌린다
 * @details 변이: 레이아웃을 견주지 않으면(예전) 첫 되돌리기가 옛 PSO 를 돌려줘 진다. 어긋난 PSO 를 그 자리에서 놓으면 구조를 되돌린 뒤의 되돌리기가 0 이라 진다.
 *          빈 레이아웃(리플렉션 실패)을 구조 변경으로 보면 코드 PSO 단언이 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, KeepsPreviousAsideWhenMaterialStructChanges )
{
    SW_EXPECT_LOG( "RenderPSOCache.PreviousPSOLayoutChanged" );
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kEnginePSO{ 81 };
    const RHIPipelineStateHandle kGlobalPSO{ 82 };
    constexpr uint64             kGlobalDescHash = 0x474C'4F42ull; // 서술체 지문 하나(값은 무엇이든 같은 키)
    const ShaderBindingLayout    oldLayout       = makeMaterialLayout( 16 );
    const ShaderBindingLayout    sameLayout      = makeMaterialLayout( 16 );
    const ShaderBindingLayout    changedLayout   = makeMaterialLayout( 32 );
    const ShaderBindingLayout    emptyLayout{};

    RenderPSOCache cache;
    cache.linkLayout( kEnginePSO, oldLayout, makeGraphicsDesc( "shaders/surface/toon.hlsl" ) );
    cache.setEnginePSO( &device, "ForwardOpaque", makePSO( kEnginePSO ) );
    cache.linkLayout( kGlobalPSO, oldLayout, makeGraphicsDesc( "shaders/surface/toon.hlsl" ) );
    cache.setGlobalPSO( &device, kGlobalDescHash, makePSO( kGlobalPSO ) );
    SW_EXPECT_EQUAL( 2u, cache.invalidatePSOsUsingShader( "shaders/surface/toon.hlsl" ) );

    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.restoreEnginePSO( "ForwardOpaque", &changedLayout ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findEnginePSO( "ForwardOpaque" ) );
    SW_EXPECT_EQUAL( kGlobalPSO, cache.restoreGlobalPSO( kGlobalDescHash, &emptyLayout ) );

    // 구조를 되돌린 다음 리로드에서도 PSO 생성이 졌다 — 맡아 둔 옛 PSO 를 다시 쓸 수 있다.
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( "shaders/surface/toon.hlsl" ) );
    SW_EXPECT_EQUAL( kEnginePSO, cache.restoreEnginePSO( "ForwardOpaque", &sameLayout ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 셰이더는 컴파일됐는데 PSO 생성이 진 변형은 새 레이아웃이 합치는 쪽까지 와, 머티리얼 구조가 바뀐 변형은 `Failed`, 그대로인 변형은 옛 PSO 다
 * @details 변이: 빌더가 진 결과의 레이아웃을 비우면(예전) 구조가 바뀐 변형도 옛 PSO 로 되돌아와 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, FailedVariantBuildComparesTheNewMaterialStruct )
{
    SW_EXPECT_LOG( "RenderPSOCache.PreviousPSOLayoutChanged" );
    SW_EXPECT_LOG( "RenderPSOCache.MaterialPSOVariantFailed" );
    SW_EXPECT_LOG( "RenderPSOCache.MaterialPSOVariantKept" );
    constexpr uint32                         kNewElementBytes = 32;
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    test::FakeRHIDevice                      device;
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() );
    device._bFailPipelineState = SW_TRUE;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<MaterialShaderProvider>( kNewElementBytes ) };

    const RHIPipelineStateHandle kSamePSO{ 91 };
    const RHIPipelineStateHandle kChangedPSO{ 92 };
    const ShaderBindingLayout    sameLayout    = makeMaterialLayout( kNewElementBytes );
    const ShaderBindingLayout    changedLayout = makeMaterialLayout( 16 );
    RHIPipelineStateDesc         desc          = makeGraphicsDesc( "engine/shaders/surface/toon.hlsl" );
    desc._renderTargetCount                    = 1;

    RenderPSOCache cache;
    cache.linkLayout( kSamePSO, sameLayout, desc );
    cache.setMaterialPSO( &device, makeVariantKey( 1 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kSamePSO ) ) );
    cache.linkLayout( kChangedPSO, changedLayout, desc );
    cache.setMaterialPSO( &device, makeVariantKey( 2 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kChangedPSO ) ) );
    SW_EXPECT_EQUAL( 2u, cache.invalidatePSOsUsingShader( "engine/shaders/surface/toon.hlsl" ) );

    for ( const uint64 permutationHash : { uint64{ 1 }, uint64{ 2 } } )
    {
        SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( permutationHash ) ) );
        cache.requestMaterialPSO( &device, makeVariantKey( permutationHash ), RHIPipelineStateDesc{ desc }, Priority::High, TaskExecutionThread::CallingThread );
    }
    SW_EXPECT_EQUAL( 0u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_EQUAL( kSamePSO, cache.findMaterialPSO( makeVariantKey( 1 ) )._pso );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 2 ) )._state == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );

    // 다음 리로드: 되돌리지 않은 변형의 `Failed` 도 지워져 다시 시작할 수 있고, 새 변형이 서면 맡아 둔 옛 PSO 를 놓는다.
    const RHIPipelineStateHandle kNewPSO{ 93 };
    SW_EXPECT_EQUAL( 1u, cache.invalidatePSOsUsingShader( "engine/shaders/surface/toon.hlsl" ) );
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( 2 ) ) );
    SW_EXPECT_TRUE( cache.setMaterialPSO( &device, makeVariantKey( 2 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kNewPSO ) ) ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kChangedPSO } );
}

/**
 * @brief [FramePSOManagerShaderReloadTest] 셰이더 리로드 뒤에 PSO 생성이 져도 출력 패스가 멈추지 않고 리로드 앞의 PSO 로 계속 낸다. 다음 리로드가 만들면 옛 PSO 를 놓는다
 * @details 가짜 장치의 생성 실패(`_bFailPipelineState`)는 셰이더는 컴파일됐는데 PSO 를 만들지 못한 경우다(정점 입력 · 스테이지 연결 · GL 링크).
 *          변이: 뺀 PSO 를 바로 놓거나(예전) 만들지 못한 칸을 되돌리지 않으면 출력 PSO 가 없어 `FatalFormat::reportFatalError` 로 멈춘다. 되돌린 패스를 로그로만 남기면(예전) 구독 단언이 진다.
 */
SW_TEST_CASE( FramePSOManagerShaderReloadTest, FailedRebuildKeepsThePreviousOutputPSO )
{
    SW_EXPECT_LOG( "FramePSOManager.PassPSOKeptPrevious" );
    test::FakeRHIDevice device;
    RHICapabilities     startup  = device.getCapabilities();
    startup._bGeometryStage      = SW_TRUE; // 표의 선택 스테이지 패스가 앞단에서 거절되지 않게(그리지 않는 장치다)
    startup._bTessellationStages = SW_TRUE;
    device.bindResourceFront( RHIBackend::Vulkan, startup );
    IRHIDevice*                          pDevice = &device;
    RenderPipelineAsset                  pipeline;
    GPUScene                             gpuScene;
    RenderFrameSettings                  settings{};
    FramePSOManager                      psoManager{ pDevice, pipeline, gpuScene, settings };
    const test::ScopedFakeShaderBytecode shaders;
    KeptNotifications                    notifications;
    const Subscription                   notificationSubscription = collectKeptPrevious( psoManager.getCache(), notifications );
    psoManager.createPassPSOs();
    SW_EXPECT_TRUE( notifications._listLabel.empty() ); // 첫 생성은 되돌릴 것이 없다

    const RHIFormat              targetFormat = device.getUITargetFormat();
    const RHIPipelineStateHandle presentPSO   = psoManager.findOutputPSO( "Present", targetFormat );
    RHIPipelineStateDesc         presentDesc{};
    SW_REQUIRE_TRUE( psoManager.getCache().tryGetDesc( presentPSO, presentDesc ) );
    const string shaderPath = presentDesc._vertexShaderPath;

    // 리로드: 그 셰이더의 PSO 를 빼고 다시 만드는데 생성이 진다 — 예전에는 출력 PSO 가 없어 여기서 멈췄다.
    device._listDestroyedPipelineState.clear();
    device._bFailPipelineState = SW_TRUE;
    psoManager.onShaderRecompiled( shaderPath );
    psoManager.createPassPSOs();
    SW_EXPECT_EQUAL( presentPSO, psoManager.findOutputPSO( "Present", targetFormat ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    // 되돌린 패스를 구독에 알린다(리로드 알림이 싣는다) — 그 셰이더를 쓰는 패스마다 하나다.
    SW_EXPECT_TRUE( ContainerUtil::containsIf( notifications._listLabel, []( const string& label )
    { return label == "Present"; } ) );
    const size_t notificationCount = notifications._listLabel.size();

    // 고친 뒤의 리로드: 새 PSO 가 서고 옛 PSO 를 놓는다. 되돌린 것이 없어 알림도 없다.
    device._bFailPipelineState = SW_FALSE;
    psoManager.onShaderRecompiled( shaderPath );
    psoManager.createPassPSOs();
    SW_EXPECT_EQUAL( notificationCount, notifications._listLabel.size() );
    const RHIPipelineStateHandle rebuiltPSO = psoManager.findOutputPSO( "Present", targetFormat );
    SW_EXPECT_TRUE( rebuiltPSO != presentPSO );
    SW_EXPECT_TRUE( VectorUtil::contains( device._listDestroyedPipelineState, presentPSO ) );
    psoManager.release();
}

/**
 * @brief [FramePSOManagerTest] 파이프라인이 선언하지 않은 뷰 패스 종류(그림자 · G버퍼 · 깊이 프리패스)는 PSO 를 만들지 않고, 엔진 슬롯(그림자 캐시 복원)은 만든다
 * @details 예전에는 고정 포맷이 있는 종류를 모두 만들어, 포워드 파이프라인이 G버퍼 PSO 와 읽힌 머티리얼마다의 G버퍼 변형을 그리지 않으면서 들고 있었다(`MaterialPSOVariantManager::forEachSceneMeshPassPSO` 가 엔진 PSO 를 모두 돈다).
 *          변이: `createPassPSOs` 가 `RenderPassTypeInfo::hasEngineGraphicsSlot` 을 묻지 않으면 G버퍼 · 깊이 프리패스 단언이 진다.
 */
SW_TEST_CASE( FramePSOManagerTest, UndeclaredViewTypesHaveNoEnginePSO )
{
    test::FakeRHIDevice device;
    RHICapabilities     startup  = device.getCapabilities();
    startup._bGeometryStage      = SW_TRUE;
    startup._bTessellationStages = SW_TRUE;
    device.bindResourceFront( RHIBackend::Vulkan, startup );
    IRHIDevice*                          pDevice = &device;
    RenderPipelineAsset                  pipeline; // 패스가 없는 파이프라인 — 어느 뷰 패스 종류도 선언하지 않았다
    GPUScene                             gpuScene;
    RenderFrameSettings                  settings{};
    FramePSOManager                      psoManager{ pDevice, pipeline, gpuScene, settings };
    const test::ScopedFakeShaderBytecode shaders;
    psoManager.createPassPSOs();
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "Shadow" ) == nullptr );
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "ShadowCacheRestore" ) != nullptr );
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "GBuffer" ) == nullptr );
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "DepthPrepass" ) == nullptr );
    psoManager.release();
}

/**
 * @brief [FramePSOManagerTest] 깊이 프리패스 뒤의 불투명 슬롯은 대신 그리는 `ForwardOpaque` 패스의 퍼뮤테이션 · 렌더 상태 · 타깃으로 짓고, 깊이는 쓰지 않고 LessEqual 로 견준다
 * @details 결함이면 프리패스가 돈 프레임에서만 그 패스의 `_listPermutation` · 컬이 빠진 다른 그림이 나온다(슬롯을 표의 값만으로 지었다).
 *          변이: `createPassPSOs` 가 슬롯에 서술을 넘기지 않으면 define · 컬 단언이, `applyPassRenderState` 가 깊이 쓰기를 끄지 않으면 쓰기 단언이,
 *          패스의 비교(Less — 프리패스와 같은 깊이가 탈락한다)를 그대로 두면 비교 단언이 진다.
 */
SW_TEST_CASE( FramePSOManagerTest, DepthPrimedSlotInheritsTheReplacedPass )
{
    test::FakeRHIDevice device;
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() );
    IRHIDevice*         pDevice = &device;
    RenderPipelineAsset pipeline;
    SW_REQUIRE_TRUE( test::RenderPipelineTestUtil::load(
        pipeline, test::RenderPipelineTestUtil::makeXML( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"None\" _depthCompare=\"Less\"", "", "",
                                                         "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>",
                                                         "<item>SW_TEST_PRIMED_SLOT=1</item>" ) ) );
    GPUScene                             gpuScene;
    RenderFrameSettings                  settings{};
    FramePSOManager                      psoManager{ pDevice, pipeline, gpuScene, settings };
    const test::ScopedFakeShaderBytecode shaders;
    psoManager.createPassPSOs();

    RHIPipelineStateDesc desc{};
    SW_REQUIRE_TRUE( psoManager.getCache().tryGetDesc( psoManager.getEnginePSO( "ForwardOpaqueNoDepthWrite" ), desc ) );
    SW_EXPECT_TRUE( VectorUtil::contains( desc._listShaderDefine, string( "SW_TEST_PRIMED_SLOT=1" ) ) );
    SW_EXPECT_TRUE( desc._renderState._cullMode == CullMode::None );
    SW_EXPECT_TRUE( desc._renderState._bEnableDepthTest != SW_FALSE );
    SW_EXPECT_TRUE( desc._renderState._bEnableDepthWrite == SW_FALSE );
    SW_EXPECT_TRUE( desc._renderState._depthCompare == CompareOp::LessEqual );
    SW_REQUIRE_EQUAL( 1u, desc._renderTargetCount );
    SW_EXPECT_TRUE( desc._arrRTVFormat[0] == RHIFormat::R16G16B16A16_FLOAT );
    // 슬롯의 머티리얼 변형도 이 서술의 거르기를 쓴다. 대신 그리는 것이 없는 엔진 슬롯은 서술이 없다.
    SW_EXPECT_TRUE( pipeline.findReplacedPass( RenderPassTypeInfo::find( "ForwardOpaqueNoDepthWrite" ) ) == pipeline.findUniquePass( "ForwardOpaque" ) );
    SW_EXPECT_TRUE( pipeline.findReplacedPass( RenderPassTypeInfo::find( "GPUCull" ) ) == nullptr );
    psoManager.release();
}

/**
 * @brief [FramePSOManagerTest] 미리 짓는 패스 PSO 묶음은 앞단이 설 때까지 옛 PSO 를 그대로 두고, 갈아 끼울 때와 백버퍼 포맷 · HDR 모니터가 바뀔 때 셰이더를 하나도 로드하지 않는다
 * @details 변이: `beginPassPSOs` 가 앞단을 이 스레드에서 끝내면(예전의 렌더 패킷) 래치가 닫힌 동안의 `Preparing` 단언이 진다. 묶음의 PSO 를 앞단 없이 서술로 만들면 갈아 끼운 뒤의 로드 수가,
 *          출력 PSO 의 앞단을 들고 있지 않거나 HDR 패스의 앞단을 모니터가 HDR 을 받을 때만 지으면 마지막 두 묶음이 진다.
 */
SW_TEST_CASE( FramePSOManagerTest, PreparedBatchReplacesPassPSOsWithoutLoadingShaders )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 작업 풀이 없어 앞단을 그 자리에서 짓는다
    const test::ScopedDeterministicRunPolicy policy{ false };
    ShaderCacheSubsystem&                    shaderCache = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>();
    test::FakeRHIDevice                      device;
    bindPassPSODevice( device );
    IRHIDevice*                           pDevice   = &device;
    const shared_ptr<RenderPipelineAsset> pPipeline = make_shared<RenderPipelineAsset>();
    SW_REQUIRE_TRUE( test::RenderPipelineTestUtil::loadMeshState( *pPipeline, test::RenderPipelineTestUtil::kOpaqueState ) );
    GPUScene                             gpuScene;
    RenderFrameSettings                  settings{};
    FramePSOManager                      psoManager{ pDevice, *pPipeline, gpuScene, settings };
    LatchShaderProvider::Latch            latch;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<LatchShaderProvider>( latch ) };
    psoManager.createPassPSOs();
    const RHIFormat              targetFormat = device.getUITargetFormat();
    const RHIPipelineStateHandle presentPSO   = psoManager.findOutputPSO( "Present", targetFormat );

    // 래치를 닫고 모두 다시 짓게 한다 — 앞단이 서지 않은 동안 저장소는 그대로다.
    device._listDestroyedPipelineState.clear();
    shaderCache.clearCache();
    latch._bOpen.store( false );
    FramePSOManager::PassPSORequest request{};
    request._pPipeline                                           = pPipeline;
    request._bRebuildAll                                         = true;
    const shared_ptr<FramePSOManager::PassPSOBatch> pBatch       = psoManager.beginPassPSOs( std::move( request ) );
    const FramePSOManager::PassPSOBatchState        stateInFront = psoManager.getPassPSOBatchState( *pBatch );
    const RHIPipelineStateHandle                    psoInFront   = psoManager.findOutputPSO( "Present", targetFormat );
    latch._bOpen.store( true );
    psoManager.waitPassPSOs( *pBatch ); // 단언이 끊기 전에 워커가 장치를 놓게 한다
    SW_EXPECT_TRUE( stateInFront == FramePSOManager::PassPSOBatchState::Preparing );
    SW_EXPECT_EQUAL( presentPSO, psoInFront );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    SW_REQUIRE_TRUE( psoManager.getPassPSOBatchState( *pBatch ) == FramePSOManager::PassPSOBatchState::Ready );

    // 갈아 끼우기 — 메모리 캐시를 비워 두어 셰이더를 한 번이라도 물으면 로드로 센다.
    shaderCache.clearCache();
    const uint32 loadCount = latch._loadCount.load();
    psoManager.releasePSOs();
    psoManager.createPassPSOs( *pBatch );
    const RHIPipelineStateHandle rebuiltPSO = psoManager.findOutputPSO( "Present", targetFormat );
    SW_EXPECT_TRUE( rebuiltPSO != presentPSO );
    SW_EXPECT_TRUE( VectorUtil::contains( device._listDestroyedPipelineState, presentPSO ) );
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "ForwardOpaque" ) != nullptr );
    SW_EXPECT_EQUAL( loadCount, latch._loadCount.load() );

    // 표면이 BGRA8 로 바뀐 프레임 — 있던 포맷의 PSO 는 그대로 두고 빠진 것만 만든다.
    device._sdrBackBufferFormatForTest = RHIFormat::B8G8R8A8_UNORM;
    psoManager.createOutputPSOs();
    SW_EXPECT_TRUE( psoManager.findOutputPSO( "Present", RHIFormat::B8G8R8A8_UNORM ) != nullptr );
    SW_EXPECT_EQUAL( rebuiltPSO, psoManager.findOutputPSO( "Present", targetFormat ) );
    SW_EXPECT_EQUAL( loadCount, latch._loadCount.load() );

    // HDR 모니터로 옮긴 프레임.
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "DisplayEncodeHDR10" ) == nullptr );
    device._displayOutputSupport = static_cast<uint8>( device._displayOutputSupport | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) );
    psoManager.createOutputPSOs();
    SW_EXPECT_TRUE( psoManager.getEnginePSO( "DisplayEncodeHDR10" ) != nullptr );
    SW_EXPECT_EQUAL( loadCount, latch._loadCount.load() );
    psoManager.release();
}

/**
 * @brief [FramePSOManagerTest] 저장소를 빌려 쓰는 관리자(미리보기)는 PSO 를 만들지 않고 소유자가 만든 패스 PSO 를 찾는다
 * @details 미리보기 렌더러는 렌더 패킷 안에서 선다 — 여기서 지으면 셰이더 컴파일을 기다린다. 변이: `createPassPSOs` 가 빌린 저장소에도 지으면 셰이더 로드 수가, 패스 주인을 정하지 않으면 패스 PSO 단언이 진다.
 */
SW_TEST_CASE( FramePSOManagerTest, BorrowingManagerFindsTheOwnersPassPSOs )
{
    test::FakeRHIDevice device;
    bindPassPSODevice( device );
    IRHIDevice*         pDevice = &device;
    RenderPipelineAsset pipeline;
    SW_REQUIRE_TRUE( test::RenderPipelineTestUtil::loadMeshState( pipeline, test::RenderPipelineTestUtil::kOpaqueState ) );
    GPUScene                             gpuScene;
    RenderFrameSettings                  settings{};
    FramePSOManager                      owner{ pDevice, pipeline, gpuScene, settings };
    FramePSOManager                      preview{ pDevice, pipeline, gpuScene, settings };
    LatchShaderProvider::Latch            latch;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<LatchShaderProvider>( latch ) };
    owner.createPassPSOs();
    preview.shareCache( owner );

    engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().clearCache();
    const uint32 loadCount       = latch._loadCount.load();
    const uint64 nextPSO         = device._nextPipelineState;
    device._displayOutputSupport = static_cast<uint8>( device._displayOutputSupport | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) ); // 저장소에 빠진 것이 있어도 만들지 않는다
    preview.createPassPSOs();
    preview.createOutputPSOs();
    SW_EXPECT_EQUAL( loadCount, latch._loadCount.load() );
    SW_EXPECT_EQUAL( nextPSO, device._nextPipelineState );

    const RenderGraphPassDesc* const pPass = pipeline.findUniquePass( "ForwardOpaque" );
    SW_REQUIRE_TRUE( pPass != nullptr );
    SW_EXPECT_TRUE( preview.getPassPSO( *pPass ) != nullptr );
    SW_EXPECT_EQUAL( owner.getPassPSO( *pPass ), preview.getPassPSO( *pPass ) );
    owner.release();
}

/**
 * @brief [FrameRendererPassPSOChangeTest] 파이프라인 바꾸기는 새 패스 PSO 의 앞단이 설 때까지 지금 파이프라인을 두고, 뒤에 청한 셰이더 리로드는 그 바꾸기를 끝낸 뒤에 간다
 * @details 변이: `requestPipeline` 이 준비를 기다리지 않고 부르거나 앞단을 이 스레드에서 지으면 래치가 닫힌 동안의 단언이, 줄을 하나로 세우지 않으면 차례 단언이 진다.
 */
SW_TEST_CASE( FrameRendererPassPSOChangeTest, KeepsTheCurrentPipelineUntilTheNewPSOsAreReady )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() );
    const test::ScopedDeterministicRunPolicy policy{ false };
    test::FakeRHIDevice                      device;
    bindPassPSODevice( device );
    RenderPipelineRequest first{};
    RenderPipelineRequest second{};
    first._path  = "test/firstpipeline.xml";
    second._path = "test/secondpipeline.xml";
    for ( RenderPipelineRequest* const pRequest : { &first, &second } )
    {
        const shared_ptr<RenderPipelineAsset> pPipeline = make_shared<RenderPipelineAsset>();
        SW_REQUIRE_TRUE( test::RenderPipelineTestUtil::loadMeshState( *pPipeline, test::RenderPipelineTestUtil::kOpaqueState ) );
        pRequest->_asset = pPipeline;
    }
    LatchShaderProvider::Latch            latch;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<LatchShaderProvider>( latch ) }; // 렌더러보다 먼저 선다 — 렌더러가 먼저 내려가며 PSO 를 놓는다
    vector<string>                       listApplied;
    FrameRenderer                        renderer;
    SW_REQUIRE_TRUE( renderer.initialize( &device, nullptr, RenderFrameSettings{}, first, OcclusionCullingSettings{} ) );

    engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().clearCache();
    latch._bOpen.store( false );
    renderer.requestPipeline( second, SW_DELEGATE_LAMBDA( FrameRenderer::PassPSOReadyDelegate, [&renderer, &second, &listApplied]()
    {
        SW_EXPECT_TRUE( renderer.selectPipeline( second ) );
        listApplied.push_back( "pipeline" );
    } ) );
    renderer.requestShaderReload( vector<string>{ "engine/shaders/surface/toon.hlsl" }, SW_DELEGATE_LAMBDA( FrameRenderer::PassPSOReadyDelegate, [&listApplied]()
    { listApplied.push_back( "reload" ); } ) );
    renderer.updatePassPSOChanges();
    const size_t appliedInFront = listApplied.size();
    const string pathInFront    = renderer.getPipeline()._path;
    latch._bOpen.store( true );
    renderer.finishPassPSOChanges();

    SW_EXPECT_EQUAL( size_t{ 0 }, appliedInFront );
    SW_EXPECT_EQUAL( first._path, pathInFront );
    SW_EXPECT_EQUAL( second._path, renderer.getPipeline()._path );
    SW_EXPECT_TRUE( listApplied == ( vector<string>{ "pipeline", "reload" } ) );
}

SW_TEST_FILE_END()
