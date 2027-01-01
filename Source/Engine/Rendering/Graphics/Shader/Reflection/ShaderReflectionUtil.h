/**
 * @file ShaderReflectionUtil.h
 * @brief ShaderReflectionData 포맷별 TU 가 함께 쓰는 선언과, SPIR-V 명세의 번호(연산 · 실행 모드 · capability · 장식 · 실행 모델 · 저장 클래스 · 내장 변수)입니다.
 * @details SPIR-V 번호는 리플렉션과 GL 패치(`SPIRVOpenGLPatch`)가 같은 목록을 본다. 값은 Khronos SPIR-V 명세(spirv.core.grammar.json)의 것이므로 바꾸지 않는다.
 *          묶음마다 열거 하나라 장식 번호를 연산 자리에 넣는 실수를 형식이 막는다(SPIRV-Headers `spv::Op` · `spv::Decoration` 과 같은 나눔).
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/RHIDeviceFeatureTable.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    enum class RHIBackend : uint32;

    /** @brief SPIR-V 연산 번호입니다(명령 첫 낱말의 하위 16 비트). */
    ENUM()
    enum class SPIRVOp : uint32
    {
        SourceContinued      = 2u,
        Source               = 3u,
        SourceExtension      = 4u,
        Name                 = 5u,
        MemberName           = 6u,
        String               = 7u,
        Extension            = 10u,
        ExtInstImport        = 11u,
        MemoryModel          = 14u,
        EntryPoint           = 15u,
        ExecutionMode        = 16u,
        Capability           = 17u,
        TypeBool             = 20u,
        TypeInt              = 21u,
        TypeFloat            = 22u,
        TypeVector           = 23u,
        TypeMatrix           = 24u,
        TypeImage            = 25u,
        TypeSampler          = 26u,
        TypeSampledImage     = 27u,
        TypeArray            = 28u,
        TypeRuntimeArray     = 29u,
        TypeStruct           = 30u,
        TypePointer          = 32u,
        Constant             = 43u,
        Variable             = 59u,
        ImageTexelPointer    = 60u,
        Load                 = 61u,
        Store                = 62u,
        AccessChain          = 65u,
        InBoundsAccessChain  = 66u,
        PtrAccessChain       = 67u,
        Decorate             = 71u,
        MemberDecorate       = 72u,
        CopyObject           = 83u,
        ImageRead            = 98u,
        ImageWrite           = 99u,
        AtomicLoad           = 227u,
        AtomicStore          = 228u,
        AtomicExchange       = 229u, ///< 229(Exchange) ~ 242(Xor) 는 모두 (결과 타입, 결과, 포인터, …) 꼴이다
        AtomicXor            = 242u,
        AtomicFlagTestAndSet = 318u,
        AtomicFlagClear      = 319u,
        ModuleProcessed      = 330u,
        ExecutionModeID      = 331u,
        AtomicFMinEXT        = 5614u,
        AtomicFMaxEXT        = 5615u,
        AtomicFAddEXT        = 6035u,
    };

    /** @brief OpExecutionMode 의 모드 번호입니다. */
    ENUM()
    enum class SPIRVExecutionMode : uint32
    {
        OriginUpperLeft = 7u,
        OriginLowerLeft = 8u,
        LocalSize       = 17u,
    };

    /** @brief Capability 번호입니다(OpCapability 의 피연산자). 장치 기능이 필요한 것만 둔다(Vulkan 명세 부록 "SPIR-V Capabilities"). */
    ENUM()
    enum class SPIRVCapability : uint32
    {
        Geometry                                  = 2u,
        Tessellation                              = 3u,
        Float16                                   = 9u, ///< 여기부터 Vulkan 1.1 · 1.2 기능 구조체가 켜는 것이 섞인다(SPIRV-Headers unified1/spirv.hpp 의 값)
        Float64                                   = 10u,
        Int64                                     = 11u,
        Int64Atomics                              = 12u,
        Int16                                     = 22u,
        TessellationPointSize                     = 23u,
        GeometryPointSize                         = 24u,
        ImageGatherExtended                       = 25u,
        StorageImageMultisample                   = 27u,
        ClipDistance                              = 32u,
        CullDistance                              = 33u,
        ImageCubeArray                            = 34u,
        SampleRateShading                         = 35u,
        Int8                                      = 39u,
        MinLOD                                    = 42u,
        SampledCubeArray                          = 45u,
        StorageImageReadWithoutFormat             = 55u,
        StorageImageWriteWithoutFormat            = 56u,
        MultiViewport                             = 57u,
        ShaderLayer                               = 69u,
        ShaderViewportIndex                       = 70u,
        DrawParameters                            = 4427u,
        StorageBuffer16BitAccess                  = 4433u,
        UniformAndStorageBuffer16BitAccess        = 4434u,
        StoragePushConstant16                     = 4435u,
        StorageInputOutput16                      = 4436u,
        MultiView                                 = 4439u,
        VariablePointersStorageBuffer             = 4441u,
        VariablePointers                          = 4442u,
        StorageBuffer8BitAccess                   = 4448u,
        UniformAndStorageBuffer8BitAccess         = 4449u,
        StoragePushConstant8                      = 4450u,
        RuntimeDescriptorArray                    = 5302u,
        UniformBufferArrayNonUniformIndexing      = 5306u,
        SampledImageArrayNonUniformIndexing       = 5307u,
        StorageBufferArrayNonUniformIndexing      = 5308u,
        StorageImageArrayNonUniformIndexing       = 5309u,
        UniformTexelBufferArrayNonUniformIndexing = 5311u,
        StorageTexelBufferArrayNonUniformIndexing = 5312u,
        VulkanMemoryModel                         = 5345u,
        VulkanMemoryModelDeviceScope              = 5346u,
        PhysicalStorageBufferAddresses            = 5347u,
    };

    /** @brief 장식 번호입니다(OpDecorate · OpMemberDecorate 의 피연산자). */
    ENUM()
    enum class SPIRVDecoration : uint32
    {
        BufferBlock   = 3u, ///< SPIR-V 1.3 이하: Uniform 클래스 + BufferBlock = SSBO 다
        ArrayStride   = 6u,
        BuiltIn       = 11u,
        NonWritable   = 24u,
        NonReadable   = 25u,
        Location      = 30u,
        Binding       = 33u,
        DescriptorSet = 34u,
        Offset        = 35u,
    };

    /** @brief 진입점의 실행 모델 번호입니다(OpEntryPoint 의 첫 피연산자). */
    ENUM()
    enum class SPIRVExecutionModel : uint32
    {
        Vertex   = 0u,
        Geometry = 3u, ///< 1(TessellationControl) · 2(TessellationEvaluation) 도 정점 파이프라인 단계다
        Fragment = 4u,
    };

    /** @brief 저장 클래스 번호입니다(OpTypePointer · OpVariable 의 피연산자). */
    ENUM()
    enum class SPIRVStorageClass : uint32
    {
        UniformConstant = 0u,
        Input           = 1u,
        Uniform         = 2u,
        Workgroup       = 4u, ///< HLSL groupshared
        PushConstant    = 9u, ///< HLSL `[[vk::push_constant]]`
        StorageBuffer   = 12u,
    };

    /** @brief 내장 변수 번호입니다(BuiltIn 장식의 피연산자). */
    ENUM()
    enum class SPIRVBuiltIn : uint32
    {
        VertexID      = 5u,
        InstanceID    = 6u,
        VertexIndex   = 42u,
        InstanceIndex = 43u,
    };

    /** @brief 백엔드별 셰이더 리플렉션입니다. */
    struct ShaderReflectionUtil
    {
        static constexpr uint32 kSPIRVMagic       = 0x07230203u; ///< SPIR-V 모듈 첫 낱말
        static constexpr size_t kSPIRVHeaderWords = 5;           ///< 모듈 머리 다섯 낱말(매직 · 판 · 생성기 · 번호 상한 · 예약)

        /** @brief 크기가 머리 이상 · 낱말 경계이고 매직이 맞으면 모듈의 낱말 수, 아니면 0 입니다. 리플렉션 · 기능 판정 · GL 패치가 함께 쓰는 머리 검사입니다. */
        [[nodiscard]] static size_t getValidSPIRVWordCount( const vector<uint8>& bytecode );

        /**
         * @brief 머리 뒤의 명령마다 @p visit( 명령 첫 낱말 포인터, 낱말 수, 연산 ) 을 부릅니다. @p TWord 는 `uint32`(고치는 쪽) 나 `const uint32` 입니다.
         * @return 길이가 깨진 명령을 만나 멈췄으면 false 입니다(그 앞까지는 불렀다).
         */
        template <typename TWord, typename TVisit>
        [[nodiscard]] static bool forEachSPIRVInstruction( TWord* pWords, size_t wordCount, TVisit&& visit )
        {
            size_t offset = kSPIRVHeaderWords;
            while ( offset < wordCount )
            {
                // 명령 첫 낱말: 상위 16 비트 = 낱말 수, 하위 16 비트 = 연산(명세 2.3 "Physical Layout").
                const uint32 count = pWords[offset] >> 16;
                if ( count == 0 || offset + count > wordCount )
                    return false;
                visit( pWords + offset, count, static_cast<SPIRVOp>( pWords[offset] & 0xFFFFu ) );
                offset += count;
            }
            return true;
        }

        [[nodiscard]] static expected<ShaderReflectionData> reflectSPIRV( const vector<uint8>& bytecode );
        /**
         * @brief SPIR-V 모듈이 요구하는 장치 기능 비트입니다(`RHIDeviceFeature`). 모듈이 아니면(크기 · 매직) 0 입니다.
         * @details 두 가지를 본다. (1) OpCapability 를 Vulkan 명세 부록 "SPIR-V Capabilities" 표의 기능으로 옮긴다. 장치 기능이 없는 capability(Shader · ImageQuery …)는 비트가 없다.
         *          (2) 저장 자원 쓰기 · 원자 연산(StorageBuffer · BufferBlock 버퍼로 가는 OpStore · OpAtomic*, 스토리지 이미지의 OpImageWrite · OpImageTexelPointer 원자)이 있으면
         *          진입점의 실행 모델로 `VertexPipelineStores`(정점 · 테셀레이션 · 지오메트리) · `FragmentStores` 를 요구한다. 명령 형식(낱말 수 << 16 | 연산)만으로 훑어 새 의존이 없다.
         *          한계: 함수 인자로 넘긴 포인터(OpFunctionParameter)는 따라가지 않는다 — DXC 는 모두 인라인한다. 명세는 쓰지 않아도 NonWritable 장식이 없는 저장 변수를 쓰는
         *          단계까지 그 기능을 요구한다(VkPhysicalDeviceFeatures). 여기서는 실제 쓰기만 본다.
         */
        [[nodiscard]] static RHIDeviceFeatureMask findSPIRVDeviceFeatures( const vector<uint8>& bytecode );

#if defined( SW_PLATFORM_WINDOWS )
        [[nodiscard]] static expected<ShaderReflectionData> reflectDx( const vector<uint8>& bytecode, RHIBackend targetFormat );
#endif
    };
} // namespace sw
