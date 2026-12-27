#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"

#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"

namespace sw
{
    uint32 RHIMeshVertexStreams::computeBufferBytes( MeshVertexFormat format, uint32 vertexCapacity )
    {
        return vertexCapacity * ( constant::render::kMeshPositionStride + constant::render::MeshVertexTable::getMeshAttributeStride( format ) );
    }

    void RHIMeshVertexStreams::bind( IRHIPassCommandList& cmd, RHIBufferHandle vertexBuffer, uint32 attributeOffset, MeshVertexFormat format )
    {
        cmd.setVertexBuffer( constant::render::kMeshPositionSlot, vertexBuffer, constant::render::kMeshPositionStride, 0 );
        cmd.setVertexBuffer( constant::render::kMeshAttributeSlot, vertexBuffer, constant::render::MeshVertexTable::getMeshAttributeStride( format ), attributeOffset );
    }

    void RHIMeshVertexStreams::write( MeshVertexFormat format, const MeshVertex* pSource, uint32 count, uint32 firstVertex, uint32 vertexCapacity, uint8* pBuffer )
    {
        SW_ASSERT( firstVertex + count <= vertexCapacity );
        uint8* const pOutPosition  = pBuffer + static_cast<size_t>( firstVertex ) * constant::render::kMeshPositionStride;
        uint8* const pOutAttribute = pBuffer + computeAttributeOffset( vertexCapacity ) + static_cast<size_t>( firstVertex ) * constant::render::MeshVertexTable::getMeshAttributeStride( format );
        for ( uint32 vertexIndex = 0; vertexIndex < count; ++vertexIndex )
        {
            const MeshVertex& vertex = pSource[vertexIndex];
            Memory::copy( pOutPosition + static_cast<size_t>( vertexIndex ) * constant::render::kMeshPositionStride, vertex._positionArray, constant::render::kMeshPositionStride );
            if ( format == MeshVertexFormat::HighPrecision )
            {
                RHIHighPrecisionMeshAttributes attributes{};
                Memory::copy( attributes._normalArray, vertex._normalArray, sizeof( attributes._normalArray ) );
                Memory::copy( attributes._uvArray, vertex._uvArray, sizeof( attributes._uvArray ) );
                Memory::copy( attributes._colorArray, vertex._colorArray, sizeof( attributes._colorArray ) );
                Memory::copy( attributes._tangents, vertex._tangents, sizeof( attributes._tangents ) );
                Memory::copy( pOutAttribute + static_cast<size_t>( vertexIndex ) * sizeof( RHIHighPrecisionMeshAttributes ), &attributes, sizeof( attributes ) );
                continue;
            }
            RHIPackedMeshAttributes attributes{};
            for ( uint32 axis = 0; axis < 3; ++axis )
            {
                attributes._normalArray[axis] = snorm8::fromFloat( vertex._normalArray[axis] ).getRaw();
                attributes._tangents[axis]    = snorm8::fromFloat( vertex._tangents[axis] ).getRaw();
            }
            // 바이탄젠트 부호(0 은 + 로 둔다. MikkTSpace 가 0 을 내지 않는다) × 이음매 표시 크기(`MeshVertex::makeSeamTangentW`, snorm8 에서 정확하다).
            const float32 handedness = vertex._tangents[3] < 0.0f ? -1.0f : 1.0f;
            attributes._tangents[3]  = snorm8::fromFloat( vertex.isOnSeam() ? vertex._tangents[3] : handedness ).getRaw();
            Memory::copy( attributes._uvArray, vertex._uvArray, sizeof( attributes._uvArray ) );
            for ( uint32 channel = 0; channel < 4; ++channel )
            {
                attributes._colorArray[channel] = half::fromFloat( vertex._colorArray[channel] ); // R-15 — 정점 색은 half(65504 넘는 값은 무한대가 된다)
            }
            Memory::copy( pOutAttribute + static_cast<size_t>( vertexIndex ) * sizeof( RHIPackedMeshAttributes ), &attributes, sizeof( attributes ) );
        }
    }
} // namespace sw
