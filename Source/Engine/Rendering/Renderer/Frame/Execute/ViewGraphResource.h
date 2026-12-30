/**
 * @file ViewGraphResource.h
 * @brief 뷰 그래프 패스 종류가 쓰는 엔진 자원(첨부 밖 — 뷰가 가진 텍스처 · 프레임 그래프 버퍼의 이 뷰 칸)의 접근 핸들입니다.
 * @details 파이프라인 XML 은 첨부만 적는다. 패스 종류가 스스로 쓰는 엔진 자원(자동 노출 기록 · FSR 중간 RT · 그림자 캐시 층 · 깊이 사본 · HZB · 컬링 버퍼)은
 *          종류가 선언한다(`FrameGraphExecutor::registerPassCallbacks`) — 언리얼 RDG 패스 파라미터가 패스 형식에 박힌 자원을 적는 자리다. 핸들은 뷰마다 `FrameGraphExecutor::registerViewResources`
 *          가 칸 0 으로 등록한다(이 뷰의 것만 — 등록 조건이 곧 실행 조건이다). 패스 몸통은 이 핸들로만 그 자원을 받고(`RenderGraphPassContext::getTexture` · `getBuffer`) 패스 안 왕복도
 *          이 핸들로 옮긴다(`RenderGraphPassContext::transition`).
 *          프레임 그래프도 같은 버퍼를 같은 이름으로 쓴다(깊이 사본 · HZB · 가림 타일 · 컬링 버퍼 · 차례 표시 — `FramePassExecutor` · `HZBOcclusion`). 이름은 이 한 곳에만 있다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassEngineResource.h"

namespace sw
{
    /**
     * @struct ViewGraphResource
     * @brief 뷰 그래프 엔진 자원의 이름 · 접근입니다. 이름은 한 번만 intern 한다(전역 문자열 표의 뮤텍스를 프레임마다 잡지 않는다).
     */
    struct ViewGraphResource
    {
        /** @brief 지난 프레임의 노출 기록(읽는 칸)입니다 — 톤맵하는 패스가 읽는다. */
        static const RenderGraphTextureSRV& getAutoExposureHistory() { return getHandles()._autoExposureHistory; }
        /** @brief 이번 프레임의 노출 기록(쓰는 칸)입니다 — 톤맵하는 패스가 히스토그램 컴퓨트(UAV) 또는 1 px 그리기(렌더 타깃)로 쓰고 같은 패스가 셰이더 읽기로 읽는다. */
        static const RenderGraphTextureUAV& getAutoExposureTarget() { return getHandles()._autoExposureTarget; }
        /** @brief FSR 1 의 EASU 출력(중간 RT)입니다 — Present 가 그리고 같은 패스의 RCAS 가 읽는다. */
        static const RenderGraphRenderTarget& getUpscaleIntermediate() { return getHandles()._upscaleIntermediate; }
        /** @brief 점광 · 스폿 그림자 캐시 층입니다 — 다시 그리는 프레임에만 등록한다(그림자 패스가 깊이로 그리고 같은 패스의 복원이 셰이더 읽기로 읽는다). */
        static const RenderGraphDepthWrite& getShadowCacheLayer() { return getHandles()._shadowCacheLayer; }
        /** @brief 같은 자리 후처리 머티리얼의 앞 결과 사본(톤맵 앞)입니다 — 출력을 복사해 다음 머티리얼이 읽는다. */
        static const RenderGraphTextureCopyDestination& getPostProcessChainBeforeTonemap() { return getHandles()._postProcessChainBeforeTonemap; }
        /** @brief 같은 자리 후처리 머티리얼의 앞 결과 사본(톤맵 뒤)입니다. */
        static const RenderGraphTextureCopyDestination& getPostProcessChainAfterTonemap() { return getHandles()._postProcessChainAfterTonemap; }
        /** @brief 뷰의 깊이 사본(R32 — 이번 프레임 장면 깊이를 옮겨 HZB 를 짓는다)입니다. 2 단계 가림의 뒤 단계 · 화면 공간 반사가 그리고(렌더 타깃) RW 텍스처로 읽는다. */
        static const RenderGraphRenderTarget& getDepthHistory() { return getHandles()._depthHistory; }
        /** @brief 뷰의 HZB 피라미드입니다(프레임 그래프 `HZB` 의 이 뷰 칸). */
        static const RenderGraphBufferUAV& getHZB() { return getHandles()._hzb; }
        /** @brief 뷰의 가림 타일입니다(프레임 그래프 `OcclusionTiles` 의 이 뷰 칸). */
        static const RenderGraphBufferUAV& getOcclusionTiles() { return getHandles()._occlusionTiles; }
        /** @brief 주 시점 컬링 슬롯의 간접 인자입니다(프레임 그래프 `CullArgs` 의 슬롯 0). 2 단계 가림의 뒤 단계가 개수를 더한다. */
        static const RenderGraphBufferUAV& getCullArgs() { return getHandles()._cullArgs; }
        /** @brief 주 시점 컬링 슬롯의 가시 목록입니다(프레임 그래프 `CullVisibleInstances` 의 슬롯 0). */
        static const RenderGraphBufferUAV& getCullVisibleInstances() { return getHandles()._cullVisibleInstances; }
        /** @brief 주 시점 컬링 슬롯의 LOD 전환 상태입니다(프레임 그래프 `CullLODState` 의 슬롯 0 — 그 슬롯에 상태가 있을 때만). */
        static const RenderGraphBufferUAV& getCullLODState() { return getHandles()._cullLODState; }
        /** @brief 뷰의 디퍼드 조명 타일 간접 인자입니다 — 분류를 돌릴 수 있는 뷰만 등록한다(조명 패스가 컴퓨트로 쓰고 같은 패스가 간접 그리기로 읽는다). */
        static const RenderGraphBufferUAV& getDeferredTileArgs() { return getHandles()._deferredTileArgs; }
        /** @brief 뷰의 디퍼드 조명 타일 목록입니다(타일 그리기의 정점 셰이더가 읽는다). */
        static const RenderGraphBufferUAV& getDeferredTileList() { return getHandles()._deferredTileList; }
        /** @brief 2 단계 가림의 차례 표시입니다(프레임 그래프 `OccludedOrders`). */
        static const RenderGraphBufferUAV& getOccludedOrders() { return getHandles()._occludedOrders; }

        /**
         * @brief 종류 표가 고른 엔진 자원 @p resource 의 그래프 접근입니다(`RenderGraphPassDesc::usesEngineResource`).
         * @details 장면 깊이 첨부(`SceneDepthAttachment`)는 첨부라 여기 없다 — 부르는 쪽이 첨부 접근으로 더한다.
         */
        static RenderGraphResourceAccess getEngineResource( RenderPassEngineResource resource ) { return getEngineResourceRow( resource )._access; }

        /**
         * @brief 그래프보다 오래 사는 엔진 자원(뷰가 가진 텍스처 · 프레임 그래프 버퍼의 이 뷰 칸)을 @p graph 에 Persistent 로 선언합니다 — 수명이 그래프 전체이고 "쓰지 않고 읽는다" 경고가 없다.
         * @details 종류 표 밖의 자동 노출 둘(톤맵하는 패스가 늘 읽고 쓴다)도 함께다. 그래프 임시 버퍼(디퍼드 타일)는 Transient 로 남는다.
         */
        static void declarePersistentResources( RenderGraph& graph )
        {
            graph.declareResource( getAutoExposureHistory()._name, RenderGraphResourceType::Persistent );
            graph.declareResource( getAutoExposureTarget()._name, RenderGraphResourceType::Persistent );
            for ( uint32 index = 0; index < kEngineResourceCount; ++index )
            {
                const EngineResourceRow row = getEngineResourceRow( static_cast<RenderPassEngineResource>( index ) );
                if ( row._type == RenderGraphResourceType::Persistent )
                    graph.declareResource( row._access._resource, RenderGraphResourceType::Persistent );
            }
        }

    private:
        /** @brief 핸들 전부를 한 번에 intern 해 두는 표입니다. 이름마다 함수 정적 지역을 두지 않고 초기화 가드는 `getHandles()` 하나다. */
        struct Handles
        {
            RenderGraphTextureSRV             _autoExposureHistory{ hashed_string( "AutoExposureHistory" ) };
            RenderGraphTextureUAV             _autoExposureTarget{ hashed_string( "AutoExposureTarget" ) };
            RenderGraphRenderTarget           _upscaleIntermediate{ hashed_string( "UpscaleIntermediate" ) };
            RenderGraphDepthWrite             _shadowCacheLayer{ hashed_string( "ShadowCacheLayer" ) };
            RenderGraphTextureCopyDestination _postProcessChainBeforeTonemap{ hashed_string( "PostProcessChainBeforeTonemap" ) };
            RenderGraphTextureCopyDestination _postProcessChainAfterTonemap{ hashed_string( "PostProcessChainAfterTonemap" ) };
            RenderGraphRenderTarget           _depthHistory{ hashed_string( "DepthHistory" ) };
            RenderGraphBufferUAV              _hzb{ hashed_string( "HZB" ) };
            RenderGraphBufferUAV              _occlusionTiles{ hashed_string( "OcclusionTiles" ) };
            RenderGraphBufferUAV              _cullArgs{ hashed_string( "CullArgs" ) };
            RenderGraphBufferUAV              _cullVisibleInstances{ hashed_string( "CullVisibleInstances" ) };
            RenderGraphBufferUAV              _cullLODState{ hashed_string( "CullLODState" ) };
            RenderGraphBufferUAV              _deferredTileArgs{ hashed_string( "DeferredTileArgs" ) };
            RenderGraphBufferUAV              _deferredTileList{ hashed_string( "DeferredTileList" ) };
            RenderGraphBufferUAV              _occludedOrders{ hashed_string( "OccludedOrders" ) };
        };

        static const Handles& getHandles()
        {
            static const Handles s_handles{};
            return s_handles;
        }

        /** @brief 종류 표 엔진 자원 하나의 접근과 그래프 수명입니다. */
        struct EngineResourceRow
        {
            RenderGraphResourceAccess _access;
            RenderGraphResourceType   _type{};
        };
        static constexpr uint32 kEngineResourceCount = static_cast<uint32>( RenderPassEngineResource::SceneDepthAttachment ); ///< 첨부인 SceneDepthAttachment 는 맨 끝이라 표 밖이다

        /** @brief 엔진 자원의 접근과 수명입니다. 디퍼드 타일 둘은 그래프가 만드는 임시 버퍼(`RenderGraph::createBuffer`)라 Transient 다. `default` 가 없어 새 열거자는 컴파일 오류다. */
        static EngineResourceRow getEngineResourceRow( RenderPassEngineResource resource )
        {
            constexpr RenderGraphResourceType kPersistent = RenderGraphResourceType::Persistent;
            constexpr RenderGraphResourceType kTransient  = RenderGraphResourceType::Transient;
            switch ( resource )
            {
                case RenderPassEngineResource::UpscaleIntermediate:
                {
                    return { getUpscaleIntermediate(), kPersistent };
                }
                case RenderPassEngineResource::DeferredTileArgs:
                {
                    return { getDeferredTileArgs(), kTransient };
                }
                case RenderPassEngineResource::DeferredTileList:
                {
                    return { getDeferredTileList(), kTransient };
                }
                case RenderPassEngineResource::ShadowCacheLayer:
                {
                    return { getShadowCacheLayer(), kPersistent };
                }
                case RenderPassEngineResource::PostProcessChainBeforeTonemap:
                {
                    return { getPostProcessChainBeforeTonemap(), kPersistent };
                }
                case RenderPassEngineResource::PostProcessChainAfterTonemap:
                {
                    return { getPostProcessChainAfterTonemap(), kPersistent };
                }
                case RenderPassEngineResource::DepthHistory:
                {
                    return { getDepthHistory(), kPersistent };
                }
                case RenderPassEngineResource::HZB:
                {
                    return { getHZB(), kPersistent };
                }
                case RenderPassEngineResource::HZBTiles:
                {
                    return { getOcclusionTiles(), kPersistent };
                }
                case RenderPassEngineResource::CullArgs:
                {
                    return { getCullArgs(), kPersistent };
                }
                case RenderPassEngineResource::CullVisibleInstances:
                {
                    return { getCullVisibleInstances(), kPersistent };
                }
                case RenderPassEngineResource::CullLODState:
                {
                    return { getCullLODState(), kPersistent };
                }
                case RenderPassEngineResource::OccludedOrders:
                {
                    return { getOccludedOrders(), kPersistent };
                }
                case RenderPassEngineResource::SceneDepthAttachment:
                case RenderPassEngineResource::Count:
                {
                    break;
                }
            }
            SW_ASSERT( false );
            return { getUpscaleIntermediate(), kPersistent };
        }
    };
} // namespace sw
