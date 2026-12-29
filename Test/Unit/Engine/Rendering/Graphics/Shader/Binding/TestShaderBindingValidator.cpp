#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/ShaderTestReflection.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"

namespace sw::shaderslot
{
    /** @struct GPUStructSizeTestAccess @brief `GPUStructSize` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUStructSizeTestAccess
    {
        static constexpr uint32 findBytes( const utf8* pName ) { return GPUStructSize::findBytes( nullptr, pName ); }
    };
} // namespace sw::shaderslot

SW_TEST_FILE_BEGIN( TestShaderBindingValidator )

// ShaderBindingValidator — 계약 표, 백엔드마다의 자리 규칙, 충돌, assert 슬롯, 정점 입력, 구조 버퍼 원소 배치. 리플렉션은 손으로 만든다(`g_Test*` 는 계약에 없는 이름이다).

using namespace sw;

namespace
{
    struct ShaderBindingValidatorTestUtil
    {
        static constexpr const utf8* kViolationLogID = "ShaderBindingValidator.ContractViolated";
        static constexpr RHIBackend  kArrFormat[]    = { RHIBackend::DirectX11, RHIBackend::DirectX12, RHIBackend::Vulkan, RHIBackend::OpenGL };

        /** @brief 라벨 @p pType 의 리소스를 더합니다. 이 파일의 배열 크기 기본값은 0 이다. */
        static void addResource( ShaderReflectionData& reflection, const utf8* pName, const utf8* pType, uint32 space, uint32 bindPoint, uint32 bindCount = 0 )
        {
            test::ShaderTestReflection::addResource( reflection, pName, test::ShaderTestReflection::toType( pType ), space, bindPoint, bindCount );
        }

        /** @brief 리소스 하나만 있는 리플렉션의 위반 수입니다. */
        static uint32 validateOne( RHIBackend format, const utf8* pName, ShaderBindingType type, uint32 space, uint32 bindPoint, uint32 bindCount = 0 )
        {
            ShaderReflectionData reflection;
            test::ShaderTestReflection::addResource( reflection, pName, type, space, bindPoint, bindCount );
            return ShaderBindingValidator::validate( reflection, format, "", "Test" );
        }
        static uint32 validateOne( RHIBackend format, const utf8* pName, const utf8* pType, uint32 space, uint32 bindPoint, uint32 bindCount = 0 )
        {
            return validateOne( format, pName, test::ShaderTestReflection::toType( pType ), space, bindPoint, bindCount );
        }

        static void addVertexInput( ShaderReflectionData& reflection, const utf8* pSemantic, uint32 semanticIndex, uint32 location )
        {
            ShaderReflectionData::VertexInputInfo input{};
            input._semantic      = pSemantic;
            input._semanticIndex = semanticIndex;
            input._location      = location;
            reflection._listVertexInput.push_back( input );
        }

        /** @brief 멤버 꼴(성분 종류 · 행 · 열)입니다. */
        struct Shape
        {
            ShaderScalarType _scalar;
            uint8            _rows;
            uint8            _columns;
        };
        static constexpr Shape kFloat{ ShaderScalarType::Float, 1, 1 };
        static constexpr Shape kFloat3{ ShaderScalarType::Float, 1, 3 };
        static constexpr Shape kFloat4{ ShaderScalarType::Float, 1, 4 };
        static constexpr Shape kFloat4x4{ ShaderScalarType::Float, 4, 4 };
        static constexpr Shape kUint{ ShaderScalarType::Uint, 1, 1 };
        static constexpr Shape kUint2{ ShaderScalarType::Uint, 1, 2 };
        static constexpr Shape kBool{ ShaderScalarType::Bool, 1, 1 };

        static void addElementMember( ShaderBufferInfo& element, const utf8* pName, const Shape& shape, uint32 offset )
        {
            ShaderVariableInfo variable{};
            variable._name    = pName;
            variable._scalar  = shape._scalar;
            variable._rows    = shape._rows;
            variable._columns = shape._columns;
            variable._offset  = offset;
            element._listVariable.push_back( variable );
        }

        /**
         * @brief 원소 하나의 위반 수입니다. 배치 규칙은 백엔드와 상관없으므로 모든 포맷에서 같아야 합니다.
         * @details C++ 크기 표(`kArrGPUStructSize`)에 없는 이름(`g_Test*`)은 DX 에서 위반이 하나 더 붙는다.
         */
        static void expectElementViolations( const ShaderBufferInfo& element, uint32 expected )
        {
            ShaderReflectionData reflection;
            reflection._listStructuredElement.push_back( element );
            const uint32 unknownCount = shaderslot::GPUStructSize::find( element._name.c_str() ) == nullptr ? 1u : 0u;
            for ( const RHIBackend format : kArrFormat )
            {
                const bool bDx = format == RHIBackend::DirectX11 || format == RHIBackend::DirectX12;
                SW_EXPECT_EQUAL( expected + ( bDx ? unknownCount : 0u ), ShaderBindingValidator::validate( reflection, format, "", "Test" ) );
            }
        }

        /** @brief 엔진 상수 버퍼 @p buffer 를 표대로(그 버퍼에 드는 칸 모두) 리플렉션에 더하고 그 버퍼를 돌려줍니다. */
        static ShaderBufferInfo& addEngineBuffer( ShaderReflectionData& reflection, EngineConstantBuffer buffer )
        {
            const shaderslot::EngineConstantBufferRow& row = shaderslot::kArrEngineConstantBuffer[buffer];
            addResource( reflection, row._pName, "ConstantBuffer", 0, row._slot );
            ShaderBufferInfo info{};
            info._name      = row._pName;
            info._bindPoint = row._slot;
            for ( const EngineConstant constant : EnumRange<EngineConstant>{} )
            {
                if ( EngineConstantInfo::getBuffer( constant ) == buffer )
                    addElementMember( info, shaderslot::kArrEngineConstant[constant]._pName, kFloat4, 0 );
            }
            reflection._listConstantBuffer.push_back( info );
            return reflection._listConstantBuffer.back();
        }

        static const ShaderBindingValidator::ReservedBinding::Location& getLocationOf( const ShaderBindingValidator::ReservedBinding& reserved, RHIBackend format )
        {
            switch ( format )
            {
                case RHIBackend::DirectX12:
                    return reserved._dx12;
                case RHIBackend::Vulkan:
                    return reserved._vulkan;
                case RHIBackend::OpenGL:
                    return reserved._opengl;
                case RHIBackend::DirectX11:
                case RHIBackend::WebGPU: // 리플렉션이 바인드 그룹 번호를 DX11 레지스터로 되돌린다
                case RHIBackend::Count:
                    break;
            }
            return reserved._dx11;
        }
    };
} // namespace

/**
 * @brief [ShaderBindingValidatorTest] 계약 표의 이름은 비어 있지 않고 겹치지 않는다 — 검사가 이름의 첫 항목만 보므로 겹치면 뒤 항목이 조용히 무시된다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, ReservedNamesAreUnique )
{
    const vector<ShaderBindingValidator::ReservedBinding>& listReserved = ShaderBindingValidator::getReservedBindings();
    SW_REQUIRE_TRUE( listReserved.empty() == false );
    for ( size_t indexA = 0; indexA < listReserved.size(); ++indexA )
    {
        SW_EXPECT_TRUE( listReserved[indexA]._name.empty() == false );
        for ( size_t indexB = indexA + 1; indexB < listReserved.size(); ++indexB )
        {
            SW_EXPECT_FALSE( listReserved[indexA]._name == listReserved[indexB]._name );
        }
    }
}

/**
 * @brief [ShaderBindingValidatorTest] 계약 표의 모든 항목은 계약 자리에 놓으면 그 백엔드의 자리 규칙까지 모두 통과한다(표와 규칙이 서로 어긋나지 않는다)
 */
SW_TEST_CASE( ShaderBindingValidatorTest, EveryReservedEntryPassesAtItsLocation )
{
    using Util = ShaderBindingValidatorTestUtil;
    for ( const RHIBackend format : Util::kArrFormat )
    {
        for ( const ShaderBindingValidator::ReservedBinding& reserved : ShaderBindingValidator::getReservedBindings() )
        {
            const ShaderBindingValidator::ReservedBinding::Location& location = Util::getLocationOf( reserved, format );
            if ( location._bDeclared == false )
                continue;
            const uint32 issueCount = Util::validateOne( format, reserved._name.c_str(), reserved._type, location._space, location._bind );
            SW_EXPECT_TRUE_MSG( issueCount == 0, reserved._name.c_str() );
        }
    }
}

/**
 * @brief [ShaderBindingValidatorTest] 슬롯 리소스의 계약 값: 상수 버퍼 · 구조 버퍼의 자리와 Vulkan 시프트, DX12 에 없는 엔진 텍스처 칸
 */
SW_TEST_CASE( ShaderBindingValidatorTest, ReservedTableHoldsSlotContract )
{
    const ShaderBindingValidator::ReservedBinding* pPass{ nullptr };
    const ShaderBindingValidator::ReservedBinding* pMaterials{ nullptr };
    const ShaderBindingValidator::ReservedBinding* pEngineTexture0{ nullptr };
    const ShaderBindingValidator::ReservedBinding* pRootConstants{ nullptr };
    for ( const ShaderBindingValidator::ReservedBinding& reserved : ShaderBindingValidator::getReservedBindings() )
    {
        const string_view name( reserved._name.c_str(), reserved._name.size() );
        if ( name == shaderslot::cbname::kPass )
            pPass = &reserved;
        else if ( name == shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials] )
            pMaterials = &reserved;
        else if ( name == shaderslot::emulated::kArrEngineTextureSlotName[EngineTextureRole::ShadowMap] )
            pEngineTexture0 = &reserved;
        else if ( name == shaderslot::cbname::kRootConstants )
            pRootConstants = &reserved;
    }
    SW_REQUIRE_NOT_NULL( pPass );
    SW_REQUIRE_NOT_NULL( pMaterials );
    SW_REQUIRE_NOT_NULL( pEngineTexture0 );
    SW_REQUIRE_NOT_NULL( pRootConstants );

    SW_EXPECT_EQUAL( ShaderBindingType::ConstantBuffer, pPass->_type );
    SW_EXPECT_EQUAL( shaderslot::kPassConstantBuffer, pPass->_dx12._bind );
    SW_EXPECT_EQUAL( shaderslot::vk::kBShift + shaderslot::kPassConstantBuffer, pPass->_vulkan._bind );

    SW_EXPECT_EQUAL( ShaderBindingType::StructuredBuffer, pMaterials->_type );
    SW_EXPECT_EQUAL( shaderslot::kMaterialBuffer, pMaterials->_dx11._bind );
    SW_EXPECT_EQUAL( shaderslot::vk::kTShift + shaderslot::kMaterialBuffer, pMaterials->_vulkan._bind );

    SW_EXPECT_EQUAL( shaderslot::kEngineTexture0, pEngineTexture0->_dx11._bind );
    SW_EXPECT_EQUAL( shaderslot::kEngineTexture0, pEngineTexture0->_opengl._bind ); // GL 유닛은 레지스터 번호 그대로다(머티리얼 칸과 같다)
    SW_EXPECT_FALSE( pEngineTexture0->_dx12._bDeclared );
    SW_EXPECT_FALSE( pEngineTexture0->_vulkan._bDeclared );

    SW_EXPECT_EQUAL( shaderslot::kRootConstantSpace, pRootConstants->_dx12._space );
    SW_EXPECT_FALSE( pRootConstants->_vulkan._bDeclared ); // 푸시 상수라 자리가 없다
}

/**
 * @brief [ShaderBindingValidatorTest] 예약 리소스의 어긋남 하나마다 위반 하나다: 위치 · 종류 · 그 백엔드에 없는 선언. 반환값과 목록이 같고 목록에 리소스 이름이 든다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, ReservedMismatchesReportOneIssueEach )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData wrongRegister;
    Util::addResource( wrongRegister, shaderslot::cbname::kPass, "ConstantBuffer", 0, shaderslot::kPassConstantBuffer + 1 );
    vector<ShaderBindingValidator> listIssue;
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( wrongRegister, RHIBackend::DirectX11, "", "Test", &listIssue ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIssue.size() );
    SW_EXPECT_TRUE( listIssue[0]._resource == shaderslot::cbname::kPass );
    SW_EXPECT_TRUE( listIssue[0]._message.empty() == false );

    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX11, shaderslot::cbname::kPass, "Texture", 0, shaderslot::kPassConstantBuffer ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX12, "g_SwEngineTexShadowMap", "Texture", 0, 0 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::Vulkan, shaderslot::cbname::kRootConstants, "ConstantBuffer", 0, 0 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX11, shaderslot::resname::kSamplers, "Sampler", 0, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] WebGPU 는 DX11 레지스터 자리로 검사하고(리플렉션이 번호를 레지스터로 되돌린다), 모르는 형식은 검사 없이 통과하지 않는다
 * @details 변이: 형식 고르기에서 WebGPU 를 Vulkan 자리로 보내면 첫 단언이, `Count` 를 DX11 로 흘리면 둘째 단언이 진다.
 */
SW_TEST_CASE( ShaderBindingValidatorTest, WebGPUUsesRegisterLocationsAndUnknownFormatFails )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::WebGPU, shaderslot::cbname::kPass, "ConstantBuffer", 0, shaderslot::kPassConstantBuffer ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::Count, shaderslot::cbname::kPass, "ConstantBuffer", 0, shaderslot::kPassConstantBuffer ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 예약 텍스처 · 샘플러 자리를 칸 이름 표에 없는 이름이 차지하면 위반이다(DX11 · DX12). 셰이더 선언 이름과 C++ 표가 어긋난 경우다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, ReservedTextureLocationNeedsTableName )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    const uint32 materialSlot = RHITextureParameter::makeMaterialSlot( static_cast<uint32>( MaterialTextureSlot::Slot3 ) ).getEmulatedRegister();
    const uint32 engineSlot   = RHITextureParameter( EngineTextureRole::SceneDepth ).getEmulatedRegister();
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::DirectX11, shaderslot::emulated::kMaterialTextureNames[MaterialTextureSlot::Slot3], "Texture", 0, materialSlot ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX11, "g_SwMatTex3", "Texture", 0, materialSlot ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX11, "g_SwEngineTextureSceneDepth", "Texture", 0, engineSlot ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX12, "g_SwSamplerLinearWrap", "Sampler", 0, static_cast<uint32>( StaticSampler::LinearWrap ) ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::DirectX12, shaderslot::kStaticSamplerNames[StaticSampler::LinearWrap], "Sampler", 0, 0 ) );
    // 예약 자리가 아니면 이름을 묻지 않는다(셰이더 고유 텍스처)
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::DirectX11, "g_TestTex", "Texture", 0, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 엔진 상수 버퍼(PassCB · ViewCB · FrameCB)를 읽는 셰이더는 그 버퍼에 드는 표의 필드를 모두 가져야 한다(DX11 · DX12). 하나 빠지면 위반 하나다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, EngineConstantBufferHoldsEveryEngineField )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData full;
    for ( const EngineConstantBuffer buffer : EnumRange<EngineConstantBuffer>{} )
    {
        Util::addEngineBuffer( full, buffer );
    }
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( full, RHIBackend::DirectX12, "", "Test" ) );

    static_assert( EngineConstantInfo::getBuffer( EngineConstant::ShadowCascade2 ) == EngineConstantBuffer::View, "아래는 ViewCB 의 칸 하나를 뺀다" );
    ShaderReflectionData missing = full;
    for ( ShaderBufferInfo& buffer : missing._listConstantBuffer )
    {
        if ( buffer._name != shaderslot::cbname::kView )
            continue;
        for ( size_t index = 0; index < buffer._listVariable.size(); ++index )
        {
            if ( buffer._listVariable[index]._name == shaderslot::kArrEngineConstant[EngineConstant::ShadowCascade2]._pName )
            {
                buffer._listVariable.erase( buffer._listVariable.begin() + static_cast<ptrdiff_t>( index ) );
                break;
            }
        }
    }
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( missing, RHIBackend::DirectX11, "", "Test" ) );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( missing, RHIBackend::Vulkan, "", "Test" ) ); // SPIR-V 는 버린 필드가 빠질 수 있어 보지 않는다
}

/**
 * @brief [ShaderBindingValidatorTest] 칸이 C++ 표와 다른 버퍼에 선언되면 위반이다 — 그 칸은 C++ 가 쓰는 때(프레임 · 뷰 · 패스)와 다른 빈도로 올라간다.
 *        패스가 고쳐 쓰는 칸(g_Flags)이 ViewCB 에 있으면 뷰마다 한 번 올라가 패스 값이 사라진다. 레지스트리 번호 칸도 PassCB 밖에 있으면 위반이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, EngineFieldInWrongBufferIsReported )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData reflection;
    Util::addEngineBuffer( reflection, EngineConstantBuffer::Pass );
    ShaderBufferInfo& view = Util::addEngineBuffer( reflection, EngineConstantBuffer::View );
    Util::addElementMember( view, shaderslot::kArrEngineConstant[EngineConstant::Flags]._pName, Util::kUint, 0 );
    Util::addElementMember( view, "g_SceneDepthIndex", Util::kUint, 0 ); // 레지스트리 번호 칸은 패스가 등록해 PassCB 에만 둔다
    SW_EXPECT_EQUAL( 2u, ShaderBindingValidator::validate( reflection, RHIBackend::DirectX12, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] binding.hlsli 의 엔진 상수 버퍼 몸통은 그 버퍼의 목록(engine_constants.hlsli)을 편 것으로 시작한다. 표(kArrEngineConstant)가 같은 목록에서 나오므로
 *        이 줄이 있으면 필드 이름 · 드는 버퍼가 표와 어긋나지 않는다
 * @details 몸통을 손으로 적은 필드로 되돌리면 굽기의 계약 검사(validateEngineConstants)가 잡지만 셰이더를 모두 구운 뒤 바이너리마다 낸다. 셰이더 글을 여기서 보아 굽기 전에 멈춘다.
 */
SW_TEST_CASE( ShaderBindingValidatorTest, EngineConstantBuffersExpandTheirList )
{
    const string bindingText = test::EngineShaderText::read( "binding/binding.hlsli" );
    SW_REQUIRE_FALSE( bindingText.empty() );

    for ( const utf8* const pExpansion : { "SW_DECLARE_CBUFFER( FrameCB, SW_SLOT_FRAME_CB )\n{\n    SW_ENGINE_FRAME_CONSTANTS( SW_ENGINE_CONSTANT_FIELD )\n",
                                           "SW_DECLARE_CBUFFER( ViewCB, SW_SLOT_VIEW_CB )\n{\n    SW_ENGINE_VIEW_CONSTANTS( SW_ENGINE_CONSTANT_FIELD )\n",
                                           "SW_DECLARE_CBUFFER( PassCB, SW_SLOT_PASS_CB )\n{\n    SW_ENGINE_PASS_CONSTANTS( SW_ENGINE_CONSTANT_FIELD )\n" } )
    {
        SW_EXPECT_TRUE_MSG( bindingText.find( pExpansion ) != string::npos, pExpansion );
    }
    // 전역 머티리얼 값은 FrameCB 뒤쪽에 그 목록 둘을 편 것이고 필드 이름은 `g_MaterialGlobal<열거자>` 다.
    SW_EXPECT_TRUE( bindingText.find( "    SW_MATERIAL_COLLECTION_GLOBALS( SW_MATERIAL_GLOBAL_FIELD )\n    SW_MATERIAL_SCENE_GLOBALS( SW_MATERIAL_GLOBAL_FIELD )\n" ) != string::npos );
    SW_EXPECT_EQUAL( string( "g_MaterialGlobalWind" ), string( shaderslot::kArrEngineConstant[EngineConstant::MaterialGlobalWind]._pName ) );
    static_assert( EngineConstantInfo::getBuffer( EngineConstant::MaterialGlobalWeather ) == EngineConstantBuffer::Frame, "전역 머티리얼 값은 프레임마다 한 번 올린다" );
    // 구조 버퍼의 번호 칸도 버퍼 목록(engine_structured_buffers.hlsli)을 편 것이고, 필드 이름은 선언 이름(`g_Sw<열거자>`)에 뒷말을 붙인 것이다.
    SW_EXPECT_TRUE( bindingText.find( "#define SW_ENGINE_BUFFER_INDEX_FIELD( name, slot, elementBytes ) uint g_Sw##name##Index;\n    SW_ENGINE_INDEXED_BUFFERS( SW_ENGINE_BUFFER_INDEX_FIELD )\n" ) != string::npos );
    SW_EXPECT_EQUAL( string( "g_SwPreviousInstanceWorlds" ), string( shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::PreviousInstanceWorlds] ) );
    SW_EXPECT_EQUAL( shaderslot::kPassBuffer, shaderslot::kArrEngineStructuredBufferSlot[EngineStructuredBuffer::Decals] );
    // 목록의 줄이 열거자 하나이고 필드 이름은 `g_<열거자>` 다(이름을 따로 적는 칸이 없다).
    SW_EXPECT_EQUAL( string( "g_PreviousViewProj" ), string( shaderslot::kArrEngineConstant[EngineConstant::PreviousViewProj]._pName ) );
    static_assert( EngineConstantInfo::getBuffer( EngineConstant::KeyLightColor ) == EngineConstantBuffer::Frame && EngineConstantInfo::getBuffer( EngineConstant::ViewProj ) == EngineConstantBuffer::View &&
                       EngineConstantInfo::getBuffer( EngineConstant::Flags ) == EngineConstantBuffer::Pass,
                   "칸이 드는 버퍼는 그 칸이 적힌 목록이다" );
}

/**
 * @brief [ShaderBindingValidatorTest] PassCB 필드마다 C++ 가 채워야 한다(DX11 · DX12). 표에도 레지스트리 번호 칸(`g_<엔진 텍스처>Index` · `g_Sw<구조 버퍼>Index`)에도 없으면 값이 늘 0 이라 위반이다.
 *        풀스크린 패스 칸은 표지(`kPassUserParamsBegin`)의 오프셋부터라 묻지 않는다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, PassConstantBufferHoldsOnlyEngineSetMembers )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData full;
    ShaderBufferInfo&    passCb = Util::addEngineBuffer( full, EngineConstantBuffer::Pass );
    Util::addElementMember( passCb, "g_SceneDepthIndex", Util::kUint, 0 );
    Util::addElementMember( passCb, "g_SwInstancesIndex", Util::kUint, 0 );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( full, RHIBackend::DirectX12, "", "Test" ) );

    ShaderReflectionData unset = full;
    Util::addElementMember( unset._listConstantBuffer[0], "g_TestUnset", Util::kFloat4, 0 );
    Util::addElementMember( unset._listConstantBuffer[0], "g_TestMissingIndex", Util::kUint, 0 ); // 등록된 리소스 이름이 아니다
    SW_EXPECT_EQUAL( 2u, ShaderBindingValidator::validate( unset, RHIBackend::DirectX11, "", "Test" ) );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( unset, RHIBackend::Vulkan, "", "Test" ) );

    ShaderReflectionData userParams = full;
    Util::addElementMember( userParams._listConstantBuffer[0], "g_TestBeforeMarker", Util::kFloat, 1000 );
    Util::addElementMember( userParams._listConstantBuffer[0], shaderslot::kPassUserParamsBegin, Util::kUint, 1004 );
    Util::addElementMember( userParams._listConstantBuffer[0], "g_TestInputIndex", Util::kUint, 1008 );
    Util::addElementMember( userParams._listConstantBuffer[0], "g_TestWeight", Util::kFloat, 1012 );
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( userParams, RHIBackend::DirectX12, "", "Test" ) ); // 표지 앞 칸만 걸린다
}

/**
 * @brief [ShaderBindingValidatorTest] SPIR-V 는 RW 구조버퍼를 StorageBuffer 로, 샘플러 짝 텍스처를 한 종류로 보고하므로 어긋남이 아니다. DX 에서는 같은 차이가 위반이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, TypeMatchToleratesSPIRVReporting )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::Vulkan, GPUCullShader{}._indirectArgs._pName, "StorageBuffer", 0, shaderslot::vk::kUShift ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::OpenGL, GPUCullShader{}._indirectArgs._pName, "StorageBuffer", 0, shaderslot::gl::kUAVBinding0 ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::Vulkan, shaderslot::resname::kBindlessTextures, "Sampler", shaderslot::bindless::kVkTextureSet, shaderslot::bindless::kVkTextureBinding ) );

    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX12, GPUCullShader{}._indirectArgs._pName, "StorageBuffer", 0, 0 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX12, "g_SwSampler0", "Texture", 0, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 리소스 목록이 위치의 1차 출처다: 같은 (이름, 종류)의 CB 목록 항목은 합쳐지고 그 자리는 보지 않는다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, ResourceListWinsOverConstantBufferList )
{
    using Util = ShaderBindingValidatorTestUtil;
    ShaderReflectionData reflection;
    Util::addResource( reflection, shaderslot::cbname::kPass, "ConstantBuffer", 0, shaderslot::kPassConstantBuffer );
    ShaderBufferInfo buffer{};
    buffer._name      = shaderslot::cbname::kPass;
    buffer._bindPoint = 2; // 리플렉터가 못 채운 값
    reflection._listConstantBuffer.push_back( buffer );

    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( reflection, RHIBackend::DirectX12, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 종류를 모르는 리소스는 DX12 · Vulkan 의 자리 규칙과 충돌 검사를 건너뛴다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, UnknownTypeSkipsSlotRules )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::DirectX12, "g_TestStrange", "OtherResource", 9, 99 ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::Vulkan, "g_TestStrange", "OtherResource", 9, 99 ) );

    ShaderReflectionData twoUnknown;
    Util::addResource( twoUnknown, "g_TestA", "OtherResource", 0, 1 );
    Util::addResource( twoUnknown, "g_TestB", "OtherResource", 0, 1 );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( twoUnknown, RHIBackend::DirectX11, "", "Test" ) );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( twoUnknown, RHIBackend::OpenGL, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] DX12 space0 의 경계: 레지스터 종류마다 슬롯 수 - 1 까지 되고 슬롯 수부터 위반이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, Dx12SlotLimitBoundaries )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::DirectX12;

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestCb", "ConstantBuffer", 0, shaderslot::kConstantBufferSlotCount - 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestCb", "ConstantBuffer", 0, shaderslot::kConstantBufferSlotCount ) );

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestTex", "Texture", 0, shaderslot::kSRVSlotCount - 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", 0, shaderslot::kSRVSlotCount ) );

    // u 의 마지막 칸은 메시지 링 자리다
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, shaderslot::resname::kGPUMessageRing, "UAV", 0, shaderslot::kComputeUAVSlotCount - 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestRw", "UAV", 0, shaderslot::kComputeUAVSlotCount ) );

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, shaderslot::resname::kShadowSampler, "Sampler", 0, shaderslot::kStaticSamplerCount - 1 ) ); // 마지막 칸은 비교 샘플러 자리다
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestSampler", "Sampler", 0, shaderslot::kStaticSamplerCount ) );
}

/**
 * @brief [ShaderBindingValidatorTest] DX12 space1 은 첫 레지스터의 무제한 텍스처 배열 전용이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, Dx12BindlessSpaceRules )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::DirectX12;
    const uint32     space  = shaderslot::bindless::kTextureSpace;

    // t0 space1 은 bindless 배열의 예약 자리라 다른 텍스처 이름이 앉으면 예약 자리 검사가 하나 더 센다. 자리 규칙만 보려고 예약 이름을 쓴다.
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, shaderslot::resname::kBindlessTextures, "Texture", space, 0, 0 ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestRw", "RWTexture", space, 0, 0 ) );

    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", space, 1, 0 ) );                            // t0 이 아니다
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, shaderslot::resname::kBindlessTextures, "Texture", space, 0, 4 ) ); // 크기가 정해진 배열이다
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestBuf", "StructuredBuffer", space, 0, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] DX12 space2 는 루트 상수(b0) 전용이고, 그 밖의 space 는 루트 시그니처에 없다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, Dx12RootConstantAndOtherSpaces )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::DirectX12;
    const uint32     space  = shaderslot::kRootConstantSpace;

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestRoot", "ConstantBuffer", space, shaderslot::kRootConstantRegister ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestRoot", "ConstantBuffer", space, shaderslot::kRootConstantRegister + 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", space, shaderslot::kRootConstantRegister ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", 3, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] Vulkan 세트 0: binding 이 b · t · u 범위의 양 끝까지 그 종류를 받고, 범위 밖이나 다른 종류는 위반이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, VulkanSetZeroRanges )
{
    using Util   = ShaderBindingValidatorTestUtil;
    namespace vk = shaderslot::vk;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::Vulkan;

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestCb", "ConstantBuffer", 0, vk::kBShift ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestCb", "ConstantBuffer", 0, vk::kBShift + vk::kRangeSize - 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestCb", "ConstantBuffer", 0, vk::kTShift ) );

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestBuf", "StorageBuffer", 0, vk::kTShift ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestBuf", "StorageBuffer", 0, vk::kUShift ) ); // SPIR-V 는 읽기 · 쓰기를 가르지 않는다
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestBuf", "StorageBuffer", 0, vk::kUShift + vk::kRangeSize - 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestBuf", "StorageBuffer", 0, vk::kBShift ) );

    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", 0, vk::kTShift ) ); // 텍스처는 세트 1 의 배열뿐이다
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestBuf", "StorageBuffer", 0, vk::kSlotBindingCount ) );
}

/**
 * @brief [ShaderBindingValidatorTest] Vulkan 세트 1: binding 마다 받는 종류가 정해져 있고, 그 밖의 세트는 파이프라인 레이아웃에 없다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, VulkanBindlessSetRules )
{
    using Util         = ShaderBindingValidatorTestUtil;
    namespace bindless = shaderslot::bindless;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::Vulkan;
    const uint32     set    = bindless::kVkTextureSet;

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestTex", "TextureOrSampler", set, bindless::kVkTextureBinding ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestSampler", "Sampler", set, bindless::kVkTextureBinding ) ); // 결합 샘플러
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestSampler", "Sampler", set, bindless::kVkSamplerBinding ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestSampler", "Sampler", set, bindless::kVkShadowSamplerBinding ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestRw", "RWTexture", set, bindless::kVkRwTextureBinding ) );

    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", set, bindless::kVkSamplerBinding ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestRw", "RWTexture", set, bindless::kVkTextureBinding ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", set, bindless::kVkRwTextureBinding ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", set, bindless::kVkRwTextureBinding + 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", set + 1, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] OpenGL 은 set 을 버리므로 0 이 아닌 set 은 위반이다. 다른 백엔드의 자리 규칙은 보지 않는다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, OpenGlRejectsNonZeroSet )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::OpenGL;

    SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestTex", "Texture", 0, 99 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestTex", "Texture", 3, 0 ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 쓰기 슬롯 u7 은 메시지 링 전용이고 링은 u7 에만 놓이며, RW 텍스처 자리(u4..u6)에는 버퍼가 놓이지 않는다 — DX 백엔드
 */
SW_TEST_CASE( ShaderBindingValidatorTest, MessageSlotOnDirectX )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const uint32 messageSlot = shaderslot::kGPUMessageUAV;
    for ( const RHIBackend format : { RHIBackend::DirectX11, RHIBackend::DirectX12 } )
    {
        SW_EXPECT_EQUAL( 0u, Util::validateOne( format, shaderslot::resname::kGPUMessageRing, "UAV", 0, messageSlot ) );
        SW_EXPECT_EQUAL( 1u, Util::validateOne( format, shaderslot::resname::kGPUMessageRing, "UAV", 0, 0 ) );
        SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestRw", "UAV", 0, messageSlot ) );
        SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestRw", "UAV", 0, messageSlot - 1 ) );
        SW_EXPECT_EQUAL( 1u, Util::validateOne( format, "g_TestRw", "UAV", 0, shaderslot::kComputeTextureUAV0 ) );
        SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestRw", "UAV", 0, shaderslot::kComputeTextureUAV0 - 1 ) );
        SW_EXPECT_EQUAL( 0u, Util::validateOne( format, "g_TestBuf", "StructuredBuffer", 0, messageSlot ) ); // t7 은 다른 이름공간이다
    }
    // 렌더 타깃 뒤의 레지스터는 DX11 만 링의 자리다
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::DirectX11, shaderslot::resname::kGPUMessageRing, "UAV", 0, shaderslot::kGPUMessageUAVBehindTargets ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::DirectX11, "g_TestRw", "UAV", 0, shaderslot::kGPUMessageUAVBehindTargets ) );
    SW_EXPECT_TRUE( Util::validateOne( RHIBackend::DirectX12, shaderslot::resname::kGPUMessageRing, "UAV", 0, shaderslot::kGPUMessageUAVBehindTargets ) > 0u );
}

/**
 * @brief [ShaderBindingValidatorTest] SPIR-V 도 같은 규칙이다 — RW 구조버퍼가 StorageBuffer 로 보고되어도(결함: 종류로 걸러 Vulkan · GL 에서 이 검사가 돌지 않았다)
 */
SW_TEST_CASE( ShaderBindingValidatorTest, MessageSlotOnSPIRV )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    const uint32 vulkanSlot = shaderslot::vk::kUShift + shaderslot::kGPUMessageUAV;
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::Vulkan, shaderslot::resname::kGPUMessageRing, "StorageBuffer", 0, vulkanSlot ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::Vulkan, shaderslot::resname::kGPUMessageRing, "StorageBuffer", 0, vulkanSlot - 1 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::Vulkan, "g_TestBuf", "StorageBuffer", 0, vulkanSlot ) );

    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::Vulkan, "g_TestBuf", "StorageBuffer", 0, vulkanSlot - 1 ) ); // RW 텍스처 자리
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::Vulkan, "g_TestBuf", "StorageBuffer", 0, shaderslot::vk::kUShift + shaderslot::kComputeShaderUAVSlotCount - 1 ) );

    const uint32 openGlSlot = shaderslot::gl::kUAVBinding0 + shaderslot::kGPUMessageUAV;
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::OpenGL, shaderslot::resname::kGPUMessageRing, "StorageBuffer", 0, openGlSlot ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::OpenGL, shaderslot::resname::kGPUMessageRing, "StorageBuffer", 0, shaderslot::gl::kUAVBinding0 ) );
    SW_EXPECT_EQUAL( 1u, Util::validateOne( RHIBackend::OpenGL, "g_TestBuf", "StorageBuffer", 0, openGlSlot ) );
    SW_EXPECT_EQUAL( 0u, Util::validateOne( RHIBackend::OpenGL, "g_TestTex", "Texture", 0, openGlSlot ) ); // 머티리얼 텍스처 유닛과 번호만 같다
}

/**
 * @brief [ShaderBindingValidatorTest] DX 충돌은 (레지스터 종류, space, 번호)가 모두 같을 때다. 같은 (이름, 종류)는 한 항목으로 합쳐 충돌이 아니다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, DirectXCollisionNamespace )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData sameRegister;
    Util::addResource( sameRegister, "g_TestA", "Texture", 0, 3 );
    Util::addResource( sameRegister, "g_TestB", "StructuredBuffer", 0, 3 ); // 둘 다 t3
    vector<ShaderBindingValidator> listIssue;
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( sameRegister, RHIBackend::DirectX11, "", "Test", &listIssue ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIssue.size() );
    SW_EXPECT_TRUE( listIssue[0]._resource == "g_TestA" );

    ShaderReflectionData otherClass;
    Util::addResource( otherClass, "g_TestA", "Texture", 0, 3 );
    Util::addResource( otherClass, "g_TestB", "UAV", 0, 3 );
    Util::addResource( otherClass, "g_TestC", "Sampler", 0, 3 );
    Util::addResource( otherClass, "g_TestD", "ConstantBuffer", 0, 3 );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( otherClass, RHIBackend::DirectX11, "", "Test" ) );

    ShaderReflectionData otherSpace;
    Util::addResource( otherSpace, "g_TestA", "Texture", 0, 3 );
    Util::addResource( otherSpace, "g_TestB", "Texture", 1, 3 );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( otherSpace, RHIBackend::DirectX11, "", "Test" ) );

    ShaderReflectionData sameName;
    Util::addResource( sameName, "g_TestA", "Texture", 0, 3 );
    Util::addResource( sameName, "g_TestA", "Texture", 0, 3 );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( sameName, RHIBackend::DirectX11, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] Vulkan 충돌은 (set, binding)이고, 범위 규칙을 지키는 두 항목도 자리가 같으면 위반이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, VulkanCollisionNamespace )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData same;
    Util::addResource( same, "g_TestA", "ConstantBuffer", 0, shaderslot::vk::kBShift );
    Util::addResource( same, "g_TestB", "ConstantBuffer", 0, shaderslot::vk::kBShift );
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( same, RHIBackend::Vulkan, "", "Test" ) );

    ShaderReflectionData otherSet;
    Util::addResource( otherSet, "g_TestA", "ConstantBuffer", 0, shaderslot::vk::kBShift );
    Util::addResource( otherSet, "g_TestB", "TextureOrSampler", shaderslot::bindless::kVkTextureSet, shaderslot::vk::kBShift );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( otherSet, RHIBackend::Vulkan, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] GL 충돌은 (이름공간, binding)이고 set 은 보지 않는다: 텍스처와 샘플러는 같은 유닛이고, UBO · SSBO · 이미지는 번호가 같아도 겹치지 않는다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, OpenGlCollisionNamespace )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    const RHIBackend format = RHIBackend::OpenGL;

    ShaderReflectionData unit;
    Util::addResource( unit, "g_TestA", "Texture", 0, 2 );
    Util::addResource( unit, "g_TestB", "Sampler", 0, 2 );
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( unit, format, "", "Test" ) );

    ShaderReflectionData otherNamespace;
    Util::addResource( otherNamespace, "g_TestA", "Texture", 0, 2 );
    Util::addResource( otherNamespace, "g_TestB", "ConstantBuffer", 0, 2 );
    Util::addResource( otherNamespace, "g_TestC", "StorageBuffer", 0, 2 );
    Util::addResource( otherNamespace, "g_TestD", "RWTexture", 0, 2 );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( otherNamespace, format, "", "Test" ) );

    ShaderReflectionData setIgnored;
    Util::addResource( setIgnored, "g_TestA", "ConstantBuffer", 0, 0 );
    Util::addResource( setIgnored, "g_TestB", "ConstantBuffer", 10, 0 );
    SW_EXPECT_EQUAL( 2u, ShaderBindingValidator::validate( setIgnored, format, "", "Test" ) ); // 0 이 아닌 set 하나 + 충돌 하나
}

/**
 * @brief [ShaderBindingValidatorTest] 정점 입력: 표의 시맨틱 · location 이면 통과하고, Vulkan · GL 만 location 을 본다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, VertexInputLocations )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData matching;
    for ( const RHIVertexAttribute& attribute : constant::render::arrPackedMeshVertexAttribute )
    {
        Util::addVertexInput( matching, attribute._pSemanticName, 0, attribute._location );
    }
    for ( const RHIBackend format : Util::kArrFormat )
    {
        SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( matching, format, "", "Test" ) );
    }

    const RHIVertexAttribute& first = constant::render::arrPackedMeshVertexAttribute[0];
    ShaderReflectionData      shifted;
    Util::addVertexInput( shifted, first._pSemanticName, 0, first._location + 1 );
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( shifted, RHIBackend::Vulkan, "", "Test" ) );
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( shifted, RHIBackend::OpenGL, "", "Test" ) );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( shifted, RHIBackend::DirectX11, "", "Test" ) );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( shifted, RHIBackend::DirectX12, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 표에 없는 시맨틱 · 0 이 아닌 시맨틱 인덱스는 어느 백엔드든 위반이고, 리소스 칸에 시맨틱과 인덱스가 적힌다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, VertexInputUnknownSemantic )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderReflectionData unknownSemantic;
    Util::addVertexInput( unknownSemantic, "NOT_A_SEMANTIC", 0, 0 );
    ShaderReflectionData secondIndex;
    Util::addVertexInput( secondIndex, constant::render::arrPackedMeshVertexAttribute[0]._pSemanticName, 1, 0 );
    for ( const RHIBackend format : Util::kArrFormat )
    {
        SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( unknownSemantic, format, "", "Test" ) );
        SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( secondIndex, format, "", "Test" ) );
    }

    vector<ShaderBindingValidator> listIssue;
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( unknownSemantic, RHIBackend::DirectX12, "", "Test", &listIssue ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIssue.size() );
    SW_EXPECT_TRUE( listIssue[0]._resource == "NOT_A_SEMANTIC0" );
}

/**
 * @brief [ShaderBindingValidatorTest] 구조 버퍼 원소 배치가 맞으면 통과한다: 스칼라 4, 2 성분 8, 3 · 4 성분 · 행렬 16 경계, 크기는 가장 큰 정렬의 배수. float3 뒤의 스칼라도 된다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, StructuredElementValidLayouts )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID ); // g_TestElement 는 C++ 크기 표에 없어 DX 에서 걸린다

    ShaderBufferInfo mixed{};
    mixed._name      = "g_TestElement";
    mixed._totalSize = 48;
    Util::addElementMember( mixed, "scalar", Util::kFloat, 0 );
    Util::addElementMember( mixed, "pair", Util::kUint2, 8 );
    Util::addElementMember( mixed, "vector3", Util::kFloat3, 16 );
    Util::addElementMember( mixed, "tail", Util::kUint, 28 );
    Util::addElementMember( mixed, "vector4", Util::kFloat4, 32 );
    Util::expectElementViolations( mixed, 0 );

    ShaderBufferInfo matrix{};
    matrix._name      = "g_TestElement";
    matrix._totalSize = 64;
    Util::addElementMember( matrix, "world", Util::kFloat4x4, 0 );
    Util::expectElementViolations( matrix, 0 );

    ShaderBufferInfo scalars{};
    scalars._name      = "g_TestElement";
    scalars._totalSize = 12; // 스칼라뿐이면 4 의 배수면 된다
    Util::addElementMember( scalars, "a", Util::kUint, 0 );
    Util::addElementMember( scalars, "b", Util::kBool, 4 );
    Util::addElementMember( scalars, "c", Util::kFloat, 8 );
    Util::expectElementViolations( scalars, 0 );
}

/**
 * @brief [ShaderBindingValidatorTest] 경계를 어긴 멤버마다, 그리고 크기가 정렬의 배수가 아닐 때 위반이다(DX 의 촘촘한 배치와 GL std430 이 달라지는 모양)
 */
SW_TEST_CASE( ShaderBindingValidatorTest, StructuredElementInvalidLayouts )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderBufferInfo misalignedVector3{};
    misalignedVector3._name      = "g_TestElement";
    misalignedVector3._totalSize = 16;
    Util::addElementMember( misalignedVector3, "scalar", Util::kFloat, 0 );
    Util::addElementMember( misalignedVector3, "vector3", Util::kFloat3, 4 );
    Util::expectElementViolations( misalignedVector3, 1 );

    ShaderBufferInfo misalignedPair{};
    misalignedPair._name      = "g_TestElement";
    misalignedPair._totalSize = 16;
    Util::addElementMember( misalignedPair, "pair", Util::kUint2, 4 );
    Util::expectElementViolations( misalignedPair, 1 );

    ShaderBufferInfo misalignedMatrix{};
    misalignedMatrix._name      = "g_TestElement";
    misalignedMatrix._totalSize = 80;
    Util::addElementMember( misalignedMatrix, "world", Util::kFloat4x4, 8 );
    Util::expectElementViolations( misalignedMatrix, 1 );

    ShaderBufferInfo sizeNotMultiple{};
    sizeNotMultiple._name      = "g_TestElement";
    sizeNotMultiple._totalSize = 20;
    Util::addElementMember( sizeNotMultiple, "vector4", Util::kFloat4, 0 );
    Util::addElementMember( sizeNotMultiple, "scalar", Util::kFloat, 16 );
    Util::expectElementViolations( sizeNotMultiple, 1 );

    ShaderBufferInfo both{};
    both._name      = "g_TestElement";
    both._totalSize = 52;
    Util::addElementMember( both, "scalar", Util::kFloat, 0 );
    Util::addElementMember( both, "vector4", Util::kFloat4, 4 );
    Util::expectElementViolations( both, 2 );
}

/**
 * @brief [ShaderBindingValidatorTest] C++ 원소 형식이 있는 구조 버퍼(g_SwDecals · g_SwLocalFogVolumes)는 stride 가 크기 표(shaderslot::kArrGPUStructSize, 공유 선언의 sizeof)와 다르면 위반이다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, StructuredElementKnownSize )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    ShaderBufferInfo fogVolume{};
    fogVolume._name      = shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::LocalFogVolumes];
    fogVolume._totalSize = sw::shaderslot::GPUStructSizeTestAccess::findBytes( fogVolume._name.c_str() );
    Util::addElementMember( fogVolume, "_worldToLocal", Util::kFloat4x4, 0 );
    Util::addElementMember( fogVolume, "_colorDensity", Util::kFloat4, 64 );
    Util::addElementMember( fogVolume, "_heightParams", Util::kFloat4, 80 );
    Util::addElementMember( fogVolume, "_screenRect", Util::kFloat4, 96 );
    Util::expectElementViolations( fogVolume, 0 );

    ShaderBufferInfo shortFogVolume = fogVolume;
    shortFogVolume._listVariable.pop_back(); // 셰이더에서만 칸 하나를 뺀 모양
    shortFogVolume._totalSize = fogVolume._totalSize - 16;
    Util::expectElementViolations( shortFogVolume, 1 );

    ShaderBufferInfo decal{};
    decal._name      = shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Decals];
    decal._totalSize = sw::shaderslot::GPUStructSizeTestAccess::findBytes( decal._name.c_str() ) + 16;
    Util::addElementMember( decal, "_worldToDecal", Util::kFloat4x4, 0 );
    Util::expectElementViolations( decal, 1 );
}

/**
 * @brief [ShaderBindingValidatorTest] C++ 크기 표(kArrGPUStructSize): 컴퓨트 상수 버퍼는 줄의 크기와 같아야 하고, 표에 없는 상수 버퍼 · 원소 구조체는 DX 에서 위반이다.
 *        기본형 원소($Element), 리플렉션 배치 줄(PassCB · g_SwMaterials), 루트 상수 블록은 묻지 않는다. SPIR-V 는 원소 크기만 본다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, GPUStructSizeTable )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    // 표의 (셰이더, 이름) 쌍은 겹치지 않는다(find 가 첫 줄만 돌려주므로 뒤 줄이 조용히 묻힌다)
    for ( const shaderslot::GPUStructSize& row : shaderslot::kArrGPUStructSize )
    {
        SW_EXPECT_TRUE( shaderslot::GPUStructSize::find( row._pShader, row._pName ) == &row );
    }
    SW_EXPECT_EQUAL( 0u, sw::shaderslot::GPUStructSizeTestAccess::findBytes( "g_TestUnknown" ) );
    SW_EXPECT_EQUAL( 0u, sw::shaderslot::GPUStructSizeTestAccess::findBytes( shaderslot::cbname::kPass ) );
    SW_EXPECT_EQUAL( 0u, sw::shaderslot::GPUStructSizeTestAccess::findBytes( shaderslot::cbname::kRootConstants ) ); // 루트 상수 줄은 셰이더를 함께 줘야 찾는다

    const auto makeBuffer = []( const utf8* pName, uint32 totalSize )
    {
        ShaderBufferInfo buffer{};
        buffer._name      = pName;
        buffer._totalSize = totalSize;
        Util::addElementMember( buffer, "_value", Util::kFloat4, 0 );
        return buffer;
    };
    // 상수 버퍼 하나만 든 리플렉션의 위반 수입니다. 예약 이름이면 그 백엔드의 계약 자리에 둔다(자리 규칙은 이 테스트가 보지 않는다).
    const auto validateBufferAlone = []( ShaderBufferInfo buffer, RHIBackend format )
    {
        for ( const ShaderBindingValidator::ReservedBinding& reserved : ShaderBindingValidator::getReservedBindings() )
        {
            if ( reserved._name != buffer._name )
                continue;
            const ShaderBindingValidator::ReservedBinding::Location& location = Util::getLocationOf( reserved, format );
            buffer._registerSpace                  = location._space;
            buffer._bindPoint                      = location._bind;
        }
        ShaderReflectionData reflection;
        reflection._listConstantBuffer.push_back( std::move( buffer ) );
        return ShaderBindingValidator::validate( reflection, format, "", "Test" );
    };
    const uint32 cullBytes = sw::shaderslot::GPUStructSizeTestAccess::findBytes( shaderslot::cbname::kCull );

    for ( const RHIBackend format : { RHIBackend::DirectX11, RHIBackend::DirectX12 } )
    {
        SW_EXPECT_EQUAL( 0u, validateBufferAlone( makeBuffer( shaderslot::cbname::kCull, cullBytes ), format ) );
        SW_EXPECT_EQUAL( 0u, validateBufferAlone( makeBuffer( shaderslot::cbname::kMaterial, 1024 ), format ) );       // 리플렉션 배치 줄은 크기를 묻지 않는다
        SW_EXPECT_EQUAL( 0u, validateBufferAlone( makeBuffer( shaderslot::cbname::kRootConstants, 1024 ), format ) );  // 셰이더 소스가 없으면 루트 상수 줄이 없다
        SW_EXPECT_EQUAL( 1u, validateBufferAlone( makeBuffer( shaderslot::cbname::kCull, cullBytes - 16 ), format ) ); // 셰이더에만 뷰 칸 하나를 뺀 모양
        SW_EXPECT_EQUAL( 1u, validateBufferAlone( makeBuffer( "g_TestParams", 16 ), format ) );
        SW_EXPECT_EQUAL( 1u, validateBufferAlone( makeBuffer( "$Globals", 16 ), format ) ); // C++ 가 채우지 않는 전역 변수
    }
    for ( const RHIBackend format : { RHIBackend::Vulkan, RHIBackend::OpenGL } )
    {
        SW_EXPECT_EQUAL( 0u, validateBufferAlone( makeBuffer( shaderslot::cbname::kCull, cullBytes - 16 ), format ) );
        SW_EXPECT_EQUAL( 0u, validateBufferAlone( makeBuffer( "g_TestParams", 16 ), format ) );
    }

    ShaderReflectionData exempt;
    exempt._listStructuredElement.push_back( makeBuffer( shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials], 1024 ) );
    ShaderBufferInfo scalar{};
    scalar._name      = "g_TestWords";
    scalar._totalSize = 4;
    Util::addElementMember( scalar, "$Element", Util::kUint, 0 );
    exempt._listStructuredElement.push_back( scalar );
    ShaderReflectionData wrongElement;
    wrongElement._listStructuredElement.push_back( makeBuffer( "g_VFXParticles", sw::shaderslot::GPUStructSizeTestAccess::findBytes( "g_VFXParticles" ) + 16 ) );
    for ( const RHIBackend format : Util::kArrFormat )
    {
        SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( exempt, format, "", "Test" ) );
        SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( wrongElement, format, "", "Test" ) );
    }
}

/**
 * @brief [ShaderBindingValidatorTest] 루트 상수 블록은 (셰이더, SwRootConstants) 줄과 견준다: 마지막 멤버의 끝이 줄의 바이트와 같으면 통과, 멤버 하나가 더하거나 빠지면 DX 에서 위반이다.
 *        줄이 없는 셰이더(데이터로 블록을 정하는 패스)는 묻지 않고, SPIR-V 는 보지 않는다
 */
SW_TEST_CASE( ShaderBindingValidatorTest, RootConstantSizeMatchesShaderRow )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );

    const utf8* const pShader = "engine/shaders/post/fsr1.hlsl";
    const uint32      bytes   = shaderslot::GPUStructSize::findBytes( pShader, shaderslot::cbname::kRootConstants );
    SW_REQUIRE_TRUE( bytes != 0 && bytes % sizeof( uint32 ) == 0 );
    // 블록을 dword 멤버로 채워 그 백엔드의 계약 자리에 둔 리플렉션입니다. cbuffer 크기는 16 바이트로 올린 값이라 판정이 보지 않는다.
    // Vulkan 은 푸시 상수라 CB 목록에 블록이 없고 끝 바이트만 나온다(ShaderReflectionUtilSPIRV 의 measurePushConstantBytes).
    const auto makeRoot = []( uint32 byteCount, RHIBackend format )
    {
        ShaderReflectionData reflection;
        if ( format == RHIBackend::Vulkan )
        {
            reflection._pushConstantBytes = byteCount;
            return reflection;
        }
        ShaderBufferInfo buffer{};
        buffer._name      = shaderslot::cbname::kRootConstants;
        buffer._totalSize = ( byteCount + 15u ) & ~15u;
        for ( const ShaderBindingValidator::ReservedBinding& reserved : ShaderBindingValidator::getReservedBindings() )
        {
            if ( reserved._name != buffer._name )
                continue;
            buffer._registerSpace = Util::getLocationOf( reserved, format )._space;
            buffer._bindPoint     = Util::getLocationOf( reserved, format )._bind;
        }
        for ( uint32 offset = 0; offset < byteCount; offset += sizeof( uint32 ) )
        {
            ShaderVariableInfo variable{};
            variable._name   = "g_TestRoot";
            variable._scalar = ShaderScalarType::Uint;
            variable._offset = offset;
            variable._size   = sizeof( uint32 );
            buffer._listVariable.push_back( variable );
        }
        reflection._listConstantBuffer.push_back( buffer );
        return reflection;
    };
    for ( const RHIBackend format : { RHIBackend::DirectX11, RHIBackend::DirectX12 } )
    {
        SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( makeRoot( bytes, format ), format, pShader, "Test" ) );
        SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( makeRoot( bytes + 4, format ), format, pShader, "Test" ) ); // 셰이더에만 멤버 하나를 더한 모양
        SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( makeRoot( bytes - 4, format ), format, pShader, "Test" ) ); // C++ 에만 칸이 남은 모양
        SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( makeRoot( bytes + 4, format ), format, "engine/shaders/compute_pass_test.hlsl", "Test" ) );
    }
    for ( const RHIBackend format : { RHIBackend::Vulkan, RHIBackend::OpenGL } )
    {
        SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( makeRoot( bytes + 4, format ), format, pShader, "Test" ) );
    }
}

/**
 * @brief [ShaderBindingValidatorTest] 단계 텍스처 단위 한도: 고정 칸 백엔드(GL)는 표의 한도를 넘는 텍스처 단위를 위반으로 세고, 결합 샘플러(같은 binding 의 텍스처 · 샘플러)와
 *        배열 원소를 단위로 센다. bindless 백엔드(DX12 · Vulkan)는 한도가 없다. 엔진 18 칸 + 머티리얼 16 칸을 다 쓰던 forward_lit 이 Mesa 에서 링크에 실패한 결함을 쿠킹에서 막는다.
 */
SW_TEST_CASE( ShaderBindingValidatorTest, StageTextureUnitLimit )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    SW_EXPECT_FALSE( ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend::DirectX12 ).has_value() );
    SW_EXPECT_FALSE( ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend::Vulkan ).has_value() );
    const optional<uint32> glLimit = ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend::OpenGL );
    SW_REQUIRE_TRUE( glLimit.has_value() );
    // 한 단계가 머티리얼 칸 전부와 엔진 칸 몇(그림자 · 접촉 그림자)을 함께 읽을 수 있어야 한다 — 장치 초기화는 이 한도보다 작은 드라이버를 거절한다.
    SW_EXPECT_TRUE( *glLimit > shaderslot::kMaterialTextureCount );
    SW_EXPECT_EQUAL( shaderslot::gl::kFragmentTextureUnitBudget, *glLimit ); // 장치 검사(validateTextureUnits)와 쿠킹 검사가 같은 Config 값이다

    const RHIBackend     format = RHIBackend::OpenGL;
    ShaderReflectionData atLimit;
    for ( uint32 unit = 0; unit < *glLimit; ++unit )
    {
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "g_TestTex%#", unit );
        Util::addResource( atLimit, name.c_str(), "Texture", 0, 100 + unit );
    }
    Util::addResource( atLimit, "g_TestTex0Sampler", "Sampler", 0, 100 );                        // 결합 샘플러 — 텍스처와 같은 단위
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( atLimit, format, "", "Test" ) ); // 같은 binding 충돌 하나뿐(한도 안)

    ShaderReflectionData overLimit = atLimit;
    Util::addResource( overLimit, "g_TestTexOver", "Texture", 0, 100 + *glLimit );
    SW_EXPECT_EQUAL( 2u, ShaderBindingValidator::validate( overLimit, format, "", "Test" ) ); // 충돌 하나 + 한도 하나

    ShaderReflectionData array;
    Util::addResource( array, "g_TestArray", "Texture", 0, 100, *glLimit + 1 ); // 배열은 원소마다 한 단위
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( array, format, "", "Test" ) );

    // WebGPU: 명세 기본 한도(16)가 계약이고 장치 검사(kStageTextureBudget)와 같은 값이다.
    const optional<uint32> wgpuLimit = ShaderBindingValidator::findStageTextureUnitLimit( RHIBackend::WebGPU );
    SW_REQUIRE_TRUE( wgpuLimit.has_value() );
    SW_EXPECT_EQUAL( shaderslot::wgpu::kStageTextureBudget, *wgpuLimit );
    SW_EXPECT_EQUAL( 16u, *wgpuLimit );

    // WGSL 은 텍스처와 샘플러를 따로 센다 — 텍스처가 한도를 채워도 샘플러는 단위를 늘리지 않는다.
    ShaderReflectionData separate;
    for ( uint32 unit = 0; unit < *wgpuLimit; ++unit )
    {
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "g_TestTex%#", unit );
        Util::addResource( separate, name.c_str(), "Texture", 0, 100 + unit );
    }
    Util::addResource( separate, "g_TestSampler", "Sampler", 0, 200 ); // 텍스처와 겹치지 않는 자리
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( separate, RHIBackend::WebGPU, "", "Test" ) );
}

/**
 * @brief [ShaderBindingValidatorTest] 단계 저장 버퍼 한도: WebGPU 는 읽기 · 쓰기 구조 버퍼를 합쳐 표의 한도(명세 기본 maxStorageBuffersPerShaderStage 8)까지 받고, 넘으면 위반 하나다.
 *        배열은 원소마다 센다. 다른 형식은 한도가 없다. 컴퓨트 칸 전부(t0..t3 · u0..u3)를 쓰는 컬링이 꼭 맞는 값이다.
 */
SW_TEST_CASE( ShaderBindingValidatorTest, StageStorageBufferLimit )
{
    using Util = ShaderBindingValidatorTestUtil;
    SW_EXPECT_LOG( Util::kViolationLogID );
    for ( const RHIBackend format : Util::kArrFormat )
    {
        SW_EXPECT_FALSE( ShaderBindingValidator::findStageStorageBufferLimit( format ).has_value() );
    }
    const RHIBackend       format = RHIBackend::WebGPU;
    const optional<uint32> limit  = ShaderBindingValidator::findStageStorageBufferLimit( format );
    SW_REQUIRE_TRUE( limit.has_value() );
    SW_EXPECT_EQUAL( shaderslot::wgpu::kStageStorageBufferBudget, *limit ); // 장치 검사와 쿠킹 검사가 같은 Config 값이다
    SW_EXPECT_EQUAL( 8u, *limit );

    ShaderReflectionData atLimit;
    for ( uint32 slot = 0; slot < shaderslot::kComputeSRVSlotCount; ++slot )
    {
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "g_TestRead%#", slot );
        Util::addResource( atLimit, name.c_str(), "StructuredBuffer", 0, slot );
    }
    for ( uint32 slot = 0; slot < shaderslot::kComputeShaderUAVSlotCount; ++slot )
    {
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "g_TestWrite%#", slot );
        Util::addResource( atLimit, name.c_str(), "RWStructuredBuffer", 0, slot );
    }
    SW_REQUIRE_EQUAL( 8u, static_cast<uint32>( atLimit._listResource.size() ) );
    SW_EXPECT_EQUAL( 0u, ShaderBindingValidator::validate( atLimit, format, "", "Test" ) );

    ShaderReflectionData overLimit = atLimit;
    Util::addResource( overLimit, "g_TestReadOver", "StructuredBuffer", 0, 40 );
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( overLimit, format, "", "Test" ) );

    ShaderReflectionData array;
    Util::addResource( array, "g_TestArray", "StructuredBuffer", 0, 40, *limit + 1 ); // 배열은 원소마다 하나
    SW_EXPECT_EQUAL( 1u, ShaderBindingValidator::validate( array, format, "", "Test" ) );
}

SW_TEST_FILE_END()
