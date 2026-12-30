/**
 * @file StrandHairRenderer.h
 * @brief 씬의 가닥 머리카락(`StrandHairComponent`)을 컴퓨트로 시뮬레이션하고 그립니다(언리얼 Groom 자리). 렌더 스레드가 씁니다.
 * @details 그룸마다 쉬는 점 버퍼 · 상태 버퍼 · 상수 버퍼를 하나씩 둔다. 상태 버퍼의 머리 칸에 색 · 굵기 · 점 수를 시뮬레이션이 적어 그리기에 상수 버퍼가 없다.
 *          색은 주 시점의 불투명 패스, 깊이는 주 시점의 깊이 프리패스와 그림자 타일(캐스케이드 · 점광 · 스폿)에 그린다. 그림자 캐시 층 · 가상 그림자 페이지에는 넣지 않는다
 *          (둘은 정적 메시만 담는다). 컴퓨트가 없는 백엔드는 그리지 않는다(대체 그림 없음).
 *          shortcut: 그림자 타일마다 모든 가닥을 그린다(가닥은 컬링하지 않는다). 그룸이 많아지면 타일 절두체로 그룸을 거른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Visual/Component/StrandHairComponent.h"

#include "shared/scene/scene_compute_params.hlsli"

namespace sw
{
    class FramePSOManager;
    class IRHICommandList;
    class IRHIDevice;
    class IRHIPassCommandList;
    class RHIUploadPhase;
    struct ComputePipeline;
    struct RHIPipelineStateDesc;
    struct RenderGraphPassDesc;

    /**
     * @class StrandHairRenderer
     * @brief 가닥 머리카락의 GPU 상태 · 시뮬레이션 · 그리기입니다.
     */
    class SW_API StrandHairRenderer
    {
    public:
        /** @brief 불투명 패스 PSO 서술 @p opaqueDesc 위에 가닥 머리카락 PSO 서술을 짓습니다(컬링 없음, 깊이 쓰기). */
        static RHIPipelineStateDesc makePSODesc( const RHIPipelineStateDesc& opaqueDesc, const string& shaderPath );

        /** @brief 깊이만 쓰는 패스(깊이 프리패스 · 그림자)의 PSO 서술 @p passDesc 위에 가닥 깊이 PSO 서술을 짓습니다(픽셀 단계 · 컬링 없음, 깊이 형식 · 바이어스는 패스 것). */
        static RHIPipelineStateDesc makeDepthPSODesc( const RHIPipelineStateDesc& passDesc, const string& shaderPath );

        StrandHairRenderer();
        ~StrandHairRenderer();

        StrandHairRenderer( const StrandHairRenderer& )            = delete;
        StrandHairRenderer& operator=( const StrandHairRenderer& ) = delete;

        /** @brief 이번 프레임의 그룸을 맞바꾸기로 받습니다(지난 프레임의 저장소가 @p inoutListDraw 로 돌아간다). @p bEnabled 가 거짓이면(`gv_strandHair`) 그룸이 없는 것과 같습니다. */
        void acceptDraws( vector<StrandHairDrawData>& inoutListDraw, bool bEnabled );
        /** @brief 이번 프레임에 받은 그룸이 있으면 true 입니다. */
        bool hasDraws() const { return _listDraw.empty() == false; }
        /** @brief 불투명 패스와 @p listPass 의 깊이 프리패스 · 그림자 패스 PSO 에 맞춰 그리기 PSO 를 갖춥니다. 받은 그룸이 없으면 잊습니다. */
        void ensurePSO( FramePSOManager& psoManager, const vector<RenderGraphPassDesc>& listPass );
        /** @brief 받은 그룸의 버퍼와 이번 걸음의 매개변수를 갖춥니다. 받지 않은 그룸의 버퍼는 놓습니다. 기록 시작 전에 부릅니다. */
        void prepareFrame( const RHIUploadPhase& phase, float32 time, const float4& wind );
        /** @brief 그룸마다 한 걸음을 디스패치합니다(프레임 시작, 렌더 패스 밖). */
        void simulate( IRHICommandList& cmd, const ComputePipeline& pipeline );
        /** @brief 열린 렌더 패스에 그룸마다 드로우 하나를 냅니다. PSO 와 PassCB 는 부르는 쪽이 걸어 둔다. */
        void                   draw( IRHIPassCommandList& cmd ) const;
        RHIPipelineStateHandle findPSO( const FramePSOManager& psoManager ) const;
        /** @brief 깊이만 쓰는 패스 @p pass 의 PSO 입니다. 없으면 0 입니다. */
        RHIPipelineStateHandle findDepthPSO( const FramePSOManager& psoManager, const RenderGraphPassDesc& pass ) const;
        /** @brief 그림자 타일 하나에 그렸음을 셉니다(감시 값 `Render.StrandHairShadowDraws`). 패스를 병렬로 기록해 원자 값이다. */
        void   recordShadowDraw() { _shadowDrawCount.fetch_add( 1 ); }
        uint32 getShadowDrawCount() const { return _shadowDrawCount.load(); }
        /** @brief 시뮬레이션해 그릴 수 있는 가닥 수입니다(감시 값 `Render.StrandHairStrands`). */
        uint32 computeSimulatedStrandCount() const;
        void   release( IRHIDevice* pDevice );

    private:
        /** @brief 그룸 하나의 GPU 상태입니다. */
        struct Instance
        {
            shadermath::GPUStrandHairParams _params{};
            StrandHairShape                 _shape{};
            /// @brief 버퍼를 만든 그룸 판입니다(없으면 절차 모양). 판이 바뀌면 버퍼를 다시 만든다.
            shared_ptr<const StrandGroomAsset> _pGroom{};
            RHIStructuredBuffer                _rest{};
            RHIStructuredBuffer                _state{};
            RHIStructuredBuffer                _density{};
            /// @brief 디스패치 종류(SW_STRAND_HAIR_MODE_*)마다 상수 버퍼 하나입니다. 한 커맨드 목록에서 값을 다시 쓰면 앞 디스패치가 뒤 값을 읽습니다.
            RHIConstantBuffer _arrParamsCb[SW_STRAND_HAIR_MODE_SOLVE + 1]{};
            uint64            _key{ 0 };
            float32           _restReach{ 0.0f }; ///< 컴포넌트 원점에서 가장 먼 쉬는 점까지(로컬). 밀도 격자의 반폭
            float32           _previousDelta{ 0.0f };
            uint16            _teleportSerial{ 0 };
            bool              _bSeen{ false };
            bool              _bSimulated{ false }; ///< 상태 버퍼에 이 모양의 점이 있다. 아니면 다음 걸음이 쉬는 모양에서 시작하고 그리지 않는다
        };

        /** @brief 깊이 패스 하나의 PSO 입니다. */
        struct DepthPSO
        {
            const RenderGraphPassDesc* _pPass{ nullptr };
            RHIPipelineStateHandle     _source{ 0 };
            uint64                     _descHash{ 0 };
        };

        void                      ensureDepthPSO( FramePSOManager& psoManager, const RenderGraphPassDesc& pass );
        Instance&                 getOrCreateInstance( uint64 key );
        void                      prepareInstance( IRHIDevice& device, const StrandHairDrawData& draw, float32 deltaTime, const float4& wind );
        [[nodiscard]] static bool createBuffers( IRHIDevice& device, const StrandHairDrawData& draw, Instance& instance );
        static void               releaseBuffers( IRHIDevice* pDevice, Instance& instance );

    private:
        vector<StrandHairDrawData> _listDraw; ///< 이번 프레임의 그룸(`acceptDraws`)
        vector<Instance>           _listInstance;
        vector<DepthPSO>           _listDepthPSO;
        atomic<uint32>             _shadowDrawCount;
        float32                    _previousTime;
        RHIPipelineStateHandle     _psoSource;
        uint64                     _psoDescHash;
    };
} // namespace sw
