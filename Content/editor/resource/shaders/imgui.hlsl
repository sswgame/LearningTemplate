// imgui.hlsl — 에디터 UI(Dear ImGui)의 그리기 목록. 에디터 전용이라 에디터 도메인에 둔다(엔진 · 게임은 쓰지 않는다). 언리얼 Slate 가 제 RHI 렌더러로 UI 를 그리듯 ImGui 렌더러 백엔드 넷 대신 RHI 하나로 그린다(Editor ImGuiRenderer).
// 정점 버퍼 · 인덱스 버퍼가 없다 — 프레임의 모든 그리기 목록을 uint 구조 버퍼 하나에 싣고(정점 다섯 칸 · 16비트 인덱스는 한 칸에 둘) SV_VertexID 로 꺼낸다(canvas 와 같은 정점 끌어오기).
// 정점 입력을 받지 않으므로 PSO 의 입력 레이아웃이 비어 한 드로우가 명령 하나의 인덱스를 모두 그린다.
// 정점 배치는 ImDrawVert(위치 float2 · UV float2 · 색 RGBA8)와 같다(C++ ImGuiRenderer 의 static_assert). 색은 곧은 알파다(PSO 블렌드 SrcAlpha/InvSourceAlpha — ImGui 의 규약).

// 이 셰이더는 루트 상수 블록을 직접 선언한다(binding.hlsli 의 그래픽스 블록 g_SwMaterialCount 대신).
#define SW_OWN_ROOT_CONSTANTS 1
// 머티리얼 텍스처 칸을 빌려 쓰는 비머티리얼 셰이더 — 칸 0 하나(에뮬이 이 칸만 남긴다, binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT).
#if !defined( MATERIAL_TEXTURE_COUNT )
    #define MATERIAL_TEXTURE_COUNT 1
#elif MATERIAL_TEXTURE_COUNT != 1
    #error "MATERIAL_TEXTURE_COUNT from the compile defines differs from this shader's material texture slots"
#endif
#include "binding/binding.hlsli"

static const uint kImGuiVertexWords = 5u; // ImDrawVert 하나 = uint 다섯(TestImGuiRendererShader 가 이 줄을 읽어 sizeof( ImDrawVert ) 와 견준다)

SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwImGuiWords, SW_SLOT_PASS_SRV );

SW_ROOT_CONSTANTS_BEGIN
{
    uint  g_SwImGuiVertexBase; // 이 그리기 목록의 첫 정점 칸(uint 번호)
    uint  g_SwImGuiIndexBase;  // 이 그리기 명령의 첫 인덱스 칸(16비트 칸 번호 = uint 칸 번호 × 2)
    uint  g_SwImGuiTexture;    // DX12/Vulkan 은 bindless 전역 번호, DX11/GL 은 서수 0(t16)
    float g_SwImGuiScaleX;     // 화면 좌표 → NDC: ndc = position * scale + offset(y 는 아래가 +)
    float g_SwImGuiScaleY;
    float g_SwImGuiOffsetX;
    float g_SwImGuiOffsetY;
    uint  g_SwImGuiLinearTexel;  // 1 이면 샘플이 선형(C++ 가 Texture2D::isSampledLinear 로 정한다)
    uint  g_SwImGuiQuarterTurns; // 열린 패스가 미리 돌린 스왑체인 이미지면 시계 방향 90 도 회전 수(IRHICommandContext::getOpenPassSurfaceTransform), 아니면 0
};
SW_ROOT_CONSTANTS_END

struct PSInput
{
    float4 _position : SV_POSITION;
    float2 _uv       : TEXCOORD0;
    float4 _color    : COLOR0;
};

// 명령 하나 = 드로우 하나 — SV_VertexID 가 명령 안의 인덱스 순번이다(시작 위치는 루트 상수, 드로우의 시작 정점은 0).
PSInput VSMain( uint vertexID : SV_VertexID )
{
    PSInput      output;
    const uint   slot     = SW_ROOT( g_SwImGuiIndexBase ) + vertexID;
    const uint   index    = ( g_SwImGuiWords[slot >> 1u] >> ( ( slot & 1u ) * 16u ) ) & 0xFFFFu; // 작은 끝 — 앞 인덱스가 아래 16비트
    const uint   word     = SW_ROOT( g_SwImGuiVertexBase ) + index * kImGuiVertexWords;
    const float2 position = float2( asfloat( g_SwImGuiWords[word] ), asfloat( g_SwImGuiWords[word + 1u] ) );
    output._uv            = float2( asfloat( g_SwImGuiWords[word + 2u] ), asfloat( g_SwImGuiWords[word + 3u] ) );
    const uint packed     = g_SwImGuiWords[word + 4u];
    output._color         = float4( packed & 0xFFu, ( packed >> 8u ) & 0xFFu, ( packed >> 16u ) & 0xFFu, packed >> 24u ) / 255.0f;
    const float2 clip     = float2( position.x * SW_ROOT( g_SwImGuiScaleX ) + SW_ROOT( g_SwImGuiOffsetX ), position.y * SW_ROOT( g_SwImGuiScaleY ) + SW_ROOT( g_SwImGuiOffsetY ) );
    output._position      = float4( CommonMath::rotateClipToSurface( clip, SW_ROOT( g_SwImGuiQuarterTurns ) ), 0.0f, 1.0f );
    return output;
}

// ImGui 는 감마 공간(sRGB 신호)에 그린다. 샘플이 선형인 텍스처(sRGB 형식 썸네일 · 타일셋 · 스프라이트, 선형 렌더 텍스처)는 게임 Canvas 와 같은 규칙으로 신호로 되돌린다(CommonMath::toGammaSpaceTexel).
float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const float4 texel = MaterialTexture::sampleIndexTexture( SW_ROOT( g_SwImGuiTexture ), input._uv );
    return input._color * CommonMath::toGammaSpaceTexel( texel, SW_ROOT( g_SwImGuiLinearTexel ) != 0u );
}
