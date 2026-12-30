#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/LatticeDeform.h"

namespace sw
{
    void LatticeDeform::populateIdentity( int32 countX, int32 countY, int32 countZ, vector<float3>& outListPoint )
    {
        outListPoint.clear();
        outListPoint.reserve( static_cast<size_t>( countX ) * countY * countZ );
        for ( int32 indexZ = 0; indexZ < countZ; ++indexZ )
        {
            for ( int32 indexY = 0; indexY < countY; ++indexY )
            {
                for ( int32 indexX = 0; indexX < countX; ++indexX )
                {
                    outListPoint.push_back( float3{ static_cast<float32>( indexX ) / static_cast<float32>( countX - 1 ),
                                                    static_cast<float32>( indexY ) / static_cast<float32>( countY - 1 ),
                                                    static_cast<float32>( indexZ ) / static_cast<float32>( countZ - 1 ) } );
                }
            }
        }
    }

    void LatticeDeform::packInputs( const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint, vector<float4>& outListValue )
    {
        outListValue.push_back( float4{ static_cast<float32>( countX ), static_cast<float32>( countY ), static_cast<float32>( countZ ), 1.0f } );
        outListValue.push_back( float4{ box._min._x, box._min._y, box._min._z, 0.0f } );
        outListValue.push_back( float4{ box._max._x, box._max._y, box._max._z, 0.0f } );
        for ( const float3& point : listPoint )
        {
            outListValue.push_back( float4{ point._x, point._y, point._z, 0.0f } );
        }
    }
} // namespace sw
