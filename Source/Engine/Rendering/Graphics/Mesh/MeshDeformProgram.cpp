#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshDeformProgram.h"

#include "Core/Math/MathUtil.h"

#include "shared/binding/binding_slots.hlsli" // SW_MODIFIER_RECORD_FLOAT4(GPU 실행기와 한 벌)

namespace sw
{
    namespace
    {
        struct MeshDeformProgramInternal
        {
            /** @brief 행렬의 행 0..@p rowCount-1 을 xyz 로 붙입니다(행 벡터 규약 v·M, 행 3 은 평행 이동). */
            static void appendRows( const float4x4& matrix, uint32 rowCount, vector<float4>& outPrograms )
            {
                const float32 rows[4][3] = {
                    {matrix._11, matrix._12, matrix._13},
                    {matrix._21, matrix._22, matrix._23},
                    {matrix._31, matrix._32, matrix._33},
                    {matrix._41, matrix._42, matrix._43}
                };
                for ( uint32 row = 0; row < rowCount; ++row )
                {
                    outPrograms.push_back( float4{ rows[row][0], rows[row][1], rows[row][2], 0.0f } );
                }
            }
        };
    } // namespace

    float32 MeshDeformProgram::computeJacobianStep( const AABB& bounds )
    {
        return MathUtil::max( bounds.getSize().getLength() * kJacobianStepRatio, kMinJacobianStep );
    }

    size_t MeshDeformProgram::appendRecord( vector<float4>& programs, uint32 kind, uint32 axisIndex, const AABB& bounds, const float4x4& localToModifier )
    {
        const float4x4 modifierToLocal = localToModifier.inverse();
        const size_t   recordStart     = programs.size();
        programs.push_back( float4{ static_cast<float32>( kind ), 0.0f, static_cast<float32>( axisIndex ), computeJacobianStep( bounds ) } );
        programs.push_back( float4{ bounds._min._x, bounds._min._y, bounds._min._z, bounds.isValid() ? 1.0f : 0.0f } );
        programs.push_back( float4{ bounds._max._x, bounds._max._y, bounds._max._z, 0.0f } );
        MeshDeformProgramInternal::appendRows( localToModifier, 4, programs );
        MeshDeformProgramInternal::appendRows( modifierToLocal, 4, programs );
        MeshDeformProgramInternal::appendRows( modifierToLocal.transpose(), 3, programs ); // 법선은 역전치로 옮긴다
        MeshDeformProgramInternal::appendRows( localToModifier.transpose(), 3, programs );
        SW_ASSERT( programs.size() - recordStart == SW_MODIFIER_RECORD_FLOAT4 );
        return recordStart;
    }
} // namespace sw
