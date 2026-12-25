/**
 * @file present_output.hlsli
 * @brief Present 패스의 출력 한 벌입니다 — 화면에 낼 색을 돌려주고, `gpu.inspect x y` 가 고른 픽셀이면 그 색을 셰이더 메시지로 적는다.
 * @details Present 를 맡는 셰이더(fullscreen_blit · post_chain — 파이프라인 XML 이 고른다)가 모두 이것으로 낸다(RenderPassKind::Present 의 kGPUMessageTarget).
 *          적는 줄이 한 셰이더에만 있으면 다른 셰이더를 고른 파이프라인(포워드의 post_chain)에서 `gpu.inspect` 가 조용히 아무것도 내지 않았다.
 *          -gv_gpuMessages 변형이 아니면 메시지 매크로가 비어 색만 돌려준다.
 *          shortcut: 미리 돌린 화면(pre-rotation)에서는 SV_Position 이 스왑체인 이미지 픽셀이라 `gpu.inspect` 좌표가 논리 좌표와 어긋난다. 회전한 기기에서 검사가 필요해지면 uv × 논리 크기로 고른다.
 */
#ifndef SW_ENGINE_PRESENT_OUTPUT_HLSLI
#define SW_ENGINE_PRESENT_OUTPUT_HLSLI

#include "gpu/gpu_message.hlsli"

struct PresentOutput
{
    static float4 write( float4 svPosition, float3 color );
};

static float4 PresentOutput::write( float4 svPosition, float3 color )
{
    // fullscreen_blit 은 Present 밖(빛 쿠키 아틀라스 칸 복사, `LightCookieAtlas::makeCellPSODesc`)에서도 그리므로 메시지 대상 변형에서만 적는다.
#if defined( SW_GPU_MESSAGE_TARGET )
    SW_GPU_MESSAGE_PIXEL( message, svPosition );
    SW_GPU_PRINT( message, SW_GPU_MESSAGE_ID_PRESENT_PIXEL, color.r, color.g, color.b, 0u );
#endif
    return float4( color, 1.0f );
}

#endif // SW_ENGINE_PRESENT_OUTPUT_HLSLI
