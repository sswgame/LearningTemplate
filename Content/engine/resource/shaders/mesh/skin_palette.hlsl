#include "common/common.hlsli"

/**
 * skin_palette.hlsl — 스킨 팔레트(역 바인드 × 모델 공간)를 짓는 컴퓨트. 스키닝(mesh_skin.hlsl) 바로 앞에 돈다.
 *
 * CPU 는 포즈의 모델 공간 행렬만 올리고, 본마다의 곱과 듀얼 쿼터니언 분해는 여기서 한다. 역 바인드는 스킨 원본마다 한 벌이라 레스트 버퍼(원본의 차이 구간 앞)에 있다.
 * 스레드 하나 = 포즈 버퍼의 본 하나다. 본 행 뒤의 프레임 값(스키닝 방식 · 모프 가중치)은 같은 자리로 옮기므로 결과 버퍼의 배치는 포즈 버퍼와 같다(binding_slots.hlsli 10 절).
 * 언리얼은 이 곱을 CPU 로 한다(`UpdateRefToLocalMatrices`). 여기서는 본 수에 비례하는 일을 컴퓨트로 하는 규칙(docs/agents/Rendering.md "컴퓨트 패스")을 따른다.
 *
 * 바인딩 계약(binding_slots.hlsli): 컴퓨트 CB 는 b0, 읽기 t0..t2, 쓰기 u0.
 */

// 디스패치 상수(GPUSkinParams)는 C++ 가 함께 컴파일하는 선언 하나다.
#include "shared/scene/scene_compute_params.hlsli"
// 역 바인드 곱과 듀얼 쿼터니언 분해. C++ 테스트가 같은 식을 돌린다.
#include "shared/mesh/skin_palette_math.hlsli"

SW_DECLARE_CBUFFER( SkinParams, SW_SLOT_COMPUTE_CB )
{
    GPUSkinParams g_Skin;
};

SW_DECLARE_STRUCTURED_BUFFER( float4, g_SkinPose, 0 );
SW_DECLARE_STRUCTURED_BUFFER( uint4, g_SkinInstances, 1 );
SW_DECLARE_STRUCTURED_BUFFER( float4, g_RestVertices, 2 );
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_SkinPaletteRW, 0 );

/** @brief 포즈 버퍼의 본 @p bone 이 속한 인스턴스 — 팔레트 시작이 그 번호 이하인 마지막 줄(줄은 팔레트 시작 순이다). */
uint findInstance( uint bone )
{
    uint low  = 0u;
    uint high = g_Skin._skinInstanceCount;
    SW_LOOP while ( high - low > 1u )
    {
        const uint middle = ( low + high ) / 2u;
        if ( g_SkinInstances[middle * SW_SKIN_UINT4_PER_INSTANCE].w <= bone )
            low = middle;
        else
            high = middle;
    }
    return low;
}

/** @brief 포즈 버퍼를 float 배열로 볼 때 @p index 번째 값(프레임 값)이다. */
float loadFrameValue( uint index )
{
    const float4 packed    = g_SkinPose[index / 4u];
    const uint   component = index % 4u;
    return component == 0u ? packed.x : ( component == 1u ? packed.y : ( component == 2u ? packed.z : packed.w ) );
}

/** @brief 본 하나의 팔레트 행 셋을 쓴다. */
void storeBone( uint bone )
{
    const uint   instanceIndex = findInstance( bone );
    const uint   paletteBase   = g_SkinInstances[instanceIndex * SW_SKIN_UINT4_PER_INSTANCE].w;
    const uint   frameBase     = g_SkinInstances[instanceIndex * SW_SKIN_UINT4_PER_INSTANCE + 1u].x;
    const uint   inverseBind   = ( g_SkinInstances[instanceIndex * SW_SKIN_UINT4_PER_INSTANCE + 2u].x + bone - paletteBase ) * SW_MORPH_FLOAT4_PER_VERTEX;
    const uint   row           = bone * SW_SKIN_FLOAT4_PER_BONE;
    const float4 bind0         = g_RestVertices[inverseBind];
    const float4 bind1         = g_RestVertices[inverseBind + 1u];
    const float4 bind2         = g_RestVertices[inverseBind + 2u];
    const float4 model0        = g_SkinPose[row];
    const float4 model1        = g_SkinPose[row + 1u];
    const float4 model2        = g_SkinPose[row + 2u];
    float4       palette0      = SkinPaletteMath::composeColumn( bind0, bind1, bind2, model0.x, model0.y, model0.z, model0.w );
    float4       palette1      = SkinPaletteMath::composeColumn( bind0, bind1, bind2, model1.x, model1.y, model1.z, model1.w );
    float4       palette2      = SkinPaletteMath::composeColumn( bind0, bind1, bind2, model2.x, model2.y, model2.z, model2.w );

    const bool bDualQuaternion = loadFrameValue( frameBase ) > 0.5f * ( SW_SKIN_METHOD_LINEAR + SW_SKIN_METHOD_DUAL_QUATERNION );
    if ( bDualQuaternion )
    {
        const SkinDualQuaternion boneTransform = SkinDualQuaternion::decompose( palette0.x, palette1.x, palette2.x, palette0.y, palette1.y, palette2.y,
                                                                                palette0.z, palette1.z, palette2.z, palette0.w, palette1.w, palette2.w );
        palette0                               = boneTransform._real;
        palette1                               = boneTransform._dual;
        palette2                               = boneTransform._scale;
    }
    g_SkinPaletteRW[row]      = palette0;
    g_SkinPaletteRW[row + 1u] = palette1;
    g_SkinPaletteRW[row + 2u] = palette2;
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint threadIndex = dispatchThreadID.x;
    if ( threadIndex < g_Skin._skinBoneCount )
    {
        storeBone( threadIndex );
    }
    else
    {
        const uint frameElement = threadIndex - g_Skin._skinBoneCount;
        if ( frameElement < g_Skin._skinFrameElementCount.x )
        {
            const uint element       = g_Skin._skinBoneCount * SW_SKIN_FLOAT4_PER_BONE + frameElement;
            g_SkinPaletteRW[element] = g_SkinPose[element];
        }
    }
}
