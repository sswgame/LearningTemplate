#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/LatticeDeform.h"

#include "Core/Math/MathUtil.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 상자 좌표 식은 GPU 실행기와 한 벌

namespace sw
{
    void LatticeDeform::computeBernstein( int32 degree, float32 t, float32* pOutWeight )
    {
        // 드 카스텔조 방식으로 쌓는다(이항 계수를 따로 구하지 않는다)
        pOutWeight[0]           = 1.0f;
        const float32 oneMinusT = 1.0f - t;
        for ( int32 order = 1; order <= degree; ++order )
        {
            float32 carry = 0.0f;
            for ( int32 index = 0; index < order; ++index )
            {
                const float32 value = pOutWeight[index];
                pOutWeight[index]   = carry + oneMinusT * value;
                carry               = t * value;
            }
            pOutWeight[order] = carry;
        }
    }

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

    float3 LatticeDeform::evaluate( const float3& normalizedPoint, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint )
    {
        float32 arrWeightX[kMaxResolution]{};
        float32 arrWeightY[kMaxResolution]{};
        float32 arrWeightZ[kMaxResolution]{};
        computeBernstein( countX - 1, normalizedPoint._x, arrWeightX );
        computeBernstein( countY - 1, normalizedPoint._y, arrWeightY );
        computeBernstein( countZ - 1, normalizedPoint._z, arrWeightZ );

        float3 result{ 0.0f, 0.0f, 0.0f };
        size_t pointIndex = 0;
        for ( int32 indexZ = 0; indexZ < countZ; ++indexZ )
        {
            for ( int32 indexY = 0; indexY < countY; ++indexY )
            {
                const float32 weightYZ = arrWeightY[indexY] * arrWeightZ[indexZ];
                for ( int32 indexX = 0; indexX < countX; ++indexX, ++pointIndex )
                {
                    result += listPoint[pointIndex] * ( arrWeightX[indexX] * weightYZ );
                }
            }
        }
        return result;
    }

    float3 LatticeDeform::deformPoint( const float3& position, const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint )
    {
        using shadermath::MeshModifierMath;
        const float3 size = box.getSize();
        const float3 normalized{ MeshModifierMath::computeLatticeFraction( position._x, box._min._x, size._x, size._x > MathUtil::kEpsilon ),
                                 MeshModifierMath::computeLatticeFraction( position._y, box._min._y, size._y, size._y > MathUtil::kEpsilon ),
                                 MeshModifierMath::computeLatticeFraction( position._z, box._min._z, size._z, size._z > MathUtil::kEpsilon ) };
        const float3 moved = evaluate( normalized, countX, countY, countZ, listPoint );
        return float3{ MeshModifierMath::computeLatticeCoordinate( moved._x, box._min._x, size._x, position._x ),
                       MeshModifierMath::computeLatticeCoordinate( moved._y, box._min._y, size._y, position._y ),
                       MeshModifierMath::computeLatticeCoordinate( moved._z, box._min._z, size._z, position._z ) };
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
