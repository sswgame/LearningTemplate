/**
 * @file VFXParticleRenderer.h
 * @brief 방출기마다의 입자 그리기(`GPUParticleBatch`)를 투명 패스에 빌보드로 그립니다(렌더 스레드). `FrameRenderer` 가 소유합니다.
 * @details 캔버스 렌더러(`CanvasRenderer`)와 같은 모양이다: 기록 전(`prepareFrame`)에 입자 버퍼와 텍스처를 갖추고, 기록 중(`drawBatches`)에는 바인딩과 드로우만 한다.
 *          CPU 방출기의 입자는 프레임마다 모두 이어 붙인 구조 버퍼 하나로 올리고(패스 전용 슬롯 t11 — `shaderslot::kPassBuffer`), 방출기 하나가 `drawInstanced( 6, 입자 수 )` 하나다.
 *          정렬 모드가 있는 CPU 방출기는 자리(`GPUTransparentParticleSlot::_order`)의 구간으로 순서 목록(t3, `shaderslot::kParticleOrderBuffer`)을 거쳐 입자를 고른다. 입자는 옮기지 않는다.
 *          GPU 방출기는 `VFXGPUSimulation` 이 프레임 그래프에서 만든 자기 렌더 입력을 t11 에 걸고 간접 인자(`drawIndirect`)로 그린다 — 입자 수를 CPU 가 모른다.
 *          PSO 와 PassCB 바인딩은 부르는 쪽(`FrameGraphExecutor::drawParticleSlots`)이 한다. 그리는 순서와 메시 투명 배치 사이의 자리는 스냅샷의 자리 목록이 정한다.
 *          메시 배치 사이에 끼는 자리마다 PSO 를 입자 것으로 바꿨다가 되돌린다(교차 정렬의 비용 — 자리가 이어지는 입자는 한 번에 그린다).
 *
 *          주의: 표본 효과의 텍스처(Kenney 파티클)는 RGB 가 알파와 함께 어두워지는 형태라 곧은 알파로 섞으면 가장자리가 두 번 곱해져 흐리다.
 *          지금은 색 커브(더하기 방출기는 1 보다 큰 HDR 색)로 맞췄다. 텍스처 임포트에 "알파만 마스크" 규칙이 필요해지면 후보로 따로 적는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PathTextureSet.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"
#include "Engine/Rendering/VFX/GPUParticle.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GPUCullSlotVisibility;
    struct GPUParticleBatch;
    struct GPUTransparentParticleSlot;

    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;
    class RHIUploadPhase;

    /**
     * @class VFXParticleRenderer
     * @brief 입자 버퍼 하나와 입자 텍스처(경로로 빌린 것)를 가집니다.
     */
    class FramePSOManager;
    struct RHIPipelineStateDesc;

    REFLECT( DevReflect )
    class SW_API VFXParticleRenderer
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 입자 PSO 의 서술입니다 — 투명 패스 PSO 의 렌더 상태(@p transparentDesc)를 물려받고 셰이더만 입자 셰이더 @p shaderPath 로 바꾼다(미리 곱한 알파 · 깊이 쓰기 없음 · 양면). */
        [[nodiscard]] static RHIPipelineStateDesc makePSODesc( const RHIPipelineStateDesc& transparentDesc, const string& shaderPath );

        /// @brief 플래그 루트 상수에서 빌보드 정렬(`VFXSpriteAlignment`, 두 비트)이 시작하는 비트입니다. particle.hlsl 의 kParticleAlignmentShift 와 같다.
        static constexpr uint32 kRootFlagAlignmentShift = SW_PARTICLE_ALIGNMENT_SHIFT;
        /// @brief 플래그 루트 상수에서 순서 구간이 시작하는 비트입니다. 위 비트는 구간의 첫 칸 + 1(0 = 순서 없음)이다. particle.hlsl 의 kParticleOrderShift 와 같다(루트 상수 16 칸이 다 차서 함께 싣는다).
        static constexpr uint32 kRootFlagOrderShift = SW_PARTICLE_ORDER_SHIFT;

        VFXParticleRenderer();
        ~VFXParticleRenderer();

        VFXParticleRenderer( const VFXParticleRenderer& )            = delete;
        VFXParticleRenderer& operator=( const VFXParticleRenderer& ) = delete;

        /**
         * @brief 이번 프레임의 입자를 올리고 텍스처를 빌립니다. 기록 시작 전에 부릅니다(버퍼 생성과 텍스처 읽기는 기록 중에 할 수 없다).
         * @details 방출기마다 버퍼 안 시작 위치를 기억한다(`drawBatches` 가 같은 목록으로 부른다). 처음 보는 텍스처 경로는 `TextureCache` 에서 빌리고 `release` 까지 든다.
         *          GPU 방출기(빌보드 · 띠 · 메시)의 상태와 매개변수도 여기서 갖춘다(`VFXGPUSimulation::prepareFrame`).
         * @param listMeshEmitter GPU 메시 방출기(인스턴스 칸 목록) — 그리기는 메시 경로가 한다
         * @param listParticleOrder 방출기 안 입자의 순서 목록(`GPUSceneSnapshot::Particles::_listOrder`) — 그대로 순서 버퍼로 올린다
         * @param input           렌더러 쪽 입력(PSO 유무 · 깊이 히스토리 · 인스턴스 버퍼). PSO 가 없으면 GPU 방출기를 그리지 않고 한 번 오류를 남긴다
         */
        void prepareFrame( const RHIUploadPhase& phase, const vector<GPUParticleBatch>& listBatch, vector_reference<const uint32> listParticleOrder, const vector<GPUVFXMeshEmitter>& listMeshEmitter,
                           vector_reference<const VFXGPUParticleSortJob> listGPUSortJob, uint32 gpuOrderCount, const VFXSimulationFrameInput& input );
        /** @brief GPU 방출기 시뮬레이션입니다 — 프레임 그래프가 자원을 등록하고(`registerFrameResources`) 세 프레임 패스(시뮬레이션 · 정렬 · 메시 쓰기)를 기록한다. */
        const VFXGPUSimulation& getGPUSimulation() const { return _gpuSimulation; }
        /**
         * @brief 지금 열린 렌더 패스에 @p listSlot 의 방출기마다 그리기 하나를 그 순서로 기록합니다. PSO 와 PassCB 는 부르는 쪽이 걸어 두었어야 합니다.
         * @details 투명 패스는 메시 투명 배치 사이의 자리마다 그 자리의 구간으로 부른다(`FrameGraphExecutor::drawParticleSlots`).
         * @param listBatch      `prepareFrame` 에 넘긴 것과 같은 목록(같은 프레임)
         * @param listSlot       그릴 입자 그리기(`GPUTransparentParticleSlot::_particleBatchIndex` 가 @p listBatch 의 번호)
         * @param visibility     이 뷰 컬링 슬롯의 패스 · 레이어(`GPUScene::getCullSlotVisibility`). 방출기의 `_instanceFlags` 가 통과하지 못하면 그리지 않는다
         * @return 그린 방출기 수입니다(텍스처가 없는 방출기는 그리지 않습니다)
         */
        uint32 drawBatches( IRHIPassCommandList& cmd, const vector<GPUParticleBatch>& listBatch, vector_reference<const GPUTransparentParticleSlot> listSlot,
                            const GPUCullSlotVisibility& visibility ) const;
        /** @brief 버퍼를 지우고 빌린 텍스처를 돌려줍니다(디바이스가 없으면 핸들만 잊습니다). 다음 `prepareFrame` 이 다시 만듭니다. */
        void release( IRHIDevice* pDevice );
        /**
         * @brief 입자 그리기가 있는 프레임에 입자 PSO 를 기록 시작 전에 만들어 둡니다(투명 패스 PSO 의 서술 위에 `makePSODesc` — PSO 는 관리자의 저장소에 있다).
         * @details 서술을 다시 짓는 것은 투명 패스 PSO 가 바뀌었거나 저장소가 그 PSO 를 놓았을 때(셰이더 핫 리로드)뿐이다 — 프레임마다는 지문 조회 하나다.
         */
        void ensurePSO( FramePSOManager& psoManager, bool bHasParticles );
        /** @brief 입자 PSO 입니다. 투명 패스 PSO 가 없거나 만들지 못했으면 0 입니다. */
        [[nodiscard]] RHIPipelineStateHandle findPSO( const FramePSOManager& psoManager ) const;

    private:
        /**
         * @brief CPU 방출기 하나의 그리기 인스턴스 수입니다. 띠는 이웃 입자 둘이 한 마디라 입자 수보다 하나 적고, 입자가 둘 못 되면 0 이다(그리지 않는다).
         * @details 빌더가 둘 이상만 싣는다는 약속에 기대면 0 개 띠의 `count - 1` 이 2^32 - 1 인스턴스가 된다. 그래서 여기서 막는다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint32 computeCPUInstanceCount( bool bRibbon, uint32 particleCount ) { return bRibbon ? ( particleCount >= 2u ? particleCount - 1u : 0u ) : particleCount; }
        /**
         * @brief CPU 방출기마다의 입자를 @p pDestination 의 그 방출기 시작 칸에 씁니다(GPU 방출기는 건너뛴다).
         * @details `prepareFrame` 이 입자 버퍼의 업로드 메모리에 바로 쓴다. 시작 칸은 그리기 기록의 입자 구간을 정한 쪽이 넘긴다(여기서 다시 세지 않는다).
         *          받는 메모리는 쓰기 결합일 수 있어 읽지 않는다.
         * @param listBatchBase 방출기마다의 시작 칸(@p listBatch 와 같은 길이, GPU 방출기 칸은 읽지 않는다)
         * @param pDestination 모든 CPU 방출기의 구간이 드는 만큼 쓸 수 있는 자리
         */
        FUNCTION( TestCallable )
        static void copyCPUParticles( const vector<GPUParticleBatch>& listBatch, const vector<uint32>& listBatchBase, GPUParticle* pDestination );

    private:
        vector<uint32>      _listBatchBase;   ///< 방출기마다 공유 버퍼 안 시작 위치(GPU 방출기는 자리표)
        vector<uint32>      _listDrawScratch; ///< 그리기 기록을 이어 붙인 사본(기록 형식은 .cpp 안에 있어 단어로 쥔다)
        PathTextureSet      _textures;        ///< 입자 텍스처 — 놓지 않고 `release` 까지 쥔다
        RHIStructuredBuffer _particleBuffer;
        /// @brief 방출기 안 입자의 순서 목록(`uint32`)입니다. 입자 그리기가 있는 프레임에는 비어 있어도 한 칸을 올려 늘 건다(셰이더가 선언한 슬롯을 비워 두지 않는다).
        RHIStructuredBuffer _orderBuffer;
        /// @brief 방출기마다의 그리기 기록(입자 구간 · 스프라이트 값, particle.hlsl `ParticleDrawData`)입니다. 원소 번호가 `listBatch` 의 번호다.
        RHIStructuredBuffer    _drawBuffer;
        VFXGPUSimulation       _gpuSimulation;
        uint32                 _uploadedParticleCount;
        RHIPipelineStateHandle _psoSource{ 0 };   ///< 입자 PSO 서술을 지은 투명 패스 PSO 입니다(바뀌면 서술 · 지문을 다시 짓는다)
        uint64                 _psoDescHash{ 0 }; ///< 입자 PSO 의 서술체 지문입니다. 0 이면 그리지 않는다
    };
} // namespace sw
