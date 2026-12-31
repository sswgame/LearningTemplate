/**
 * dynamic_position_math.hlsli: 동적 메시(천)의 원천 위치를 메시 정점 위치로 펴는 식. 모프 컴퓨트(mesh/mesh_morph.hlsl)와 C++ 단위 테스트가 **같은 파일**을 컴파일한다.
 *
 * 시뮬레이션은 격자 점마다 위치 하나를 내고 메시는 그 점을 여러 정점이 나눠 쓴다(양면 천의 앞 · 뒷면). C++ 쪽 짝은 `MeshDynamicVertices::getVertexPosition` 이고 구간의 배치는 binding_slots.hlsli 10 절이다.
 */

#ifndef SW_ENGINE_DYNAMICPOSITIONMATH_HLSLI
#define SW_ENGINE_DYNAMICPOSITIONMATH_HLSLI

#include "shared/common/shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

struct DynamicPositionMath
{
    /// 메시 안 정점 번호 @p vertexIndex 가 읽는 원천 번호. 원천 수 0 은 1 로 본다(빈 구간에서 0 으로 나누지 않는다).
    static uint computeSourceIndex( uint vertexIndex, uint sourceCount );
    /// 점 ( x, y, z, 1 ) 과 행렬의 열 ( columnX, columnY, columnZ, columnW ) 의 내적 — 옮긴 점의 한 축.
    static float transformAxis( float x, float y, float z, float columnX, float columnY, float columnZ, float columnW );
};

SW_SHADER_SHARED_DEFINITION uint DynamicPositionMath::computeSourceIndex( uint vertexIndex, uint sourceCount )
{
    return vertexIndex % ( sourceCount > 0u ? sourceCount : 1u );
}

SW_SHADER_SHARED_DEFINITION float DynamicPositionMath::transformAxis( float x, float y, float z, float columnX, float columnY, float columnZ, float columnW )
{
    return x * columnX + y * columnY + z * columnZ + columnW;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_DYNAMICPOSITIONMATH_HLSLI
