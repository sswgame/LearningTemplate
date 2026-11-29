/**
 * @file RHICommandListForwarder.h
 * @brief 자기 커맨드 컨텍스트로 기록 API 를 그대로 넘기는 IRHICommandList 기반 클래스입니다.
 */
#pragma once
#include "Engine/Graphics/RHI/IRHICommandList.h"

namespace sw
{
    /**
     * @class RHICommandListForwarder
     * @brief `IRHICommandList` 의 기록 API 모두를 파생이 지정한 컨텍스트로 넘깁니다.
     * @tparam ContextT 백엔드의 커맨드 컨텍스트 구체 타입
     * @details 네 백엔드의 CommandList 는 모두 "자기 컨텍스트로 그대로 넘기기" 만 합니다. 그 26개
     *          메서드를 백엔드마다 복사해 두면 기록 API 를 하나 추가할 때마다 네 곳을 똑같이 고쳐야
     *          하고, 시그니처가 어긋나도 컴파일 전까지 모릅니다.
     *
     *          매크로로 풀면 "DX12 에서 setViewport 가 어디 구현됐나" 를 정의로 점프해서 찾을 수 없습니다.
     *          템플릿 기반 클래스는 같은 중복 제거를 얻으면서 평범한 C++ 로 남습니다.
     *
     *          `ContextT` 가 구체 타입이라 호출은 정적 디스패치로 인라인됩니다. 컨텍스트는 파생 클래스의 다른 멤버(기록 상태 등)에 의존해 만들어지므로
     *          기반이 소유하지 않고, 파생이 생성자에서 `_pContext` 를 자기 것으로 가리키게 합니다.
     *
     *          특정 메서드만 다르게 처리해야 하면 파생에서 그것만 다시 override 하면 됩니다.
     */
    template <typename ContextT>
    class RHICommandListForwarder : public IRHICommandList
    {
    public:
        void setViewport( const RHIViewport& viewport ) override { _pContext->setViewport( viewport ); }
        void setScissorRect( const RHIScissorRect& rect ) override { _pContext->setScissorRect( rect ); }
        void setPipelineState( RHIPipelineStateHandle pso ) override { _pContext->setPipelineState( pso ); }
        void beginRenderPass( const RHIRenderPassBeginInfo& beginInfo ) override { _pContext->beginRenderPass( beginInfo ); }
        void endRenderPass() override { _pContext->endRenderPass(); }
        void setVertexBuffer( uint32 slot, RHIBufferHandle buffer, uint32 stride, uint32 offset = 0 ) override
        {
            _pContext->setVertexBuffer( slot, buffer, stride, offset );
        }
        void draw( uint32 vertexCount, uint32 startVertex = 0 ) override { _pContext->draw( vertexCount, startVertex ); }
        void drawInstanced( uint32 vertexCount, uint32 instanceCount, uint32 startVertex = 0, uint32 startInstance = 0 ) override
        {
            _pContext->drawInstanced( vertexCount, instanceCount, startVertex, startInstance );
        }
        void setIndexBuffer( RHIBufferHandle buffer, uint32 indexStride = 4, uint32 offset = 0 ) override
        {
            _pContext->setIndexBuffer( buffer, indexStride, offset );
        }
        void drawIndexedInstanced( uint32 indexCount, uint32 instanceCount, uint32 startIndex = 0, int32 baseVertex = 0, uint32 startInstance = 0 ) override
        {
            _pContext->drawIndexedInstanced( indexCount, instanceCount, startIndex, baseVertex, startInstance );
        }
        void setComputePipelineState( RHIPipelineStateHandle pso ) override { _pContext->setComputePipelineState( pso ); }
        void dispatchCompute( uint32 x, uint32 y, uint32 z ) override { _pContext->dispatchCompute( x, y, z ); }
        void dispatchThreads( uint32 x, uint32 y, uint32 z ) override { _pContext->dispatchThreads( x, y, z ); }
        void uavBarrier( RHIBufferHandle buffer ) override { _pContext->uavBarrier( buffer ); }
        void uavBarrierTexture( RHITextureHandle texture ) override { _pContext->uavBarrierTexture( texture ); }
#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
        void fullBarrier() override { _pContext->fullBarrier(); }
#endif
        void setGraphicsRootConstants( uint32 num32BitValues, const void* pData, uint32 destOffsetIn32BitValues = 0 ) override
        {
            _pContext->setGraphicsRootConstants( num32BitValues, pData, destOffsetIn32BitValues );
        }
        void setComputeRootConstants( uint32 num32BitValues, const void* pData, uint32 destOffsetIn32BitValues = 0 ) override
        {
            _pContext->setComputeRootConstants( num32BitValues, pData, destOffsetIn32BitValues );
        }
        void                 bindGraphicsUAV( RHIUnorderedAccessIndex index, uint32 slot ) override { _pContext->bindGraphicsUAV( index, slot ); }
        void                 bindShaderResource( RHITextureSRVIndex index, uint32 slot ) override { _pContext->bindShaderResource( index, slot ); }
        [[nodiscard]] uint32 bindSampledTexture( RHITextureSRVIndex srv, uint32 emulatedSlot ) override { return _pContext->bindSampledTexture( srv, emulatedSlot ); }
        [[nodiscard]] uint32 bindRawMaterialTexture( RHITextureSRVIndex srv, uint32 ordinal ) override { return _pContext->bindRawMaterialTexture( srv, ordinal ); }
        void                 bindConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot ) override { _pContext->bindConstantBuffer( constantBufferIndex, slot ); }
        void                 updateConstantBuffer( RHIBufferHandle buffer, const void* pData, uint32 size ) override { _pContext->updateConstantBuffer( buffer, pData, size ); }
        void                 bindStructuredBuffer( RHIBufferSRVIndex index, uint32 slot ) override { _pContext->bindStructuredBuffer( index, slot ); }
        void                 prepareTextureForShaderRead( RHITextureHandle texture ) override { _pContext->prepareTextureForShaderRead( texture ); }
        void                 prepareTextureForRenderTarget( RHITextureHandle texture ) override { _pContext->prepareTextureForRenderTarget( texture ); }
        void                 prepareTextureForUnorderedAccess( RHITextureHandle texture ) override { _pContext->prepareTextureForUnorderedAccess( texture ); }
        void                 beginTextureAlias( RHITextureHandle texture ) override { _pContext->beginTextureAlias( texture ); }
        void                 transitionTextures( const RHITextureTransition* pTransition, uint32 count ) override { _pContext->transitionTextures( pTransition, count ); }
        void                 blitTexture( RHITextureHandle src, RHITextureHandle dst ) override { _pContext->blitTexture( src, dst ); }
        void                 drawIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset = 0, uint32 drawCount = 1,
                                           RHIBufferHandle countBuffer = nullptr, uint32 countBufferOffset = 0 ) override
        {
            _pContext->drawIndirect( argumentBuffer, argumentBufferOffset, drawCount, countBuffer, countBufferOffset );
        }
        void dispatchIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset = 0 ) override
        {
            _pContext->dispatchIndirect( argumentBuffer, argumentBufferOffset );
        }
        void transitionBuffer( RHIBufferHandle buffer, RHIBufferState newState ) override { _pContext->transitionBuffer( buffer, newState ); }
        void transitionBuffers( const RHIBufferTransition* pTransition, uint32 count ) override { _pContext->transitionBuffers( pTransition, count ); }
        void copyBufferToReadback( RHIBufferHandle source, RHIBufferHandle readback, uint32 sizeBytes ) override { _pContext->copyBufferToReadback( source, readback, sizeBytes ); }
        void copyBufferRegion( RHIBufferHandle destination, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceOffset, uint64 sizeBytes ) override { _pContext->copyBufferRegion( destination, destinationOffset, source, sourceOffset, sizeBytes ); }
        void drawIndexedIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset = 0, uint32 drawCount = 1, RHIBufferHandle countBuffer = nullptr,
                                  uint32 countBufferOffset = 0 ) override
        {
            _pContext->drawIndexedIndirect( argumentBuffer, argumentBufferOffset, drawCount, countBuffer, countBufferOffset );
        }
        void beginEventMarker( const utf8* pName ) override { _pContext->beginEventMarker( pName ); }
        void endEventMarker() override { _pContext->endEventMarker(); }
        void writeBreadcrumb( uint32 markerID ) override { _pContext->writeBreadcrumb( markerID ); }

    private:
        // 컴퓨트 레지스터 번호 걸기는 셰이더 매개변수 구조체만 부른다(`IRHIPassCommandList` 의 비공개 — 전달자도 공개하지 않는다).
        void bindComputeUAV( RHIUnorderedAccessIndex index, uint32 slot ) override { _pContext->bindComputeUAV( index, slot ); }
        void bindComputeConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot ) override { _pContext->bindComputeConstantBuffer( constantBufferIndex, slot ); }
        void bindComputeShaderResource( RHIBufferSRVIndex index, uint32 slot ) override { _pContext->bindComputeShaderResource( index, slot ); }

    protected:
        /// @brief 파생 클래스가 생성자에서 자기 컨텍스트를 가리키게 설정합니다.
        ContextT* _pContext{ nullptr };
    };
} // namespace sw
