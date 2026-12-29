#include "pch.h"

#include "Engine/Rendering/Visual/MeshInstanceBatch.h"

#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

namespace sw
{
    MeshInstanceBatch::MeshInstanceBatch( shared_ptr<Mesh> mesh, Material* pMaterial, shared_ptr<MaterialInstance> instance, uint32 count, ProcessorType writer )
        : PrimitiveBatch{ count }
        , _listEntry{ count }
        , _mesh{ std::move( mesh ) }
        , _pMaterial{ pMaterial }
        , _instance{ std::move( instance ) }
        , _sectionName{}
        , _pOwnerComponent{ nullptr }
        , _renderFlags{}
        , _sortKey{ 0 }
        , _writer{ writer }
        , _bVisible{ SW_TRUE }
    {
        if ( _writer == ProcessorType::GPU )
        {
            // 자리표 — 컴퓨트가 쓰기 전(첫 프레임 · 디스패치를 못 한 프레임)에 그려도 넓이 0 이다.
            for ( Entry& entry : _listEntry )
            {
                entry._world             = float4x4::makeScale( 0.0f );
                entry._localBoundsRadius = 0.0f;
            }
        }
    }

    MeshInstanceBatch::~MeshInstanceBatch()
    {
        // 항목 목록이 사라지기 전에 레지스트리에서 뺀다(`PrimitiveBatch::unregisterBatch`).
        unregisterBatch();
    }

    bool MeshInstanceBatch::canAcceptCPUWrite() const
    {
        SW_LOG_ASSERT( _writer == ProcessorType::CPU, "MeshInstanceBatch: entry values of a GPU-written batch live in the GPU instance buffer" );
        return _writer == ProcessorType::CPU;
    }

    void MeshInstanceBatch::setWorld( uint32 index, const float4x4& world )
    {
        if ( index >= _listEntry.size() || canAcceptCPUWrite() == false )
            return;
        _listEntry[index]._world = world;
        markEntryDirty( index );
    }

    void MeshInstanceBatch::setLocalBoundsRadius( uint32 index, float32 radius )
    {
        if ( index >= _listEntry.size() || canAcceptCPUWrite() == false )
            return;
        _listEntry[index]._localBoundsRadius = radius;
        markEntryDirty( index );
    }

    void MeshInstanceBatch::setMesh( shared_ptr<Mesh> mesh )
    {
        if ( mesh == _mesh )
            return;
        _mesh = std::move( mesh );
        markAllEntriesDirty();
    }

    void MeshInstanceBatch::setSpinSeed( uint32 index, uint32 seed )
    {
        if ( index >= _listEntry.size() || canAcceptCPUWrite() == false )
            return;
        _listEntry[index]._spinSeed = seed;
        markEntryDirty( index );
    }

    void MeshInstanceBatch::setSprite( uint32 index, const InstanceSpriteFrame& sprite )
    {
        const bool bUnchanged = index >= _listEntry.size() || _listEntry[index]._sprite == sprite;
        if ( bUnchanged || canAcceptCPUWrite() == false )
            return;
        _listEntry[index]._sprite = sprite;
        markEntryDirty( index );
    }

    void MeshInstanceBatch::setCustomData( uint32 index, const InstanceCustomData& customData )
    {
        const bool bUnchanged = index >= _listEntry.size() || _listEntry[index]._customData == customData;
        if ( bUnchanged || canAcceptCPUWrite() == false )
            return;
        _listEntry[index]._customData = customData;
        markEntryDirty( index );
    }

    void MeshInstanceBatch::setEntryVisible( uint32 index, bool bVisible )
    {
        const uint8 newValue = bVisible ? SW_TRUE : SW_FALSE;
        if ( index >= _listEntry.size() || _listEntry[index]._bVisible == newValue )
            return;
        _listEntry[index]._bVisible = newValue;
        markEntryDirty( index );
    }

    void MeshInstanceBatch::setVisible( bool bVisible )
    {
        const uint8 newValue = bVisible ? SW_TRUE : SW_FALSE;
        if ( _bVisible == newValue )
            return;
        _bVisible = newValue;
        markAllEntriesDirty();
    }

    void MeshInstanceBatch::setSortKey( uint32 sortKey )
    {
        if ( _sortKey == sortKey )
            return;
        _sortKey = sortKey;
        markAllEntriesDirty();
    }

    void MeshInstanceBatch::setDrawSection( const hashed_string& sectionName )
    {
        if ( _sectionName == sectionName )
            return;
        _sectionName = sectionName;
        markAllEntriesDirty();
    }

    void MeshInstanceBatch::setOwnerComponent( const Component* pOwnerComponent, const PrimitiveRenderFlags& renderFlags )
    {
        _pOwnerComponent = pOwnerComponent;
        if ( _renderFlags == renderFlags )
            return;
        _renderFlags = renderFlags;
        markAllEntriesDirty();
    }

    void MeshInstanceBatch::markAllEntriesDirty()
    {
        for ( uint32 index = 0; index < _listEntry.size(); ++index )
        {
            markEntryDirty( index );
        }
    }
} // namespace sw
