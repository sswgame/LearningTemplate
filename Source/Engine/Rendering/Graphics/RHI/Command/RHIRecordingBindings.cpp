#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    RHIRootConstantWrite RHIRecordingBindings::RootConstants::write( uint32 count, const void* pData, uint32 firstDword )
    {
        if ( count == 0 || pData == nullptr )
            return RHIRootConstantWrite::Empty;
        if ( firstDword >= shaderslot::kRootConstantDwords || count > shaderslot::kRootConstantDwords - firstDword )
            return RHIRootConstantWrite::Overflow;
        Memory::copy( _arrDword + firstDword, pData, static_cast<size_t>( count ) * sizeof( uint32 ) );
        const bool bWasDirty = isDirty();
        _dirtyBegin          = bWasDirty ? MathUtil::min( _dirtyBegin, firstDword ) : firstDword;
        _dirtyEnd            = bWasDirty ? MathUtil::max( _dirtyEnd, firstDword + count ) : firstDword + count;
        return RHIRootConstantWrite::Written;
    }

    RHIShaderSlots::RHIShaderSlots()
    {
        for ( RHIDescriptorIndex( &arrSlot )[kShaderResourceCount] : _arrIndex )
        {
            for ( RHIDescriptorIndex& index : arrSlot )
            {
                index = kInvalidDescriptorIndex;
            }
        }
    }

    void RHIShaderSlots::bind( RHIShaderSlotType type, uint32 slot, RHIDescriptorIndex index )
    {
        const uint32        typeIndex = static_cast<uint32>( type );
        RHIDescriptorIndex& current   = _arrIndex[typeIndex][slot];
        if ( current == index )
            return;
        current = index;
        _arrDirtyMask[typeIndex].set( slot );
        if ( index != kInvalidDescriptorIndex )
            _arrBoundMask[typeIndex].set( slot );
        else
            _arrBoundMask[typeIndex].reset( slot );
    }

    void RHIShaderSlots::clear()
    {
        for ( uint32 type = 0; type < kTypeCount; ++type )
        {
            _arrBoundMask[type].forEachSet( [this, type]( uint32 slot )
            { _arrIndex[type][slot] = kInvalidDescriptorIndex; } );
            _arrDirtyMask[type] |= _arrBoundMask[type];
            _arrBoundMask[type] = Mask{};
        }
    }

    void RHIShaderSlots::markAllDirty()
    {
        for ( uint32 type = 0; type < kTypeCount; ++type )
        {
            _arrDirtyMask[type] |= _arrBoundMask[type];
        }
    }

    void RHIShaderSlots::markDirty( RHIShaderSlotType type, uint32 slot )
    {
        if ( isBound( type, slot ) )
            _arrDirtyMask[static_cast<uint32>( type )].set( slot );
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
