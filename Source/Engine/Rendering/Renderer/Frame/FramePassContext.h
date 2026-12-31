/**
 * @file FramePassContext.h
 * @brief 패스 하나를 기록하는 동안 쓰는 로컬 상태(`FramePassContext`)입니다. 렌더러와 그 협력 객체(패스 실행 · 후처리 · 확장 패스)가 함께 씁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameResourceRegistry.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <cstddef>

namespace sw
{
    struct FrameViewTarget;
    class IRHIPassCommandList;
    struct RenderGraphPassContext;
    class RHIRenderPassBeginInfo;
    class ShaderBindingLayout;
    class SharedConstantBufferTable;

    /** @brief 그림자 패스가 그릴 배치를 정적 여부(`GPUMeshBatch::_bStaticShadowCaster`)로 거르는 방식입니다. 그림자 캐시가 쓴다(`FrameGraphExecutor::drawLocalShadowTiles`). */
    ENUM()
    enum class ShadowCasterFilter : uint8
    {
        All,         ///< 거르지 않는다(그림자 캐시가 아닌 모든 그리기)
        StaticOnly,  ///< 정적 배치만 — 캐시 층을 다시 그릴 때
        MovableOnly, ///< 움직이는 배치만 — 캐시 층을 옮긴 칸 위에
    };

    /**
     * @brief 패스 하나를 기록하는 동안 쓰는 로컬 상태입니다.
     * @details 병렬 기록에서는 패스마다 하나씩 존재한다. 주의: 이 값들을 FrameRenderer 멤버로 두고
     *          저장하고 복원하면 "한 번에 한 패스만 돈다" 는 전제가 생기고, 병렬 기록에서 패스끼리 값을 덮어쓴다.
     *          상수 버퍼도 패스마다 따로 있어야 한다. 하나를 공유하면 기록은 지연되고
     *          버퍼 쓰기는 즉시 일어나므로, replay 시점에는 마지막으로 쓴 값만 남는다.
     */
    struct FramePassContext
    {
        /**
         * @brief 그리기 하나의 루트 상수 블록입니다(binding.hlsli 2 절 `SwRootConstants` — 멤버 차례 · 자리가 같아야 한다). `FrameGraphExecutor::bindForDraw` 가 그리기마다 싣는다.
         * @details 그리기마다 바뀌는 값을 PassCB 에 두면 그리기마다 칸을 새로 잡아 통째로 올려야 한다. 언리얼은 이 자리를 FMeshDrawCommand 의 느슨한 매개변수로,
         *          Godot 는 128 B 푸시 상수로 싣는다. 블록이 SW_ROOT_DWORD_COUNT(32) 를 넘으면 Vulkan 최솟값 밖이라 아래 단언이 막는다.
         */
        struct DrawRootConstants
        {
            uint32   _materialCount{ 0 };                                 ///< g_SwMaterialCount — 이 그리기 묶음의 머티리얼 원소 수
            uint32   _shadowTileEntry{ constant::InvalidIndex::kUint32 }; ///< g_SwShadowTileEntry — 타일을 묶어 그리는 묶음만 덮는다(`drawBatchGroup`)
            uint32   _shadowTileFirstSlot{ 0 };                           ///< g_SwShadowTileFirstSlot
            uint32   _surfaceQuarterTurns{ 0 };                           ///< g_SwSurfaceQuarterTurns — 미리 돌린 백버퍼에 쓰는 풀스크린 그리기만 0 이 아니다
            float4x4 _matrix{};                                           ///< g_SwDrawMatrix — 그림자 패스의 빛 뷰-투영(타일이면 타일 것), 확장 요소의 월드
            uint32   _first{ 0 };                                         ///< g_SwDrawFirst — 데칼 묶음 첫 원소 · 렌즈 플레어 구간 첫 스프라이트
            uint32   _texture{ constant::InvalidIndex::kUint32 };         ///< g_SwDrawTexture — 렌즈 플레어 Image 구간의 텍스처 번호
            float32  _weight{ 0.0f };                                     ///< g_SwDrawWeight — 후처리 머티리얼의 블렌더블 무게
            /// g_SwDrawSource: 원본(SourceColor) 역할의 텍스처 번호. 쿠키 칸 · 이어 그린 후처리는 원본이 그리기마다 바뀌어 `bindForDraw` 가 레지스트리에서 채운다
            uint32 _source{ constant::InvalidIndex::kUint32 };
            /// g_SwDrawConstants: 확장 요소 상수(`ExtensionDrawElement::_arrConstant`, 칸 수 대조는 `FrameGraphExecutor::drawExtensionElements`). 확장 요소 그리기만 채운다
            float4 _arrConstant[2]{};

            /** @brief 원본 칸(`_source`)의 끝 dword 입니다. 셰이더 블록이 이만큼 길면 원본을 루트에서 읽는다(`FrameGraphExecutor::bindForDraw`). */
            static constexpr uint32 kSourceDwordEnd = 24;
            /** @brief 셰이더 블록이 읽는 dword 수입니다(마지막 멤버의 끝). */
            static constexpr uint32 kDwordCount = 32;
        };
        // 빈틈 없이 이어 놓여야 셰이더 블록과 같은 자리다. 끝이 kDwordCount 와 맞으면 float4x4 도 dword 16 칸이다.
        static_assert( offsetof( DrawRootConstants, _matrix ) == offsetof( DrawRootConstants, _surfaceQuarterTurns ) + sizeof( uint32 ) &&
                           offsetof( DrawRootConstants, _first ) == offsetof( DrawRootConstants, _matrix ) + sizeof( float4x4 ) &&
                           offsetof( DrawRootConstants, _source ) == offsetof( DrawRootConstants, _weight ) + sizeof( float32 ) &&
                           offsetof( DrawRootConstants, _source ) + sizeof( uint32 ) == DrawRootConstants::kSourceDwordEnd * sizeof( uint32 ) &&
                           offsetof( DrawRootConstants, _arrConstant ) == DrawRootConstants::kSourceDwordEnd * sizeof( uint32 ) &&
                           sizeof( DrawRootConstants ) == DrawRootConstants::kDwordCount * sizeof( uint32 ),
                       "DrawRootConstants 의 자리가 binding.hlsli SwRootConstants 와 다르다" );
        static_assert( DrawRootConstants::kDwordCount <= shaderslot::kRootConstantDwords, "그리기 루트 상수가 블록(SW_ROOT_DWORD_COUNT)을 넘는다" );

        /**
         * @brief 이 패스의 기록 면입니다 — 텍스처 상태 전이 · 기록 범위가 없는 형식이다(`IRHIPassCommandList`).
         * @details 전이는 그래프가 선언에서 낸다. 패스 안 왕복은 쓰기로 선언한 자원만 `_pGraphPass->transition` 으로 한다.
         */
        IRHIPassCommandList* _pCmd{ nullptr };
        /** @brief 이 패스의 그래프 문맥입니다(선언한 접근 · 뷰 자원 표 · 리스트) — 뷰 그래프 패스를 기록하는 동안만 가리킨다(`FrameGraphExecutor::onGraphPassExecute`). 그 밖에서는 nullptr 이다. */
        const RenderGraphPassContext* _pGraphPass{ nullptr };
        /** @brief 이 패스가 그리는 뷰입니다. 뷰의 시드가 싣고 패스 문맥이 베껴 받는다 — 여러 뷰가 동시에 기록되므로 "지금 뷰" 를 문맥 밖에 두지 않는다. */
        FrameViewTarget* _pView{ nullptr };
        /** @brief 그 뷰가 한 번 올린 ViewCB 의 슬롯 표입니다. 뷰와 함께 시드가 싣는다. */
        SharedConstantBufferTable* _pViewCbTable{ nullptr };
        /** @brief 엔진 상수 버퍼(FrameCB · ViewCB · PassCB) 값입니다(이름 기반). ShaderParameterBinder 가 리플렉션 오프셋에 기록합니다. */
        EngineConstantValues _passValues{};
        RHIBufferSlice       _passCb{};                               ///< 이 패스의 PassCB 링 칸(덩어리 버퍼의 구간)
        RHIBufferSRVIndex    _passCbIndex{ kInvalidDescriptorIndex }; ///< 그 구간의 디스크립터 — 칸마다 달라 칸을 가르는 값이다
        /**
         * @brief 이 패스가 어느 컬링 슬롯의 결과를 쓸지 정합니다. 뷰 번호 n 의 시점이 2n, 그림자가 2n + 1 입니다(`kCullSlotsPerView`).
         * @details 그림자 패스만 그림자 슬롯을 쓰고, 나머지는 지금 그리는 뷰의 슬롯을 쓴다. 컬링 결과는 절두체에 종속되므로
         *          뷰를 잘못 고르면 그림자 캐스터가 사라지거나 화면 밖 물체를 그린다.
         */
        uint32 _cullViewIndex{ 0 };
        /**
         * @brief "마지막으로 바인딩한 것" 캐시입니다. 같은 값을 다시 거는 일을 건너뛰는 판정(`FrameGraphExecutor::bindForDraw`)이 이것만 본다. 문맥과 함께 복사된다.
         * @details 핸들 값은 디바이스 안에서만 식별자 역할을 한다. 새 디바이스의 PSO 가 옛 디바이스의 PSO 와 같은 값을 받을 수 있고(둘 다 첫 PSO 가 같은 번호),
         *          그러면 `_lastLayoutPSO == pso` 가 참이 되어 이미 파괴된 레이아웃(`_pLastLayout`)을 쓰고 리소스 재바인딩도 건너뛴다 — 백엔드를 교체한 뒤 아무것도
         *          그려지지 않는다. 그래서 PSO · 레이아웃 · 패스 CB 를 놓는 쪽(`FrameRenderer::releasePassResources`)은 새 값(`BindingCache{}`)을 통째로 대입한다.
         *          패스 기록은 `beginRenderPass` · `setPipeline` 이 스스로 잊는다.
         */
        struct BindingCache
        {
            /**
             * @brief 이 패스가 마지막으로 찾은 뷰 · 프레임 상수 버퍼 슬롯입니다(`FrameGraphExecutor::bindForDraw`). 표의 세대와 키가 같으면 표를 다시 묻지 않는다.
             * @details 패스 시작 때 프레임 시드에서 복사돼 와도 세대가 지난 뷰 · 프레임의 것이면 맞지 않아 다시 찾는다.
             */
            struct SharedCbMemo
            {
                uint64            _tableKey{ 0 }; ///< 표의 키(배치 해시, 리스트마다 따로 두는 백엔드는 리스트까지 섞은 값)
                uint32            _generation{ 0 };
                RHIBufferSRVIndex _index{ kInvalidDescriptorIndex };
            };
            SharedCbMemo _viewCbMemo{};
            SharedCbMemo _frameCbMemo{};
            /// @brief 엔진 상수 버퍼를 마지막으로 올린 시점의 링 칸, 값 버전, 레지스트리 버전입니다.
            ///        셋이 그대로면 그 드로우는 버퍼를 다시 올릴 필요가 없습니다.
            RHIBufferSRVIndex _lastCbIndex{ kInvalidDescriptorIndex };
            uint32            _lastCbValuesVersion{ 0 };
            uint32            _lastCbRegistryVersion{ 0 };   ///< PassCB 가 본 레지스트리 번호(머티리얼 번호 칸이 없으면 `getNonMaterialVersion`)
            uint32            _lastBindRegistryVersion{ 0 }; ///< 리소스를 마지막으로 건 때의 `FrameResourceRegistry::getVersion`
            uint64            _lastCbLayoutHash{ 0 };        ///< 마지막으로 올린 PassCB 배치(`ShaderEngineCbPlan::_layoutHash`) — 다르면 같은 값이라도 바이트가 다르다
            /// 마지막으로 올린 PassCB 바이트의 해시(`ShaderParameterBinder::hashPassConstantBuffer`). 버전이 바뀌어도 이 값이 같으면 칸을 새로 잡지 않는다
            uint64 _lastCbBytesHash{ 0 };
            /// @brief bindForDraw 가 마지막으로 조회한 PSO 와 그 레이아웃입니다. 같은 PSO 로 연속해서 드로우할 때
            ///        `RenderPSOCache::findLayout` 의 뮤텍스와 해시맵 조회를 건너뛰는 패스 로컬 캐시입니다(1항목).
            RHIPipelineStateHandle     _lastLayoutPSO{ 0 };
            const ShaderBindingLayout* _pLastLayout{ nullptr };
            uint32                     _lastLayoutRootDwords{ 0 }; ///< 그 PSO 에 싣는 루트 상수 칸 수(셰이더 블록과 `DrawRootConstants::kDwordCount` 가운데 작은 것)
            /// 그 PSO 의 셰이더 블록 길이를 알고 `kSourceDwordEnd` 이상인지. 그런 셰이더는 원본 번호를 PassCB 가 아니라 루트(g_SwDrawSource)에서 읽는다(binding.hlsli 2 절)
            uint8 _bLastLayoutReadsRootSource{ SW_FALSE };
            /// 마지막으로 올린 PassCB 에서 원본 번호 칸을 뺐는지. 칸을 뺀 링 슬롯은 원본을 루트에서 읽는 PSO 만 다시 쓴다
            uint8 _bLastCbSkippedSource{ SW_FALSE };
            /**
             * @brief 마지막으로 리소스를 실제로 바인딩한 PSO 입니다.
             * @details 슬롯 상태는 PSO 단위다. `setPipelineState` 는 이전 PSO 가 바인딩한 t/u 슬롯이 다음 PSO 로
             *          새지 않게 슬롯 상태를 통째로 비운다. 그래서 값과 레지스트리가 그대로여도 PSO 가 바뀌었으면
             *          다시 바인딩해야 한다. 이를 빼먹으면 배치가 퍼뮤테이션 PSO 로 바뀐 순간 t5(g_SwMaterials)
             *          가 바인딩되지 않은 채 드로우가 나가고, Vulkan 은 초기화되지 않은 디스크립터를 읽어
             *          디바이스를 잃는다(GPU-AV: "binding 25 Descriptor index 0 is uninitialized").
             */
            RHIPipelineStateHandle _lastBindPSO{ 0 };
            RHIPipelineStateHandle _boundPSO{ 0 }; ///< 이 패스가 마지막으로 건 PSO(`setPipeline`) — 다른 PSO 를 걸면 슬롯이 비므로 `_lastBindPSO` 를 잊는다

            /** @brief 커맨드 리스트가 슬롯을 비운 뒤입니다 — 건 PSO 를 @p boundPSO 로 적고 리소스는 다시 걸게 합니다. */
            void clearSlots( RHIPipelineStateHandle boundPSO )
            {
                _boundPSO    = boundPSO;
                _lastBindPSO = nullptr;
            }
        };
        BindingCache _bindingCache{};
        /** @brief 패스 스코프 이름에서 리소스를 찾는 레지스트리입니다. 패스를 시작할 때마다 reset 합니다.
         *         병렬 기록에서는 패스마다 독립이어야 하므로 FrameRenderer 의 공유 멤버가 아니라 여기에 둡니다. */
        FrameResourceRegistry _resourceRegistry{};
        /// @brief 그림자 캐시가 정한 배치 거르기입니다. 그림자 패스의 타일 그리기만 바꾸고 바로 되돌린다 — 병렬 기록에서 패스마다 사본이라 다른 패스로 새지 않는다.
        ShadowCasterFilter _shadowCasterFilter{ ShadowCasterFilter::All };
        /// @brief 지금 기록하는 패스의 종류입니다. `executePass` 가 정하며, 드로우 루프가 이 패스에서 그리지 않는 머티리얼의 배치를 거를 때 봅니다.
        hashed_string _passType{ hashed_string{} };
        /// @brief 지금 기록하는 파이프라인 패스의 서술입니다(`executePass` 가 정한다). 그 패스의 PSO(`FramePSOManager::getPassPSO`)를 찾는다. 파이프라인 패스 밖(모듈 확장 패스)이면 nullptr 이다.
        const RenderGraphPassDesc* _pPassDesc{ nullptr };
        /// @brief 지금 기록하는 패스의 파이프라인 이름입니다(진단 로그용 — bindless 인덱스 검사가 어느 패스인지 적는다). 패스 밖이면 비어 있습니다.
        hashed_string _passName;
        /// @brief 다음 그리기의 루트 상수 값입니다. 배치마다 다른 값(인스턴스 시작, 모프 풀, 정점 풀)은 배치 테이블(g_SwBatches)과 인스턴스 슬롯 스트림이 제공하므로
        ///        묶음 안에서 루트 상수를 다시 걸지 않습니다. 회전 수 · 타일 원소는 `bindForDraw` 가 그리기마다 덮는다.
        DrawRootConstants _drawRoot{};

        /** @brief 렌더 패스를 엽니다. 패스를 열면 커맨드 리스트가 PSO 와 슬롯을 비우므로(`IRHICommandContext`) 바인딩 캐시도 잊습니다 — 패스 기록은 리스트를 직접 열지 않고 이것을 부른다. */
        void beginRenderPass( const RHIRenderPassBeginInfo& beginInfo );
        /**
         * @brief 렌더 패스를 닫습니다. 파이프라인이 이 패스를 다음 오프너와 묶었으면(`RenderGraphPassDesc::_bSuspendRenderPass`) 네이티브 패스를 열어 둔다(`IRHIPassCommandList::suspendRenderPass`).
         * @details 패스 기록은 리스트를 직접 닫지 않고 이것을 부른다 — 묶음 판정이 패스 종류마다 흩어지지 않는다.
         */
        void endRenderPass();
        /** @brief PSO 를 겁니다. 다른 PSO 면 커맨드 리스트가 슬롯을 비우므로 바인딩 캐시도 잊습니다 — 패스 기록은 리스트에 직접 걸지 않고 이것을 부른다. */
        void setPipeline( RHIPipelineStateHandle pso );
    };
} // namespace sw
