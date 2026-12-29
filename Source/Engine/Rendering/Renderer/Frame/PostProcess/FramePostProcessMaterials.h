/**
 * @file FramePostProcessMaterials.h
 * @brief 후처리 머티리얼의 렌더 스레드 쪽 준비입니다 — 머티리얼마다의 원소 버퍼(g_SwMaterials 원소 하나)와 패스 자리마다의 PSO 를 셋업에서 만들어 뷰에 둡니다.
 * @details 흐름: 게임 스레드(`PostProcessMaterialManager`)가 블렌더블을 머티리얼 사본으로 풀어 뷰 설정에 싣고 → 셋업(`prepareView`, 뷰마다 프레임에 한 번)이 PSO 와 버퍼를 맞춰
 *          `FrameViewTarget::_listPostProcessMaterialPass` 에 두고 → PostProcessMaterial 패스(`executePostProcessMaterialPass`(PostProcessMaterialPassExecutor.cpp))가 그린다.
 *          버퍼 생성 · bindless 등록은 기록 중에 할 수 없어(패스가 병렬로 기록된다) 셋업에서 한다. 언리얼 `AddPostProcessMaterialPass` 의 머티리얼 셰이더 · 파라미터 준비 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MaterialRenderSnapshot;

    class FramePSOManager;
    class IRHIDevice;
    class RHIUploadPhase;
    class RenderPipelineAsset;

    /**
     * @class FramePostProcessMaterials
     * @brief 렌더러가 소유하는 후처리 머티리얼 준비입니다. 디바이스 · 파이프라인 · PSO 관리자는 렌더러의 것을 참조로 읽는다.
     */
    REFLECT( DevReflect )
    class SW_API FramePostProcessMaterials
    {
    public:
        REFLECT_BODY( DevReflect );
        FramePostProcessMaterials( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FramePSOManager& psoManager );
        ~FramePostProcessMaterials();
        FramePostProcessMaterials( const FramePostProcessMaterials& )            = delete;
        FramePostProcessMaterials& operator=( const FramePostProcessMaterials& ) = delete;

        /**
         * @brief (셋업) @p view 가 이번 프레임에 그릴 후처리 머티리얼의 PSO · 원소 버퍼를 맞춰 `_listPostProcessMaterialPass` 에 둡니다(설정 `_listPostProcessMaterial` 과 같은 차례).
         * @details 파이프라인에 그 자리의 PostProcessMaterial 패스가 없는 블렌더블은 오류를 남기고 싣지 않는다(그릴 패스가 없다). PSO 를 만들지 못한 머티리얼은 PSO 0 으로 실려 그 그리기만 빠진다(이유는 PSO 관리자가 남겼다).
         */
        void prepareView( const RHIUploadPhase& phase, FrameViewTarget& view );
        /** @brief 이번 프레임에 어느 뷰도 쓰지 않은 원소 버퍼를 놓습니다(프레임 끝). */
        void pruneUnused();
        /** @brief 원소 버퍼를 모두 놓습니다(디바이스가 바뀌거나 내려갈 때). 디바이스가 없으면 핸들만 잊는다. */
        void release();

    private:
        /** @brief 머티리얼 하나의 원소 버퍼입니다. 사본이 바뀐 때만 다시 올린다(`_uploaded`). */
        struct ElementBuffer
        {
            RHIStructuredBuffer                      _buffer;
            shared_ptr<const MaterialRenderSnapshot> _uploaded;
            uint64                                   _lastUsedFrame{ 0 };
        };

        /** @brief 그 자리 패스의 출력 첨부 선언(형식 · 해상도 공간)입니다. 그 자리 패스가 없으면 nullptr 입니다. */
        const RenderPassAttachment* findOutputAttachment( PostProcessBlendableLocation location ) const;
        /** @brief @p location 에 이어 읽는 그리기가 있으면 사본 @p chain 을 갖추고 그 그리기들에 겁니다. 없으면 사본을 놓는다. */
        void prepareChain( FrameViewTarget& view, PostProcessBlendableLocation location, RHITextureSlot& chain );
        /** @brief @p data 를 @p materialPath 의 원소 버퍼에 올립니다. 못 만들면 nullptr 입니다(오류를 남긴다). */
        const RHIStructuredBuffer* ensureElementBuffer( const RHIUploadPhase& phase, const hashed_string& materialPath, const shared_ptr<const MaterialRenderSnapshot>& data );
        /**
         * @brief @p listDraw 의 @p drawIndex 번 그리기가 같은 자리 앞 머티리얼의 결과를 이어 읽는지입니다(앞에 PSO 가 있는 같은 자리 그리기가 있다).
         * @details 톤맵 대체 자리는 잇지 않는다 — HDR 원본을 읽어 LDR 출력을 내므로 앞 결과(LDR)가 그 입력이 될 수 없다(언리얼도 대체 톤맵퍼는 하나다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isChainedDraw( const vector<FrameViewTarget::PostProcessMaterialPass>& listDraw, size_t drawIndex );

    private:
        IRHIDevice* const&                          _pDevice;
        const RenderPipelineAsset&                  _pipeline;
        FramePSOManager&                            _psoManager;
        unordered_map<hashed_string, ElementBuffer> _mapElementBuffer;
        uint64                                      _frame;
        vector<RHIPipelineStateDesc>                _listScratchWarmDesc; ///< `prepareView` 가 뷰마다 모으는 PSO 서술(데우기와 PSO 만들기가 함께 쓴다. 프레임마다 다시 채우고 용량이 남는다)
    };
} // namespace sw
