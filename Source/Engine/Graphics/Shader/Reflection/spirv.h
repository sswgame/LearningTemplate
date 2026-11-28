/**
 * @file SPIRVConstants.h
 * @brief SPIR-V 명세의 번호(매직, 연산, 장식, 저장 클래스, 내장 변수)입니다. 리플렉션과 GL 패치가 같은 목록을 봅니다.
 * @details 값은 Khronos SPIR-V 명세(spirv.core.grammar.json)의 것이므로 바꾸지 않는다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw::spirv
{
    inline constexpr uint32 kMagic = 0x07230203u;

    inline constexpr uint32 kOpSourceContinued            = 2u;
    inline constexpr uint32 kOpSource                     = 3u;
    inline constexpr uint32 kOpSourceExtension            = 4u;
    inline constexpr uint32 kOpName                       = 5u;
    inline constexpr uint32 kOpMemberName                 = 6u;
    inline constexpr uint32 kOpString                     = 7u;
    inline constexpr uint32 kOpExtension                  = 10u;
    inline constexpr uint32 kOpExtInstImport              = 11u;
    inline constexpr uint32 kOpMemoryModel                = 14u;
    inline constexpr uint32 kOpEntryPoint                 = 15u;
    inline constexpr uint32 kOpExecutionMode              = 16u;
    inline constexpr uint32 kOpCapability                 = 17u;
    inline constexpr uint32 kOpModuleProcessed            = 330u;
    inline constexpr uint32 kOpExecutionModeId            = 331u;
    inline constexpr uint32 kExecutionModeOriginUpperLeft = 7u;
    inline constexpr uint32 kExecutionModeOriginLowerLeft = 8u;
    inline constexpr uint32 kExecutionModeLocalSize       = 17u;
    inline constexpr uint32 kOpTypeBool                   = 20u;
    inline constexpr uint32 kOpTypeInt                    = 21u;
    inline constexpr uint32 kOpTypeFloat                  = 22u;
    inline constexpr uint32 kOpTypeVector                 = 23u;
    inline constexpr uint32 kOpTypeMatrix                 = 24u;
    inline constexpr uint32 kOpTypeImage                  = 25u;
    inline constexpr uint32 kOpTypeSampler                = 26u;
    inline constexpr uint32 kOpTypeSampledImage           = 27u;
    inline constexpr uint32 kOpTypeArray                  = 28u;
    inline constexpr uint32 kOpTypeRuntimeArray           = 29u;
    inline constexpr uint32 kOpTypeStruct                 = 30u;
    inline constexpr uint32 kOpTypePointer                = 32u;
    inline constexpr uint32 kOpConstant                   = 43u;
    inline constexpr uint32 kOpVariable                   = 59u;
    inline constexpr uint32 kOpDecorate                   = 71u;
    inline constexpr uint32 kOpMemberDecorate             = 72u;
    inline constexpr uint32 kOpImageTexelPointer          = 60u;
    inline constexpr uint32 kOpStore                      = 62u;
    inline constexpr uint32 kOpAccessChain                = 65u;
    inline constexpr uint32 kOpInBoundsAccessChain        = 66u;
    inline constexpr uint32 kOpPtrAccessChain             = 67u;
    inline constexpr uint32 kOpCopyObject                 = 83u;
    inline constexpr uint32 kOpImageWrite                 = 99u;
    inline constexpr uint32 kOpAtomicLoad                 = 227u;
    inline constexpr uint32 kOpAtomicStore                = 228u;
    inline constexpr uint32 kOpAtomicExchange             = 229u; ///< 229(Exchange) ~ 242(Xor) 는 모두 (결과 타입, 결과, 포인터, …) 꼴이다
    inline constexpr uint32 kOpAtomicXor                  = 242u;
    inline constexpr uint32 kOpAtomicFlagTestAndSet       = 318u;
    inline constexpr uint32 kOpAtomicFlagClear            = 319u;
    inline constexpr uint32 kOpAtomicFMinEXT              = 5614u;
    inline constexpr uint32 kOpAtomicFMaxEXT              = 5615u;
    inline constexpr uint32 kOpAtomicFAddEXT              = 6035u;

    /** @brief Capability 번호입니다(OpCapability 의 피연산자). 장치 기능이 필요한 것만 둔다(Vulkan 명세 부록 "SPIR-V Capabilities"). */
    inline constexpr uint32 kCapabilityGeometry                       = 2u;
    inline constexpr uint32 kCapabilityTessellation                   = 3u;
    inline constexpr uint32 kCapabilityFloat64                        = 10u;
    inline constexpr uint32 kCapabilityInt64                          = 11u;
    inline constexpr uint32 kCapabilityInt16                          = 22u;
    inline constexpr uint32 kCapabilityTessellationPointSize          = 23u;
    inline constexpr uint32 kCapabilityGeometryPointSize              = 24u;
    inline constexpr uint32 kCapabilityImageGatherExtended            = 25u;
    inline constexpr uint32 kCapabilityStorageImageMultisample        = 27u;
    inline constexpr uint32 kCapabilityClipDistance                   = 32u;
    inline constexpr uint32 kCapabilityCullDistance                   = 33u;
    inline constexpr uint32 kCapabilityImageCubeArray                 = 34u;
    inline constexpr uint32 kCapabilitySampleRateShading              = 35u;
    inline constexpr uint32 kCapabilityMinLOD                         = 42u;
    inline constexpr uint32 kCapabilitySampledCubeArray               = 45u;
    inline constexpr uint32 kCapabilityStorageImageReadWithoutFormat  = 55u;
    inline constexpr uint32 kCapabilityStorageImageWriteWithoutFormat = 56u;
    inline constexpr uint32 kCapabilityMultiViewport                  = 57u;
    // Vulkan 1.1 · 1.2 기능 구조체가 켜는 capability(SPIRV-Headers unified1/spirv.hpp 의 값)
    inline constexpr uint32 kCapabilityFloat16                                   = 9u;
    inline constexpr uint32 kCapabilityInt64Atomics                              = 12u;
    inline constexpr uint32 kCapabilityInt8                                      = 39u;
    inline constexpr uint32 kCapabilityShaderLayer                               = 69u;
    inline constexpr uint32 kCapabilityShaderViewportIndex                       = 70u;
    inline constexpr uint32 kCapabilityDrawParameters                            = 4427u;
    inline constexpr uint32 kCapabilityStorageBuffer16BitAccess                  = 4433u;
    inline constexpr uint32 kCapabilityUniformAndStorageBuffer16BitAccess        = 4434u;
    inline constexpr uint32 kCapabilityStoragePushConstant16                     = 4435u;
    inline constexpr uint32 kCapabilityStorageInputOutput16                      = 4436u;
    inline constexpr uint32 kCapabilityMultiView                                 = 4439u;
    inline constexpr uint32 kCapabilityVariablePointersStorageBuffer             = 4441u;
    inline constexpr uint32 kCapabilityVariablePointers                          = 4442u;
    inline constexpr uint32 kCapabilityStorageBuffer8BitAccess                   = 4448u;
    inline constexpr uint32 kCapabilityUniformAndStorageBuffer8BitAccess         = 4449u;
    inline constexpr uint32 kCapabilityStoragePushConstant8                      = 4450u;
    inline constexpr uint32 kCapabilityRuntimeDescriptorArray                    = 5302u;
    inline constexpr uint32 kCapabilityUniformBufferArrayNonUniformIndexing      = 5306u;
    inline constexpr uint32 kCapabilitySampledImageArrayNonUniformIndexing       = 5307u;
    inline constexpr uint32 kCapabilityStorageBufferArrayNonUniformIndexing      = 5308u;
    inline constexpr uint32 kCapabilityStorageImageArrayNonUniformIndexing       = 5309u;
    inline constexpr uint32 kCapabilityUniformTexelBufferArrayNonUniformIndexing = 5311u;
    inline constexpr uint32 kCapabilityStorageTexelBufferArrayNonUniformIndexing = 5312u;
    inline constexpr uint32 kCapabilityVulkanMemoryModel                         = 5345u;
    inline constexpr uint32 kCapabilityVulkanMemoryModelDeviceScope              = 5346u;
    inline constexpr uint32 kCapabilityPhysicalStorageBufferAddresses            = 5347u;

    /** @brief SPIR-V 1.3 이하: Uniform 클래스 + BufferBlock = SSBO 입니다. */
    inline constexpr uint32 kDecorationBufferBlock   = 3u;
    inline constexpr uint32 kDecorationArrayStride   = 6u;
    inline constexpr uint32 kDecorationBuiltIn       = 11u;
    inline constexpr uint32 kDecorationLocation      = 30u;
    inline constexpr uint32 kDecorationBinding       = 33u;
    inline constexpr uint32 kDecorationDescriptorSet = 34u;
    inline constexpr uint32 kDecorationOffset        = 35u;

    inline constexpr uint32 kExecutionModelVertex   = 0u;
    inline constexpr uint32 kExecutionModelGeometry = 3u; ///< 1(TessellationControl) · 2(TessellationEvaluation) 도 정점 파이프라인 단계다
    inline constexpr uint32 kExecutionModelFragment = 4u;

    inline constexpr uint32 kStorageClassUniformConstant = 0u;
    inline constexpr uint32 kStorageClassInput           = 1u;
    inline constexpr uint32 kStorageClassUniform         = 2u;
    inline constexpr uint32 kStorageClassStorageBuffer   = 12u;

    inline constexpr uint32 kBuiltInVertexID      = 5u;
    inline constexpr uint32 kBuiltInInstanceID    = 6u;
    inline constexpr uint32 kBuiltInVertexIndex   = 42u;
    inline constexpr uint32 kBuiltInInstanceIndex = 43u;
} // namespace sw::spirv
