/**
 * post_grade_math.hlsli — 컬러 그레이딩 LUT 띠(가로 N² × 세로 N)의 텍셀 중심 UV 식. 셰이더 `CameraGrade::computeLUTUV`(post_grade.hlsli)와
 * C++ 단위 테스트(TestPostGradeConstants)가 **같은 파일**을 읽는다(shading_math.hlsli 와 같은 길 — 테스트가 셰이더가 아닌 사본을 재지 않게).
 * 인자 · 반환은 스칼라뿐이라 UV 두 성분을 따로 낸다.
 */

#ifndef SW_ENGINE_POSTGRADEMATH_HLSLI
#define SW_ENGINE_POSTGRADEMATH_HLSLI

#include "shader_shared.hlsli"
#if defined( __cplusplus )
    #include "Engine/Rendering/Graphics/Lighting/ShadingMath.h" // HLSL 내장 함수(saturate)의 C++ 판
#endif

SW_SHADER_SHARED_BEGIN

struct PostGradeMath
{
    static float computeLUTU( float red, float size, float slice ); ///< 파랑 조각 @p slice 안 빨강의 텍셀 중심 U
    static float computeLUTV( float green, float size );            ///< 초록의 텍셀 중심 V
};

SW_SHADER_SHARED_DEFINITION float PostGradeMath::computeLUTU( float red, float size, float slice )
{
    return ( slice * size + saturate( red ) * ( size - 1.0f ) + 0.5f ) / ( size * size );
}

SW_SHADER_SHARED_DEFINITION float PostGradeMath::computeLUTV( float green, float size )
{
    return ( saturate( green ) * ( size - 1.0f ) + 0.5f ) / size;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_POSTGRADEMATH_HLSLI
