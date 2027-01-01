#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderBackendRunResult.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestShaderEnginePolicy )

// 셰이더가 읽는 렌더 정책 값 — 설정 파일(EngineConfig `_render`)이 정본이고, 엔진이 모든 컴파일에 넣는 define 한 경로로만 셰이더에 간다.

using namespace sw;

namespace
{
    struct ShaderEngineDefinesTestUtil : private PassKeyAccess<ShaderCompileKey>
    {
        using PassKeyAccess<ShaderCompileKey>::makeKey; // 컴파일 자체를 보는 테스트다
        /** @brief @p listDefine 에서 이름이 @p pName 인 define 의 수를 세고, 하나라도 있으면 마지막 값을 @p outValue 에 둡니다. */
        static uint32 countDefine( const vector<ShaderMacroDefine>& listDefine, const utf8* pName, string& outValue )
        {
            uint32 foundCount = 0;
            for ( const ShaderMacroDefine& define : listDefine )
            {
                if ( define._name != pName )
                    continue;
                ++foundCount;
                outValue = define._value;
            }
            return foundCount;
        }
        /** @brief 텍스처 칸이 @p pTextureCount 개인 머티리얼의 포워드 픽셀 셰이더를 @p format 으로 컴파일합니다. */
        static ShaderCompileResult compileForwardPixel( RHIBackend format, const utf8* pTextureCount )
        {
            ShaderCompileDesc desc{};
            desc._source       = ShaderSourceID{ "engine/shaders/surface/forward_lit.hlsl" };
            desc._entryPoint   = "PSMain";
            desc._stage        = ShaderStage::Pixel;
            desc._targetFormat = format;
            desc._enginePolicy = ShaderEnginePolicy::capture();
            desc._listDefine.push_back( ShaderMacroDefine::parse( "MATERIAL_SURFACE_MODEL_LIT=1" ) );
            desc._listDefine.push_back( ShaderMacroDefine::parse( pTextureCount ) );
            return ShaderCompiler::compileHLSL( makeKey(), desc );
        }
        /** @brief 이름이 @p prefix 로 시작하는 텍스처의 수입니다(짝 샘플러는 뺀다). */
        static uint32 countTexture( const ShaderReflectionData& reflection, string_view prefix )
        {
            uint32 count = 0;
            for ( const ShaderReflectionData::ReflectedBinding& resource : reflection._listResource )
            {
                const string_view name = resource._name;
                if ( StringUtil::startsWith( name, prefix ) && StringUtil::endsWith( name, "Sampler" ) == false )
                    ++count;
            }
            return count;
        }
    };

    /** @brief 받은 요청의 코드젠을 적어 두는 공급자입니다. */
    class CodegenSeenProvider final : public IShaderBytecodeProvider
    {
    public:
        mutable uint8 _bLoadedDebugCodegen{ SW_FALSE };

        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& desc ) const override
        {
            _bLoadedDebugCodegen = desc._bDebugCodegen;
            ShaderCompileResult result;
            result._bytecode = { 1 };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& ) const override { return nullptr; }
    };
} // namespace

/** @brief [ShaderEngineDefinesTest] 엔진 define 에 렌더 정책 값(TAA · 자동 노출)이 설정에서 뜬 사본 그대로 한 번씩 든다(셰이더는 기본값 없이 이 define 을 요구한다) */
SW_TEST_CASE( ShaderEngineDefinesTest, RenderPolicyDefinesComeFromEngineConfig )
{
    vector<ShaderMacroDefine> listDefine;
    ShaderCompiler::appendEngineDefines( listDefine, ShaderEnginePolicy::capture() );
    const RenderSettings& render = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
    struct Expected
    {
        const utf8* _pName;
        float32     _value;
    };
    const Expected arrExpected[] = {
        {             "SW_TAA_HISTORY_WEIGHT",            render._taaHistoryWeight},
        {         "SW_TAA_MIN_HISTORY_WEIGHT",         render._taaMinHistoryWeight},
        {        "SW_TAA_VARIANCE_CLIP_GAMMA",        render._taaVarianceClipGamma},
        {     "SW_TAA_VELOCITY_REJECT_PIXELS",     render._taaVelocityRejectPixels},
        {"SW_TAA_TRANSLUCENT_VELOCITY_OPACITY", render._taaTranslucentVelocityOpacity},
        {      "SW_AUTO_EXPOSURE_LOW_PERCENT",      render._autoExposureLowPercent},
        {     "SW_AUTO_EXPOSURE_HIGH_PERCENT",     render._autoExposureHighPercent},
        {"SW_AUTO_EXPOSURE_HISTOGRAM_LOG_MIN", render._autoExposureHistogramLogMin},
        {"SW_AUTO_EXPOSURE_HISTOGRAM_LOG_MAX", render._autoExposureHistogramLogMax},
    };
    for ( const Expected& expected : arrExpected )
    {
        string value;
        SW_EXPECT_EQUAL( 1u, ShaderEngineDefinesTestUtil::countDefine( listDefine, expected._pName, value ) );
        SW_EXPECT_EQUAL( to_string( expected._value ), value );
    }
}

/** @brief [ShaderEngineDefinesTest] 프로브 GI 빛샘 막기 계수(lighting.hlsli 가 기본값 없이 요구한다)가 설정에서 뜬 사본 그대로 하나씩 든다 */
SW_TEST_CASE( ShaderEngineDefinesTest, ProbeVisibilityComesFromEngineConfig )
{
    const ProbeVisibilitySettings& config = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._probeVisibility;
    vector<ShaderMacroDefine>      listDefine;
    ShaderCompiler::appendEngineDefines( listDefine, ShaderEnginePolicy::capture() );
    const struct
    {
        const utf8* _pName;
        float32     _value;
    } arrExpected[] = {
        {       "SW_PROBE_NORMAL_BIAS",        config._normalBias},
        {         "SW_PROBE_VIEW_BIAS",          config._viewBias},
        {    "SW_PROBE_BACKFACE_FLOOR",     config._backfaceFloor},
        {"SW_PROBE_CHEBYSHEV_EXPONENT", config._chebyshevExponent},
    };
    for ( const auto& expected : arrExpected )
    {
        uint32 foundCount = 0;
        for ( const ShaderMacroDefine& define : listDefine )
        {
            if ( define._name != expected._pName )
                continue;
            ++foundCount;
            SW_EXPECT_EQUAL( to_string( expected._value ), define._value );
        }
        SW_EXPECT_EQUAL( 1u, foundCount );
    }
}

/** @brief [ShaderEngineDefinesTest] 빛 종류의 처리 마스크(light_data.h 가 기본값 없이 요구한다)가 C++ 처리 표(LightTypeTable) 그대로 처리마다 하나씩 든다 */
SW_TEST_CASE( ShaderEngineDefinesTest, LightTypeMasksComeFromTheTypeTable )
{
    vector<ShaderMacroDefine> listDefine;
    ShaderCompiler::appendEngineDefines( listDefine, ShaderEnginePolicy::capture() );
    for ( const LightFeatureFlags ability : EnumRange<LightFeatureFlags>{} )
    {
        string value;
        SW_EXPECT_EQUAL( 1u, ShaderEngineDefinesTestUtil::countDefine( listDefine, EnumNameCache::getEnumText( ability ), value ) );
        StringBuilder<constant::buffer::kMax32> expected;
        expected.appendFormat( "%#u", LightTypeTable::computeTypeMask( ability ) );
        SW_EXPECT_EQUAL( expected.toString(), value );
    }
}

/**
 * @brief [ShaderEngineDefinesTest] bindless 번호 칸의 셰이더 필드 이름마다 바인더의 대조(BindlessIndexField::tryParse)가 그 필드를 낸 목록 줄(출처 · 열거자 서수)을 돌려준다
 * @details 대상은 목록 줄이 정하고 필드 이름은 binding.hlsli 가 그 줄에서 짓는다. 변이: 대조의 앞말 · 뒷말이 셰이더가 짓는 꼴과 달라지면 찾지 못해 진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, BindlessIndexNamesMatchDeclaration )
{
    using Source = shaderslot::BindlessIndexField::Source;
    const auto expectDeclared = []( string_view fieldName, Source source, uint32 ordinal )
    {
        shaderslot::BindlessIndexField field{};
        SW_REQUIRE_TRUE( shaderslot::BindlessIndexField::tryParse( fieldName, field ) );
        SW_EXPECT_TRUE( field._source == source );
        SW_EXPECT_EQUAL( ordinal, field._ordinal );
    };
    // binding.hlsli 가 역할 목록으로 펴는 필드 이름 그대로다(`g_<역할>Index`)
#define SW_TEST_ENGINE_TEXTURE_FIELD( role, slot, attachment ) expectDeclared( "g_" #role "Index", Source::EngineTexture, slot - SW_SLOT_ENGINE_TEXTURE0 );
    SW_ENGINE_TEXTURE_ROLES( SW_TEST_ENGINE_TEXTURE_FIELD )
#undef SW_TEST_ENGINE_TEXTURE_FIELD
    // binding.hlsli 가 버퍼 목록으로 펴는 필드 이름 그대로다(`g_Sw<이름>Index`)
#define SW_TEST_ENGINE_BUFFER_FIELD( name, slot, elementBytes ) expectDeclared( "g_Sw" #name "Index", Source::EngineStructuredBuffer, static_cast<uint32>( EngineStructuredBuffer::name ) );
    SW_ENGINE_INDEXED_BUFFERS( SW_TEST_ENGINE_BUFFER_FIELD )
#undef SW_TEST_ENGINE_BUFFER_FIELD
}

/**
 * @brief [ShaderEngineDefinesTest] 채움 칸 앞말 매크로가 하나 들고, 그 값에 번호를 붙인 이름(SW_MATERIAL_PADDING 이 짓는 꼴)만 머티리얼이 채움 칸으로 가린다
 * @details 변이: 매크로 값과 대조 앞말이 다르면 첫 단언이, 앞말로 시작하기만 하면 채움 칸으로 보면 번호 아닌 꼬리 단언이 진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, MaterialPaddingMacroMatchesDeclaration )
{
    vector<ShaderMacroDefine> listDefine;
    ShaderCompiler::appendEngineDefines( listDefine, ShaderEnginePolicy::capture() );
    string prefix;
    SW_REQUIRE_EQUAL( 1u, ShaderEngineDefinesTestUtil::countDefine( listDefine, shaderslot::kMaterialPaddingMacro, prefix ) );
    SW_EXPECT_TRUE( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( string( prefix ).append( "0" ) ) );
    SW_EXPECT_TRUE( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( string( prefix ).append( "12" ) ) );
    SW_EXPECT_FALSE( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( prefix ) );                        // 번호가 없다
    SW_EXPECT_FALSE( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( string( prefix ).append( "X" ) ) ); // 번호가 아닌 꼬리
    SW_EXPECT_FALSE( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( string( "x" ).append( prefix ).append( "0" ) ) );
    SW_EXPECT_FALSE( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( "_albedoMap" ) );
}

/**
 * @brief [ShaderEngineDefinesTest] 형식 define 은 그 형식의 단계 한도(CookContract)를 하나씩 싣고, 한도가 없는 형식은 비어 있다
 * @details 컴파일(makeFullDesc)과 컴파일 계획(writeCompilePlan)이 이 함수를 함께 쓴다. 변이: 웹 한도를 빼면 shader-syntax-check 가 웹에서 빠지는 표면 읽기의 갈래(common.hlsli 단계 텍스처 예산)를 못 본다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, TargetDefinesCarryTheStageLimits )
{
    vector<ShaderMacroDefine> listWeb;
    ShaderCompiler::appendTargetDefines( listWeb, RHIBackend::WebGPU );
    const optional<uint32> textureLimit = ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend::WebGPU );
    const optional<uint32> storageLimit = ShaderBindingValidator::findStageStorageBufferLimit( RHIBackend::WebGPU );
    SW_REQUIRE_TRUE( textureLimit.has_value() && storageLimit.has_value() );
    string value;
    SW_EXPECT_EQUAL( 1u, ShaderEngineDefinesTestUtil::countDefine( listWeb, "SW_STAGE_TEXTURE_UNIT_LIMIT", value ) );
    SW_EXPECT_EQUAL( to_string( *textureLimit ), value );
    SW_EXPECT_EQUAL( 1u, ShaderEngineDefinesTestUtil::countDefine( listWeb, "SW_STAGE_STORAGE_BUFFER_LIMIT", value ) );
    SW_EXPECT_EQUAL( to_string( *storageLimit ), value );

    vector<ShaderMacroDefine> listD3D12;
    ShaderCompiler::appendTargetDefines( listD3D12, RHIBackend::DirectX12 );
    SW_EXPECT_TRUE( listD3D12.empty() );
}

/**
 * @brief [ShaderEngineDefinesTest] 웹 표면 셰이더는 머티리얼 칸을 빼고 남는 자리만큼 선택 읽기(데칼 · SSAO · 비 가림 …)를 켜고, 어느 수에서도 단계 한도를 넘지 않는다
 * @details 셰이더의 예산(common.hlsli)은 전처리로만 정해져 그림이 아니면 드러나지 않는다. 변이: 웹에서 선택 읽기를 통째로 빼면 칸 둘 줄이, 우선순위를 뒤집으면 칸 아홉 줄이, 머티리얼 칸을
 *          세지 않으면 한도 단언이 진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, WebSurfaceSpendsTheLeftoverTextures, ._timeout = Duration::fromSeconds( 120 ) )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 DXC 를 싣지 않는다(sw_deploy_runtime_dependencies 는 App 만 부른다)" );
    struct Expected
    {
        const utf8* _pTextureCount;
        uint32      _materialTextureCount;
        uint32      _decalCount;     ///< DBuffer 셋
        uint32      _occlusionCount; ///< SSAO
        uint32      _rainCount;      ///< 비 가림
    };
    const Expected arrExpected[] = {
        { "MATERIAL_TEXTURE_COUNT=2",  2, 3, 1, 1},
        { "MATERIAL_TEXTURE_COUNT=9",  9, 3, 0, 0},
        {"MATERIAL_TEXTURE_COUNT=12", 12, 0, 0, 0},
    };
    const optional<uint32> limit = ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend::WebGPU );
    SW_REQUIRE_TRUE( limit.has_value() );
    for ( const Expected& row : arrExpected )
    {
        const ShaderCompileResult result = ShaderEngineDefinesTestUtil::compileForwardPixel( RHIBackend::WebGPU, row._pTextureCount );
        if ( result._bSuccess == false && StringUtil::contains( result._errorMessage, "is not in Bin/ThirdParty" ) )
            SW_TEST_SKIP( "Tint 가 없는 빌드는 웹 셰이더를 굽지 않는다" );
        SW_REQUIRE_TRUE_MSG( result._bSuccess, result._errorMessage.c_str() );
        const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( result._bytecode, RHIBackend::WebGPU );
        SW_REQUIRE_TRUE( reflected.has_value() );
        const uint32 materialCount = ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwMaterialTexture" );
        SW_EXPECT_EQUAL( row._materialTextureCount, materialCount );
        SW_EXPECT_EQUAL( row._decalCount, ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwEngineTextureDBuffer" ) );
        SW_EXPECT_EQUAL( row._occlusionCount, ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwEngineTextureAmbientOcclusion" ) );
        SW_EXPECT_EQUAL( row._rainCount, ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwEngineTextureRainOcclusion" ) );
        SW_EXPECT_TRUE( materialCount + ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwEngineTexture" ) <= *limit );
    }
}

/**
 * @brief [ShaderEngineDefinesTest] GL 표면 셰이더도 머티리얼이 가진 칸만 읽고, 칸 수를 주지 않은 머티리얼 셰이더는 컴파일을 멈춘다
 * @details 변이: 칸 상한을 열여섯으로 되돌리면 첫 단언이, 웹에서만 칸 수를 요구하면 마지막 단언이 진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, SlotBackendsReadOnlyTheMaterialTextures, ._timeout = Duration::fromSeconds( 120 ) )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 DXC 를 싣지 않는다(sw_deploy_runtime_dependencies 는 App 만 부른다)" );
    const ShaderCompileResult result = ShaderEngineDefinesTestUtil::compileForwardPixel( RHIBackend::OpenGL, "MATERIAL_TEXTURE_COUNT=2" );
    SW_REQUIRE_TRUE_MSG( result._bSuccess, result._errorMessage.c_str() );
    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( result._bytecode, RHIBackend::OpenGL );
    SW_REQUIRE_TRUE( reflected.has_value() );
    SW_EXPECT_EQUAL( 2u, ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwMaterialTexture" ) );
    SW_EXPECT_EQUAL( 1u, ShaderEngineDefinesTestUtil::countTexture( *reflected, "g_SwEngineTextureVirtualShadowPool" ) );

    SW_EXPECT_LOG( "ShaderCompiler.DXCFailed" );
    const ShaderCompileResult missing = ShaderEngineDefinesTestUtil::compileForwardPixel( RHIBackend::OpenGL, "SW_FORWARD=1" );
    SW_EXPECT_FALSE( missing._bSuccess );
    SW_EXPECT_TRUE( StringUtil::contains( missing._errorMessage, "MATERIAL_TEXTURE_COUNT" ) );
}

/**
 * @brief [ShaderEngineDefinesTest] 엔진 설정 사본을 싣지 않은 요청은 컴파일하지 않고 진다 — 컴파일 워커가 설정을 직접 읽어 채우지 않는다
 * @details 설정 다시 읽기는 제자리 덮기이고 그 울타리는 렌더 스레드만 기다린다. 요청을 만드는 쪽(`ShaderCacheSubsystem` · 쿠킹 시작)이 사본을 싣는다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, CompileWithoutEnginePolicyFails )
{
    ShaderCompileDesc desc{};
    desc._entryPoint = "PSMain";
    desc._stage      = ShaderStage::Pixel;
    SW_EXPECT_LOG( "ShaderCompiler.EnginePolicyMissing" );
    const ShaderCompileResult result = ShaderCompiler::compileHLSL( ShaderEngineDefinesTestUtil::makeKey(), desc );
    SW_EXPECT_FALSE( result._bSuccess );
    SW_EXPECT_TRUE( StringUtil::contains( result._errorMessage, "engine policy" ) );
}

/** @brief [ShaderEngineDefinesTest] 묶음 컴파일은 요청마다 결과 칸 하나를 돌려준다 — 컴파일하지 못하는 요청도 실패 결과를 받고, 변환 입구도 요청마다 한 칸이다 */
SW_TEST_CASE( ShaderEngineDefinesTest, BatchReportsEveryRequestOnce )
{
    ShaderCompileDesc desc{};
    desc._entryPoint = "PSMain";
    desc._stage      = ShaderStage::Pixel;
    const vector<ShaderCompileDesc> listDesc( 3, desc );
    SW_EXPECT_LOG( "ShaderCompiler.EnginePolicyMissing" );
    const vector<ShaderCompileResult> listResult = ShaderCompiler::compileBatch( ShaderEngineDefinesTestUtil::makeKey(), listDesc, ShaderRecordScope::Source );
    SW_REQUIRE_EQUAL( listDesc.size(), listResult.size() );
    for ( const ShaderCompileResult& result : listResult )
    {
        SW_EXPECT_FALSE( result._bSuccess );
    }
    const auto requestNumber = []( uint32 requestIndex, const ShaderCompileResult& /*result*/ )
    { return requestIndex + 1; };
    const vector<uint32> listNumber =
        ShaderCompiler::compileBatch( ShaderEngineDefinesTestUtil::makeKey(), listDesc, ShaderRecordScope::Source, SW_DELEGATE_LAMBDA( ShaderCompileTransform<uint32>, requestNumber ) );
    SW_REQUIRE_EQUAL( listDesc.size(), listNumber.size() );
    for ( uint32 index = 0; index < static_cast<uint32>( listNumber.size() ); ++index )
    {
        SW_EXPECT_EQUAL( index + 1, listNumber[index] ); // 값은 그 요청의 칸에 든다
    }
}

/**
 * @brief [ShaderEngineDefinesTest] 실시간 컴파일의 코드젠은 캐시가 기동에서 뜬 깃발이 정하고, 공급자는 그 요청을 받는다 — 표와 리로드 목록에는 받은 요청이 남는다
 * @details 깃발이 꺼졌으면 요청 그대로(쿠킹과 같은 최적화)이고, 켜졌으면 디버그 코드젠이다. 요청이 이미 디버그면 깃발이 꺼도 그대로다.
 *          변이: 캐시가 받은 요청을 공급자에 그대로 넘기면 공급자가 본 코드젠이, 바꾼 요청을 항목에 두면 목록 단언이 진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, LiveCodegenComesFromTheCacheFlag )
{
    ShaderCacheSubsystem                cache;
    unique_ptr<CodegenSeenProvider>     pOwnedProvider = make_unique<CodegenSeenProvider>();
    const CodegenSeenProvider* const    pProvider      = pOwnedProvider.get();
    SW_REQUIRE_TRUE( ShaderCacheSubsystemTestAccess::initializeWithProvider( cache, std::move( pOwnedProvider ) ) );
    ShaderCompileDesc desc{};
    desc._source     = ShaderSourceID{ "engine/shaders/surface/forward_lit.hlsl" };
    desc._entryPoint = "PSMain";
    desc._stage      = ShaderStage::Pixel;
    SW_EXPECT_EQUAL( static_cast<uint8>( SW_FALSE ), cache.makeLiveCompileDesc( desc )._bDebugCodegen );

    ShaderCacheSubsystemTestAccess::setLiveDebugCodegen( cache, true );
    SW_EXPECT_EQUAL( static_cast<uint8>( SW_TRUE ), cache.makeLiveCompileDesc( desc )._bDebugCodegen );
    SW_REQUIRE_TRUE( cache.getOrCompile( desc )->_bSuccess );
    SW_EXPECT_EQUAL( static_cast<uint8>( SW_TRUE ), pProvider->_bLoadedDebugCodegen );
    vector<ShaderCompileDesc> listDesc;
    cache.collectCompiledDescs( listDesc );
    SW_REQUIRE_EQUAL( size_t( 1 ), listDesc.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( SW_FALSE ), listDesc[0]._bDebugCodegen );

    ShaderCacheSubsystemTestAccess::setLiveDebugCodegen( cache, false );
    desc._bDebugCodegen = SW_TRUE;
    SW_EXPECT_EQUAL( static_cast<uint8>( SW_TRUE ), cache.makeLiveCompileDesc( desc )._bDebugCodegen );
}

/**
 * @brief [ShaderEngineDefinesTest] 단계마다 컴파일러가 넣는 매크로가 있고 모두 다르다(머티리얼 샘플이 픽셀 단계에서만 밉 바이어스를 더한다)
 * @details 변이: 두 단계가 같은 매크로를 쓰면 정점 셰이더에도 `SampleBias` 가 들어가 컴파일이 깨진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, StageMacroIsUniquePerStage )
{
    SW_EXPECT_TRUE( StringUtil::equals( string_view( ShaderStageInfo::find( ShaderStage::Pixel )._pStageMacro ), string_view( "SW_SHADER_STAGE_PIXEL" ) ) );
    for ( uint32 first = 0; first < kEnumCount<ShaderStage>; ++first )
    {
        const utf8* pFirst = ShaderStageInfo::find( static_cast<ShaderStage>( first ) )._pStageMacro;
        SW_REQUIRE_TRUE( pFirst != nullptr );
        for ( uint32 second = first + 1; second < kEnumCount<ShaderStage>; ++second )
        {
            SW_EXPECT_FALSE( StringUtil::equals( string_view( pFirst ), string_view( ShaderStageInfo::find( static_cast<ShaderStage>( second ) )._pStageMacro ) ) );
        }
    }
}

/** @brief [ShaderWarningPolicyTest] 경고 줄만 보고(DXC · FXC · Tint 꼴), 목록의 글이 든 줄은 받아 주며, 목록 밖 줄만 돌려준다 */
SW_TEST_CASE( ShaderWarningPolicyTest, OnlyWarningsOutsideTheListRemain )
{
    ShaderWarningPolicy policy;
    policy._listAllowed.push_back( ShaderAllowedWarning{ "X3571", "test" } );
    const string_view text       = "a.hlsl:3:5: warning: implicit truncation of vector type [-Wconversion]\n"
                                   "    float2 v = f4;\n"
                                   "               ^\n"
                                   "a.hlsl(7,9-20): warning X3571: pow(f, e) will not work for negative f\n"
                                   "a.hlsl:9:1: note: declared here\n";
    const string      disallowed = policy.findDisallowedWarnings( text );
    SW_EXPECT_TRUE( disallowed.find( "-Wconversion" ) != string::npos );
    SW_EXPECT_TRUE( disallowed.find( "X3571" ) == string::npos );
    SW_EXPECT_TRUE( disallowed.find( "note" ) == string::npos );
    SW_EXPECT_TRUE( policy.findDisallowedWarnings( "" ).empty() );
    const string tintDisallowed = policy.findDisallowedWarnings( "sw_tint_1.spv:4:2 warning: unreachable code\nwarning: no source\nsw_tint_1.spv:5:1 note: here\n" );
    SW_EXPECT_TRUE( tintDisallowed.find( "unreachable code" ) != string::npos );
    SW_EXPECT_TRUE( tintDisallowed.find( "no source" ) != string::npos );
    SW_EXPECT_TRUE( tintDisallowed.find( "note" ) == string::npos );
    SW_EXPECT_TRUE( ConfigReader::parseConfig<ShaderWarningPolicy>( R"({ "_listAllowed": [ { "_pattern": "X3571", "_reason": "" } ] })", "test" ).has_value() == false );
}

/**
 * @brief [ShaderEngineDefinesTest] 형식 인자가 이미 넣는 `SW_NO_WAVE_OPS` 는 요청 define 에서 빠진다(웨이브 없는 형식만)
 * @details 변이: `makeRequestDefines` 가 DXC 형식(WebGPU)에서 이 이름을 거르지 않으면 `-D` 가 두 번 가서 재정의 경고로 진다. 웨이브가 있는 DX12 에서까지 거르면 웨이브 없는 장치 변형이 사라진다.
 */
SW_TEST_CASE( ShaderEngineDefinesTest, TargetFixedNoWaveDefineIsNotPassedTwice )
{
    ShaderCompileDesc desc;
    desc._listDefine.push_back( ShaderMacroDefine::parse( "SW_NO_WAVE_OPS" ) );
    desc._listDefine.push_back( ShaderMacroDefine::parse( "MATERIAL_WET" ) );
    for ( const RHIBackend backend : { RHIBackend::DirectX11, RHIBackend::WebGPU, RHIBackend::DirectX12, RHIBackend::Vulkan } )
    {
        desc._targetFormat                          = backend;
        const vector<ShaderMacroDefine> listRequest = ShaderBackendParams::makeRequestDefines( desc );
        const bool                      bNoWave     = ShaderTargetFormatTable::find( backend )->_bNoWaveOperations != 0;
        SW_REQUIRE_EQUAL( bNoWave ? size_t( 1 ) : size_t( 2 ), listRequest.size() );
        SW_EXPECT_EQUAL( string( "MATERIAL_WET" ), listRequest.back()._name );
    }
    SW_EXPECT_TRUE( ShaderTargetFormatTable::find( RHIBackend::WebGPU )->_bNoWaveOperations != 0 );
    SW_EXPECT_TRUE( ShaderTargetFormatTable::find( RHIBackend::DirectX12 )->_bNoWaveOperations == 0 );
}

SW_TEST_FILE_END()
