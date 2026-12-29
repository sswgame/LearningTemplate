#include "pch.h"

#include "Engine/Rendering/Graphics/Lighting/SceneVoxelizeInput.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/PackedValues.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

namespace sw
{
    bool SceneVoxelSource::hasSameVoxelization( const SceneVoxelSource& other ) const
    {
        return _mesh == other._mesh && _contentID == other._contentID && _world == other._world && _firstIndex == other._firstIndex && _indexCount == other._indexCount &&
               _packedEmission == other._packedEmission && _pDynamicVertices == other._pDynamicVertices;
    }

    uint32 SceneVoxelizeInput::findEmissionRank( uint32 packedEmission ) const
    {
        const optional<uint32> index = VectorUtil::findIndex<uint32>( _listEmissionPalette, packedEmission );
        return index.has_value() ? *index + 1u : 0u;
    }

    const vector<SceneVoxelSource>& SceneVoxelizeInput::getStaticSources() const
    {
        static const vector<SceneVoxelSource> s_listEmpty;
        return _pListStaticSource != nullptr ? *_pListStaticSource : s_listEmpty;
    }

    void SceneVoxelizeInput::setStaticSources( vector<SceneVoxelSource>&& listSource )
    {
        _pListStaticSource = make_shared<const vector<SceneVoxelSource>>( std::move( listSource ) );
    }

    void SceneVoxelizeInput::rebuildEmissionPalette()
    {
        _listEmissionPalette.clear();
        const auto addEmission = [this]( const SceneVoxelSource& source )
        {
            if ( source.hasMesh() && source._packedEmission != 0 )
                _listEmissionPalette.push_back( source._packedEmission );
        };
        for ( const SceneVoxelSource& source : getStaticSources() )
        {
            addEmission( source );
        }
        for ( const SceneVoxelMovingSource& moving : _listMovingSource )
        {
            addEmission( moving._source );
        }
        // 밝기(푼 세 채널의 합) 차례, 같은 밝기는 비트 차례 — 실행마다 같다. 중복은 하나로 합친다.
        const auto computeBrightness = []( uint32 packed )
        {
            const float3 color = PackUtil::unpackRGB9E5( packed );
            return color._x + color._y + color._z;
        };
        VectorUtil::sortUnique( _listEmissionPalette, [&computeBrightness]( uint32 lhs, uint32 rhs )
        {
            const float32 lhsBrightness = computeBrightness( lhs );
            const float32 rhsBrightness = computeBrightness( rhs );
            return lhsBrightness != rhsBrightness ? lhsBrightness < rhsBrightness : lhs < rhs;
        } );
    }
} // namespace sw
