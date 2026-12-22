/**
 * @file FrameMeshDeformState.cpp
 * @brief 정점 변형 디스패치 상수 버퍼의 생성 · 해제를 구현합니다.
 */
#include "Engine/Rendering/Renderer/Frame/FrameMeshDeformState.h"

#include "Core/Log/Logger.h"

#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"

namespace sw
{
    namespace FrameMeshDeformStateInternal
    {
        void createDispatchBuffer( RHIConstantBuffer& buffer, IRHIDevice* pDevice, uint32 byteSize, const utf8* pUsage )
        {
            if ( buffer.create( pDevice, byteSize ) == false )
                SW_LOG_ERROR_ID( "FrameRenderer.FailedCreateConstantBuffer", "Failed to create the %# constant buffer - its compute dispatch is skipped", pUsage );
        }
    } // namespace FrameMeshDeformStateInternal

    void FrameMeshDeformState::createConstantBuffers( IRHIDevice* pDevice )
    {
        using namespace FrameMeshDeformStateInternal;
        createDispatchBuffer( _instanceAnimationCb, pDevice, static_cast<uint32>( sizeof( GPUAnimationParams ) ), "instance animation" );
        createDispatchBuffer( _meshMorphCb, pDevice, static_cast<uint32>( sizeof( GPUMorphParams ) ), "mesh morph" );
        createDispatchBuffer( _meshSkinCb, pDevice, static_cast<uint32>( sizeof( GPUSkinParams ) ), "mesh skin" );
    }

    void FrameMeshDeformState::releaseConstantBuffers( IRHIDevice* pDevice )
    {
        _instanceAnimationCb.release( pDevice );
        _meshMorphCb.release( pDevice );
        _meshSkinCb.release( pDevice );
    }
} // namespace sw
