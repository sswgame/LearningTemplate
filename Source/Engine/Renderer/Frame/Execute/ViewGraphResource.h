/**
 * @file ViewGraphResource.h
 * @brief 뷰 그래프 패스 종류가 쓰는 엔진 자원(첨부 밖 — 뷰가 가진 텍스처 · 프레임 그래프 버퍼의 이 뷰 칸)의 접근 핸들입니다.
 * @details 파이프라인 XML 은 첨부만 적는다. 패스 종류가 스스로 쓰는 엔진 자원(자동 노출 기록 · FSR 중간 RT · 그림자 캐시 층 · 깊이 사본 · HZB · 컬링 버퍼)은
 *          종류가 선언한다(`FrameRecorder::registerPassCallbacks`) — 언리얼 RDG 패스 파라미터가 패스 형식에 박힌 자원을 적는 자리다. 핸들은 뷰마다 `FrameRecorder::registerViewResources`
 *          가 칸 0 으로 등록한다(이 뷰의 것만 — 등록 조건이 곧 실행 조건이다). 패스 몸통은 이 핸들로만 그 자원을 받고(`RenderGraphPassContext::getTexture` · `getBuffer`) 패스 안 왕복도
 *          이 핸들로 옮긴다(`RenderGraphPassContext::transition`).
 *          프레임 그래프도 같은 버퍼를 같은 이름으로 쓴다(깊이 사본 · HZB · 가림 타일 · 컬링 버퍼 · 차례 표시 — `FramePassRecorder` · `HZBOcclusion`). 이름은 이 한 곳에만 있다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Engine/Renderer/Graph/RenderGraph.h"
#include "Engine/Renderer/Pipeline/RenderPassEngineResource.h"

namespace sw
{
    /**
     * @struct ViewGraphResource
     * @brief 뷰 그래프 엔진 자원의 이름 · 접근입니다. 이름은 한 번만 intern 한다(전역 문자열 표의 뮤텍스를 프레임마다 잡지 않는다).
     */
    struct ViewGraphResource
    {
        /** @brief 지난 프레임의 노출 기록(읽는 칸)입니다 — 톤맵하는 패스가 읽는다. */
        static RenderGraphTextureSRV autoExposureHistory()
        {
            static const hashed_string kName( "AutoExposureHistory" );
            return RenderGraphTextureSRV{ kName };
        }
        /** @brief 이번 프레임의 노출 기록(쓰는 칸)입니다 — 톤맵하는 패스가 히스토그램 컴퓨트(UAV) 또는 1 px 그리기(렌더 타깃)로 쓰고 같은 패스가 셰이더 읽기로 읽는다. */
        static RenderGraphTextureUAV autoExposureTarget()
        {
            static const hashed_string kName( "AutoExposureTarget" );
            return RenderGraphTextureUAV{ kName };
        }
        /** @brief FSR 1 의 EASU 출력(중간 RT)입니다 — Present 가 그리고 같은 패스의 RCAS 가 읽는다. */
        static RenderGraphRenderTarget upscaleIntermediate()
        {
            static const hashed_string kName( "UpscaleIntermediate" );
            return RenderGraphRenderTarget{ kName };
        }
        /** @brief 점광 · 스폿 그림자 캐시 층입니다 — 다시 그리는 프레임에만 등록한다(그림자 패스가 깊이로 그리고 같은 패스의 복원이 셰이더 읽기로 읽는다). */
        static RenderGraphDepthWrite shadowCacheLayer()
        {
            static const hashed_string kName( "ShadowCacheLayer" );
            return RenderGraphDepthWrite{ kName };
        }
        /** @brief 같은 자리 후처리 머티리얼의 앞 결과 사본(톤맵 앞)입니다 — 출력을 복사해 다음 머티리얼이 읽는다. */
        static RenderGraphTextureCopyDestination postProcessChainBeforeTonemap()
        {
            static const hashed_string kName( "PostProcessChainBeforeTonemap" );
            return RenderGraphTextureCopyDestination{ kName };
        }
        /** @brief 같은 자리 후처리 머티리얼의 앞 결과 사본(톤맵 뒤)입니다. */
        static RenderGraphTextureCopyDestination postProcessChainAfterTonemap()
        {
            static const hashed_string kName( "PostProcessChainAfterTonemap" );
            return RenderGraphTextureCopyDestination{ kName };
        }
        /** @brief 뷰의 깊이 사본(R32 — 이번 프레임 장면 깊이를 옮겨 HZB 를 짓는다)입니다. 2 단계 가림의 뒤 단계 · 화면 공간 반사가 그리고(렌더 타깃) RW 텍스처로 읽는다. */
        static RenderGraphRenderTarget depthHistory()
        {
            static const hashed_string kName( "DepthHistory" );
            return RenderGraphRenderTarget{ kName };
        }
        /** @brief 뷰의 HZB 피라미드입니다(프레임 그래프 `HZB` 의 이 뷰 칸). */
        static RenderGraphBufferUAV hzb()
        {
            static const hashed_string kName( "HZB" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 뷰의 가림 타일입니다(프레임 그래프 `OcclusionTiles` 의 이 뷰 칸). */
        static RenderGraphBufferUAV occlusionTiles()
        {
            static const hashed_string kName( "OcclusionTiles" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 주 시점 컬링 슬롯의 간접 인자입니다(프레임 그래프 `CullArgs` 의 슬롯 0). 2 단계 가림의 뒤 단계가 개수를 더한다. */
        static RenderGraphBufferUAV cullArgs()
        {
            static const hashed_string kName( "CullArgs" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 주 시점 컬링 슬롯의 가시 목록입니다(프레임 그래프 `CullVisibleInstances` 의 슬롯 0). */
        static RenderGraphBufferUAV cullVisibleInstances()
        {
            static const hashed_string kName( "CullVisibleInstances" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 주 시점 컬링 슬롯의 LOD 전환 상태입니다(프레임 그래프 `CullLODState` 의 슬롯 0 — 그 슬롯에 상태가 있을 때만). */
        static RenderGraphBufferUAV cullLODState()
        {
            static const hashed_string kName( "CullLODState" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 뷰의 디퍼드 조명 타일 간접 인자입니다 — 분류를 돌릴 수 있는 뷰만 등록한다(조명 패스가 컴퓨트로 쓰고 같은 패스가 간접 그리기로 읽는다). */
        static RenderGraphBufferUAV deferredTileArgs()
        {
            static const hashed_string kName( "DeferredTileArgs" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 뷰의 디퍼드 조명 타일 목록입니다(타일 그리기의 정점 셰이더가 읽는다). */
        static RenderGraphBufferUAV deferredTileList()
        {
            static const hashed_string kName( "DeferredTileList" );
            return RenderGraphBufferUAV{ kName };
        }
        /** @brief 2 단계 가림의 차례 표시입니다(프레임 그래프 `OccludedOrders`). */
        static RenderGraphBufferUAV occludedOrders()
        {
            static const hashed_string kName( "OccludedOrders" );
            return RenderGraphBufferUAV{ kName };
        }

        /**
         * @brief 종류 표가 고른 엔진 자원 @p resource 의 그래프 접근입니다(`RenderGraphPassDesc::usesEngineResource`). 표는 열거 차례다.
         * @details 장면 깊이 첨부(`SceneDepthAttachment`)는 첨부라 여기 없다 — 부르는 쪽이 첨부 접근으로 더한다.
         */
        static RenderGraphResourceAccess getEngineResource( RenderPassEngineResource resource )
        {
            const uint32 index = static_cast<uint32>( resource );
            SW_ASSERT( index < kEngineResourceCount );
            return getEngineResourceTable()[index]._access;
        }

        /**
         * @brief 그래프보다 오래 사는 엔진 자원(뷰가 가진 텍스처 · 프레임 그래프 버퍼의 이 뷰 칸)을 @p graph 에 Persistent 로 선언합니다 — 수명이 그래프 전체이고 "쓰지 않고 읽는다" 경고가 없다.
         * @details 종류 표 밖의 자동 노출 둘(톤맵하는 패스가 늘 읽고 쓴다)도 함께다. 그래프 임시 버퍼(디퍼드 타일)는 Transient 로 남는다.
         */
        static void declarePersistentResources( RenderGraph& graph )
        {
            graph.declareResource( autoExposureHistory()._resource, RenderGraphResourceKind::Persistent );
            graph.declareResource( autoExposureTarget()._resource, RenderGraphResourceKind::Persistent );
            for ( const EngineResourceRow& row : getEngineResourceTable() )
            {
                if ( row._kind == RenderGraphResourceKind::Persistent )
                    graph.declareResource( row._access._resource, RenderGraphResourceKind::Persistent );
            }
        }

    private:
        /** @brief 종류 표 엔진 자원 하나의 접근과 그래프 수명입니다. */
        struct EngineResourceRow
        {
            RenderGraphResourceAccess _access;
            RenderGraphResourceKind   _kind;
        };
        static constexpr uint32 kEngineResourceCount = static_cast<uint32>( RenderPassEngineResource::SceneDepthAttachment ); ///< 첨부인 SceneDepthAttachment 는 맨 끝이라 표 밖이다

        /** @brief 엔진 자원 열거 차례의 표입니다. 디퍼드 타일 둘은 그래프가 만드는 임시 버퍼(`RenderGraph::createBuffer`)라 Transient 다. */
        static const EngineResourceRow ( &getEngineResourceTable() )[kEngineResourceCount]
        {
            constexpr RenderGraphResourceKind kPersistent = RenderGraphResourceKind::Persistent;
            constexpr RenderGraphResourceKind kTransient  = RenderGraphResourceKind::Transient;
            static const EngineResourceRow    kArrRow[]   = {
                {          upscaleIntermediate(), kPersistent},
                {             deferredTileArgs(),  kTransient},
                {             deferredTileList(),  kTransient},
                {             shadowCacheLayer(), kPersistent},
                {postProcessChainBeforeTonemap(), kPersistent},
                { postProcessChainAfterTonemap(), kPersistent},
                {                 depthHistory(), kPersistent},
                {                          hzb(), kPersistent},
                {               occlusionTiles(), kPersistent},
                {                     cullArgs(), kPersistent},
                {         cullVisibleInstances(), kPersistent},
                {                 cullLODState(), kPersistent},
                {               occludedOrders(), kPersistent}
            };
            static_assert( sizeof( kArrRow ) / sizeof( kArrRow[0] ) == kEngineResourceCount, "엔진 자원 열거와 접근 표의 차례 · 수가 같아야 한다(첨부인 SceneDepthAttachment 는 맨 끝)" );
            return kArrRow;
        }
    };
} // namespace sw
