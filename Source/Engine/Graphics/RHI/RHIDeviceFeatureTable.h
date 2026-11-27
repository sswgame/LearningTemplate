/**
 * @file RHIDeviceFeatureTable.h
 * @brief 엔진이 장치에 요구하는 기능 표입니다. 백엔드는 이 표 하나로 기능을 묻고 켜며, 필수 기능이 없으면 시작을 거절합니다.
 */
#pragma once
#include "Core/Foundation/Types.h"

namespace sw
{
    /** @brief 엔진이 쓰는 장치 기능입니다. 백엔드마다 네이티브 기능에 하나씩 짝짓는다(짝이 없는 백엔드는 늘 있는 것으로 답한다 — D3D · GL 코어 기능). */
    enum class RHIDeviceFeature : uint8
    {
        IndirectFirstInstance, ///< 간접 인자의 첫 인스턴스(GPU 장면이 `_startInstanceLocation` 에 배치 시작을 적는다) — Vulkan `drawIndirectFirstInstance`, WebGPU `indirect-first-instance`
        Float32Filterable,     ///< 32 비트 부동소수 텍스처의 선형 필터(깊이 히스토리 · 노출) — WebGPU `float32-filterable`
        IndependentBlend,      ///< 렌더 타깃마다 다른 블렌드 · 쓰기 마스크 — Vulkan `independentBlend`(없으면 그런 PSO 를 거절한다)
    };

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
            {RHIDeviceFeature::IndirectFirstInstance, RHIDeviceFeatureNeed::Required, "IndirectFirstInstance"},
            {    RHIDeviceFeature::Float32Filterable, RHIDeviceFeatureNeed::Required,     "Float32Filterable"},
            {     RHIDeviceFeature::IndependentBlend, RHIDeviceFeatureNeed::Optional,      "IndependentBlend"},
        };

        /**
         * @brief 표를 차례로 대조합니다. @p fnHas( feature ) 가 장치에 있다고 답한 기능은 @p fnEnable( feature ) 로 켜게 한다.
         * @return 필수 기능이 하나라도 없으면 @p pBackend 와 기능 이름으로 오류를 남기고 false 입니다(남은 기능도 끝까지 보고 모두 알린다).
         */
        template <typename FnHas, typename FnEnable>
        [[nodiscard]] static bool apply( const utf8* pBackend, FnHas&& fnHas, FnEnable&& fnEnable )
        {
            bool bAllRequired = true;
            for ( const RHIDeviceFeatureRule& rule : kRules )
            {
                if ( fnHas( rule._feature ) )
                {
                    fnEnable( rule._feature );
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

    private:
        static void reportMissing( const utf8* pBackend, const utf8* pFeature );
    };
} // namespace sw
