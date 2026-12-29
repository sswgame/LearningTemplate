/**
 * @file TestRHIPipelineFront.cpp
 * @brief PSO 앞단(`IRHIDevice::createPipelineState` · `RHIShaderRequest::populateGraphicsStages`)이 컴파일 전에 끊어야 할 것을 끊는가: 묶지 않은 앞단, 기동 능력에 없는 선택 스테이지 —
 *        그리고 정점 속성 마스크를 리플렉션(바이트코드가 아니라)에서 읽는가입니다(nogpu. 깊이 셰이더 변형 케이스만 DXC 로 컴파일한다).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"

#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequestTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"

SW_TEST_FILE_BEGIN( TestRHIPipelineFront )

using namespace sw;

/**
 * @brief [RHIPipelineFrontTest] 장치가 앞단을 묶기 전의 PSO 생성은 오류이고 핸들 0 이다(셰이더 캐시를 부르기 전에 끊는다)
 * @details 변이: 묶임 검사를 빼면 셰이더 형식이 값 초기화(0)인 채로 컴파일을 부른다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, UnboundFrontRejectsBeforeCompiling )
{
    SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
    test::FakeRHIDevice  device;
    RHIPipelineStateDesc desc;
    desc._vertexShaderPath = "engine/shaders/surface/forward_lit.hlsl";
    RHIPipelineState pso;
    SW_EXPECT_FALSE( pso.createGraphics( device, desc ) ); // 컴퓨트 앞단의 같은 거절은 `SplitFrontAndCreateBuildsThePipeline` 이 본다
}

/**
 * @brief [RHIPipelineFrontTest] 앞단(컴파일 · 리플렉션)과 생성을 나눠 불러도 PSO 가 선다 — 렌더 스레드가 앞단을 작업자에 나누고 생성만 차례로 하는 길(`PreparedGraphicsPSO`)
 * @details 변이: `compilePipelineStages` 가 서술을 싣지 않으면 첫 단언이, 생성이 받은 스테이지 대신 다시 컴파일하거나 묶임 검사를 앞단에서 빼면 묶기 전 단언이 진다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, SplitFrontAndCreateBuildsThePipeline )
{
    const test::ScopedFakeShaderBytecode shaders;
    test::FakeRHIDevice                 device;
    RHIPipelineStateDesc                desc;
    desc._vertexShaderPath = "engine/shaders/surface/forward_lit.hlsl";
    {
        SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
        RHICompiledGraphicsStages unbound;
        SW_EXPECT_FALSE( device.compilePipelineStages( desc, unbound ) );
        RHICompiledShaderStage unboundCompute;
        SW_EXPECT_FALSE( device.compileComputeStage( "engine/shaders/cull.hlsl", {}, {}, unboundCompute ) );
    }
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() ); // 가짜 공급자는 SPIR-V 만 낸다

    RHICompiledGraphicsStages stages;
    SW_REQUIRE_TRUE( device.compilePipelineStages( desc, stages ) );
    SW_EXPECT_EQUAL( desc.computeHash(), stages._desc.computeHash() );
    RHIPipelineState graphics;
    SW_EXPECT_TRUE( graphics.createGraphics( device, stages ) );

    RHICompiledShaderStage computeStage;
    SW_REQUIRE_TRUE( device.compileComputeStage( "engine/shaders/cull.hlsl", {}, {}, computeStage ) );
    RHIPipelineState compute;
    SW_EXPECT_TRUE( compute.createCompute( device, computeStage, "engine/shaders/cull.hlsl" ) );
}

/**
 * @brief [RHIPipelineFrontTest] 기동 능력에 지오메트리 · 테셀레이션이 없으면 컴파일하기 전에 거절한다(예전에는 WebGPU 와 Vulkan 이 각자 다른 차례로 거절했다)
 * @details 변이: 능력 검사를 빼면 셰이더 캐시를 불러(이 테스트에는 없다) 멈추거나 컴파일 실패 경고가 난다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, OptionalStageOutsideTheCapabilitiesIsRejected )
{
    SW_EXPECT_LOG( "RHI.PipelineOptionalStageUnsupported" );
    RHIPipelineStateDesc desc;
    desc._vertexShaderPath   = "engine/shaders/surface/forward_lit.hlsl";
    desc._geometryEntryPoint = "GSMain";
    RHICapabilities           capabilities{}; // 선택 스테이지 없음(WebGPU 와 같다)
    RHICompiledGraphicsStages stages;
    SW_EXPECT_FALSE( RHIShaderRequest::populateGraphicsStages( desc, RHIBackend::WebGPU, capabilities, stages ) );
}

/**
 * @brief [RHIPipelineFrontTest] 정점 셰이더가 없는 그래픽스 서술은 앞단이 거절한다 — 백엔드 생성은 정점 스테이지가 늘 있다고 본다
 * @details 변이: 검사를 빼면 빈 정점 스테이지가 성공으로 나가 단언이 지고 기대한 로그가 없다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, GraphicsDescWithoutVertexShaderIsRejected )
{
    SW_EXPECT_LOG( "RHI.PipelineNoVertexShader" );
    const RHIPipelineStateDesc desc;
    RHICompiledGraphicsStages  stages;
    SW_EXPECT_FALSE( RHIShaderRequest::populateGraphicsStages( desc, RHIBackend::Vulkan, RHICapabilities{}, stages ) );
}

/**
 * @brief [RHIPipelineFrontTest] 정점 리플렉션은 셰이더 캐시의 공급자에게서 받는다 — 바이트코드를 직접 읽으면 리플렉터가 없는 배포본에서 PSO 가 서지 않는다
 * @details 변이: 앞단이 `ShaderReflectionData::reflect` 로 바이트코드를 읽으면 가짜의 빈 SPIR-V 에는 입력이 없어 마스크가 0 이다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, VertexReflectionComesFromTheShaderCache )
{
    const test::ScopedFakeShaderBytecode shaders;
    RHIPipelineStateDesc                desc;
    desc._vertexShaderPath = "engine/shaders/surface/forward_lit.hlsl";
    RHICompiledGraphicsStages stages;
    SW_REQUIRE_TRUE( RHIShaderRequest::populateGraphicsStages( desc, RHIBackend::Vulkan, RHICapabilities{}, stages ) );
    SW_EXPECT_EQUAL( 1u, stages._consumedAttributeMask );
}

/**
 * @brief [RHIPipelineFrontTest] 셰이더 데우기(`appendGraphicsStages`)는 PSO 생성이 컴파일하는 스테이지를 모두 낸다 — 지오메트리 · 테셀레이션 포함, define 도 같다
 * @details 변이: 데우기가 지오메트리 스테이지를 빼면 목록이 VS · PS · HS · DS 넷이라 첫 단언이 지고, 데운 캐시가 지오메트리 PSO 에 적중하지 않는다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, WarmupListsEveryStageThePipelineCompiles )
{
    RHIPipelineStateDesc desc;
    desc._vertexShaderPath   = "engine/shaders/surface/forward_lit.hlsl";
    desc._pixelShaderPath    = "engine/shaders/surface/forward_lit.hlsl";
    desc._geometryEntryPoint = "GSMain";
    desc._hullEntryPoint     = "HSMain";
    desc._domainEntryPoint   = "DSMain";
    desc._listShaderDefine   = { "SW_FORWARD" };
    vector<ShaderCompileDesc> listShader;
    RHIShaderRequest::appendGraphicsStages( RHIBackend::Vulkan, RHICapabilities{}, desc, listShader );
    SW_REQUIRE_EQUAL( size_t( 5 ), listShader.size() );
    const ShaderStage arrStage[] = { ShaderStage::Vertex, ShaderStage::Pixel, ShaderStage::Geometry, ShaderStage::Hull, ShaderStage::Domain };
    for ( size_t index = 0; index < listShader.size(); ++index )
    {
        SW_EXPECT_TRUE( listShader[index]._stage == arrStage[index] );
        SW_REQUIRE_EQUAL( size_t( 1 ), listShader[index]._listDefine.size() );
        SW_EXPECT_EQUAL( string( "SW_FORWARD" ), listShader[index]._listDefine[0]._name );
    }
}

/**
 * @brief [RHIPipelineFrontTest] 셰이더 메시지 define 은 정점 ~ 지오메트리 단계가 버퍼에 쓰지 못하는 장치(WebGPU)에서 픽셀 단계에만 남고, 쓸 수 있는 장치에서는 모든 단계에 남는다
 * @details 변이: 단계별로 빼는 줄이 없으면 WebGPU 의 정점 단언이, 능력을 보지 않고 늘 빼면 DX12 의 단언이, WebGPU 의 픽셀 쓰기 능력을 끄면 첫 단언이 진다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, MessageDefineStaysOnlyWhereTheDeviceCanWrite )
{
    const RHICapabilities webGPU = RHIAvailability::getStaticCapabilities( RHIBackend::WebGPU );
    SW_EXPECT_TRUE( webGPU._bGraphicsShaderWrites != SW_FALSE );
    RHIPipelineStateDesc desc;
    desc._vertexShaderPath   = "engine/shaders/surface/forward_lit.hlsl";
    desc._pixelShaderPath    = "engine/shaders/surface/forward_lit.hlsl";
    desc._geometryEntryPoint = "GSMain";
    desc._hullEntryPoint     = "HSMain";
    desc._domainEntryPoint   = "DSMain";
    desc._listShaderDefine   = { kGPUMessagesDefine, "SW_FORWARD" };
    vector<ShaderCompileDesc> listShader;
    RHIShaderRequest::appendGraphicsStages( RHIBackend::WebGPU, webGPU, desc, listShader );
    const size_t webGPUCount = listShader.size();
    RHIShaderRequest::appendGraphicsStages( RHIBackend::DirectX12, RHIAvailability::getStaticCapabilities( RHIBackend::DirectX12 ), desc, listShader );
    SW_REQUIRE_EQUAL( size_t( 5 ), webGPUCount );
    SW_REQUIRE_EQUAL( size_t( 10 ), listShader.size() );
    for ( size_t index = 0; index < listShader.size(); ++index )
    {
        const ShaderCompileDesc& shader    = listShader[index];
        const bool               bExpected = index >= webGPUCount || shader._stage == ShaderStage::Pixel;
        SW_EXPECT_EQUAL( bExpected, VectorUtil::findBy<&ShaderMacroDefine::_name>( shader._listDefine, string_view( kGPUMessagesDefine ) ) != nullptr );
        SW_EXPECT_TRUE( VectorUtil::findBy<&ShaderMacroDefine::_name>( shader._listDefine, string_view( "SW_FORWARD" ) ) != nullptr );
        SW_EXPECT_TRUE( VectorUtil::findBy<&ShaderMacroDefine::_name>( shader._listDefine, string_view( kGPUMessagesBehindTargetsDefine ) ) == nullptr );
    }
}

/**
 * @brief [RHIPipelineFrontTest] D3D11 의 메시지 링은 기능 수준 11_1 이상이면 모든 그래픽스 단계에서 렌더 타깃 뒤의 레지스터로 가고, 11_0 이나 메시지 없는 변형이면 그대로다
 * @details 변이: 옮기는 줄이 없으면 첫 표 줄이, 능력을 보지 않으면 11_0 줄이, 메시지 define 을 보지 않으면 마지막 줄이 진다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, D3D11MessageRingMovesBehindRenderTargets )
{
    struct Row
    {
        uint8       _bFeatureLevel11_1;
        const utf8* _pDefine;
        bool        _bMoved;
    };
    const Row arrRow[] = {
        { SW_TRUE, kGPUMessagesDefine,  true},
        {SW_FALSE, kGPUMessagesDefine, false},
        { SW_TRUE,       "SW_FORWARD", false},
    };
    RHIPipelineStateDesc desc;
    desc._vertexShaderPath   = "engine/shaders/surface/forward_lit.hlsl";
    desc._pixelShaderPath    = "engine/shaders/surface/forward_lit.hlsl";
    desc._geometryEntryPoint = "GSMain";
    for ( const Row& row : arrRow )
    {
        RHICapabilities capabilities              = RHIAvailability::getStaticCapabilities( RHIBackend::DirectX11 );
        capabilities._bVertexPipelineShaderWrites = row._bFeatureLevel11_1;
        desc._listShaderDefine                    = { row._pDefine };
        vector<ShaderCompileDesc> listShader;
        RHIShaderRequest::appendGraphicsStages( RHIBackend::DirectX11, capabilities, desc, listShader );
        SW_REQUIRE_EQUAL( size_t( 3 ), listShader.size() );
        for ( const ShaderCompileDesc& shader : listShader )
        {
            SW_EXPECT_EQUAL( row._bMoved, VectorUtil::findBy<&ShaderMacroDefine::_name>( shader._listDefine, string_view( kGPUMessagesBehindTargetsDefine ) ) != nullptr );
        }
    }
}

/**
 * @brief [RHIPipelineFrontTest] 정점 속성 마스크는 리플렉션의 시맨틱으로 정한다 — 깊이 · 그림자 셰이더(위치 + 인스턴스 슬롯)는 속성 스트림을 묶지 않고, 노멀을 읽으면 묶는다
 * @details 변이: 시맨틱 대조를 빼거나 리플렉션 대신 늘 전체 표를 내면, 또는 위치만 읽는 셰이더에 속성 슬롯을 켜면 슬롯 단언이 진다.
 */
SW_TEST_CASE( RHIPipelineFrontTest, ConsumedMaskComesFromTheReflection )
{
    ShaderReflectionData empty;
    SW_EXPECT_EQUAL( 0u, RHIShaderRequestTestAccess::computeConsumedVertexAttributeMask( empty ) );

    ShaderReflectionData reflection;
    const auto           addInput = [&reflection]( const utf8* pSemantic )
    {
        ShaderReflectionData::VertexInputInfo input{};
        input._semantic = pSemantic;
        reflection._listVertexInput.push_back( input );
    };
    addInput( "POSITION" );
    SW_EXPECT_EQUAL( 1u, RHIShaderRequestTestAccess::computeConsumedVertexAttributeMask( reflection ) );

    const uint32 positionOnlySlots = ( 1u << constant::render::kMeshPositionSlot ) | ( 1u << constant::render::kInstanceSlotStreamSlot );
    addInput( "SW_INSTANCESLOT" );
    SW_EXPECT_EQUAL( positionOnlySlots, RHIShaderRequestTestAccess::toVertexSlotMask( RHIShaderRequestTestAccess::computeConsumedVertexAttributeMask( reflection ) ) );

    addInput( "NORMAL" );
    SW_EXPECT_EQUAL( positionOnlySlots | ( 1u << constant::render::kMeshAttributeSlot ),
                     RHIShaderRequestTestAccess::toVertexSlotMask( RHIShaderRequestTestAccess::computeConsumedVertexAttributeMask( reflection ) ) );
}

#if defined( SW_PLATFORM_WINDOWS ) // DXIL 리플렉션은 Windows 에만 있다. DX 는 선언한 정점 입력이 모두 남아 셰이더의 입력 구조를 그대로 본다
namespace
{
    /** @brief 셰이더 변형을 직접 컴파일해 리플렉션을 보는 증표입니다. */
    struct DepthShaderTestKey : private PassKeyAccess<ShaderCompileKey>
    {
        using PassKeyAccess<ShaderCompileKey>::makeKey;
    };
} // namespace

/**
 * @brief [RHIPipelineFrontTest] 깊이 · 그림자 셰이더 변형이 속성 스트림을 읽는지는 읽을 훅이 있는지로 갈린다 — 머티리얼 없는 셰이더는 위치 스트림만 읽는다
 * @details 변이: material_shader.hlsli 가 SW_MATERIAL_POSITION_ONLY 를 정의하지 않으면 앞의 두 줄이, 정점 변형 · 컷오프 머티리얼 셰이더까지 위치만 받게 하면 잎 줄이 진다.
 */
// 셰이더 DDC 가 빈 첫 실행은 변형마다 DXC 로 컴파일한다 — ASan · 바쁜 기계에서 기본 30 초에 가깝다.
SW_TEST_CASE( RHIPipelineFrontTest, DepthShaderVariantsReadOnlyThePositionStream, ._timeout = Duration::fromSeconds( 120 ) )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 DXC 를 싣지 않는다(sw_deploy_runtime_dependencies 는 App 만 부른다)" );
    struct Variant
    {
        const utf8*         _pShader;
        vector<const utf8*> _listDefine;
        bool                _bReadsAttributes;
    };
    const Variant arrVariant[] = {
        { "engine/shaders/lighting/shadow_depth.hlsl", { "SW_PASS_SHADOW" }, false },
        { "engine/shaders/lighting/shadow_depth.hlsl", { "SW_PASS_DEPTH_PREPASS" }, false },
        { "engine/shaders/surface/foliage.hlsl", { "SW_PASS_SHADOW", "MATERIAL_VERTEX_DEFORM", "MATERIAL_ALPHA_CUTOFF" }, true }, // foliage.material — 흔들림 훅과 컷오프가 색 · UV 를 읽는다
    };
    const uint32 positionOnlySlots = ( 1u << constant::render::kMeshPositionSlot ) | ( 1u << constant::render::kInstanceSlotStreamSlot );
    for ( const Variant& variant : arrVariant )
    {
        ShaderCompileDesc desc{};
        desc._source       = ShaderSourceID{ variant._pShader };
        desc._entryPoint   = "VSMain";
        desc._stage        = ShaderStage::Vertex;
        desc._targetFormat = RHIBackend::DirectX12;
        desc._enginePolicy = ShaderEnginePolicy::capture();
        for ( const utf8* pDefine : variant._listDefine )
        {
            desc._listDefine.push_back( ShaderMacroDefine::parse( pDefine ) );
        }
        const ShaderCompileResult result = ShaderCompiler::compileHLSL( DepthShaderTestKey::makeKey(), desc );
        SW_REQUIRE_TRUE_MSG( result._bSuccess, result._errorMessage.c_str() );
        const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( result._bytecode, desc._targetFormat );
        SW_REQUIRE_TRUE( reflected.has_value() );
        const uint32 slotMask = RHIShaderRequestTestAccess::toVertexSlotMask( RHIShaderRequestTestAccess::computeConsumedVertexAttributeMask( *reflected ) );
        SW_EXPECT_EQUAL( variant._bReadsAttributes ? positionOnlySlots | ( 1u << constant::render::kMeshAttributeSlot ) : positionOnlySlots, slotMask );
    }
}
#endif

SW_TEST_FILE_END()
