/**
 * @file RHIDeviceFeatureTable.h
 * @brief 엔진이 장치에 요구하는 기능 표입니다. 백엔드는 이 표 하나로 기능을 묻고 켜며, 필수 기능이 없으면 시작을 거절합니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/Types.h"

namespace sw
{
    /**
     * @brief 엔진이 쓰는 장치 기능입니다. 백엔드마다 네이티브 기능에 하나씩 짝짓는다(짝이 없는 백엔드는 늘 있는 것으로 답한다 — D3D · GL 코어 기능).
     * @details `ShaderGeometry` 부터는 셰이더가 요구하는 기능이다. 컴파일한 SPIR-V 의 OpCapability · 저장 자원 쓰기에서 나오고(`ShaderReflectionUtil::findSPIRVDeviceFeatures`),
     *          PSO 공용 입구가 켠 기능(`RHICapabilities::_deviceFeatures`)과 대조한다. 짝은 Vulkan 명세 부록 "SPIR-V Capabilities" 표다
     *          (https://docs.vulkan.org/spec/latest/appendices/spirvenv.html).
     */
    enum class RHIDeviceFeature : uint8
    {
        IndirectFirstInstance,           ///< 간접 인자의 첫 인스턴스(GPU 장면이 `_startInstanceLocation` 에 배치 시작을 적는다) — Vulkan `drawIndirectFirstInstance`, WebGPU `indirect-first-instance`
        Float32Filterable,               ///< 32 비트 부동소수 텍스처의 선형 필터(깊이 히스토리 · 노출) — WebGPU `float32-filterable`
        IndependentBlend,                ///< 렌더 타깃마다 다른 블렌드 · 쓰기 마스크 — Vulkan `independentBlend`(없으면 그런 PSO 를 거절한다)
        ShaderGeometry,                  ///< SPIR-V Geometry — Vulkan `geometryShader`
        ShaderTessellation,              ///< SPIR-V Tessellation — Vulkan `tessellationShader`
        ShaderPointSize,                 ///< SPIR-V GeometryPointSize · TessellationPointSize — Vulkan `shaderTessellationAndGeometryPointSize`
        ShaderFloat64,                   ///< SPIR-V Float64 — Vulkan `shaderFloat64`
        ShaderInt64,                     ///< SPIR-V Int64 — Vulkan `shaderInt64`
        ShaderInt16,                     ///< SPIR-V Int16 — Vulkan `shaderInt16`
        ShaderClipDistance,              ///< SPIR-V ClipDistance — Vulkan `shaderClipDistance`
        ShaderCullDistance,              ///< SPIR-V CullDistance — Vulkan `shaderCullDistance`
        ShaderSampleRate,                ///< SPIR-V SampleRateShading — Vulkan `sampleRateShading`
        ShaderImageCubeArray,            ///< SPIR-V ImageCubeArray · SampledCubeArray — Vulkan `imageCubeArray`
        ShaderImageGatherExtended,       ///< SPIR-V ImageGatherExtended — Vulkan `shaderImageGatherExtended`
        ShaderResourceMinLOD,            ///< SPIR-V MinLod — Vulkan `shaderResourceMinLod`
        ShaderStorageImageMultisample,   ///< SPIR-V StorageImageMultisample — Vulkan `shaderStorageImageMultisample`
        ShaderStorageImageReadNoFormat,  ///< SPIR-V StorageImageReadWithoutFormat — Vulkan `shaderStorageImageReadWithoutFormat`(엔진은 1.2 로 만들어 1.3 의 대체 길이 없다)
        ShaderStorageImageWriteNoFormat, ///< SPIR-V StorageImageWriteWithoutFormat — Vulkan `shaderStorageImageWriteWithoutFormat`
        ShaderMultiViewport,             ///< SPIR-V MultiViewport — Vulkan `multiViewport`
        VertexPipelineStores,            ///< 정점 · 테셀레이션 · 지오메트리 단계의 저장 자원 쓰기 · 원자 연산 — Vulkan `vertexPipelineStoresAndAtomics`
        FragmentStores,                  ///< 픽셀 단계의 저장 자원 쓰기 · 원자 연산(셰이더 메시지 채널) — Vulkan `fragmentStoresAndAtomics`
    };

    /** @brief 기능 비트의 합입니다(`makeDeviceFeatureBit`). */
    using RHIDeviceFeatureMask = uint32;

    /** @brief 기능 하나의 비트입니다. */
    inline constexpr RHIDeviceFeatureMask makeDeviceFeatureBit( RHIDeviceFeature feature )
    {
        return RHIDeviceFeatureMask{ 1 } << static_cast<uint32>( feature );
    }

    /** @brief 기능이 없을 때의 처리입니다. */
    enum class RHIDeviceFeatureNeed : uint8
    {
        Required, ///< 없으면 장치를 만들지 않는다(대체 길 없음)
        Optional, ///< 있으면 켜고, 없으면 그 기능을 요구하는 자원 생성이 거절한다
    };

    /** @brief 표의 한 줄입니다. */
    struct RHIDeviceFeatureRule
    {
        RHIDeviceFeature     _feature;
        RHIDeviceFeatureNeed _need;
        const utf8*          _pName;
    };

    /**
     * @class RHIDeviceFeatureTable
     * @brief 장치 기능 요구의 정본입니다. 기능을 백엔드마다 손으로 켜면 같은 요구(firstInstance)가 한 백엔드에서만 빠진다(Vulkan 이 그랬다).
     * @details 언리얼의 `GRHISupports…` 능력 깃발과 같은 자리지만, 엔진이 대체 길을 두지 않는 기능은 필수로 두고 장치 생성에서 거절한다.
     */
    class RHIDeviceFeatureTable
    {
    public:
        static constexpr RHIDeviceFeatureRule kRules[] = {
            {          RHIDeviceFeature::IndirectFirstInstance, RHIDeviceFeatureNeed::Required,           "IndirectFirstInstance"},
            {              RHIDeviceFeature::Float32Filterable, RHIDeviceFeatureNeed::Required,               "Float32Filterable"},
            {               RHIDeviceFeature::IndependentBlend, RHIDeviceFeatureNeed::Optional,                "IndependentBlend"},
            {                 RHIDeviceFeature::ShaderGeometry, RHIDeviceFeatureNeed::Optional,                  "ShaderGeometry"},
            {             RHIDeviceFeature::ShaderTessellation, RHIDeviceFeatureNeed::Optional,              "ShaderTessellation"},
            {                RHIDeviceFeature::ShaderPointSize, RHIDeviceFeatureNeed::Optional,                 "ShaderPointSize"},
            {                  RHIDeviceFeature::ShaderFloat64, RHIDeviceFeatureNeed::Optional,                   "ShaderFloat64"},
            {                    RHIDeviceFeature::ShaderInt64, RHIDeviceFeatureNeed::Optional,                     "ShaderInt64"},
            {                    RHIDeviceFeature::ShaderInt16, RHIDeviceFeatureNeed::Optional,                     "ShaderInt16"},
            {             RHIDeviceFeature::ShaderClipDistance, RHIDeviceFeatureNeed::Optional,              "ShaderClipDistance"},
            {             RHIDeviceFeature::ShaderCullDistance, RHIDeviceFeatureNeed::Optional,              "ShaderCullDistance"},
            {               RHIDeviceFeature::ShaderSampleRate, RHIDeviceFeatureNeed::Optional,                "ShaderSampleRate"},
            {           RHIDeviceFeature::ShaderImageCubeArray, RHIDeviceFeatureNeed::Optional,            "ShaderImageCubeArray"},
            {      RHIDeviceFeature::ShaderImageGatherExtended, RHIDeviceFeatureNeed::Optional,       "ShaderImageGatherExtended"},
            {           RHIDeviceFeature::ShaderResourceMinLOD, RHIDeviceFeatureNeed::Optional,            "ShaderResourceMinLOD"},
            {  RHIDeviceFeature::ShaderStorageImageMultisample, RHIDeviceFeatureNeed::Optional,   "ShaderStorageImageMultisample"},
            { RHIDeviceFeature::ShaderStorageImageReadNoFormat, RHIDeviceFeatureNeed::Optional,  "ShaderStorageImageReadNoFormat"},
            {RHIDeviceFeature::ShaderStorageImageWriteNoFormat, RHIDeviceFeatureNeed::Optional, "ShaderStorageImageWriteNoFormat"},
            {            RHIDeviceFeature::ShaderMultiViewport, RHIDeviceFeatureNeed::Optional,             "ShaderMultiViewport"},
            {           RHIDeviceFeature::VertexPipelineStores, RHIDeviceFeatureNeed::Optional,            "VertexPipelineStores"},
            {                 RHIDeviceFeature::FragmentStores, RHIDeviceFeatureNeed::Optional,                  "FragmentStores"},
        };
        static_assert( SW_COUNT_OF( kRules ) <= sizeof( RHIDeviceFeatureMask ) * 8u, "RHIDeviceFeatureMask holds one bit per rule" );

        /**
         * @brief 표를 차례로 대조합니다. @p fnHas( feature ) 가 장치에 있다고 답한 기능은 @p fnEnable( feature ) 로 켜게 한다.
         * @param outEnabled 켠 기능의 비트입니다(`RHICapabilities::_deviceFeatures` 로 싣는다).
         * @return 필수 기능이 하나라도 없으면 @p pBackend 와 기능 이름으로 오류를 남기고 false 입니다(남은 기능도 끝까지 보고 모두 알린다).
         */
        template <typename FnHas, typename FnEnable>
        [[nodiscard]] static bool apply( const utf8* pBackend, FnHas&& fnHas, FnEnable&& fnEnable, RHIDeviceFeatureMask& outEnabled )
        {
            bool bAllRequired = true;
            outEnabled        = 0;
            for ( const RHIDeviceFeatureRule& rule : kRules )
            {
                if ( fnHas( rule._feature ) )
                {
                    fnEnable( rule._feature );
                    outEnabled |= makeDeviceFeatureBit( rule._feature );
                    continue;
                }
                if ( rule._need == RHIDeviceFeatureNeed::Required )
                {
                    reportMissing( pBackend, rule._pName );
                    bAllRequired = false;
                }
            }
            return bAllRequired;
        }

        /**
         * @brief @p required 가운데 @p enabled 에 없는 기능이 있으면 @p pCaller · @p pWhat 과 기능 이름을 `RHI.PipelineFeatureMissing` 으로 남기고 false 입니다.
         * @details PSO 공용 입구(`IRHIResourceFactory::createPipelineState` · `createComputePipelineState`)가 부른다. Vulkan 은 켜지 않은 기능의 capability 를 선언한 셰이더 모듈을
         *          받지 않는다(명세 부록 "SPIR-V Environment" — 모듈이 선언한 capability 는 표의 기능이 켜져 있어야 한다).
         */
        [[nodiscard]] static bool validateEnabled( RHIDeviceFeatureMask required, RHIDeviceFeatureMask enabled, const utf8* pCaller, const utf8* pWhat );

    private:
        static void reportMissing( const utf8* pBackend, const utf8* pFeature );
    };
} // namespace sw
