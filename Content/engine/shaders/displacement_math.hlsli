/**
 * displacement_math.hlsli — 머티리얼 변위(MATERIAL_DISPLACEMENT)의 스칼라 식(테셀레이션 계수 · 높이 밉 · 이음매 누름 · UV 탄젠트 풀이). 셰이더와 C++ 가 **같은 파일**을 읽는다.
 *
 * 셰이더는 material_displacement.hlsli 의 `Displacement` 가, C++ 는 `MaterialDisplacement`(Engine/Rendering/Graphics/Material/MaterialDisplacement.h)가 부른다 —
 * 단위 테스트가 셰이더가 아닌 사본을 재지 않게(shading_math.hlsli 와 같은 길). 인자 · 반환은 스칼라뿐이고 벡터 식(길이 · 외적 · 정규화)은 부르는 쪽이 성분마다 부른다.
 */

#ifndef SW_ENGINE_DISPLACEMENTMATH_HLSLI
#define SW_ENGINE_DISPLACEMENTMATH_HLSLI

#include "binding/binding_slots.hlsli"
#include "shader_shared.hlsli"
#if defined( __cplusplus )
    #include "Engine/Rendering/Graphics/Lighting/ShadingMath.h" // HLSL 내장 함수(max · clamp · log2 · abs · saturate · lerp)의 C++ 판
#endif

SW_SHADER_SHARED_BEGIN

static const float kDisplacementMaxTessFactor = SW_DISPLACEMENT_MAX_TESS_FACTOR;        ///< 변 계수 상한(D3D11 · Vulkan 최소 보장, `[maxtessfactor]` 와 같다)
static const float kDisplacementMinViewDepth  = SW_DISPLACEMENT_MIN_VIEW_DEPTH;         ///< 거리 나눗셈의 바닥(m) — 카메라에 붙은 변이 무한 계수를 내지 않게
static const float kDisplacementMinUVArea     = SW_DISPLACEMENT_MIN_UV_AREA;            ///< UV 행렬식의 바닥 — 아래면 퇴화로 본다
static const float kDisplacementMinWeight     = SW_DISPLACEMENT_MIN_BARYCENTRIC_WEIGHT; ///< 변 무게 합의 바닥 — 아래면 원래 꼭짓점으로 본다

struct DisplacementMath
{
    static float computeEdgeFactor( float edgeLength, float viewDepth0, float viewDepth1, float density, float maxFactor ); ///< 변 계수 — 월드 길이 / 평균 뷰 깊이 × 밀도를 [1, 상한] 으로
    static float computeInsideFactor( float edgeFactor0, float edgeFactor1, float edgeFactor2 );                            ///< 안쪽 계수 — 세 변의 최댓값
    static float computeOffset( float height, float scale, float midLevel );                                                ///< 노멀 방향 변위 길이 — 기준 높이에서 0
    static float computeEdgeHeightMipLevel( float edgeTexelLength, float edgeFactor );                                      ///< 변의 높이 밉 — 텍셀 단위 UV 변 길이 / 변 계수의 log2(0 이상)
    static float computeVertexHeightMipLevel( float viewDepth, float meanWorldEdge, float meanUVEdge, float density, float maxFactor, float textureSizeX,
                                              float textureSizeY );                                                               ///< 원래 꼭짓점의 높이 밉(변의 밉과 같은 식)
    static float blendEdges( float barycentric0, float barycentric1, float barycentric2, float edge0, float edge1, float edge2 ); ///< 세 변 값을 b1·b2 · b2·b0 · b0·b1 로 섞는다(꼭짓점은 0)
    static float blendEdgeHeightMipLevels( float barycentric0, float barycentric1, float barycentric2, float edgeMip0, float edgeMip1, float edgeMip2, float vertexMip0,
                                           float vertexMip1, float vertexMip2 );                 ///< 한 점의 높이 밉 — 변 섞기, 원래 꼭짓점은 꼭짓점 밉
    static float computeSeamTerm( float barycentric, float seam, float edgeSeam, float factor ); ///< 꼭짓점 i 와 그 맞은편 변 i 의 누름 중 작은 값
    static float computeSeamFade( float barycentric0, float barycentric1, float barycentric2, float seam0, float seam1, float seam2, float edgeSeam0, float edgeSeam1,
                                  float edgeSeam2, float edgeFactor0, float edgeFactor1, float edgeFactor2 );   ///< 이음매 누름 — 이음매 꼭짓점 · 변에서 0, 한 칸 안쪽부터 1
    static float computeInverseUVDeterminant( float uvEdge1U, float uvEdge1V, float uvEdge2U, float uvEdge2V ); ///< UV 2x2 풀이의 1 / det, 퇴화하면 0
    static float computeSurfaceGradientScale( float determinant, float scale );                                 ///< 표면 기울기 배율 scale / det, 퇴화하면 0
};

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeEdgeFactor( float edgeLength, float viewDepth0, float viewDepth1, float density, float maxFactor )
{
    // 두 끝점만 읽고 순서를 바꿔도 같은 값이라 변을 나누는 두 패치가 같은 계수를 내어 틈이 없다.
    const float viewDepth = max( ( viewDepth0 + viewDepth1 ) * 0.5f, kDisplacementMinViewDepth );
    const float upper     = clamp( maxFactor, 1.0f, kDisplacementMaxTessFactor );
    return clamp( edgeLength / viewDepth * density, 1.0f, upper );
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeInsideFactor( float edgeFactor0, float edgeFactor1, float edgeFactor2 )
{
    return max( max( edgeFactor0, edgeFactor1 ), edgeFactor2 );
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeOffset( float height, float scale, float midLevel )
{
    return ( height - midLevel ) * scale;
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeEdgeHeightMipLevel( float edgeTexelLength, float edgeFactor )
{
    const float texelSpan = edgeTexelLength / max( edgeFactor, 1.0f );
    return log2( max( texelSpan, 1.0f ) );
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeVertexHeightMipLevel( float viewDepth, float meanWorldEdge, float meanUVEdge, float density, float maxFactor, float textureSizeX,
                                                                                 float textureSizeY )
{
    // 꼭짓점의 뷰 깊이와 배치 하나에 같은 값만 읽어 꼭짓점을 나누는 어느 패치에서나 같다(틈이 없다).
    const float upper     = clamp( maxFactor, 1.0f, kDisplacementMaxTessFactor );
    const float factor    = clamp( meanWorldEdge / max( viewDepth, kDisplacementMinViewDepth ) * density, 1.0f, upper );
    const float texelSpan = meanUVEdge * max( textureSizeX, textureSizeY ) / factor;
    return log2( max( texelSpan, 1.0f ) );
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::blendEdges( float barycentric0, float barycentric1, float barycentric2, float edge0, float edge1, float edge2 )
{
    const float weight0 = barycentric1 * barycentric2;
    const float weight1 = barycentric2 * barycentric0;
    const float weight2 = barycentric0 * barycentric1;
    const float sum     = weight0 + weight1 + weight2;
    return sum > kDisplacementMinWeight ? ( weight0 * edge0 + weight1 * edge1 + weight2 * edge2 ) / sum : 0.0f;
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::blendEdgeHeightMipLevels( float barycentric0, float barycentric1, float barycentric2, float edgeMip0, float edgeMip1, float edgeMip2,
                                                                              float vertexMip0, float vertexMip1, float vertexMip2 )
{
    const float weightSum = barycentric1 * barycentric2 + barycentric2 * barycentric0 + barycentric0 * barycentric1;
    const float vertexMip = barycentric0 * vertexMip0 + barycentric1 * vertexMip1 + barycentric2 * vertexMip2;
    return weightSum > kDisplacementMinWeight ? DisplacementMath::blendEdges( barycentric0, barycentric1, barycentric2, edgeMip0, edgeMip1, edgeMip2 ) : vertexMip;
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeSeamTerm( float barycentric, float seam, float edgeSeam, float factor )
{
    const float vertexTerm = lerp( 1.0f, saturate( ( 1.0f - barycentric ) * factor ), seam );
    const float edgeTerm   = lerp( 1.0f, saturate( barycentric * factor ), edgeSeam );
    return min( vertexTerm, edgeTerm );
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeSeamFade( float barycentric0, float barycentric1, float barycentric2, float seam0, float seam1, float seam2, float edgeSeam0,
                                                                     float edgeSeam1, float edgeSeam2, float edgeFactor0, float edgeFactor1, float edgeFactor2 )
{
    // 변 위의 값은 그 변의 두 끝점 표시와 변 계수만 읽는다 — 변을 나누는 두 패치가 같은 값이라 틈이 없다.
    const float factor = DisplacementMath::blendEdges( barycentric0, barycentric1, barycentric2, edgeFactor0, edgeFactor1, edgeFactor2 );
    const float term0  = DisplacementMath::computeSeamTerm( barycentric0, seam0, edgeSeam0, factor );
    const float term1  = DisplacementMath::computeSeamTerm( barycentric1, seam1, edgeSeam1, factor );
    const float term2  = DisplacementMath::computeSeamTerm( barycentric2, seam2, edgeSeam2, factor );
    return min( term0, min( term1, term2 ) );
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeInverseUVDeterminant( float uvEdge1U, float uvEdge1V, float uvEdge2U, float uvEdge2V )
{
    // 고르기는 값 선택이다 — 퇴화한 패치는 탄젠트 · 바이탄젠트가 0 이 된다.
    const float determinant = uvEdge1U * uvEdge2V - uvEdge2U * uvEdge1V;
    return abs( determinant ) >= kDisplacementMinUVArea ? 1.0f / determinant : 0.0f;
}

SW_SHADER_SHARED_DEFINITION float DisplacementMath::computeSurfaceGradientScale( float determinant, float scale )
{
    return abs( determinant ) >= kDisplacementMinUVArea ? scale / determinant : 0.0f;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_DISPLACEMENTMATH_HLSLI
