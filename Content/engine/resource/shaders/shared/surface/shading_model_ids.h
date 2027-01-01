/**
 * shading_model_ids.h — 셰이딩 모델 번호 표 한 벌. G버퍼 알베도 알파(8 비트)에 실리고, 디퍼드 조명이 번호마다 사용자 칸(GBufferCustomData)을 푼다.
 *
 * 번호와 칸 값의 담기 · 풀기(ShadingModelPacking)만 둔다 — C++ `GBufferLayout`(Renderer/Pipeline/GBufferLayout.h)이 그대로 include 해 `ShadingModelID` 를 만들고 static_assert 로 맞춘다
 * (표가 두 벌이면 한쪽만 고친 번호가 조용히 다른 모델로 풀린다). 언리얼 ShadingModelID(4 비트, GBufferB.a)와 같은 자리다.
 * 0 은 클리어 값이라 "G버퍼 패스가 그리지 않았다" 의 뜻이다(옛 머티리얼 칸 알파의 그려짐 표시를 대신한다).
 * 머티리얼 그래프 Output 의 ShadingModel 설정도 이 번호를 쓴다(C++ ShadingModelID 값을 생성물의 SW_MATERIAL_GRAPH_SHADING_MODEL 로 적는다, material_graph.hlsli).
 *
 * 사용자 칸(RGBA8)의 뜻 — 번호마다(binding_output.hlsli SurfaceShading · deferred_lighting.hlsl 이 쓰고 읽는다):
 * | 번호              | r                 | g                 | b                 | a                    |
 * |-------------------|-------------------|-------------------|-------------------|----------------------|
 * | SUBSURFACE        | 감쌈 R            | 감쌈 G            | 감쌈 B            | 투과 세기            |
 * | CLOTH             | 시엔 색 R         | 시엔 색 G         | 시엔 색 B         | 거칠기 · 무게 4 비트씩(SurfaceShading::packPair) |
 * | CLEAR_COAT        | 코트 무게         | 코트 거칠기       | —                 | —                    |
 * | HAIR              | 머리카락이 정한다(탄젠트 옥타헤드럴 · 옮김) — 병합 지점                                    |
 * | EYE(공막, a = 0)  | 코트(각막 젖음)   | 코트 거칠기       | 공막 감쌈         | 0                    |
 * | EYE(홍채, a > 0)  | 코트 무게 · 거칠기(packCoat) | 홍채 노멀 옥타 u | 홍채 노멀 옥타 v | 홍채 마스크   |
 * | THIN_TRANSLUCENT  | 투과 색 R         | 투과 색 G         | 투과 색 B         | 감쌈                 |
 * | ANISOTROPIC       | 탄젠트 옥타 u     | 탄젠트 옥타 v     | 비등방 (0..1 → -1..1) | 코트 무게 · 거칠기(packCoat) |
 * | SUBSURFACE_COAT   | 감쌈(밝은 채널)   | 감쌈 색조(packChroma) | 코트 무게     | 코트 거칠기(제곱근) · 투과 세기 4 비트씩 |
 * | CLOTH_COAT        | 시엔 색(밝은 채널) | 시엔 색조(packChroma) | 시엔 거칠기 · 무게 4 비트씩 | 코트 무게 · 거칠기(packCoat) |
 * | THIN_TRANSLUCENT_COAT | 투과 색(밝은 채널) | 투과 색조(packChroma) | 코트 무게 · 거칠기(packCoat) | 감쌈 |
 *
 * 번호 하나에 엽 하나, 젖음 · 기름막(코트)은 그 위에 얹힌다 — 코트가 있는 픽셀만 _COAT 번호를 쓰고, 색을 밝은 채널 + 색조(4 비트씩)로 줄여 코트 칸을 만든다
 * (binding_output.hlsli SurfaceShading::makeLayered — 칸을 묶는 곳은 SurfaceShading::packCustomData 하나다). 코트 없는 픽셀의 칸은 그대로라 마른 면의 그림이 바뀌지 않는다.
 * 언리얼은 피부 위 코트를 따로 된 번호로 두지 않아 같은 픽셀에 싣지 못한다(Substrate 는 싣는다 — 기억에 의존).
 * 엽이 둘 이상 겹치는 머티리얼(박막 · 털 · 그물 아래층 · 시엔 + 비등방/산란)은 칸이 넷을 넘어 포워드 전용이다.
 */

#ifndef SW_ENGINE_SHADING_MODEL_IDS_H
#define SW_ENGINE_SHADING_MODEL_IDS_H

#include "shared/common/shader_shared.h"

#define SW_SHADING_MODEL_ID_NONE                  0  // 클리어 — 그리지 않았다
#define SW_SHADING_MODEL_ID_UNLIT                 1  // 알베도 그대로(보기 모드 Unlit · 조명 없는 머티리얼)
#define SW_SHADING_MODEL_ID_DEFAULT_LIT           2  // 금속도 · 거칠기 PBR
#define SW_SHADING_MODEL_ID_SUBSURFACE            3  // 피부 — 채널마다 감싼 확산 + 투과
#define SW_SHADING_MODEL_ID_CLOTH                 4  // 천 — Charlie 시엔
#define SW_SHADING_MODEL_ID_CLEAR_COAT            5  // 코트 — 기름막 · 니스 · 젖음
#define SW_SHADING_MODEL_ID_HAIR                  6  // 머리카락
#define SW_SHADING_MODEL_ID_EYE                   7  // 눈 — 각막 젖음 + 공막 감쌈 · 홍채 노멀
#define SW_SHADING_MODEL_ID_THIN_TRANSLUCENT      8  // 얇은 면 — 뒤에서 오는 빛
#define SW_SHADING_MODEL_ID_ANISOTROPIC           9  // 비등방 GGX — 솔질 금속 · 비단
#define SW_SHADING_MODEL_ID_SUBSURFACE_COAT       10 // 젖은 · 기름진 피부 — 피부 + 코트
#define SW_SHADING_MODEL_ID_CLOTH_COAT            11 // 젖은 천 — 천 + 코트
#define SW_SHADING_MODEL_ID_THIN_TRANSLUCENT_COAT 12 // 젖은 얇은 면 — 얇은 면 + 코트
#define SW_SHADING_MODEL_ID_COUNT                 13
#define SW_SHADING_MODEL_ID_SCALE                 255.0f // 8 비트 UNORM 칸의 정수 값(칸 값 / 255)
// 칸의 아래 4 비트가 번호(언리얼 ShadingModelID 도 4 비트), 위 4 비트가 받는 쪽 조명 채널이다.
// 조명 채널 수는 이 상수 하나다. 빛의 채널 비트는 이 안에만 둘 수 있어(LightComponent 가 설정 · 로드에서 밖 비트를 거절한다) 포워드(인스턴스 플래그 4..7 비트)와 디퍼드(G버퍼 4 비트)가 같은 겹침을 낸다.
// 언리얼 Lighting Channels 도 채널 3 개를 G버퍼 비트로 실어 디퍼드 · 포워드가 같은 수를 받는다. 첨부를 더 두는 것보다 대역폭이 들지 않는 쪽을 골랐다.
#define SW_SHADING_MODEL_ID_BITS  4u
#define SW_LIGHTING_CHANNEL_COUNT 4u

SW_SHADER_SHARED_BEGIN

/** @brief G버퍼 셰이딩 모델 칸(알베도 알파, 8 비트 UNORM)의 담기 · 풀기입니다(binding_output.hlsli SurfaceOutput · C++ GBufferTexelDecoder). */
struct ShadingModelPacking
{
    static float encodeShadingModel( uint shadingModel, uint lightingChannels ); ///< 번호(아래 비트)와 받는 쪽 조명 채널(위 비트)을 8 비트 UNORM 칸 값으로
    static uint  decodeShadingModel( float encoded );                            ///< 칸 값의 번호(위 채널 비트는 버린다)
    static uint  decodeLightingChannels( float encoded );                        ///< 칸 값의 받는 쪽 조명 채널 비트
};

SW_SHADER_SHARED_DEFINITION float ShadingModelPacking::encodeShadingModel( uint shadingModel, uint lightingChannels )
{
    // 채널 수 밖의 비트는 버린다 — 인스턴스 · 빛의 채널도 같은 수라 버린 비트가 판정을 바꾸지 않는다.
    const uint channelBits = lightingChannels & ( ( 1u << SW_LIGHTING_CHANNEL_COUNT ) - 1u );
    return (float)( shadingModel | ( channelBits << SW_SHADING_MODEL_ID_BITS ) ) / SW_SHADING_MODEL_ID_SCALE;
}

SW_SHADER_SHARED_DEFINITION uint ShadingModelPacking::decodeShadingModel( float encoded )
{
    return (uint)( saturate( encoded ) * SW_SHADING_MODEL_ID_SCALE + 0.5f ) & ( ( 1u << SW_SHADING_MODEL_ID_BITS ) - 1u );
}

SW_SHADER_SHARED_DEFINITION uint ShadingModelPacking::decodeLightingChannels( float encoded )
{
    return (uint)( saturate( encoded ) * SW_SHADING_MODEL_ID_SCALE + 0.5f ) >> SW_SHADING_MODEL_ID_BITS;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SHADING_MODEL_IDS_H
