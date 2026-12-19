#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

#include "Framework/TestCaseRegistration.h"

#include <cstring>

SW_TEST_FILE_BEGIN( TestShaderReflectionSPIRV )

// ShaderReflectionSPIRVTest — SPIR-V 리플렉션: 손으로 지은 모듈에서 cbuffer 멤버 이름 · 오프셋 · 타입(정사각 아닌 행렬 포함), 깨진 길이 · 고리 진 타입에서도 멈추지 않기(nogpu).

using namespace sw;

namespace
{
    /** @brief 열거 번호를 명령 피연산자 낱말로 씁니다. */
    template <typename TEnum>
    constexpr uint32 word( TEnum value )
    {
        return static_cast<uint32>( value );
    }

    /** @brief SPIR-V 워드를 명령어 단위로 쌓습니다(헤더 다섯 워드로 시작한다). */
    struct SPIRVBuilder
    {
        vector<uint32> _listWord{ ShaderReflectionUtil::kSPIRVMagic, 0x00010000u, 0u, 100u, 0u };

        void add( SPIRVOp opcode, std::initializer_list<uint32> listOperand )
        {
            _listWord.push_back( ( static_cast<uint32>( listOperand.size() + 1 ) << 16 ) | word( opcode ) );
            _listWord.insert( _listWord.end(), listOperand.begin(), listOperand.end() );
        }

        /** @brief 이름 명령어(OpName · OpMemberName)입니다 — 글은 널 끝 · 4 바이트 채움이다. */
        void addName( SPIRVOp opcode, std::initializer_list<uint32> listOperand, const utf8* pName )
        {
            const size_t   length = StringUtil::strlen( pName ) + 1;
            vector<uint32> listText( ( length + 3 ) / 4, 0u );
            std::memcpy( listText.data(), pName, length );
            _listWord.push_back( ( static_cast<uint32>( listOperand.size() + listText.size() + 1 ) << 16 ) | word( opcode ) );
            _listWord.insert( _listWord.end(), listOperand.begin(), listOperand.end() );
            _listWord.insert( _listWord.end(), listText.begin(), listText.end() );
        }

        vector<uint8> toBytes() const
        {
            vector<uint8> bytes( _listWord.size() * 4 );
            std::memcpy( bytes.data(), _listWord.data(), bytes.size() );
            return bytes;
        }
    };

    /** @brief `cbuffer Params { float4x3 world; float3 tint; }`(binding 2, set 1)을 담은 모듈입니다. 행렬은 DXC 처럼 float3 열 4 개다. */
    SPIRVBuilder makeConstantBufferModule()
    {
        enum : uint32
        {
            kFloat = 1,
            kFloat3,
            kMatrix,
            kBlock,
            kPointer,
            kVariable
        };
        SPIRVBuilder builder;
        builder.addName( SPIRVOp::Name, { kVariable }, "Params" );
        builder.addName( SPIRVOp::MemberName, { kBlock, 0 }, "world" );
        builder.addName( SPIRVOp::MemberName, { kBlock, 1 }, "tint" );
        builder.add( SPIRVOp::Decorate, { kVariable, word( SPIRVDecoration::Binding ), 2 } );
        builder.add( SPIRVOp::Decorate, { kVariable, word( SPIRVDecoration::DescriptorSet ), 1 } );
        builder.add( SPIRVOp::MemberDecorate, { kBlock, 0, word( SPIRVDecoration::Offset ), 0 } );
        builder.add( SPIRVOp::MemberDecorate, { kBlock, 1, word( SPIRVDecoration::Offset ), 64 } );
        builder.add( SPIRVOp::TypeFloat, { kFloat, 32 } );
        builder.add( SPIRVOp::TypeVector, { kFloat3, kFloat, 3 } );
        builder.add( SPIRVOp::TypeMatrix, { kMatrix, kFloat3, 4 } );
        builder.add( SPIRVOp::TypeStruct, { kBlock, kMatrix, kFloat3 } );
        builder.add( SPIRVOp::TypePointer, { kPointer, word( SPIRVStorageClass::Uniform ), kBlock } );
        builder.add( SPIRVOp::Variable, { kPointer, kVariable, word( SPIRVStorageClass::Uniform ) } );
        return builder;
    }
} // namespace

/**
 * @brief [ShaderReflectionSPIRVTest] cbuffer 의 이름 · 자리 · 멤버 오프셋 · 타입을 읽는다 — 정사각이 아닌 행렬은 DX 리플렉터와 같은 `Float{행}x{열}` 이다
 * @details 예전에는 열 수를 두 번 써 HLSL `float4x3`(DXC 가 float3 열 4 개로 낸다)을 `Float4x4` 로 불렀다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, ReadsConstantBufferLayout )
{
    const expected<ShaderReflectionData> reflected = ShaderReflectionUtil::reflectSPIRV( makeConstantBufferModule().toBytes() );
    SW_REQUIRE_TRUE( reflected.has_value() );
    const ShaderReflectionData& data = *reflected;
    SW_REQUIRE_EQUAL( size_t( 1 ), data._listConstantBuffer.size() );
    const ShaderBufferInfo& buffer = data._listConstantBuffer[0];
    SW_EXPECT_EQUAL( string( "Params" ), buffer._name );
    SW_EXPECT_EQUAL( 1u, buffer._registerSpace );
    SW_EXPECT_EQUAL( 2u, buffer._bindPoint );
    SW_REQUIRE_EQUAL( size_t( 2 ), buffer._listVariable.size() );
    SW_EXPECT_EQUAL( string( "world" ), buffer._listVariable[0]._name );
    SW_EXPECT_TRUE( buffer._listVariable[0]._scalar == ShaderScalarKind::Float );
    SW_EXPECT_EQUAL( uint32( 4 ), uint32( buffer._listVariable[0]._rows ) ); // HLSL float4x3: 행 4, 열 3
    SW_EXPECT_EQUAL( uint32( 3 ), uint32( buffer._listVariable[0]._columns ) );
    SW_EXPECT_EQUAL( string( "Float4x3" ), buffer._listVariable[0].describeType() );
    SW_EXPECT_EQUAL( string( "tint" ), buffer._listVariable[1]._name );
    SW_EXPECT_TRUE( buffer._listVariable[1]._scalar == ShaderScalarKind::Float );
    SW_EXPECT_EQUAL( uint32( 1 ), uint32( buffer._listVariable[1]._rows ) );
    SW_EXPECT_EQUAL( uint32( 3 ), uint32( buffer._listVariable[1]._columns ) );
    SW_EXPECT_EQUAL( 64u, buffer._listVariable[1]._offset );
    SW_EXPECT_EQUAL( 0u, buffer._totalSize % 256u ); // 256 바이트로 맞춘다
    SW_REQUIRE_EQUAL( size_t( 1 ), data._listResource.size() );
    SW_EXPECT_TRUE( data._listResource[0]._kind == ShaderBindingKind::ConstantBuffer );
}

/** @brief [ShaderReflectionSPIRVTest] 길이가 모듈 끝을 넘는 명령어 · 고리 진 타입(벡터의 성분이 자기 자신)에서도 멈추지 않고 읽은 데까지 답한다 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, MalformedModulesDoNotHang )
{
    SPIRVBuilder cyclic = makeConstantBufferModule();
    cyclic.add( SPIRVOp::TypeVector, { 3, 3, 2 } ); // 열 타입을 자기 성분을 가리키는 벡터로 덮는다
    const expected<ShaderReflectionData> cyclicData = ShaderReflectionUtil::reflectSPIRV( cyclic.toBytes() );
    SW_REQUIRE_TRUE( cyclicData.has_value() );
    SW_EXPECT_EQUAL( size_t( 1 ), cyclicData->_listConstantBuffer.size() ); // 재귀가 스택을 넘기지 않는다

    SPIRVBuilder truncated = makeConstantBufferModule();
    truncated._listWord.push_back( ( 50u << 16 ) | word( SPIRVOp::TypeStruct ) ); // 모듈 끝을 넘는 길이
    const expected<ShaderReflectionData> truncatedData = ShaderReflectionUtil::reflectSPIRV( truncated.toBytes() );
    SW_REQUIRE_TRUE( truncatedData.has_value() );
    SW_EXPECT_EQUAL( size_t( 1 ), truncatedData->_listConstantBuffer.size() ); // 앞까지 읽은 표로 답한다

    // 읽을 수 없는 모듈은 빈 결과가 아니라 오류다 — 빈 레이아웃으로 PSO 가 서면 슬롯이 조용히 빠진다.
    vector<uint8> badMagic = makeConstantBufferModule().toBytes();
    badMagic[0]            = 0;
    SW_EXPECT_FALSE( ShaderReflectionUtil::reflectSPIRV( badMagic ).has_value() );
    SW_EXPECT_FALSE( ShaderReflectionUtil::reflectSPIRV( vector<uint8>( 18, 0 ) ).has_value() );
}

/**
 * @brief [ShaderReflectionSPIRVTest] 빈 바이트코드 · 모르는 형식은 `reflect` 가 오류로 돌려준다
 * @details 변이: 옛 빈 결과 반환으로 되돌리면 `has_value()` 가 참이라 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, ReflectFailsInsteadOfReturningEmpty )
{
    SW_EXPECT_FALSE( ShaderReflectionData::reflect( vector<uint8>{}, RHIBackend::Vulkan ).has_value() );
    SW_EXPECT_FALSE( ShaderReflectionData::reflect( vector<uint8>( 64, 0 ), RHIBackend::WebGPU ).has_value() );
    SW_EXPECT_FALSE( ShaderReflectionData::reflect( vector<uint8>( 64, 0 ), RHIBackend::Count ).has_value() );
    SW_EXPECT_TRUE( ShaderReflectionData::reflect( makeConstantBufferModule().toBytes(), RHIBackend::Vulkan ).has_value() );
}

/**
 * @brief [ShaderReflectionSPIRVTest] 컴퓨트의 스레드 그룹 크기는 OpExecutionMode LocalSize 다 — 없는 모듈(다른 스테이지)은 0 이다
 * @details 변이: LocalSize 를 읽지 않으면 첫 단언이, 실행 모드 번호를 보지 않으면(다른 모드의 피연산자를 읽으면) 둘째 단언이 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, ReadsComputeThreadGroupSize )
{
    SPIRVBuilder compute = makeConstantBufferModule();
    compute.add( SPIRVOp::ExecutionMode, { 50u, word( SPIRVExecutionMode::LocalSize ), 8u, 4u, 2u } );
    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( compute.toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflected.has_value() );
    SW_EXPECT_TRUE( reflected->_groupSize._x == 8u && reflected->_groupSize._y == 4u && reflected->_groupSize._z == 2u );

    SPIRVBuilder pixel = makeConstantBufferModule();
    pixel.add( SPIRVOp::ExecutionMode, { 50u, word( SPIRVExecutionMode::OriginUpperLeft ) } );
    const expected<ShaderReflectionData> reflectedPixel = ShaderReflectionData::reflect( pixel.toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflectedPixel.has_value() );
    SW_EXPECT_FALSE( reflectedPixel->_groupSize.isValid() );
}

/**
 * @brief [ShaderReflectionSPIRVTest] groupshared 바이트는 Workgroup 변수의 합이다 — 배열 길이 × 원소, 구조체는 멤버 합이고 다른 저장 클래스는 세지 않는다
 * @details `groupshared uint a[512]; groupshared struct { float4 c; uint n; } s;` 는 2048 + 20 바이트다. 변이: 저장 클래스를 보지 않으면 cbuffer 까지 세고,
 *          배열 길이를 곱하지 않으면 합이 달라 첫 단언이 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, SumsWorkgroupVariableBytes )
{
    enum : uint32
    {
        kUint = 100,
        kFloat,
        kFloat4,
        kLength,
        kArray,
        kStruct,
        kArrayPointer,
        kStructPointer,
        kArrayVariable,
        kStructVariable
    };
    SPIRVBuilder compute = makeConstantBufferModule();
    compute.add( SPIRVOp::TypeInt, { kUint, 32u, 0u } );
    compute.add( SPIRVOp::TypeFloat, { kFloat, 32u } );
    compute.add( SPIRVOp::TypeVector, { kFloat4, kFloat, 4u } );
    compute.add( SPIRVOp::Constant, { kUint, kLength, 512u } );
    compute.add( SPIRVOp::TypeArray, { kArray, kUint, kLength } );
    compute.add( SPIRVOp::TypeStruct, { kStruct, kFloat4, kUint } );
    compute.add( SPIRVOp::TypePointer, { kArrayPointer, word( SPIRVStorageClass::Workgroup ), kArray } );
    compute.add( SPIRVOp::TypePointer, { kStructPointer, word( SPIRVStorageClass::Workgroup ), kStruct } );
    compute.add( SPIRVOp::Variable, { kArrayPointer, kArrayVariable, word( SPIRVStorageClass::Workgroup ) } );
    compute.add( SPIRVOp::Variable, { kStructPointer, kStructVariable, word( SPIRVStorageClass::Workgroup ) } );
    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( compute.toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflected.has_value() );
    SW_EXPECT_EQUAL( 2068u, reflected->_groupSharedBytes );

    const expected<ShaderReflectionData> reflectedPlain = ShaderReflectionData::reflect( makeConstantBufferModule().toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflectedPlain.has_value() );
    SW_EXPECT_EQUAL( 0u, reflectedPlain->_groupSharedBytes );
}

/**
 * @brief [ShaderReflectionSPIRVTest] Vulkan 루트 상수(푸시 상수 블록)의 바이트는 마지막 멤버 끝이고, 바인딩 자리가 없어 CB · 리소스 목록에 들지 않는다
 * @details `[[vk::push_constant]] ConstantBuffer<{ uint g_Count; uint g_Slot; }>`(오프셋 0 · 8)은 12 바이트다. 변이: PushConstant 를 보지 않으면 0 이 나와 첫 단언이,
 *          블록을 CB 목록에 넣으면 둘째 단언이 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, ReadsPushConstantBlockEnd )
{
    enum : uint32
    {
        kUint = 100,
        kBlock,
        kPointer,
        kVariable
    };
    SPIRVBuilder module = makeConstantBufferModule();
    module.addName( SPIRVOp::Name, { kVariable }, "SwRootConstants" );
    module.add( SPIRVOp::MemberDecorate, { kBlock, 0, word( SPIRVDecoration::Offset ), 0 } );
    module.add( SPIRVOp::MemberDecorate, { kBlock, 1, word( SPIRVDecoration::Offset ), 8 } );
    module.add( SPIRVOp::TypeInt, { kUint, 32u, 0u } );
    module.add( SPIRVOp::TypeStruct, { kBlock, kUint, kUint } );
    module.add( SPIRVOp::TypePointer, { kPointer, word( SPIRVStorageClass::PushConstant ), kBlock } );
    module.add( SPIRVOp::Variable, { kPointer, kVariable, word( SPIRVStorageClass::PushConstant ) } );
    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( module.toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflected.has_value() );
    SW_EXPECT_EQUAL( 12u, reflected->findRootConstantBytes() );
    SW_EXPECT_EQUAL( size_t( 1 ), reflected->_listConstantBuffer.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), reflected->_listResource.size() );

    const expected<ShaderReflectionData> reflectedPlain = ShaderReflectionData::reflect( makeConstantBufferModule().toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflectedPlain.has_value() );
    SW_EXPECT_EQUAL( 0u, reflectedPlain->findRootConstantBytes() );
}

/**
 * @brief [ShaderReflectionSPIRVTest] 두 언어 공유 구조체 하나로 감싼 루트 상수 블록(`{ RootData g_Root; }`)도 바이트는 안쪽 마지막 멤버 끝이다
 * @details 안쪽 구조체 `{ uint; uint; uint; }`(오프셋 0 · 4 · 8)는 12 바이트다. 변이: 푸시 상수 블록을 한 겹 벗기지 않으면 구조체 멤버 크기가 0 이라 0 이 나와 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, ReadsWrappedPushConstantBlockEnd )
{
    enum : uint32
    {
        kUint = 100,
        kInner,
        kBlock,
        kPointer,
        kVariable
    };
    SPIRVBuilder module = makeConstantBufferModule();
    module.add( SPIRVOp::MemberDecorate, { kInner, 0, word( SPIRVDecoration::Offset ), 0 } );
    module.add( SPIRVOp::MemberDecorate, { kInner, 1, word( SPIRVDecoration::Offset ), 4 } );
    module.add( SPIRVOp::MemberDecorate, { kInner, 2, word( SPIRVDecoration::Offset ), 8 } );
    module.add( SPIRVOp::MemberDecorate, { kBlock, 0, word( SPIRVDecoration::Offset ), 0 } );
    module.add( SPIRVOp::TypeInt, { kUint, 32u, 0u } );
    module.add( SPIRVOp::TypeStruct, { kInner, kUint, kUint, kUint } );
    module.add( SPIRVOp::TypeStruct, { kBlock, kInner } );
    module.add( SPIRVOp::TypePointer, { kPointer, word( SPIRVStorageClass::PushConstant ), kBlock } );
    module.add( SPIRVOp::Variable, { kPointer, kVariable, word( SPIRVStorageClass::PushConstant ) } );
    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( module.toBytes(), RHIBackend::Vulkan );
    SW_REQUIRE_TRUE( reflected.has_value() );
    SW_EXPECT_EQUAL( 12u, reflected->findRootConstantBytes() );
}

namespace
{
    /** @brief 진입점 하나(@p executionModel)와 저장 클래스 @p storageClass 의 uint 변수 하나에 쓰는 모듈입니다. @p bBufferBlock 이면 Uniform + BufferBlock 구조체 배열(옛 SSBO)이다. */
    SPIRVBuilder makeStoreModule( SPIRVExecutionModel executionModel, SPIRVStorageClass storageClass, bool bBufferBlock )
    {
        enum : uint32
        {
            kUint = 1,
            kStruct,
            kArray,
            kPointer,
            kElementPointer,
            kVariable,
            kChain,
            kZero,
            kEntry
        };
        SPIRVBuilder module;
        module.add( SPIRVOp::Capability, { 1u } ); // Shader — 장치 기능이 없다
        module.add( SPIRVOp::EntryPoint, { word( executionModel ), kEntry } );
        if ( bBufferBlock )
            module.add( SPIRVOp::Decorate, { kStruct, word( SPIRVDecoration::BufferBlock ) } );
        module.add( SPIRVOp::TypeInt, { kUint, 32u, 0u } );
        module.add( SPIRVOp::TypeStruct, { kStruct, kUint } );
        module.add( SPIRVOp::TypeRuntimeArray, { kArray, kStruct } );
        module.add( SPIRVOp::TypePointer, { kPointer, word( storageClass ), bBufferBlock ? kArray : kStruct } );
        module.add( SPIRVOp::TypePointer, { kElementPointer, word( storageClass ), kUint } );
        module.add( SPIRVOp::Constant, { kUint, kZero, 0u } );
        module.add( SPIRVOp::Variable, { kPointer, kVariable, word( storageClass ) } );
        module.add( SPIRVOp::AccessChain, { kElementPointer, kChain, kVariable, kZero } );
        module.add( SPIRVOp::Store, { kChain, kZero } );
        return module;
    }
} // namespace

/**
 * @brief [ShaderReflectionSPIRVTest] OpCapability 는 Vulkan 장치 기능 비트로 옮기고, 장치 기능이 없는 capability(Shader)는 비트가 없다. 모듈이 아니면 0 이다
 * @details 변이: capability 표에서 Geometry 줄을 빼면 첫 단언이, 큐브 배열 두 capability 를 다른 기능으로 짝지으면 둘째 단언이 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, CapabilitiesBecomeDeviceFeatures )
{
    SPIRVBuilder module;
    module.add( SPIRVOp::Capability, { 1u } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::Geometry ) } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::SampledCubeArray ) } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::StorageImageWriteWithoutFormat ) } );
    const RHIDeviceFeatureMask features = ShaderReflectionUtil::findSPIRVDeviceFeatures( module.toBytes() );
    SW_EXPECT_EQUAL( RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderGeometry ) | RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderImageCubeArray ) |
                         RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderStorageImageWriteNoFormat ),
                     features );
    SW_EXPECT_EQUAL( RHIDeviceFeatureMask{ 0 }, ShaderReflectionUtil::findSPIRVDeviceFeatures( vector<uint8>( 18, 0 ) ) );
}

/**
 * @brief [ShaderReflectionSPIRVTest] Vulkan 1.1 · 1.2 기능 구조체가 켜는 capability 도 장치 기능 비트로 옮기고, 1.2 코어인 ShaderNonUniform 은 비트가 없다
 * @details DXC 가 bindless · 16 비트 형식 · SV_StartInstanceLocation 으로 내는 것들이다. 변이: 표에서 DrawParameters 줄을 빼면 단언이 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, Vulkan1xCapabilitiesBecomeDeviceFeatures )
{
    constexpr uint32 kCapabilityShaderNonUniform = 5301u;
    SPIRVBuilder     module;
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::DrawParameters ) } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::Float16 ) } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::RuntimeDescriptorArray ) } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::SampledImageArrayNonUniformIndexing ) } );
    module.add( SPIRVOp::Capability, { word( SPIRVCapability::Int64Atomics ) } );
    module.add( SPIRVOp::Capability, { kCapabilityShaderNonUniform } );
    const RHIDeviceFeatureMask expected = RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderDrawParameters ) | RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderFloat16 ) |
                                          RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::RuntimeDescriptorArray ) | RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::SampledImageArrayNonUniformIndexing ) |
                                          RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderInt64Atomics );
    SW_EXPECT_EQUAL( expected, ShaderReflectionUtil::findSPIRVDeviceFeatures( module.toBytes() ) );
}

/**
 * @brief [ShaderReflectionSPIRVTest] 저장 버퍼(StorageBuffer · Uniform + BufferBlock)에 쓰는 단계는 그 실행 모델의 쓰기 기능을 요구하고, 함수 지역 변수 쓰기는 아니다
 * @details 변이: 접근 사슬을 따라가지 않으면 모든 쓰기를 놓쳐 첫 단언이, BufferBlock 을 보지 않으면 셋째 단언이, 저장 클래스를 보지 않으면 넷째 단언이 진다.
 */
SW_TEST_CASE( ShaderReflectionSPIRVTest, StorageWritesNeedStageStoreFeature )
{
    constexpr SPIRVExecutionModel kFragment             = SPIRVExecutionModel::Fragment;
    constexpr SPIRVStorageClass   kStorageClassFunction = static_cast<SPIRVStorageClass>( 7u );
    const RHIDeviceFeatureMask    fragmentStores        = RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::FragmentStores );
    const RHIDeviceFeatureMask    vertexStores          = RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::VertexPipelineStores );
    SW_EXPECT_EQUAL( fragmentStores, ShaderReflectionUtil::findSPIRVDeviceFeatures( makeStoreModule( kFragment, SPIRVStorageClass::StorageBuffer, false ).toBytes() ) );
    SW_EXPECT_EQUAL( vertexStores, ShaderReflectionUtil::findSPIRVDeviceFeatures( makeStoreModule( SPIRVExecutionModel::Vertex, SPIRVStorageClass::StorageBuffer, false ).toBytes() ) );
    SW_EXPECT_EQUAL( fragmentStores, ShaderReflectionUtil::findSPIRVDeviceFeatures( makeStoreModule( kFragment, SPIRVStorageClass::Uniform, true ).toBytes() ) );
    constexpr RHIDeviceFeatureMask kNone{ 0 };
    SW_EXPECT_EQUAL( kNone, ShaderReflectionUtil::findSPIRVDeviceFeatures( makeStoreModule( kFragment, kStorageClassFunction, false ).toBytes() ) );
    SW_EXPECT_EQUAL( kNone, ShaderReflectionUtil::findSPIRVDeviceFeatures( makeStoreModule( kFragment, SPIRVStorageClass::Uniform, false ).toBytes() ) );                                    // 상수 버퍼는 쓸 수 없다
    SW_EXPECT_EQUAL( kNone, ShaderReflectionUtil::findSPIRVDeviceFeatures( makeStoreModule( static_cast<SPIRVExecutionModel>( 5u ), SPIRVStorageClass::StorageBuffer, false ).toBytes() ) ); // 컴퓨트는 기능이 없다
}

SW_TEST_FILE_END()
