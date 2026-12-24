/**
 * @file StrandHairRenderer.h
 * @brief 씬의 가닥 머리카락(`StrandHairComponent`)을 컴퓨트로 시뮬레이션하고 주 시점의 불투명 패스에 그립니다(언리얼 Groom 자리). 렌더 스레드가 씁니다.
 * @details 그룸마다 쉬는 점 버퍼 · 상태 버퍼 · 상수 버퍼를 하나씩 둔다. 상태 버퍼의 머리 칸에 색 · 굵기 · 점 수를 시뮬레이션이 적어 그리기에 상수 버퍼가 없다.
 *          컴퓨트가 없는 백엔드는 그리지 않는다(대체 그림 없음). shortcut: 그림자를 드리우지 않고 깊이 프리패스에 없다. 긴 머리 콘텐츠가 생기면 그림자 패스에 넣는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/RHIStructuredBuffer.h"
#include "Engine/Rendering/Visual/Component/StrandHairComponent.h"

#include "scene/scene_compute_params.hlsli"

namespace sw
{
    class FramePSOManager;
    class IRHICommandList;
    class IRHIDevice;
    class IRHIPassCommandList;
    class RHIUploadPhase;
    struct ComputePipeline;
    struct RHIPipelineStateDesc;

    /**
     * @class StrandHairRenderer
     * @brief 가닥 머리카락의 GPU 상태 · 시뮬레이션 · 그리기입니다.
     */
    class SW_API StrandHairRenderer
    {
    public:
        /** @brief 불투명 패스 PSO 서술 @p opaqueDesc 위에 가닥 머리카락 PSO 서술을 짓습니다(컬링 없음, 깊이 쓰기). */
        static RHIPipelineStateDesc makePSODesc( const RHIPipelineStateDesc& opaqueDesc, const string& shaderPath );

        StrandHairRenderer();
        ~StrandHairRenderer();

        StrandHairRenderer( const StrandHairRenderer& )            = delete;
        StrandHairRenderer& operator=( const StrandHairRenderer& ) = delete;

        /** @brief 불투명 패스 PSO 에 맞춰 그리기 PSO 를 갖춥니다. @p bHasHair 가 거짓이면 잊습니다. */
        void ensurePSO( FramePSOManager& psoManager, bool bHasHair );
        /** @brief 그룸의 버퍼와 이번 걸음의 매개변수를 갖춥니다. 목록에 없는 그룸의 버퍼는 놓습니다. 기록 시작 전에 부릅니다. */
        void prepareFrame( const RHIUploadPhase& phase, const vector<StrandHairDrawData>& listDraw, float32 time, const float4& wind );
        /** @brief 그룸마다 한 걸음을 디스패치합니다(프레임 시작, 렌더 패스 밖). */
        void simulate( IRHICommandList& cmd, const ComputePipeline& pipeline );
        /** @brief 열린 렌더 패스에 그룸마다 드로우 하나를 냅니다. PSO 와 PassCB 는 부르는 쪽이 걸어 둔다. */
        void                   draw( IRHIPassCommandList& cmd ) const;
        RHIPipelineStateHandle findPSO( const FramePSOManager& psoManager ) const;
        /** @brief 시뮬레이션해 그릴 수 있는 가닥 수입니다(감시 값 `Render.StrandHairStrands`). */
        uint32 computeSimulatedStrandCount() const;
        void   release( IRHIDevice* pDevice );

    private:
        /** @brief 그룸 하나의 GPU 상태입니다. */
        struct Instance
        {
            shadermath::GPUStrandHairParams _params{};
            StrandHairShape                 _shape{};
            RHIStructuredBuffer             _rest{};
            RHIStructuredBuffer             _state{};
            RHIConstantBuffer               _paramsCb{};
            uint64                          _key{ 0 };
            float32                         _previousDelta{ 0.0f };
            uint16                          _teleportSerial{ 0 };
            bool                            _bSeen{ false };
            bool                            _bSimulated{ false }; ///< 상태 버퍼에 이 모양의 점이 있다. 아니면 다음 걸음이 쉬는 모양에서 시작하고 그리지 않는다
        };

        Instance&                 getOrCreateInstance( uint64 key );
        void                      prepareInstance( IRHIDevice& device, const StrandHairDrawData& draw, float32 deltaTime, const float4& wind );
        [[nodiscard]] static bool createBuffers( IRHIDevice& device, const StrandHairShape& shape, Instance& instance );
        static void               releaseBuffers( IRHIDevice* pDevice, Instance& instance );

    private:
        vector<Instance>       _listInstance;
        RHIPipelineStateHandle _psoSource;
        uint64                 _psoDescHash;
        float32                _previousTime;
    };
} // namespace sw
