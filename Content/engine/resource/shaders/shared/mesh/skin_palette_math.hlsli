/**
 * skin_palette_math.hlsli: 스킨 팔레트 본 하나(역 바인드 × 모델 공간)와 그 듀얼 쿼터니언 분해의 식. 팔레트 컴퓨트(mesh/skin_palette.hlsl)와 C++ 단위 테스트가 **같은 파일**을 컴파일한다.
 *
 * C++ 쪽 짝은 `Pose::computeSkinPalette` · `DualQuaternion::fromMatrix` 다. 행렬은 행벡터 규약이고, 아핀이라 넷째 열(0 0 0 1)은 싣지 않는다(버퍼 배치는 binding_slots.hlsli 10 절).
 */

#ifndef SW_ENGINE_SKINPALETTEMATH_HLSLI
#define SW_ENGINE_SKINPALETTEMATH_HLSLI

#include "shared/common/shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

struct SkinPaletteMath
{
    /// 팔레트의 한 열. @p inverseBind0 ~ @p inverseBind2 는 역 바인드의 0 · 1 · 2 열, 나머지 넷은 모델 공간 행렬의 그 열이다.
    static float4 composeColumn( float4 inverseBind0, float4 inverseBind1, float4 inverseBind2, float modelX, float modelY, float modelZ, float modelW );
    /// 길이의 역수. 0 이면 0 이다(0 으로 나누지 않는다).
    static float computeInverseLength( float lengthValue );
};

/// 듀얼 쿼터니언 본 행 — 실수부 · 허수부 · 스케일(xyz).
struct SkinDualQuaternion
{
    float4 _real;
    float4 _dual;
    float4 _scale;

    /// 아핀 행렬(행 우선 @p m11 ~ @p m33, 이동 @p x · @p y · @p z)을 스케일 → 회전 → 이동으로 나눈다. 거울(행렬식이 음수)은 x 스케일의 부호로, 길이가 0 인 축이 있으면 회전 없이 나눈다.
    static SkinDualQuaternion decompose( float m11, float m12, float m13, float m21, float m22, float m23, float m31, float m32, float m33, float x, float y, float z );
    /// 단위 회전 ( @p rotationX, @p rotationY, @p rotationZ, @p rotationW )과 이동의 허수부.
    static float4 computeDual( float rotationX, float rotationY, float rotationZ, float rotationW, float x, float y, float z );
};

SW_SHADER_SHARED_DEFINITION float4 SkinPaletteMath::composeColumn( float4 inverseBind0, float4 inverseBind1, float4 inverseBind2, float modelX, float modelY, float modelZ, float modelW )
{
    return inverseBind0 * modelX + inverseBind1 * modelY + inverseBind2 * modelZ + float4( 0.0f, 0.0f, 0.0f, modelW );
}

SW_SHADER_SHARED_DEFINITION float SkinPaletteMath::computeInverseLength( float lengthValue )
{
    return lengthValue > 0.0f ? 1.0f / lengthValue : 0.0f;
}

SW_SHADER_SHARED_DEFINITION float4 SkinDualQuaternion::computeDual( float rotationX, float rotationY, float rotationZ, float rotationW, float x, float y, float z )
{
    return float4( 0.5f * ( x * rotationW + y * rotationZ - z * rotationY ),
                   0.5f * ( y * rotationW + z * rotationX - x * rotationZ ),
                   0.5f * ( x * rotationY - y * rotationX + z * rotationW ),
                   -0.5f * ( x * rotationX + y * rotationY + z * rotationZ ) );
}

SW_SHADER_SHARED_DEFINITION SkinDualQuaternion SkinDualQuaternion::decompose( float m11, float m12, float m13, float m21, float m22, float m23, float m31, float m32, float m33, float x, float y, float z )
{
    const float length1          = sqrt( m11 * m11 + m12 * m12 + m13 * m13 );
    const float length2          = sqrt( m21 * m21 + m22 * m22 + m23 * m23 );
    const float length3          = sqrt( m31 * m31 + m32 * m32 + m33 * m33 );
    const float determinantValue = m11 * ( m22 * m33 - m23 * m32 ) - m12 * ( m21 * m33 - m23 * m31 ) + m13 * ( m21 * m32 - m22 * m31 );
    const float mirror           = determinantValue < 0.0f ? -1.0f : 1.0f;

    float rotationX = 0.0f;
    float rotationY = 0.0f;
    float rotationZ = 0.0f;
    float rotationW = 1.0f;
    // 경계는 float4x4::decomposeLossy 의 `isNearlyEqual( 길이, 0 )` 과 같다.
    const bool bDegenerate = min( length1, min( length2, length3 ) ) < 1e-6f;
    if ( bDegenerate == false )
    {
        const float inverse1 = SkinPaletteMath::computeInverseLength( length1 ) * mirror;
        const float inverse2 = SkinPaletteMath::computeInverseLength( length2 );
        const float inverse3 = SkinPaletteMath::computeInverseLength( length3 );
        const float r11      = m11 * inverse1;
        const float r12      = m12 * inverse1;
        const float r13      = m13 * inverse1;
        const float r21      = m21 * inverse2;
        const float r22      = m22 * inverse2;
        const float r23      = m23 * inverse2;
        const float r31      = m31 * inverse3;
        const float r32      = m32 * inverse3;
        const float r33      = m33 * inverse3;
        const float trace    = r11 + r22 + r33;
        // 가장 큰 성분을 먼저 구해 그것으로 나눈다. root 는 그 성분의 두 배다.
        if ( trace > 0.0f )
        {
            const float root    = sqrt( trace + 1.0f );
            const float inverse = SkinPaletteMath::computeInverseLength( root * 2.0f );
            rotationX           = ( r23 - r32 ) * inverse;
            rotationY           = ( r31 - r13 ) * inverse;
            rotationZ           = ( r12 - r21 ) * inverse;
            rotationW           = root * 0.5f;
        }
        else if ( r11 >= max( r22, r33 ) )
        {
            const float root    = sqrt( max( 1.0f + r11 - r22 - r33, 0.0f ) );
            const float inverse = SkinPaletteMath::computeInverseLength( root * 2.0f );
            rotationX           = root * 0.5f;
            rotationY           = ( r12 + r21 ) * inverse;
            rotationZ           = ( r13 + r31 ) * inverse;
            rotationW           = ( r23 - r32 ) * inverse;
        }
        else if ( r22 >= r33 )
        {
            const float root    = sqrt( max( 1.0f + r22 - r11 - r33, 0.0f ) );
            const float inverse = SkinPaletteMath::computeInverseLength( root * 2.0f );
            rotationX           = ( r12 + r21 ) * inverse;
            rotationY           = root * 0.5f;
            rotationZ           = ( r23 + r32 ) * inverse;
            rotationW           = ( r31 - r13 ) * inverse;
        }
        else
        {
            const float root    = sqrt( max( 1.0f + r33 - r11 - r22, 0.0f ) );
            const float inverse = SkinPaletteMath::computeInverseLength( root * 2.0f );
            rotationX           = ( r13 + r31 ) * inverse;
            rotationY           = ( r23 + r32 ) * inverse;
            rotationZ           = root * 0.5f;
            rotationW           = ( r12 - r21 ) * inverse;
        }
    }

    SkinDualQuaternion result;
    result._real  = float4( rotationX, rotationY, rotationZ, rotationW );
    result._dual  = SkinDualQuaternion::computeDual( rotationX, rotationY, rotationZ, rotationW, x, y, z );
    result._scale = float4( bDegenerate ? length1 : length1 * mirror, length2, length3, 0.0f );
    return result;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SKINPALETTEMATH_HLSLI
