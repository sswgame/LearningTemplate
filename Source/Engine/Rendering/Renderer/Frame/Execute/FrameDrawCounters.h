/**
 * @file FrameDrawCounters.h
 * @brief 한 프레임의 씬 그리기 수입니다 — PSO 를 기다리거나 못 만들어 빠진 배치 묶음, 다른 변형으로 대신 그린 묶음, meshlet 인자로 낸 드로우.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"

namespace sw
{
    /**
     * @class FrameDrawCounters
     * @brief 병렬 기록의 워커가 함께 더하고, 렌더러가 기록이 끝난 뒤 읽습니다. 수만 보므로 모두 relaxed 다.
     */
    class FrameDrawCounters
    {
    public:
        /** @brief 모든 수를 0 으로 되돌립니다. 기록을 시작하기 전에 부릅니다. */
        void reset()
        {
            for ( atomic<uint32>* const pCount : { &_pending, &_failed, &_fallback, &_baseFallback, &_meshlet, &_meshletShadow } )
            {
                pCount->store( 0, std::memory_order_relaxed );
            }
        }
        /** @brief PSO 를 만드는 중이라 건너뛴 묶음을 셉니다. */
        void addPendingBatch() { _pending.fetch_add( 1, std::memory_order_relaxed ); }
        /** @brief 그리지 못하고 버린 묶음을 셉니다. */
        void addFailedBatch() { _failed.fetch_add( 1, std::memory_order_relaxed ); }
        /** @brief PSO 를 만드는 중이라 다른 변형으로 그린 묶음을 셉니다. @p bBaseVariant 면 기본 변형, 아니면 직전 변형입니다. */
        void addFallbackBatch( bool bBaseVariant )
        {
            _fallback.fetch_add( 1, std::memory_order_relaxed );
            if ( bBaseVariant )
                _baseFallback.fetch_add( 1, std::memory_order_relaxed );
        }
        /** @brief meshlet 인자로 낸 간접 드로우를 셉니다. @p bMainView 가 false 면 그림자 캐스케이드의 것입니다. */
        void addMeshletDraw( bool bMainView ) { ( bMainView ? _meshlet : _meshletShadow ).fetch_add( 1, std::memory_order_relaxed ); }

        /**
         * @brief 지난 `submitGraph` 가 PSO 가 아직 만드는 중이라 건너뛰었거나 기본 변형으로 대신 그린 배치 묶음 수입니다. 0 이 아니면 그 프레임은 다 그린 그림이 아니다.
         * @details 직전 변형으로 그린 묶음(런타임 스위치)은 세지 않는다 — 그 그림은 바꾸기 전 그림이라 사진이 기다릴 까닭이 없다(material_switch 시나리오).
         */
        uint32 getPendingPSOBatchCount() const { return _pending.load( std::memory_order_relaxed ) + _baseFallback.load( std::memory_order_relaxed ); }
        /**
         * @brief 지난 `submitGraph` 가 그리지 못한 배치 묶음 수입니다 — PSO 를 만들지 못했거나 그릴 자원이 없어 버렸다. 기다려도 그려지지 않으니 `getPendingPSOBatchCount` 와 따로 센다.
         * @details 버리는 자리는 모두 오류를 남긴다. 패스 PSO 가 없는 패스는 세지 않는다 — 디바이스 능력에 따라 만들지 않는 패스가 있다.
         */
        uint32 getFailedBatchCount() const { return _failed.load( std::memory_order_relaxed ); }
        /**
         * @brief 지난 `submitGraph` 에서 PSO 를 아직 만드는 중이던 배치 묶음 수입니다 — 건너뛴 것과 직전 · 기본 변형으로 대신 그린 것을 모두 셉니다.
         * @details 한 번 그려 오래 남기는 그림(그림자 캐시 층 · 에디터 썸네일)은 이것이 0 이어야 한다. 직전 변형으로 그린 그림을 굳히면 바뀐 머티리얼이 옛 모습으로 남는다.
         */
        uint32 getBuildingPSOBatchCount() const { return _pending.load( std::memory_order_relaxed ) + _fallback.load( std::memory_order_relaxed ); }
        /** @brief 지난 `submitGraph` 가 기본 변형으로 대신 그린 배치 묶음 수입니다(감시 값 `Render.PSOBaseFallbackBatches`). */
        uint32 getBaseFallbackPSOBatchCount() const { return _baseFallback.load( std::memory_order_relaxed ); }
        /** @brief 지난 `submitGraph` 가 meshlet 인자로 낸 간접 드로우 수입니다(감시 값 `Render.MeshletDraws`). 컬링이 인자를 써도 그리는 쪽이 배치 인자를 쓰면 0 이다. */
        uint32 getMeshletDrawCount() const { return _meshlet.load( std::memory_order_relaxed ); }
        /** @brief 지난 `submitGraph` 가 그림자 캐스케이드 슬롯의 meshlet 인자로 낸 간접 드로우 수입니다(감시 값 `Render.MeshletShadowDraws`). */
        uint32 getMeshletShadowDrawCount() const { return _meshletShadow.load( std::memory_order_relaxed ); }

    private:
        atomic<uint32> _pending{ 0 };
        atomic<uint32> _failed{ 0 };
        atomic<uint32> _fallback{ 0 };     ///< 직전 · 기본 변형으로 그린 것 모두. 다시 그리지 않는 그림자 캐시 층에는 굳으면 안 된다(`FrameGraphExecutor::prepareShadowCacheLayer`)
        atomic<uint32> _baseFallback{ 0 }; ///< `_fallback` 가운데 기본 변형
        atomic<uint32> _meshlet{ 0 };
        atomic<uint32> _meshletShadow{ 0 };
    };
} // namespace sw
