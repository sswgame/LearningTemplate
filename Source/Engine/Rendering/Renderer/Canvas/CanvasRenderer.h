/**
 * @file CanvasRenderer.h
 * @brief 캔버스 그리기 목록을 GPU 로 그립니다(렌더 스레드). 준비 순서를 정하고 일괄마다 인스턴스 드로우와 렌더 텍스처 대상(월드 공간 UI) 그리기를 기록합니다.
 * @details 언리얼 `FSlateRHIRenderer` 에 해당합니다(게임 스레드가 만든 그리기 목록만 읽습니다). `FrameRenderer` 가 소유합니다.
 *          자원은 협력 객체가 나눠 듭니다: 글리프 아틀라스 텍스처(`CanvasGlyphAtlasTexture`), 캐시에서 빌린 텍스처(`CanvasTextureReferences`),
 *          사각형 구조 버퍼(`CanvasQuadBuffer`), 화면 마커 투영(`CanvasRenderer::MarkerProjection`). 이 클래스는 그 순서와 드로우 기록만 갖습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasGlyphAtlasTexture.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasQuadBuffer.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasTextureReferences.h"

namespace sw
{
    struct ComputePipeline;

    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    class RenderPSOCache;
    struct RHISurfaceRotation;

    /**
     * @class CanvasRenderer
     * @brief 캔버스 렌더러입니다. 기록 전(`prepareFrame`)에 자원을 갖추고, 기록 중(`drawList`)에는 조회와 기록만 합니다.
     * @details 아틀라스 페이지마다 CPU 미러를 보관해, 디바이스를 다시 만들거나 백엔드를 바꿔도 게임 스레드에 묻지 않고 페이지를 다시 업로드합니다
     *          (`release` 는 GPU 자원만 놓고 미러는 남깁니다). 사각형 버퍼는 프레임에 한 번 갱신합니다. 같은 프레임에 같은 버퍼를 두 번 갱신하지 않습니다.
     *          내용 번호(`CanvasFrameData::_contentRevision`)가 지난번과 같으면 갱신을 건너뜁니다.
     */
    class SW_API CanvasRenderer
    {
    public:
        CanvasRenderer();
        ~CanvasRenderer();

        CanvasRenderer( const CanvasRenderer& )            = delete;
        CanvasRenderer& operator=( const CanvasRenderer& ) = delete;

        /** @brief 이번 프레임의 캔버스를 맞바꾸기로 받습니다(지난 프레임의 저장소가 @p inoutFrame 으로 돌아간다). */
        void acceptFrame( CanvasFrameData& inoutFrame ) { std::swap( _frame, inoutFrame ); }
        /** @brief 이번 프레임에 그릴 캔버스입니다. */
        const CanvasFrameData& getFrame() const { return _frame; }
        /**
         * @brief 받은 캔버스를 그릴 준비를 합니다. 기록 시작 전에 부릅니다(버퍼와 텍스처 생성, bindless 등록은 기록 중에 할 수 없습니다).
         * @details 페이지 텍스처를 만들거나(없으면) 바뀐 구간의 업로드를 내고
         *          (GPU 완료를 기다리지 않는다 — 새 페이지는 첫 업로드가 끝난 이후 프레임부터 그려진다),
         *          사각형 버퍼를 갱신합니다. 주 출력 다음에 렌더 텍스처 대상들을 이어 한 버퍼에 담아(같은 프레임에 버퍼를 두 번 갱신하지 않게) 갱신하고, 대상마다 시작 위치는
         *          `CanvasQuadBuffer::getTargetQuadBase` 로 얻습니다. 프로파일 항목은 RT.Canvas.Upload 입니다.
         *          그 앞에 렌더 텍스처 대상을 `TextureCache` 에서 빌리고(위젯이 그리기 크기를 바꾸면 다시 만듭니다) 목록에서 사라진 대상은 돌려줍니다.
         *          대상 포맷의 캔버스 PSO 가 셋업(@p psoCache, `FramePSOManager::createOutputPSOs`)에 없으면 그 대상은 처음 빌릴 때 오류로 거절하고 그리지 않습니다.
         */
        void prepareFrame( const RHIUploadPhase& phase, const RenderPSOCache& psoCache );
        /**
         * @brief 글리프 아틀라스 업로드 @p inoutListUpload 를 거울에 옮기고 비웁니다. 디바이스가 없어도 된다(거울은 CPU 바이트다).
         * @details 업로드는 차분이라 그리지 않고 버리는 패킷의 것도 받아야 한다 — 렌더 스레드가 패킷 차분(`RenderFramePacketDeltas`)을 받자마자 부른다(`RenderThread::executePacket`).
         */
        void acceptAtlasUploads( vector<GlyphAtlasUpload>& inoutListUpload, GlyphAtlas* pSource );
        /**
         * @brief 목록 하나를 지금 열린 렌더 패스에 그립니다. 일괄마다 가위, 루트 상수(시작, 텍스처 넷, 대상 크기, 색각 보정, 회전 수), `drawInstanced( 6, n )` 을 기록합니다.
         * @param quadBase       사각형 버퍼에서 이 목록이 시작하는 위치(주 출력 0, 대상은 `CanvasQuadBuffer::getTargetQuadBase`)
         * @param pso            대상 포맷의 캔버스 PSO
         * @param target         대상의 회전과 논리 픽셀 크기(셰이더의 NDC 변환 · 가위). 미리 돌린 백버퍼면 셰이더가 클립 위치를, 여기서 가위를 돌린다. 텍스처 대상은 Identity 다
         * @param colorVisionMode 색각 보정 방식(`CanvasFrameData::_colorVisionMode`, 주 출력만 쓰고 렌더 텍스처 대상은 0)
         * @return 그린 일괄 수입니다
         */
        uint32 drawList( IRHIPassCommandList& cmd, const CanvasDrawList& list, uint32 quadBase, RHIPipelineStateHandle pso, const RHISurfaceRotation& target,
                         uint32 colorVisionMode = 0 ) const;
        /**
         * @brief 렌더 텍스처 대상(월드 공간 UI)을 지우고 그립니다. 내용 번호와 텍스처가 지난번과 같은 대상은 건너뜁니다(언리얼 위젯 컴포넌트의 다시 그리기 조건에 해당합니다).
         * @details 장면 뷰가 그 텍스처를 읽기 전에 먼저 제출하는 프리패스 리스트에 기록한다. PSO 는 대상 포맷의 출력 PSO(`RenderPSOCache::findOutputPSO`)뿐이다 —
         *          셋업에 없는 포맷의 대상은 등록(`prepareFrame`)이 이미 거절하고 알렸으므로 여기서는 그리지 않는다(다른 포맷의 PSO 로 대신 그리지 않는다).
         *          그린 텍스처는 셰이더가 읽으므로(머티리얼, 에디터 이미지) 읽기 상태로 둔다.
         */
        void drawTargets( IRHICommandList& cmd, const RenderPSOCache& psoCache );
        /**
         * @brief 화면 마커 투영 컴퓨트(`canvas_marker.hlsl`)를 기록합니다. 마커 입력(`CanvasFrameData::_listMarker`)이 있는 프레임에만 돌고, 렌더 패스 밖(프레임 그래프)에서 부릅니다 —
         *        `prepareFrame` 이 사각형 버퍼에 올린 앵커 원소 중 켜진 마커의 것을 화면 좌표 · 배율로 덮어쓰고, 캔버스 그리기(셰이더 읽기)를 위해 읽기 상태로 돌려놓는다.
         * @param instanceBuffer GPUScene 인스턴스 버퍼와 그 SRV 입니다(`GPUScene::getInstanceBuffer` 의 `_buffer` · `_srv`). 인스턴스 칸을 읽는 마커가 있으면 읽기 상태로 전환해 바인딩한다. 없으면 @p placeholderSRV 를 건다(읽지 않는다).
         * @param pipeline `CanvasMarker` 의 엔진 컴퓨트 PSO 입니다. 비면(셰이더가 쿠킹되지 않았거나 컴퓨트 능력이 없는 백엔드) 오류를 한 번 남기고 아무것도 하지 않습니다 —
         *        그 마커는 CPU 가 앵커 배율을 0 으로 올렸으므로 그려지지 않는다(CPU 투영으로 대신하지 않는다).
         * @param bShowInstanceSlots 보기 모드 `MarkerSlots` 입니다 — 참이면 컴퓨트가 앵커의 네 번째 값에 인스턴스 칸 유무 코드를 써 캔버스가 마커 위젯을 칠한다.
         */
        void recordMarkerProjection( IRHIPassCommandList& cmd, const ComputePipeline& pipeline, RHIBufferHandle instanceBuffer, RHIBufferSRVIndex instanceSRV, RHIBufferSRVIndex placeholderSRV,
                                     bool bShowInstanceSlots );
        /** @brief 마지막 `prepareFrame` 에서 주 출력 사각형이 버퍼에서 시작하는 위치입니다(버퍼 맨 앞은 화면 앵커입니다). */
        uint32 getMainQuadBase() const { return _quadBuffer.getMainQuadBase(); }
        /** @brief 이번 프레임 사각형 버퍼(앵커 · 주 출력 · 대상)입니다. 마커 투영이 쓰는 프레임에 프레임 그래프 표가 등록한다(`CanvasMarkers`). */
        const RHIStructuredBuffer& getQuadBuffer() const { return _quadBuffer.getSlot(); }
        /** @brief 이번 프레임 마커 투영 컴퓨트가 돌릴 마커 수입니다(0 이면 돌지 않는다). */
        uint32 getMarkerCount() const { return _markers.getMarkerCount(); }
        /** @brief 마지막 `prepareFrame` 에서 개발 겹치기 사각형이 버퍼에서 시작하는 위치입니다. */
        uint32 getDevOverlayQuadBase() const { return _quadBuffer.getDevOverlayQuadBase(); }
        /**
         * @brief GPU 자원을 해제합니다(디바이스가 없으면 핸들만 잊습니다). 아틀라스 미러는 남깁니다. 다음 `prepareFrame` 이 다시 업로드합니다.
         * @details 경로로 빌린 이미지와 렌더 텍스처 대상은 캐시에 돌려줍니다(다음 `prepareFrame` 이 다시 빌립니다).
         */
        void release( IRHIDevice* pDevice );

    private:
        /**
         * @class MarkerProjection
         * @brief GPU 가 투영하는 화면 마커입니다. 기록 전(`prepare`)에 입력 행을 올리고, 프레임 그래프(`record`)에서 사각형 버퍼의 앵커 원소를 씁니다.
         * @details `CanvasRenderer` 가 값으로 소유합니다. 컴퓨트는 사각형 버퍼(`CanvasQuadBuffer`) 맨 앞의 앵커 원소를 화면 좌표 · 배율로 덮어씁니다.
         */
        class SW_API MarkerProjection
        {
        public:
            MarkerProjection();
            ~MarkerProjection();

            MarkerProjection( const MarkerProjection& )            = delete;
            MarkerProjection& operator=( const MarkerProjection& ) = delete;

            /** @brief 마커 입력 행을 만들어 올립니다. 켜진 마커가 없거나 버퍼를 만들지 못하면 마커 수를 0 으로 둡니다(컴퓨트를 돌리지 않는다). */
            void prepare( const RHIUploadPhase& phase, const CanvasFrameData& frame );
            /**
             * @brief 화면 마커 투영 컴퓨트를 기록합니다. 마커 입력이 있는 프레임에만 돌고, 렌더 패스 밖(프레임 그래프)에서 부릅니다 —
             *        @p quadBuffer 에 올린 앵커 원소 중 켜진 마커의 것을 화면 좌표 · 배율로 덮어쓰고, 캔버스 그리기(셰이더 읽기)를 위해 읽기 상태로 돌려놓는다.
             * @details 인자는 `CanvasRenderer::recordMarkerProjection` 과 같습니다.
             */
            void record( IRHIPassCommandList& cmd, const CanvasQuadBuffer& quadBuffer, const ComputePipeline& pipeline, RHIBufferHandle instanceBuffer, RHIBufferSRVIndex instanceSRV,
                         RHIBufferSRVIndex placeholderSRV, bool bShowInstanceSlots ) const;
            /** @brief 입력 행 버퍼를 해제합니다(디바이스가 없으면 핸들만 잊습니다). */
            void release( IRHIDevice* pDevice );

            /** @brief 이번 프레임 컴퓨트가 돌릴 마커 기록 수입니다(0 이면 돌리지 않는다 — 사각형 버퍼에 UAV 가 필요한지도 이것으로 정한다). */
            uint32 getMarkerCount() const { return _markerCount; }

        private:
            vector<float4>      _listMarkerRowScratch;      ///< 마커 입력 행의 사본입니다(`canvas_marker.hlsl` 의 kRow* 배치)
            RHIStructuredBuffer _markerRowBuffer;           ///< 마커 입력 행(float4)입니다. 마커가 있는 프레임마다 다시 올린다.
            uint32              _markerCount;               ///< 이번 프레임 컴퓨트가 돌릴 마커 기록 수(0 이면 돌리지 않는다)
            uint8               _bMarkerReadsInstances : 1; ///< 이번 프레임 마커 중 GPUScene 인스턴스 칸을 읽는 것이 있다(인스턴스 버퍼를 읽기 상태로 둔다).
        };

        /**
         * @brief 일괄 텍스처 하나의 SRV 입니다(직접 텍스처 · 경로 이미지 · 아틀라스 페이지 순). 없으면 kInvalidDescriptorIndex 입니다.
         * @details 경로 이미지 조회(선형 검색)를 한 번만 하려고 이미지 객체도 @p pOutImage 로 준다(직접 텍스처 · 경로 이미지, 아틀라스 페이지이거나 아직 없으면 nullptr).
         */
        RHITextureSRVIndex findTextureSRV( const CanvasTextureRef& texture, const Texture2D*& pOutImage ) const;
        /**
         * @brief 목록의 그림이 이대로 굳어도 되면 true 입니다 — 읽는 중인 이미지 · 올리는 중인 글리프 페이지가 없고, 프레임마다 바뀌는 렌더 텍스처를 그리지 않는다.
         * @details 거짓이면 그 대상은 내용 번호가 같아도 다음 프레임에 다시 그린다. 굳히면 월드 위젯의 글 · 그림이 내용이 바뀔 때까지 빈 채 남는다.
         */
        bool hasAllTextures( const CanvasDrawList& list ) const;

    private:
        CanvasFrameData         _frame;      ///< 이번 프레임의 캔버스(`acceptFrame`)
        CanvasGlyphAtlasTexture _atlas;      ///< 글리프 아틀라스 페이지의 CPU 미러와 GPU 텍스처
        CanvasTextureReferences _textures;   ///< `TextureCache` 에서 빌린 경로 이미지와 렌더 텍스처 대상
        CanvasQuadBuffer        _quadBuffer; ///< 앵커 · 주 출력 · 대상 사각형을 이은 구조 버퍼
        MarkerProjection        _markers;    ///< 화면 마커 투영 컴퓨트의 입력과 디스패치
    };
} // namespace sw
