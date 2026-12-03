// canvas.hlsl — 화면 2D(UI · 월드 글자). 사각형 하나 = 인스턴스 하나, 모서리 여섯을 SV_VertexID 로 만든다(동적 정점 버퍼가 없다).
// 모양(둥근 모서리 · 테두리 · 그림자 · 둥근 자르기)은 픽셀 셰이더의 부호 거리(SDF)다. 사각 자르기는 일괄의 가위가 한다(C++ CanvasBatch).
// 출력은 프리멀티플라이 알파다(PSO _bPremultipliedAlpha — One/InvSourceAlpha) — 렌더 텍스처에 그려도 알파가 두 번 곱해지지 않는다.
// 축 정렬 사각형의 꼭짓점은 정점 단계(VSMain)가 화소 경계에 맞춰, 화면 회전과 상관없이 같은 화소를 덮는다.
// 사각형 원소는 C++ CanvasQuad(Graphics/Canvas/CanvasDrawList.h)와 같은 배치다(CanvasDrawListTest.QuadLayoutMatchesShader).
// 색각 보정(gv_colorVisionMode)은 여기서 건다 — UI 는 톤맵 뒤에 그리므로 톤맵 쪽 보정이 닿지 않는다. 함수는 톤맵 쪽과 같은 color_vision.hlsli 하나다.

// 이 셰이더는 루트 상수 블록을 직접 선언한다(binding.hlsli 의 그래픽스 블록 g_SwMaterialCount 대신).
#define SW_OWN_ROOT_CONSTANTS 1
// 머티리얼 텍스처 칸을 빌려 쓰는 비머티리얼 셰이더 — 배치 하나가 앞 넷(SW_CANVAS_TEXTURE_COUNT)(웹 에뮬이 이 칸만 남긴다, binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT).
#include "binding_slots.hlsli"
#if !defined( MATERIAL_TEXTURE_COUNT )
    #define MATERIAL_TEXTURE_COUNT SW_CANVAS_TEXTURE_COUNT
#elif MATERIAL_TEXTURE_COUNT != SW_CANVAS_TEXTURE_COUNT
    #error "MATERIAL_TEXTURE_COUNT from the compile defines differs from this shader's material texture slots"
#endif
#include "binding.hlsli"
#include "canvas_quad.hlsli"
#include "color_vision.hlsli"

static const uint kCanvasQuadRect              = SW_CANVAS_QUAD_RECT;
static const uint kCanvasQuadImage             = SW_CANVAS_QUAD_IMAGE;
static const uint kCanvasQuadGlyph             = SW_CANVAS_QUAD_GLYPH;
static const uint kCanvasQuadShadow            = SW_CANVAS_QUAD_SHADOW;
static const uint kCanvasFlagRoundedClip       = SW_CANVAS_FLAG_ROUNDED_CLIP;
static const uint kCanvasFlagMultiChannelGlyph = SW_CANVAS_FLAG_MULTI_CHANNEL_GLYPH; // 글리프 아틀라스 페이지가 MSDF(RGBA) — RGB 의 중앙값이 거리값(C++ CanvasQuadFlag::kMultiChannelGlyph)

SW_DECLARE_STRUCTURED_BUFFER( CanvasQuad, g_SwCanvasQuads, SW_SLOT_PASS_SRV );

SW_ROOT_CONSTANTS_BEGIN
{
    uint  g_SwCanvasQuadBase; // 이 일괄의 첫 사각형 — D3D 는 SV_InstanceID 에 시작 인스턴스를 더하지 않아 시작을 여기로 받는다
    uint  g_SwCanvasTexture0; // 일괄 텍스처 넷 — DX12/Vulkan 은 bindless 전역 번호, DX11/GL 은 서수(t16..t19)
    uint  g_SwCanvasTexture1;
    uint  g_SwCanvasTexture2;
    uint  g_SwCanvasTexture3;
    float g_SwCanvasTargetWidth; // 대상 픽셀 크기
    float g_SwCanvasTargetHeight;
    uint  g_SwCanvasColorVision;  // 색각 보정 방식(0 끔 · 1 적색약 · 2 녹색약 · 3 청색약) — 주 출력만, 렌더 텍스처 대상은 0
    uint  g_SwCanvasLinearMask;   // 일괄 텍스처 칸마다 한 비트, 켜지면 샘플이 선형(C++ 가 Texture2D::isSampledLinear 로 정한다: sRGB 형식 · 선형 렌더 텍스처)
    uint  g_SwCanvasQuarterTurns; // 대상이 미리 돌린 스왑체인 이미지면 시계 방향 90 도 회전 수(RHISurfaceRotation::getQuarterTurns), 텍스처 대상은 0
};
SW_ROOT_CONSTANTS_END

struct PSInput
{
    float4                _position : SV_POSITION;
    float2                _local : TEXCOORD0; // 사각형 안 픽셀(0..너비, 0..높이) — 넓힌 가장자리는 밖
    float2                _uv : TEXCOORD1;
    float2                _screen : TEXCOORD2; // 대상 픽셀(둥근 자르기)
    nointerpolation uint  _quadIndex : TEXCOORD3;
    nointerpolation float _markerDebug : TEXCOORD4; // 보기 모드 MarkerSlots — 앵커의 네 번째 값(0 끔 · 1 칸 있음 · 2 칸 없음 · 3 칸이 버퍼 밖)
};

static const float2 kCornerTable[6] = { float2( 0.0f, 0.0f ), float2( 1.0f, 0.0f ), float2( 0.0f, 1.0f ),
                                        float2( 1.0f, 0.0f ), float2( 1.0f, 1.0f ), float2( 0.0f, 1.0f ) };

// 둥근 상자의 부호 거리(안쪽 음수). position 은 상자 가운데 기준, radius 는 (왼위, 오위, 오아, 왼아) — y 는 아래가 + 다.
float computeRoundedBoxDistance( float2 position, float2 halfSize, float4 radius )
{
    const float  cornerRadius = ( position.x < 0.0f ) ? ( ( position.y < 0.0f ) ? radius.x : radius.w ) : ( ( position.y < 0.0f ) ? radius.y : radius.z );
    const float2 corner       = abs( position ) - halfSize + cornerRadius;
    return min( max( corner.x, corner.y ), 0.0f ) + length( max( corner, 0.0f ) ) - cornerRadius;
}

uint selectTexture( uint slot )
{
    if ( slot == 0u )
        return SW_ROOT( g_SwCanvasTexture0 );
    if ( slot == 1u )
        return SW_ROOT( g_SwCanvasTexture1 );
    if ( slot == 2u )
        return SW_ROOT( g_SwCanvasTexture2 );
    if ( slot == 3u )
        return SW_ROOT( g_SwCanvasTexture3 );
    return kInvalidIndex;
}

PSInput VSMain( uint vertexID : SV_VertexID, uint instanceId : SV_InstanceID )
{
    PSInput          output;
    const uint       quadIndex = SW_ROOT( g_SwCanvasQuadBase ) + instanceId;
    const CanvasQuad quad      = g_SwCanvasQuads[quadIndex];
    const float2     corner    = kCornerTable[vertexID % 6u];
    // 모양을 셰이더가 깎는 종류(사각형 · 그림자)는 가장자리 계단 없애기 1 px · 흐림만큼 넓힌다. 텍스처 종류는 UV 가 밖으로 새지 않게 넓히지 않는다.
    float expand = 0.0f;
    if ( quad._kind == kCanvasQuadRect )
        expand = 1.0f;
    else if ( quad._kind == kCanvasQuadShadow )
        expand = quad._params.y * 2.0f + 1.0f;
    const float2 local  = lerp( float2( -expand, -expand ), quad._rect.zw + expand, corner );
    float2       screen = quad._rect.xy + local.x * quad._axis.xy + local.y * quad._axis.zw;
    // 화면 마커 — 사각형은 앵커 점 기준으로 칠했다. 앵커가 움직여도 사각형 버퍼는 그대로다(앵커 원소만 올린다).
    float markerDebug = 0.0f;
    if ( quad._anchor != kInvalidIndex )
    {
        const float4 anchor = g_SwCanvasQuads[quad._anchor]._rect;
        screen              = anchor.xy + screen * anchor.z;
        markerDebug         = anchor.w;
    }
    // 축 정렬 사각형은 꼭짓점을 화소 경계(정수)에 맞춘다(언리얼 Slate ESlateVertexRounding). 변이 화소 중심에 걸리면 top-left 채우기 규칙이
    // 한쪽 화소를 고르는데, 미리 돌린 화면(180 · 270 도)에서는 왼쪽 · 위 변이 오른쪽 · 아래 변이 되어 반대 화소를 고른다. 회전하거나 기울인 사각형은 맞추지 않는다.
    if ( quad._axis.y == 0.0f && quad._axis.z == 0.0f )
        screen = floor( screen + 0.5f );
    // 대상 크기는 논리 크기다. 클립 위치만 돌리고 _local · _screen 은 논리 그대로 두어 SDF · 둥근 자르기가 회전과 무관하다.
    const float2 clip   = float2( screen.x / SW_ROOT( g_SwCanvasTargetWidth ) * 2.0f - 1.0f, 1.0f - screen.y / SW_ROOT( g_SwCanvasTargetHeight ) * 2.0f );
    output._position    = float4( CommonMath::rotateClipToSurface( clip, SW_ROOT( g_SwCanvasQuarterTurns ) ), 0.0f, 1.0f );
    output._local       = local;
    output._uv          = lerp( quad._uvRect.xy, quad._uvRect.zw, local / max( quad._rect.zw, float2( 1e-5f, 1e-5f ) ) );
    output._screen      = screen;
    output._quadIndex   = quadIndex;
    output._markerDebug = markerDebug;
    return output;
}

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const CanvasQuad quad     = g_SwCanvasQuads[input._quadIndex];
    const float2     halfSize = quad._rect.zw * 0.5f;
    float4           color    = quad._color;
    float            coverage = 1.0f;

    if ( quad._kind == kCanvasQuadRect )
    {
        const float distance       = computeRoundedBoxDistance( input._local - halfSize, halfSize, quad._cornerRadius );
        const float fillCoverage   = saturate( 0.5f - distance );
        const float borderCoverage = ( quad._params.x > 0.0f ) ? saturate( 0.5f + distance + quad._params.x ) : 0.0f;
        // 테두리 띠는 테두리 색, 안쪽은 채움 색 — 둘 다 곧은 색이라 여기서 섞고 아래에서 한 번 프리멀티플라이한다.
        color    = lerp( quad._color, quad._borderColor, borderCoverage );
        coverage = fillCoverage;
    }
    else if ( quad._kind == kCanvasQuadImage )
    {
        // UI 는 감마 공간에 그린다. 샘플이 선형인 이미지(sRGB 형식, 미니맵 같은 선형 렌더 텍스처)는 신호로 되돌린다(ImGui 와 같은 함수).
        const float4 texel       = MaterialTexture::sampleIndex( selectTexture( quad._textureSlot ), input._uv );
        const bool   bLinearSlot = quad._textureSlot < 32u && ( ( SW_ROOT( g_SwCanvasLinearMask ) >> quad._textureSlot ) & 1u ) != 0u;
        color *= CommonMath::toGammaSpaceTexel( texel, bLinearSlot );
        if ( any( quad._cornerRadius > 0.0f ) )
            coverage = saturate( 0.5f - computeRoundedBoxDistance( input._local - halfSize, halfSize, quad._cornerRadius ) );
    }
    else if ( quad._kind == kCanvasQuadGlyph )
    {
        // 아틀라스 값 0..1 → 윤곽까지의 화면 픽셀 거리(안쪽 +). params.x = 2 × spread × (화면 px / 래스터 px).
        const float4 atlasSample = MaterialTexture::sampleIndex( selectTexture( quad._textureSlot ), input._uv );
        // MSDF 는 세 채널의 중앙값이 안팎을 정한다 — 쌍선형 보간해도 모서리가 둥글어지지 않는다. SDF 는 R 채널 하나다.
        const float sdfValue = ( ( quad._flags & kCanvasFlagMultiChannelGlyph ) != 0u )
                                 ? max( min( atlasSample.r, atlasSample.g ), min( max( atlasSample.r, atlasSample.g ), atlasSample.b ) )
                                 : atlasSample.r;
        const float distance = ( sdfValue - 0.5f ) * quad._params.x + quad._params.z;
        const float fill     = saturate( distance + 0.5f );
        const float outline  = ( quad._params.y > 0.0f ) ? saturate( distance + quad._params.y + 0.5f ) : fill;
        color                = lerp( quad._borderColor, quad._color, ( outline > 0.0f ) ? fill / outline : 0.0f );
        coverage             = outline;
    }
    else
    {
        // 흐린 둥근 상자 그림자 — 부호 거리를 흐림 폭으로 부드럽게(가우시안 적분의 근사).
        const float distance = computeRoundedBoxDistance( input._local - halfSize, halfSize, quad._cornerRadius );
        const float blur     = max( quad._params.y, 0.5f );
        coverage             = 1.0f - smoothstep( -blur, blur, distance );
    }

    if ( ( quad._flags & kCanvasFlagRoundedClip ) != 0u )
    {
        const float2 clipHalf   = ( quad._clipRect.zw - quad._clipRect.xy ) * 0.5f;
        const float2 clipCenter = ( quad._clipRect.zw + quad._clipRect.xy ) * 0.5f;
        coverage *= saturate( 0.5f - computeRoundedBoxDistance( input._screen - clipCenter, clipHalf, quad._params.wwww ) );
    }
    // 보기 모드 MarkerSlots — 마커 위젯을 인스턴스 칸 유무의 색조로 칠한다(1 초록 · 2 빨강 · 3 자홍).
    if ( input._markerDebug > 0.5f )
    {
        const float3 tint = input._markerDebug < 1.5f ? float3( 0.10f, 0.90f, 0.25f ) : ( input._markerDebug < 2.5f ? float3( 0.95f, 0.15f, 0.10f ) : float3( 1.0f, 0.0f, 1.0f ) );
        color.rgb         = lerp( color.rgb, tint, 0.6f );
    }
    const float  alpha     = color.a * coverage;
    const float3 corrected = ColorVision::applyCorrection( color.rgb, SW_ROOT( g_SwCanvasColorVision ) );
    return float4( corrected * alpha, alpha );
}
