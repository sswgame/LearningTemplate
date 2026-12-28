/**
 * @file RHIDeviceFeatureTable.h
 * @brief 엔진이 장치에 요구하는 기능 표입니다. 백엔드는 이 표 하나로 기능을 묻고 켜며, 필수 기능이 없으면 시작을 거절합니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 엔진이 쓰는 장치 기능의 목록입니다. 기능을 더하면 여기 한 줄이다 — 열거자(`RHIDeviceFeature`) · Vulkan 짝 표 · SPIR-V capability 표가 함께 나온다.
     * @details 칸은 열거자, Vulkan 기능 구조체의 짝(`VulkanRHIDevice.cpp` 의 `findFeatureSlot` 에서만 펼치는 식 — `Core` · `V11` · `V12` 는 코어 · 1.1 · 1.2 기능 구조체다),
     *          그 기능을 요구하는 SPIR-V capability 묶음(`ShaderReflectionUtilSPIRV.cpp` 의 `tryGetCapabilityFeature` 에서만 펼친다. 없으면 `()`)이다.
     *          capability 와 Vulkan 멤버의 짝은 Vulkan 명세 부록 "SPIR-V Capabilities" 표다(https://docs.vulkan.org/spec/latest/appendices/spirvenv.html).
     *          `ShaderGeometry` 부터는 셰이더가 요구하는 기능이다. 컴파일한 SPIR-V 의 OpCapability · 저장 자원 쓰기에서 나오고(`ShaderReflectionUtil::findSPIRVDeviceFeatures`),
     *          PSO 공용 입구가 켠 기능(`RHICapabilities::_deviceFeatures`)과 대조한다. Vulkan 이 아닌 백엔드는 제 짝이 있는 기능만 적고 나머지는 늘 있는 것으로 답한다(WebGPU 2 개, D3D · GL 없음).
     */
    // clang-format off
#define SW_RHI_DEVICE_FEATURE_LIST( X ) \
    X( IndirectFirstInstance,                     makeCore( &Core::drawIndirectFirstInstance ),                                       ()                                                                                    ) /* 간접 인자의 첫 인스턴스(GPU 장면이 `_startInstanceLocation` 에 배치 시작을 적는다). WebGPU `indirect-first-instance` */ \
    X( Float32Filterable,                         makeUnpaired(),                                                                     ()                                                                                    ) /* 32 비트 부동소수 텍스처의 선형 필터(깊이 히스토리 · 노출). WebGPU `float32-filterable`, Vulkan 에선 형식 기능이라 짝이 없다 */ \
    X( IndependentBlend,                          makeCore( &Core::independentBlend ),                                                ()                                                                                    ) /* 렌더 타깃마다 다른 블렌드 · 쓰기 마스크(없으면 그런 PSO 를 거절한다). WebGPU 는 코어라 짝이 없다 */ \
    X( ShaderGeometry,                            makeCore( &Core::geometryShader ),                                                  ( SPIRVCapability::Geometry )                                                         ) \
    X( ShaderTessellation,                        makeCore( &Core::tessellationShader ),                                              ( SPIRVCapability::Tessellation )                                                     ) /* dzn(Mesa 26.0.8)에 없어 선택이다(재질 변위는 `_bMaterialTessellation` 으로 빠지고 테셀레이션 PSO 는 `_bTessellationStages` 로 거절된다) */ \
    X( ShaderPointSize,                           makeCore( &Core::shaderTessellationAndGeometryPointSize ),                          ( SPIRVCapability::GeometryPointSize, SPIRVCapability::TessellationPointSize )        ) \
    X( ShaderFloat64,                             makeCore( &Core::shaderFloat64 ),                                                   ( SPIRVCapability::Float64 )                                                          ) \
    X( ShaderInt64,                               makeCore( &Core::shaderInt64 ),                                                     ( SPIRVCapability::Int64 )                                                            ) \
    X( ShaderInt16,                               makeCore( &Core::shaderInt16 ),                                                     ( SPIRVCapability::Int16 )                                                            ) \
    X( ShaderClipDistance,                        makeCore( &Core::shaderClipDistance ),                                              ( SPIRVCapability::ClipDistance )                                                     ) \
    X( ShaderCullDistance,                        makeCore( &Core::shaderCullDistance ),                                              ( SPIRVCapability::CullDistance )                                                     ) \
    X( ShaderSampleRate,                          makeCore( &Core::sampleRateShading ),                                               ( SPIRVCapability::SampleRateShading )                                                ) \
    X( ShaderImageCubeArray,                      makeCore( &Core::imageCubeArray ),                                                  ( SPIRVCapability::ImageCubeArray, SPIRVCapability::SampledCubeArray )                ) \
    X( ShaderImageGatherExtended,                 makeCore( &Core::shaderImageGatherExtended ),                                       ( SPIRVCapability::ImageGatherExtended )                                              ) \
    X( ShaderResourceMinLOD,                      makeCore( &Core::shaderResourceMinLod ),                                            ( SPIRVCapability::MinLOD )                                                           ) \
    X( ShaderStorageImageMultisample,             makeCore( &Core::shaderStorageImageMultisample ),                                   ( SPIRVCapability::StorageImageMultisample )                                          ) \
    X( ShaderStorageImageReadNoFormat,            makeCore( &Core::shaderStorageImageReadWithoutFormat ),                             ( SPIRVCapability::StorageImageReadWithoutFormat )                                    ) /* 엔진은 1.2 로 만들어 1.3 의 대체 길이 없다 */ \
    X( ShaderStorageImageWriteNoFormat,           makeCore( &Core::shaderStorageImageWriteWithoutFormat ),                            ( SPIRVCapability::StorageImageWriteWithoutFormat )                                   ) \
    X( ShaderMultiViewport,                       makeCore( &Core::multiViewport ),                                                   ( SPIRVCapability::MultiViewport )                                                    ) \
    X( VertexPipelineStores,                      makeCore( &Core::vertexPipelineStoresAndAtomics ),                                  ()                                                                                    ) /* 정점 · 테셀레이션 · 지오메트리 단계의 저장 자원 쓰기 · 원자 연산(capability 가 아니라 셰이더의 쓰기에서 나온다) */ \
    X( FragmentStores,                            makeCore( &Core::fragmentStoresAndAtomics ),                                        ()                                                                                    ) /* 픽셀 단계의 저장 자원 쓰기 · 원자 연산(셰이더 메시지 채널) */ \
    X( ShaderDrawParameters,                      make11( &V11::shaderDrawParameters ),                                               ( SPIRVCapability::DrawParameters )                                                   ) /* BaseInstance · BaseVertex · DrawIndex */ \
    X( StorageBuffer16BitAccess,                  make11( &V11::storageBuffer16BitAccess ),                                           ( SPIRVCapability::StorageBuffer16BitAccess )                                         ) \
    X( UniformAndStorageBuffer16BitAccess,        make11( &V11::uniformAndStorageBuffer16BitAccess ),                                 ( SPIRVCapability::UniformAndStorageBuffer16BitAccess )                               ) \
    X( StoragePushConstant16,                     make11( &V11::storagePushConstant16 ),                                              ( SPIRVCapability::StoragePushConstant16 )                                            ) \
    X( StorageInputOutput16,                      make11( &V11::storageInputOutput16 ),                                               ( SPIRVCapability::StorageInputOutput16 )                                             ) \
    X( ShaderMultiview,                           make11( &V11::multiview ),                                                          ( SPIRVCapability::MultiView )                                                        ) \
    X( VariablePointersStorageBuffer,             make11( &V11::variablePointersStorageBuffer ),                                      ( SPIRVCapability::VariablePointersStorageBuffer )                                    ) \
    X( VariablePointers,                          make11( &V11::variablePointers ),                                                   ( SPIRVCapability::VariablePointers )                                                 ) \
    X( ShaderFloat16,                             make12( &V12::shaderFloat16 ),                                                      ( SPIRVCapability::Float16 )                                                          ) \
    X( ShaderInt8,                                make12( &V12::shaderInt8 ),                                                         ( SPIRVCapability::Int8 )                                                             ) \
    X( StorageBuffer8BitAccess,                   make12( &V12::storageBuffer8BitAccess ),                                            ( SPIRVCapability::StorageBuffer8BitAccess )                                          ) \
    X( UniformAndStorageBuffer8BitAccess,         make12( &V12::uniformAndStorageBuffer8BitAccess ),                                  ( SPIRVCapability::UniformAndStorageBuffer8BitAccess )                                ) \
    X( StoragePushConstant8,                      make12( &V12::storagePushConstant8 ),                                               ( SPIRVCapability::StoragePushConstant8 )                                             ) \
    X( ShaderInt64Atomics,                        make12( &V12::shaderBufferInt64Atomics, &V12::shaderSharedInt64Atomics ),           ( SPIRVCapability::Int64Atomics )                                                     ) /* 두 멤버 가운데 하나로 켜진다 */ \
    X( ShaderOutputLayer,                         make12( &V12::shaderOutputLayer ),                                                  ( SPIRVCapability::ShaderLayer )                                                      ) \
    X( ShaderOutputViewportIndex,                 make12( &V12::shaderOutputViewportIndex ),                                          ( SPIRVCapability::ShaderViewportIndex )                                              ) \
    X( RuntimeDescriptorArray,                    make12( &V12::runtimeDescriptorArray ),                                             ( SPIRVCapability::RuntimeDescriptorArray )                                           ) /* 크기 없는 bindless 배열 */ \
    X( UniformBufferArrayNonUniformIndexing,      make12( &V12::shaderUniformBufferArrayNonUniformIndexing ),                         ( SPIRVCapability::UniformBufferArrayNonUniformIndexing )                             ) \
    X( SampledImageArrayNonUniformIndexing,       make12( &V12::shaderSampledImageArrayNonUniformIndexing ),                          ( SPIRVCapability::SampledImageArrayNonUniformIndexing )                              ) \
    X( StorageBufferArrayNonUniformIndexing,      make12( &V12::shaderStorageBufferArrayNonUniformIndexing ),                         ( SPIRVCapability::StorageBufferArrayNonUniformIndexing )                             ) \
    X( StorageImageArrayNonUniformIndexing,       make12( &V12::shaderStorageImageArrayNonUniformIndexing ),                          ( SPIRVCapability::StorageImageArrayNonUniformIndexing )                              ) \
    X( UniformTexelBufferArrayNonUniformIndexing, make12( &V12::shaderUniformTexelBufferArrayNonUniformIndexing ),                    ( SPIRVCapability::UniformTexelBufferArrayNonUniformIndexing )                        ) \
    X( StorageTexelBufferArrayNonUniformIndexing, make12( &V12::shaderStorageTexelBufferArrayNonUniformIndexing ),                    ( SPIRVCapability::StorageTexelBufferArrayNonUniformIndexing )                        ) \
    X( VulkanMemoryModel,                         make12WithCompanion( &V12::vulkanMemoryModel, &V12::vulkanMemoryModelDeviceScope ), ( SPIRVCapability::VulkanMemoryModel, SPIRVCapability::VulkanMemoryModelDeviceScope ) ) /* 두 멤버가 둘 다 있을 때만 함께 켠다(하나만 켜면 Device 범위 원자 연산을 쓰는 셰이더가 모두 거절된다) */ \
    X( BufferDeviceAddress,                       make12( &V12::bufferDeviceAddress ),                                                ( SPIRVCapability::PhysicalStorageBufferAddresses )                                   )
    // clang-format on

    /** @brief 엔진이 쓰는 장치 기능입니다(`SW_RHI_DEVICE_FEATURE_LIST`). 비트 자리는 목록의 차례다(`RHIDeviceFeatureTable::makeBit`). */
    ENUM()
    enum class RHIDeviceFeature : uint8
    {
#define SW_RHI_DEVICE_FEATURE_ENUMERATOR( id, vulkanSlot, spirvCapabilities ) id,
        SW_RHI_DEVICE_FEATURE_LIST( SW_RHI_DEVICE_FEATURE_ENUMERATOR )
#undef SW_RHI_DEVICE_FEATURE_ENUMERATOR
        Count
    };

    /** @brief 기능 비트의 합입니다(`RHIDeviceFeatureTable::makeBit`). */
    using RHIDeviceFeatureMask = uint64;
    static_assert( kEnumCount<RHIDeviceFeature> <= sizeof( RHIDeviceFeatureMask ) * 8u, "RHIDeviceFeatureMask holds one bit per feature" );

    /**
     * @class RHIDeviceFeatureTable
     * @brief 장치 기능 요구의 정본입니다. 기능을 백엔드마다 손으로 켜면 같은 요구(firstInstance)가 한 백엔드에서만 빠진다(Vulkan 이 그랬다).
     * @details 언리얼의 `GRHISupports…` 능력 깃발과 같은 자리지만, 엔진이 대체 길을 두지 않는 기능은 필수로 두고 장치 생성에서 거절한다.
     */
    class SW_API RHIDeviceFeatureTable
    {
    public:
        /** @brief 기능 하나의 비트입니다. */
        [[nodiscard]] static constexpr RHIDeviceFeatureMask makeBit( RHIDeviceFeature feature ) { return EnumUtil::bit<RHIDeviceFeatureMask>( feature ); }

        /**
         * @brief 필수 기능입니다. 없으면 장치를 만들지 않는다(대체 길 없음). 나머지는 선택이라 있으면 켜고, 없으면 그 기능을 요구하는 자원 생성이 거절한다.
         * @details bindless 세트가 쓰는 기능은 장치 고르기가 이미 요구한다(`VulkanRHIDevice::isBindlessCapable`). 표는 셰이더가 선언한 capability 와 켠 기능을 맞춘다.
         */
        static constexpr RHIDeviceFeatureMask kRequiredMask = // 클래스 안 상수 초기화는 아직 정의되지 않은 `makeBit` 를 부를 수 없다
            EnumUtil::bit<RHIDeviceFeatureMask>( RHIDeviceFeature::IndirectFirstInstance ) | EnumUtil::bit<RHIDeviceFeatureMask>( RHIDeviceFeature::Float32Filterable );

        /**
         * @brief 열거자를 차례로 대조합니다. @p hasFeatureFunction( feature ) 가 장치에 있다고 답한 기능은 @p enableFunction( feature ) 로 켜게 한다.
         * @param outEnabled 켠 기능의 비트입니다(`RHICapabilities::_deviceFeatures` 로 싣는다).
         * @return 필수 기능이 하나라도 없으면 @p pBackend 와 기능 이름으로 오류를 남기고 false 입니다(남은 기능도 끝까지 보고 모두 알린다).
         */
        template <typename FnHas, typename FnEnable>
        [[nodiscard]] static bool apply( const utf8* pBackend, FnHas&& hasFeatureFunction, FnEnable&& enableFunction, RHIDeviceFeatureMask& outEnabled )
        {
            bool bAllRequired = true;
            outEnabled        = 0;
            for ( const RHIDeviceFeature feature : EnumRange<RHIDeviceFeature>{} )
            {
                if ( hasFeatureFunction( feature ) )
                {
                    enableFunction( feature );
                    outEnabled |= makeBit( feature );
                    continue;
                }
                if ( ( kRequiredMask & makeBit( feature ) ) != 0 )
                {
                    reportMissing( pBackend, feature );
                    bAllRequired = false;
                }
            }
            return bAllRequired;
        }

        /**
         * @brief @p required 가운데 @p enabled 에 없는 기능이 있으면 @p pCaller · @p pWhat 과 기능 이름을 `RHI.PipelineFeatureMissing` 으로 남기고 false 입니다.
         * @details PSO 공용 입구(`IRHIDevice::createPipelineState` · `createComputePipelineState`)가 부른다. Vulkan 은 켜지 않은 기능의 capability 를 선언한 셰이더 모듈을
         *          받지 않는다(명세 부록 "SPIR-V Environment" — 모듈이 선언한 capability 는 표의 기능이 켜져 있어야 한다).
         */
        [[nodiscard]] static bool validateEnabled( RHIDeviceFeatureMask required, RHIDeviceFeatureMask enabled, const utf8* pCaller, const utf8* pWhat );

    private:
        static void reportMissing( const utf8* pBackend, RHIDeviceFeature feature );
    };
} // namespace sw
