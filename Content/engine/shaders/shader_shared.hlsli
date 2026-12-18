/**
 * shader_shared.hlsli: 셰이더와 C++ 가 같은 글을 컴파일하는 헤더(shading_math · curve_math · temporal_math · vfx_module_math · GPU 구조체 헤더)의 뼈대 한 벌.
 *
 * 그 헤더들은 이 파일만 include 하고 몸통을 `SW_SHADER_SHARED_BEGIN` · `SW_SHADER_SHARED_END` 로 감싼다. C++ 에서는 `sw::shadermath` 네임스페이스가 된다.
 *   - 바깥 정의의 `static` 은 C++ 에서 `inline` 이어야 하므로 `SW_SHADER_SHARED_DEFINITION` 이 고른다(FXC 는 선언과 정의의 static 이 다르면 거절한다).
 *   - C++ 에 없는 HLSL 형식 이름은 같은 배치의 C++ 형식으로 둔다: `uint` 는 uint32, `uint2` · `uint4` 는 uint32[2] · uint32[4](칸은 [0] 부터). float3 · float4 · float4x4 는 sw 의 형식을 그대로 쓴다.
 *   - HLSL 구조체 칸은 초기화자를 받지 않는다. C++ 기본 멤버 초기화자는 `SW_SHADER_SHARED_VALUE_INIT`(값 초기화 `{}`)이나 `SW_SHADER_SHARED_DEFAULT( 값 )` 으로 적고, HLSL 에서는 지워진다.
 *     값은 C++ 식 하나다. FXC 전처리기의 가변 인자 매크로를 믿지 못해 여러 성분은 `float4( … )` 처럼 생성자 하나로 묶는다.
 *   - HLSL 전용 선언(멤버 함수 · out 인자)은 구조체 안에서도 `#if !defined( __cplusplus )` 로 감싼다.
 *   - C++ 가 `static_assert` 로 짝 값과 견줄 실수 상수는 `SW_SHADER_SHARED_CONSTANT` 로 적는다. C++ 에서 `static constexpr`(실수 `static const` 는 상수식이 아니다), HLSL 에서 `static const` 다.
 * 비교(기억에 의존): 언리얼은 SHADER_PARAMETER_STRUCT 를 C++ 에 한 번 적고 셰이더 쪽 선언을 만들어 낸다. 여기는 셰이더 글이 원본이라 C++ 가 같은 파일을 읽는다.
 */

#ifndef SW_ENGINE_SHADERSHARED_HLSLI
#define SW_ENGINE_SHADERSHARED_HLSLI

#if defined( __cplusplus )
    #include "Core/Base/TypeAliases.h"
    #define SW_SHADER_SHARED_DEFINITION inline // 헤더의 바깥 정의라 번역 단위마다 한 벌
    #define SW_SHADER_SHARED_BEGIN \
        namespace sw::shadermath   \
        {
    #define SW_SHADER_SHARED_END }
    #define SW_SHADER_SHARED_VALUE_INIT \
        {                               \
        }
    #define SW_SHADER_SHARED_DEFAULT( value ) { value }
    #define SW_SHADER_SHARED_CONSTANT         static constexpr
namespace sw::shadermath
{
    using uint  = uint32;    // HLSL 의 32 비트 부호 없는 정수. 곱의 넘침을 버리는 것도 두 언어가 같다
    using uint2 = uint32[2]; // C++ 에 uint2 · uint4 형식이 없어 같은 배치의 배열로 받는다
    using uint4 = uint32[4];
} // namespace sw::shadermath
#else
    #define SW_SHADER_SHARED_DEFINITION static
    #define SW_SHADER_SHARED_BEGIN
    #define SW_SHADER_SHARED_END
    #define SW_SHADER_SHARED_VALUE_INIT
    #define SW_SHADER_SHARED_DEFAULT( value )
    #define SW_SHADER_SHARED_CONSTANT static const
#endif

SW_SHADER_SHARED_BEGIN
// 원주율과 그 배수. 셰이더 전역(common.hlsli)과 두 언어 헤더(shading_math · vfx_module_math)가 이 한 벌을 쓴다.
SW_SHADER_SHARED_CONSTANT float kPi     = 3.14159265358979323846f;
SW_SHADER_SHARED_CONSTANT float kTwoPi  = 6.28318530717958647692f;
SW_SHADER_SHARED_CONSTANT float kHalfPi = 1.57079632679489661923f;
SW_SHADER_SHARED_CONSTANT float kInvPi  = 0.31830988618379067154f;
SW_SHADER_SHARED_END

#endif // SW_ENGINE_SHADERSHARED_HLSLI
