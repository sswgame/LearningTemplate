#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    RHIRootConstantWrite RHIRootConstants::write( uint32 count, const void* pData, uint32 firstDword )
    {
        if ( count == 0 || pData == nullptr )
            return RHIRootConstantWrite::Empty;
        if ( firstDword >= shaderslot::kRootConstantDwords || count > shaderslot::kRootConstantDwords - firstDword )
            return RHIRootConstantWrite::Overflow;
        Memory::copy( _dwords + firstDword, pData, static_cast<size_t>( count ) * sizeof( uint32 ) );
        const bool bWasDirty = isDirty();
        _dirtyBegin          = bWasDirty ? MathUtil::min( _dirtyBegin, firstDword ) : firstDword;
        _dirtyEnd            = bWasDirty ? MathUtil::max( _dirtyEnd, firstDword + count ) : firstDword + count;
        return RHIRootConstantWrite::Written;
    }

    RHIShaderSlots::RHIShaderSlots()
    {
        for ( RHIDescriptorIndex( &slots )[kShaderResourceCount] : _indexArray )
        {
            for ( RHIDescriptorIndex& index : slots )
            {
                index = kInvalidDescriptorIndex;
            }
        }
    }

    void RHIShaderSlots::bind( RHIShaderSlotType type, uint32 slot, RHIDescriptorIndex index )
    {
        const uint32        typeIndex = static_cast<uint32>( type );
        RHIDescriptorIndex& current   = _indexArray[typeIndex][slot];
        if ( current == index )
            return;
        current = index;
        _dirtyMasks[typeIndex].set( slot );
        if ( index != kInvalidDescriptorIndex )
            _boundMasks[typeIndex].set( slot );
        else
            _boundMasks[typeIndex].reset( slot );
    }

    void RHIShaderSlots::clear()
    {
        for ( uint32 type = 0; type < kTypeCount; ++type )
        {
            _boundMasks[type].forEachSet( [this, type]( uint32 slot )
            { _indexArray[type][slot] = kInvalidDescriptorIndex; } );
            _dirtyMasks[type] |= _boundMasks[type];
            _boundMasks[type] = Mask{};
        }
    }

    void RHIShaderSlots::markAllDirty()
    {
        for ( uint32 type = 0; type < kTypeCount; ++type )
        {
            _dirtyMasks[type] |= _boundMasks[type];
        }
    }

    void RHIShaderSlots::markDirty( RHIShaderSlotType type, uint32 slot )
    {
        if ( isBound( type, slot ) )
            _dirtyMasks[static_cast<uint32>( type )].set( slot );
    }

    void RHIRecordingBindings::setGraphicsPipeline( RHIPipelineStateHandle pso )
    {
        if ( pso == _graphicsPSO )
            return;
        _graphicsPSO = pso;
        getSlots( RHIBindPoint::Graphics ).clear();
        _geometry.clearVertexBuffers();
    }

    void RHIRecordingBindings::setComputePipeline( RHIPipelineStateHandle pso )
    {
        if ( pso == _computePSO )
            return;
        _computePSO = pso;
        getSlots( RHIBindPoint::Compute ).clear();
    }

    void RHIRecordingBindings::resetGraphics()
    {
        _graphicsPSO = nullptr;
        _geometry    = RHIGeometryBindings{};
        getSlots( RHIBindPoint::Graphics ).clear();
    }
} // namespace sw
