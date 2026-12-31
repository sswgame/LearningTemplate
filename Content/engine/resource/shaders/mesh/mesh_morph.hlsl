#include "common/common.hlsli"
#include "common/octahedral.hlsli"
#include "gpu/gpu_message.hlsli"

/**
 * mesh_morph.hlsl — GPU 메시 모프 (컴퓨트).
 *
 * 레스트 포즈를 읽어 변형 결과를 **다른 버퍼**에 쓴다. 원본을 덮지 않는 이유는 둘이다 —
 * (1) 변형은 절대 시간의 함수라 매 프레임 원본에서 다시 만들어야 하고(누적하면 프레임 시간
 * 흔들림이 그대로 쌓여 백엔드마다 다른 모양이 나온다), (2) 예산이 모자라 이 메시가 풀에 못
 * 들어가면 레스트 포즈 그대로 그려야 한다. 언리얼 GPU Skin Cache 가 원본을 두고 결과를 캐시에
 * 쓰는 것과 같은 구성이다.
 *
 * 정점을 CPU 에서 매 프레임 다시 올리면 `Mesh::setVertices` 가 정점 버퍼를 파괴하고 다시 만든다 —
 * 메시마다, 프레임마다. 게다가 그 호출은 게임 스레드라 OpenGL 에서는 컨텍스트가 없다. 그래서 GPU 다.
 *
 * 바인딩 계약(binding_slots.hlsli): 컴퓨트 CB 는 b0, 레스트 읽기는 t0, 프로그램은 t1, 동적 메시의 원천 위치는 t2, 결과 쓰기는 u0.
 * C++: bindComputeConstantBuffer( cb, 0 ) / bindComputeStructuredBuffer( restSRV, 0 ) / bindComputeUAV( morphUAV, 0 ).
 */

// 결과 배치는 binding.hlsli 의 g_SwMorphVertices 와 같다 — 정점 하나 = SW_MORPH_RESULT_WORDS_PER_VERTEX 개의 uint(binding_slots.hlsli 10 절). 레스트는 float4 셋 그대로다.
// 구조체가 아니라 평면 배열인 이유는 그쪽 주석에 있다(OpenGL 이 구조체 멤버를 옆 원소에서 읽는다).

// 디스패치 상수(GPUMorphParams)는 C++ 가 함께 컴파일하는 선언 하나다.
#include "shared/scene/scene_compute_params.hlsli"
// 동적 메시의 원천 위치 → 메시 공간. C++ 테스트가 같은 식을 돌린다.
#include "shared/mesh/dynamic_position_math.hlsli"

SW_DECLARE_CBUFFER( MorphParams, SW_SLOT_COMPUTE_CB )
{
    GPUMorphParams g_Morph;
};

SW_DECLARE_STRUCTURED_BUFFER( float4, g_RestVertices, 0 );
// [모프 메시 칸마다 float4 하나(x = 그 메시 변형 프로그램의 시작 원소, 없으면 -1 · y = 그 메시 구간의 풀 안 시작 정점)][프로그램들] — GPUDeformPool::updateDeformPrograms.
// 레스트 노멀의 w 가 칸 번호 + 1 이다. 프로그램이 있는 메시는 아래 물결 대신 프로그램(mesh_modifier.hlsli)을 건다.
SW_DECLARE_STRUCTURED_BUFFER( float4, g_DeformPrograms, 1 );
// 동적 메시(천)가 이번에 받은 원천 위치 — 메시마다 [머리 SW_DYNAMIC_POSITION_HEADER_FLOAT4][위치들]. 구간의 시작은 칸 표의 w 다(GPUMorphRestPool::updatePrograms).
SW_DECLARE_STRUCTURED_BUFFER( float4, g_DynamicPositions, 2 );
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_MorphVerticesRW, 0 );

#include "mesh/mesh_modifier.hlsli"

/// 두 모서리 사이 각도 — 탄젠트를 모서리 각도로 가중한다(`MeshTangentBuilder` 와 같은 규칙).
float computeCornerAngle( float3 toNext, float3 toPrevious )
{
    const float lengthProduct = sqrt( dot( toNext, toNext ) * dot( toPrevious, toPrevious ) );
    return lengthProduct > 0.0f ? acos( clamp( dot( toNext, toPrevious ) / lengthProduct, -1.0f, 1.0f ) ) : 0.0f;
}

/// 동적 메시의 정점 @p localVertex(메시 안 번호)의 메시 공간 위치. @p positionStart 는 그 메시 원천 구간의 시작 원소다.
float3 loadDynamicPosition( uint positionStart, uint localVertex )
{
    const float4 axisX       = g_DynamicPositions[positionStart];
    const float4 axisY       = g_DynamicPositions[positionStart + 1u];
    const float4 axisZ       = g_DynamicPositions[positionStart + 2u];
    const uint   sourceCount = (uint)g_DynamicPositions[positionStart + 3u].x;
    const uint   source      = positionStart + SW_DYNAMIC_POSITION_HEADER_FLOAT4 + DynamicPositionMath::computeSourceIndex( localVertex, sourceCount );
    const float3 position    = g_DynamicPositions[source].xyz;
    return float3( DynamicPositionMath::transformAxis( position.x, position.y, position.z, axisX.x, axisX.y, axisX.z, axisX.w ),
                   DynamicPositionMath::transformAxis( position.x, position.y, position.z, axisY.x, axisY.y, axisY.z, axisY.w ),
                   DynamicPositionMath::transformAxis( position.x, position.y, position.z, axisZ.x, axisZ.y, axisZ.z, axisZ.w ) );
}

/**
 * 동적 메시(천)의 노멀 · 탄젠트를 이웃 삼각형에서 다시 구한다. 표 배치는 GPUMorphRestPool::appendNeighborTable.
 * 노멀은 면 넓이로, 탄젠트는 모서리 각도로 가중한다. 위치는 원천 구간에서, UV 는 레스트(위치 w = u, 노멀 x = v)에서 읽는다.
 */
void recomputeNormalAndTangent( uint vertexIndex, uint baseVertex, uint tableStart, uint positionStart, float3 position, inout float3 outNormal, inout float3 outTangent )
{
    const float4 head  = g_DeformPrograms[tableStart + ( vertexIndex - baseVertex )];
    const uint   first = tableStart + (uint)head.x;
    const uint   count = (uint)head.y;

    const uint   element    = vertexIndex * SW_MORPH_FLOAT4_PER_VERTEX;
    const float2 uv         = float2( g_RestVertices[element].w, g_RestVertices[element + 1u].x );
    float3       normalSum  = float3( 0.0f, 0.0f, 0.0f );
    float3       tangentSum = float3( 0.0f, 0.0f, 0.0f );
    for ( uint index = 0u; index < count; ++index )
    {
        const float4 corner     = g_DeformPrograms[first + index];
        const uint   nextRest   = ( baseVertex + (uint)corner.x ) * SW_MORPH_FLOAT4_PER_VERTEX;
        const uint   lastRest   = ( baseVertex + (uint)corner.y ) * SW_MORPH_FLOAT4_PER_VERTEX;
        const float3 toNext     = loadDynamicPosition( positionStart, (uint)corner.x ) - position;
        const float3 toPrevious = loadDynamicPosition( positionStart, (uint)corner.y ) - position;
        normalSum += cross( toNext, toPrevious );

        const float2 toNextUV     = float2( g_RestVertices[nextRest].w, g_RestVertices[nextRest + 1u].x ) - uv;
        const float2 toPreviousUV = float2( g_RestVertices[lastRest].w, g_RestVertices[lastRest + 1u].x ) - uv;
        const float  determinant  = toNextUV.x * toPreviousUV.y - toPreviousUV.x * toNextUV.y;
        if ( determinant != 0.0f )
        {
            const float3 faceTangent   = ( toNext * toPreviousUV.y - toPrevious * toNextUV.y ) / determinant;
            const float  lengthSquared = dot( faceTangent, faceTangent );
            if ( lengthSquared > 0.0f )
                tangentSum += faceTangent * ( computeCornerAngle( toNext, toPrevious ) / sqrt( lengthSquared ) );
        }
    }
    const float normalLengthSquared = dot( normalSum, normalSum );
    outNormal                       = normalLengthSquared > 0.0f ? normalSum / sqrt( normalLengthSquared ) : float3( 0.0f, 1.0f, 0.0f );
    outTangent                      = tangentSum;
}

/// assert 의 범위 검사가 쓰는 레스트 버퍼 원소 수입니다(assert 변형에서만 평가된다).
uint getRestVertexElementCount()
{
    uint count  = 0u;
    uint stride = 0u;
    g_RestVertices.GetDimensions( count, stride );
    return count;
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    SW_GPU_MESSAGE_THREAD( message, dispatchThreadID.x );
    const uint vertexIndex = dispatchThreadID.x;
    if ( vertexIndex >= g_Morph._vertexCount )
        return;

    const uint element = vertexIndex * SW_MORPH_FLOAT4_PER_VERTEX;
    SW_GPU_ASSERT( message, element + 1u < getRestVertexElementCount(), "rest vertex element %u is outside the rest buffer", element );
    const float4 restPositionElement = g_RestVertices[element];
    const float4 restNormalElement   = g_RestVertices[element + 1u];

    // 변형은 **정점 노멀 방향**으로 민다(원점 기준 방향은 원점 중심 도형에만 맞아 바닥 평면 같은 건 엉뚱하게 밀린다).
    const float3 restPosition = restPositionElement.xyz;
    const uint   slot         = (uint)max( restNormalElement.w - 1.0f, 0.0f );
    SW_GPU_ASSERT( message, restNormalElement.w <= 0.5f || slot < MeshDeform::countProgramElements(), "deform program slot %u is outside the program table", slot );
    const float4 slotHead = restNormalElement.w > 0.5f ? g_DeformPrograms[slot] : float4( -1.0f, 0.0f, 0.0f, 0.0f );
    const bool   bDynamic = slotHead.z > 0.5f;
    // 동적 메시의 노멀 칸은 UV 다 — 아래 물결의 노멀로 읽지 않는다.
    const float3 restNormal = bDynamic ? float3( 0.0f, 1.0f, 0.0f ) : normalize( restNormalElement.xyz );

    // 위상을 위치에서 뽑아 정점마다 어긋나게 한다 — 전부 같은 위상이면 도형이 통째로 커졌다 작아질 뿐
    // 모양이 변하지 않아, 변형이 실제로 걸렸는지 그림으로 구분할 수 없다.
    const float phase = ( restPosition.x + restPosition.y + restPosition.z ) * g_Morph._frequency;
    const float wave  = sin( g_Morph._time * 2.0f + phase );

    // **노멀도 같이 만든다.** 위치만 바꾸면 변형된 표면이 원래 모양의 빛을 받는다 — 물결이 이는데
    // 음영은 가만히 있어서 "변형이 안 걸렸나" 로 보인다.
    //
    // 높이장 변위의 표준 근사다: 표면을 노멀 방향으로 h 만큼 밀면 새 노멀은 normalize(n - ∇_t h) 다
    // (∇_t 는 h 의 기울기에서 노멀 성분을 뺀 접선 성분). 여기서 h = A*sin(2t + F*(x+y+z)) 이므로
    // ∇h = A*F*cos(2t + F*(x+y+z)) * (1,1,1) 이다. 진폭이 작을 때의 근사이고, 이 용도에는 충분하다.
    const float  gradientScale      = g_Morph._amplitude * g_Morph._frequency * cos( g_Morph._time * 2.0f + phase );
    const float3 gradient           = float3( gradientScale, gradientScale, gradientScale );
    const float3 tangentialGradient = gradient - restNormal * dot( gradient, restNormal );

    float3 position = restPosition + restNormal * ( wave * g_Morph._amplitude );
    float3 normal   = normalize( restNormal - tangentialGradient );

    // 변형 프로그램이 있는 메시 — 물결 대신 프로그램 결과를 쓴다(한 출구, early return 없음)
    const float programStart   = slotHead.x;
    float3      restTangentXYZ = g_RestVertices[element + 2u].xyz;
    if ( bDynamic )
    {
        position = loadDynamicPosition( (uint)slotHead.w, vertexIndex - (uint)slotHead.y );
        recomputeNormalAndTangent( vertexIndex, (uint)slotHead.y, (uint)programStart, (uint)slotHead.w, position, normal, restTangentXYZ );
    }
    else if ( programStart >= 0.0f )
    {
        position = restPosition;
        normal   = restNormalElement.xyz;
        // mesh_modifier 의 범위 검사(SW_GPU_CHECK)가 기억한 첫 실패를 END 가 한 번 적는다
        SW_GPU_CHECKS_BEGIN( checks, message )
        MeshDeform::applyProgram( (uint)programStart, vertexIndex - (uint)slotHead.y, position, normal, checks );
        SW_GPU_CHECKS_END( checks )
    }

    // 탄젠트 — 변형은 노멀만 바꾸므로 레스트 탄젠트를 새 노멀에 다시 직교화한다. w(바이탄젠트 부호)는 레스트 그대로라 싣지 않는다.
    const float3 orthogonal      = restTangentXYZ - normal * dot( normal, restTangentXYZ );
    const float  tangentLength   = length( orthogonal );
    const uint   word            = vertexIndex * SW_MORPH_RESULT_WORDS_PER_VERTEX;
    g_MorphVerticesRW[word]      = asuint( position.x );
    g_MorphVerticesRW[word + 1u] = asuint( position.y );
    g_MorphVerticesRW[word + 2u] = asuint( position.z );
    g_MorphVerticesRW[word + 3u] = Octahedral::pack( normal );
    g_MorphVerticesRW[word + 4u] = Octahedral::pack( tangentLength > 1e-6f ? orthogonal / tangentLength : g_RestVertices[element + 2u].xyz );
}
