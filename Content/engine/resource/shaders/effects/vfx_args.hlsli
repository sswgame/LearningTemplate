/**
 * vfx_args.hlsli: GPU 입자 간접 인자 버퍼(원시 버퍼, 단어 배치는 vfx_simulate.hlsli 의 SW_VFX_ARGS_WORD_*)의 선언과 단어 읽기 · 쓰기 한 벌.
 *
 * 시뮬레이션(vfx_simulate.hlsl)은 u2 로 읽고 쓰며, include 앞에 `SW_VFX_ARGS_READ_WRITE` 를 정의한다. 정렬(vfx_particle_sort.hlsl)과
 * 메시 인스턴스 쓰기(vfx_mesh_instance.hlsl)는 t2 로 읽기만 한다. 방출기 여럿이 버퍼 하나를 나눠 쓰므로 그 방출기 구간의 첫 단어(@p argsFirst)를 함께 받는다. 버퍼 이름은 C++ 바인딩 표(GPUCullShader.h)가 이름으로 찾으므로 바꾸지 않는다.
 */

#ifndef SW_ENGINE_VFXARGS_HLSLI
#define SW_ENGINE_VFXARGS_HLSLI

#include "common/common.hlsli"

#if defined( SW_VFX_ARGS_READ_WRITE )
SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( g_VFXArgsRW, 2 );
    #define SW_VFX_ARGS_BUFFER g_VFXArgsRW
#else
SW_DECLARE_BYTE_ADDRESS_BUFFER( g_VFXArgs, 2 );
    #define SW_VFX_ARGS_BUFFER g_VFXArgs
#endif

uint loadArgsWord( uint argsFirst, uint word )
{
    return SW_VFX_ARGS_BUFFER.Load( ( argsFirst + word ) * 4u );
}

#if defined( SW_VFX_ARGS_READ_WRITE )
void storeArgsWord( uint argsFirst, uint word, uint value )
{
    g_VFXArgsRW.Store( ( argsFirst + word ) * 4u, value );
}
#endif

#endif // SW_ENGINE_VFXARGS_HLSLI
