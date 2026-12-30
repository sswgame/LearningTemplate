/**
 * @file toon.hlsl
 * @brief 셀 셰이딩(툰) 머티리얼 셰이더 — 파라미터 체계는 VRM MToon 1.0(`VRMC_materials_mtoon`)을 따른다.
 * @details 셰이딩은 MToon 과 같은 식이다.
 *            shading = linearstep( -1 + toony, 1 - toony, dot( N, L ) + shift ) × 그림자
 *            색      = lerp( 그림자색, 기본색, shading ) × 빛 + 기본색 × 환경광 + 림(프레넬 · 맷캡) + 발광
 *          빛마다 같은 계단을 쓴다(주광 · 점광 · 스폿, 포워드 경로가 보는 빛 목록 그대로). 그림자 맵은 그림자를 드리우는 빛 하나에만 곱한다.
 *
 *          **외곽선은 같은 파일의 다른 퍼뮤테이션이다**(`SW_PASS_MESH_OUTLINE` — 메시 외곽선 패스가 얹는다). 뒤집은 껍질(inverted hull):
 *          정점을 노멀 방향으로 밀어 앞면을 컬링해 그린다(컬 모드는 패스가 정한다). 두께는 월드(미터) 또는 화면(화면 높이 비율, 거리와 무관)이다.
 *          정점은 모프 · 스키닝 결과를 읽으므로(MorphPool::loadVertex) 움직이는 메시에서도 껍질이 따라간다. 외곽선 패스는 퍼뮤테이션에
 *          `MATERIAL_TAG_OUTLINE` 이 있는 배치만 그린다(RenderPassTypeInfo 의 `_pRequiredMaterialDefine`).
 *
 *          **머티리얼은 한 스테이지에서만 읽는다**(GL 은 구조버퍼를 두 단계가 읽으면 링크를 거절한다). 기본 퍼뮤테이션은 픽셀이,
 *          외곽선 퍼뮤테이션은 정점이 읽어(두께가 정점에 필요하다) 픽셀이 쓸 값을 보간 칸으로 넘긴다.
 *
 *          **알파 컷오프 머티리얼은 깊이 패스도 이 파일로 그린다**(`SW_PASS_SHADOW` · `SW_PASS_DEPTH_PREPASS` — `RenderPassTypeInfo::usesMaterialShaderForDepth`).
 *          shadow_depth.hlsl 은 머티리얼을 몰라 머리카락 카드가 사각형 그림자를 드리우므로, 같은 정점 경로(MorphPool::loadVertex)로 투영하고 픽셀에서 같은 알파로 버린다.
 *          컬러 출력이 없어 픽셀 셰이더는 `clip` 만 한다.
 *
 *          머티리얼 define: `MATERIAL_TAG_OUTLINE`(외곽선 패스에 들어간다) · `MATERIAL_ALPHA_CUTOFF`(알파 컷오프) · `MATERIAL_TWO_SIDED`(양면 —
 *          컬링을 끄는 것은 PSO 변형이 하고, 셰이더는 뒷면의 노멀을 뒤집는다) · `MATERIAL_BLEND_TRANSLUCENT`(반투명, 머티리얼 alphaMode="Blend" 와 짝).
 *          표면 모델은 Toon 이다(`surfaceModel="Toon"` — 모델이 `MATERIAL_FORWARD_ONLY` 를 낸다). G버퍼 퍼뮤테이션은 뼈대의 `#error` 로 쿠킹에서 멈춘다.
 *
 *          UV 애니메이션(MToon uvAnimation*)은 PassCB `g_SwMaterialTime` 으로 픽셀에서 UV 를 스크롤 · 회전한다(computeAnimatedUV).
 */
#include "lighting/lighting.hlsli"

// toon.material 의 프로퍼티와 이름 · 순서가 같다. 머티리얼 패커는 리플렉션 오프셋(이름)으로 채운다.
SW_MATERIAL_BEGIN
{
    float4 _baseColor;                // 빛을 받는 쪽 색(MToon baseColorFactor · 0.x _Color). a 는 알파
    float4 _shadeColor;               // 빛을 못 받는 쪽 색(shadeColorFactor · 0.x _ShadeColor)
    float4 _emissiveColor;            // 발광 색(emissiveFactor · 0.x _EmissionColor)
    float4 _rimColor;                 // 프레넬 림 색(parametricRimColorFactor · 0.x _RimColor)
    float4 _matcapColor;              // 맷캡에 곱하는 색(matcapFactor). 맷캡 텍스처가 없으면 맷캡이 없다
    float4 _outlineColor;             // 외곽선 색(outlineColorFactor · 0.x _OutlineColor)
    float4 _hairBandColor;            // 머리카락 띠 하이라이트(천사 고리) 색. a 가 세기이고 0 이면 띠가 없다
    float4 _faceForward;              // 얼굴 그림자 지도의 앞 방향(물체 공간 xyz)
    float  _shadingShift;             // 계단 위치(shadingShiftFactor). 음수일수록 빛 쪽이 넓다
    float  _shadingToony;             // 계단의 날카로움(shadingToonyFactor). 1 이면 칼같이, 0 이면 램버트처럼 부드럽다
    float  _shadowReceive;            // 그림자 맵을 얼마나 받는가(0.x _ReceiveShadowRate). 1.0 은 늘 1
    float  _emissiveStrength;         // 발광 배율(KHR_materials_emissive_strength)
    float  _rimFresnelPower;          // 림 지수(parametricRimFresnelPowerFactor)
    float  _rimLift;                  // 림 들어올림(parametricRimLiftFactor)
    float  _rimLightingMix;           // 림 · 맷캡에 빛을 섞는 정도(rimLightingMixFactor). 0 이면 빛과 무관하게 빛난다
    float  _outlineWidth;             // 외곽선 두께 — 월드 모드는 미터, 화면 모드는 화면 높이 비율(outlineWidthFactor)
    float  _outlineWidthMode;         // 0 월드 · 1 화면(outlineWidthMode)
    float  _outlineLightingMix;       // 외곽선 색에 빛을 곱하는 정도(outlineLightingMixFactor)
    float  _outlineMaxDistance;       // 화면 모드 두께가 거리와 무관하게 유지되는 거리 상한(0.x _OutlineScaledMaxDistance). 넘으면 멀수록 가늘어진다
    float  _alphaCutoff;              // MATERIAL_ALPHA_CUTOFF 일 때 이 값보다 작은 알파를 버린다(alphaCutoff · 0.x _Cutoff)
    float  _normalScale;              // 노멀 맵 xy 배율(normalTexture.scale · 0.x _BumpScale)
    float  _shadingShiftTextureScale; // 셰이딩 시프트 텍스처 배율(shadingShiftTexture.scale) — 시프트 += 마스크 r × 배율. 0 이면 마스크의 r 을 쓰지 않는다
    uint   _baseColorMap;             // 기본 텍스처(baseColorTexture · 0.x _MainTex)
    uint   _shadeMap;                 // 그림자 텍스처(shadeMultiplyTexture · 0.x _ShadeTexture)
    uint   _emissiveMap;              // 발광 텍스처(emissiveTexture · 0.x _EmissionMap)
    uint   _matcapMap;                // 맷캡 텍스처(matcapTexture · 0.x _SphereAdd)
    uint   _normalMap;                // 탄젠트 공간 노멀 맵(normalTexture · 0.x _BumpMap) — glTF 규약(초록이 위). 없으면 정점 노멀 그대로
    // 마스크 한 장(선형) — r 셰이딩 시프트(shadingShiftTexture) · g 외곽선 두께 곱(outlineWidthMultiplyTexture) · b UV 애니메이션(uvAnimationMaskTexture).
    // 웹은 단계 텍스처가 엔진 몫까지 16 장이라(쿠킹이 센다 — ShaderBindingValidator::validateStageTextureUnitLimit) 세 장을 따로 두면 넘친다. MToon 1.0 이 채널을 갈라
    // 한 텍스처에 담게 정했고, 언리얼 · 유니티도 단계 한도를 채널 묶기(ORM · Mask Map)로 푼다. 배열은 크기 · 형식이 같아야 하고, 아틀라스는 UV 반복이 깨지고, 패스 분리는 그리기가 는다.
    // 출처: https://github.com/vrm-c/vrm-specification/blob/master/specification/VRMC_materials_mtoon-1.0/README.md
    uint  _maskMap;
    uint  _rimMultiplyMap;           // 림 곱 텍스처(rimMultiplyTexture · 0.x _RimTexture) — 림(프레넬 + 맷캡)에 rgb 를 곱한다
    float _outlineWidthMaskStrength; // 마스크 g 를 외곽선 두께에 곱하는 정도 — 0 이면 쓰지 않는다
    float _uvAnimationScrollSpeedX;  // UV 스크롤 u 속도(uvAnimationScrollXSpeedFactor, UV / 초)
    float _uvAnimationScrollSpeedY;  // UV 스크롤 v 속도(uvAnimationScrollYSpeedFactor, glTF UV — v 는 아래가 +)
    float _uvAnimationRotationSpeed; // UV 회전 속도(uvAnimationRotationSpeedFactor, 라디안 / 초, 중심 (0.5, 0.5))
    float _uvAnimationMaskStrength;  // 마스크 b 를 UV 애니메이션에 곱하는 정도 — 0 이면 쓰지 않아 전체가 움직인다
    float _hairBandHeight;           // 띠 중심 — 시선 공간 노멀의 세로 성분(-1 ~ 1)
    float _hairBandWidth;            // 띠 반폭(같은 단위)
    float _faceShadowSoftness;       // 얼굴 그림자 경계의 반폭
    uint  _rampMap;                  // 램프 텍스처 — 있으면 그늘색 대신 u = 셰이딩 값으로 읽은 색을 기본색에 곱한다
    uint  _faceShadowMap;            // 얼굴 그림자 문턱 지도(r) — 있으면 노멀 대신 빛의 수평 각으로 계단을 정한다. 오른쪽(+X)에서 오는 빛 기준으로 그린다
    // 원소 크기를 16 의 배수로 — DX 의 촘촘한 간격과 GL std430 배열 간격이 같아야 한다(ShaderBindingValidator::validateStructuredElementLayouts). 머티리얼 속성이 아니다
    SW_MATERIAL_PADDING( 0 );
}
SW_MATERIAL_END

// 포워드 전용이다 — 계단 · 림 · 맷캡은 G버퍼로 나타낼 수 없다. 표면 모델 Toon(`surfaceModel="Toon"`)이 MATERIAL_FORWARD_ONLY 를 내 디퍼드의 G버퍼 패스가 이 배치를 빼고
// ForwardOnlyOpaque 패스가 포워드로 그린다. 셰이딩 훅 없는 조명 훅의 G버퍼 변형은 뼈대(material_shader.hlsli)가 쿠킹에서 멈춘다 — 램버트로 조용히 칠하지 않는다.

// 훅 선택(material_shader.hlsli). 조명은 툰 식이라 직접 정의한다. 외곽선 퍼뮤테이션은 머티리얼을 정점에서만 읽고(GL 이 구조버퍼를 두 단계에서 읽으면 링크를 거절한다)
// 픽셀이 쓸 값을 사용자 보간 칸으로 넘긴다. 노멀 맵의 탄젠트는 색을 내는 퍼뮤테이션(깊이 · 외곽선이 아닌 것)만 월드로 옮긴다.
#define SW_MATERIAL_CUSTOM_LIGHTING
#if defined( SW_PASS_MESH_OUTLINE )
    #define SW_MATERIAL_READ_IN_VERTEX
    #define SW_MATERIAL_CUSTOM_VARYINGS
struct MaterialVaryings
{
    nointerpolation float4 _outlineColor : TEXCOORD8; // rgb 색 · a 빛 섞기
    nointerpolation float4 _alphaParams  : TEXCOORD9; // x 기본색 알파 · y 컷오프
    nointerpolation uint   _baseColorMap : TEXCOORD10;
};
#elif !defined( MATERIAL_DISPLACEMENT )
    #define SW_MATERIAL_CUSTOM_VARYINGS
// 얼굴 그림자 지도가 물체의 방향을 알아야 한다. 변위 머티리얼은 사용자 보간 칸을 나르지 못해 지도가 꺼진다.
// shortcut: 물체 행렬만 본다 — 스킨 뼈로만 돌린 머리는 따라가지 않는다. 고개를 크게 돌리는 연출이 생기면 머리 뼈 방향을 인스턴스에 싣는다.
struct MaterialVaryings
{
    nointerpolation float3 _axisX : TEXCOORD8; // 물체 공간 x 축의 월드 방향
    nointerpolation float3 _axisZ : TEXCOORD9; // 물체 공간 z 축의 월드 방향
};
#else
    #define SW_MATERIAL_DEFAULT_VARYINGS
#endif
#if !defined( SW_PASS_SHADOW ) && !defined( SW_PASS_DEPTH_PREPASS ) && !defined( SW_PASS_MESH_OUTLINE )
    #define SW_MATERIAL_USES_TANGENT
#endif
#if !defined( SW_PASS_MESH_OUTLINE )
    #define SW_MATERIAL_EMISSIVE
#endif
#include "common/normal_map.hlsli"
#include "material/material_shader.hlsli"

/** @brief MToon 의 linearstep — [a, b] 를 [0, 1] 로 옮기고 자른다. a == b 면 계단 하나다. */
float linearStep( float lower, float upper, float value )
{
    return saturate( ( value - lower ) / max( upper - lower, 1e-4f ) );
}

/**
 * @brief 환경광(PassCB 키라이트의 앰비언트 — Lighting::shadeLights 와 같은 값)입니다.
 * @details 스페큘러 오클루전 · 다중 산란 보상은 일부러 받지 않는다. 툰은 저작한 계단 · 림이 그대로 보여야 하는 스타일 셰이딩이라서다(언리얼 · 유니티의 툰 셰이더도 PBR 보정을 쓰지 않는다).
 */
float3 computeAmbient()
{
    return g_KeyLightColor.rgb * g_KeyLightColor.a;
}

/** @brief 램프 · 얼굴 그림자 지도의 입력입니다. 번호가 kInvalidIndex 면 그 기능이 꺼진다. */
struct ToonShading
{
    uint   _rampMap;
    uint   _faceShadowMap;
    float  _faceShadowSoftness;
    float2 _uv;
    float3 _faceForward; // 월드 수평면의 단위 벡터
    float3 _faceRight;
};

/** @brief 빛 하나의 계단 값(0 = 그늘 · 1 = 빛)입니다. 얼굴 그림자 지도가 있으면 노멀 대신 빛의 수평 각으로 정합니다. */
float computeToonStep( ToonShading toon, float3 normal, float3 toLight, float shadingShift, float shadingToony )
{
    if ( toon._faceShadowMap == kInvalidIndex )
        return linearStep( -1.0f + shadingToony, 1.0f - shadingToony, dot( normal, toLight ) + shadingShift );
    const float2 flat      = toLight.xz;
    const float  flatScale = 1.0f / max( length( flat ), 1e-4f );
    const float  front     = dot( flat, toon._faceForward.xz ) * flatScale;
    const float  side      = dot( flat, toon._faceRight.xz ) * flatScale;
    // 왼쪽에서 오는 빛은 지도를 좌우로 뒤집어 읽는다.
    const float2 faceUV    = ( side < 0.0f ) ? float2( 1.0f - toon._uv.x, toon._uv.y ) : toon._uv;
    const float  threshold = 1.0f - MaterialTexture::sampleLevel( toon._faceShadowMap, faceUV, 0.0f ).r;
    return smoothstep( threshold - toon._faceShadowSoftness, threshold + toon._faceShadowSoftness + 1e-4f, front * 0.5f + 0.5f + shadingShift );
}

/**
 * @brief 빛 목록 전부의 툰 셰이딩 합과 직접광의 합을 구합니다.
 * @param outDirectLighting 빛마다의 색 × 세기 × 감쇠 합(그림자 · 노멀과 무관) — 림 · 외곽선이 빛을 섞을 때 쓴다
 * @details 빛은 커서(lighting.hlsli LightCursor::begin)로 돈다. 3D 빛이 없으면 0 이다(Lighting::shadeLights 와 같은 규칙 — 키라이트로 대신하지 않는다).
 */
float3 shadeToonLights( ToonShading toon, float3 litColor, float3 shadeColor, float3 worldPosition, float3 normal, float shadingShift, float shadingToony,
                        float shadowReceive, uint receiverChannels, out float3 outDirectLighting )
{
    float3      color             = float3( 0.0f, 0.0f, 0.0f );
    float3      directLighting    = float3( 0.0f, 0.0f, 0.0f );
    const float directionalShadow = Shadow::sampleBeforeLightLoop( worldPosition, normal );
    LightCursor cursor            = LightCursor::begin( worldPosition, receiverChannels );
    LightData   light;
    while ( cursor.next( light ) )
    {
        float3 toLight;
        float  attenuation;
        if ( light.computeIncidence( worldPosition, toLight, attenuation ) == false )
            continue;

        // 그림자는 그것을 받는 빛(params.x)마다다 — 방향광은 캐스케이드, 점광 · 스폿은 자기 타일(LightData::computeShadow). 계단을 지난 뒤에 곱한다(MToon 1.0) — 그림자 경계도 그림자색으로 떨어진다.
        const float  shadowTerm = lerp( 1.0f, light.computeShadow( worldPosition, normal, directionalShadow ), shadowReceive );
        const float  shading    = computeToonStep( toon, normal, toLight, shadingShift, shadingToony ) * shadowTerm;
        const float3 radiance   = light.computeRadiance( worldPosition, attenuation );
        float3       tone       = lerp( shadeColor, litColor, shading );
        if ( toon._rampMap != kInvalidIndex )
            tone = litColor * MaterialTexture::sampleLevel( toon._rampMap, float2( clamp( shading, 0.004f, 0.996f ), 0.5f ), 0.0f ).rgb; // 양 끝 텍셀을 감아 읽지 않는다
        color += tone * radiance;
        directLighting += radiance;
    }
    outDirectLighting = directLighting;
    return color;
}

/**
 * @brief 빛마다의 색 × 세기 × 감쇠 합입니다(노멀 · 그림자와 무관) — 외곽선이 빛을 섞을 때 쓴다. 3D 빛이 없으면 0 입니다.
 */
float3 computeDirectLighting( float3 worldPosition, uint receiverChannels )
{
    float3      directLighting = float3( 0.0f, 0.0f, 0.0f );
    LightCursor cursor         = LightCursor::begin( worldPosition, receiverChannels );
    LightData   light;
    while ( cursor.next( light ) )
    {
        float3 toLight;
        float  attenuation;
        if ( light.computeIncidence( worldPosition, toLight, attenuation ) == false )
            continue;
        directLighting += light.computeRadiance( worldPosition, attenuation );
    }
    return directLighting;
}

/**
 * @brief 맷캡 UV — 시선 공간의 노멀 xy 입니다(MToon 과 같은 식). 텍스처는 위가 v = 0 이라 v 를 뒤집는다.
 */
float2 computeMatcapUV( float3 normal, float3 viewDirection )
{
    const float3 worldUp   = float3( 0.0f, 1.0f, 0.0f );
    const float3 viewUp    = normalize( worldUp - viewDirection * dot( viewDirection, worldUp ) + float3( 0.0f, 0.0f, 1e-5f ) );
    const float3 viewRight = normalize( cross( viewDirection, viewUp ) );
    const float2 matcapUV  = float2( dot( viewRight, normal ), dot( viewUp, normal ) ) * 0.5f + 0.5f;
    return float2( matcapUV.x, 1.0f - matcapUV.y );
}

/**
 * @brief MToon UV 애니메이션을 적용한 UV 입니다 — (0.5, 0.5) 를 중심으로 돌린 뒤 스크롤한다. 마스크(b)가 0 인 텍셀은 움직이지 않습니다.
 * @details 시계는 PassCB g_SwMaterialTime(장면 애니메이션 시계)이다. 맷캡 UV 와 외곽선(정점이 머티리얼을 읽는 퍼뮤테이션)에는 적용하지 않는다.
 */
float2 computeAnimatedUV( MaterialData material, float2 uv )
{
    // VRMC_materials_mtoon-1.0 "Transform Order" 의 식 그대로다(three-vrm mtoon.frag 와 같다): 먼저 (0.5, 0.5) 중심으로 돌리고 그 뒤에 스크롤한다.
    // 회전 행렬은 [ cos sin ; -sin cos ] — U 오른쪽 · V 아래 공간에서 반시계(KHR_texture_transform 과 같은 방향)다. 마스크는 각과 스크롤 양 모두에 곱한다.
    const float  mask     = lerp( 1.0f, MaterialTexture::sampleIndex( material._maskMap, uv ).b, material._uvAnimationMaskStrength );
    const float  angle    = material._uvAnimationRotationSpeed * g_SwMaterialTime * mask;
    const float  cosAngle = cos( angle );
    const float  sinAngle = sin( angle );
    const float2 centered = uv - 0.5f;
    const float2 rotated  = float2( cosAngle * centered.x + sinAngle * centered.y, -sinAngle * centered.x + cosAngle * centered.y ) + 0.5f;
    return rotated + float2( material._uvAnimationScrollSpeedX, material._uvAnimationScrollSpeedY ) * ( g_SwMaterialTime * mask );
}

// ------------------------------------------------------------------------------
// 훅 — 정점 · 픽셀 진입점은 material_shader_main.hlsli 가 가진다(깊이 · 외곽선 · 색 퍼뮤테이션 모두).
// ------------------------------------------------------------------------------
#if defined( SW_PASS_MESH_OUTLINE )

/**
 * @brief 외곽선 — 정점을 노멀 방향으로 민다. 월드 모드는 월드 위치를, 화면 모드는 클립 xy 를 밀어 두께가 거리와 무관하다.
 * @details 화면 모드는 노멀을 클립 공간에 투영해 그 방향으로 밀어낸다. 클립 xy 에 w 를 곱해 더하므로 나눗셈 뒤 화면 크기가 거리와 무관하다
 *          (outlineMaxDistance 를 넘으면 멀수록 가늘어진다). 화면 가로세로 비를 맞춰야 위아래 · 좌우 두께가 같다. 시선을 바로 보는 면(노멀이 카메라 쪽)은
 *          밀어도 실루엣이 안 생기고 안쪽에 얼룩만 남으니 줄인다(MToon 과 같다).
 */
OutlineOffset computeMaterialOutline( VertexContext context )
{
    // 두께 곱은 마스크의 g 다. 정점이라 밉 0 으로 읽는다. 마스크가 없으면 흰색이라 1 이다.
    const float   widthMask    = MaterialTexture::sampleLevel( context._material._maskMap, context._input._uv, 0.0f ).g;
    const float   outlineWidth = context._material._outlineWidth * lerp( 1.0f, widthMask, context._material._outlineWidthMaskStrength );
    const bool    bScreenWidth = context._material._outlineWidthMode > 0.5f;
    OutlineOffset offset;
    offset._worldOffset = bScreenWidth ? float3( 0.0f, 0.0f, 0.0f ) : context._worldNormal * outlineWidth;
    offset._clipOffset  = float2( 0.0f, 0.0f );
    if ( bScreenWidth )
    {
        const float4 clipPosition = Transform::computeClipPosition( float4( context._worldPosition, 1.0f ), g_ViewProj );
        const float2 clipNormal   = mul( float4( context._worldNormal, 0.0f ), g_ViewProj ).xy;
        const float  normalLength = length( clipNormal );
        const float2 direction    = ( normalLength > 1e-6f ) ? clipNormal / normalLength : float2( 0.0f, 0.0f );
        const float  aspect       = g_OutlineParams.y / max( g_OutlineParams.z, 1e-6f ); // (1/W) / (1/H) = H / W
        const float  facing       = saturate( 1.0f - abs( dot( context._worldNormal, View::computeToView( context._worldPosition ) ) ) );
        const float  scale        = outlineWidth * 2.0f * min( clipPosition.w, context._material._outlineMaxDistance ) * facing;
        offset._clipOffset        = direction * float2( aspect, 1.0f ) * scale;
    }
    return offset;
}

MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    MaterialVaryings varyings;
    varyings._outlineColor = float4( context._material._outlineColor.rgb, context._material._outlineLightingMix );
    varyings._alphaParams  = float4( context._material._baseColor.a, context._material._alphaCutoff, 0.0f, 0.0f );
    varyings._baseColorMap = context._material._baseColorMap;
    return varyings;
}

// 머리카락 카드처럼 알파로 오린 면은 외곽선도 같은 모양으로 오린다. 알파를 쓰지 않는 변형은 텍스처를 읽지 않는다.
    #if defined( MATERIAL_ALPHA_CUTOFF )
float computeOutlineCoverage( PixelContext context )
{
    return MaterialTexture::sampleIndex( context._user._baseColorMap, context._uv ).a;
}
    #else
float computeOutlineCoverage( PixelContext context )
{
    return 1.0f;
}
    #endif

MaterialSurface computeMaterialSurface( PixelContext context )
{
    const float     alpha = context._color.a * context._user._alphaParams.x * computeOutlineCoverage( context );
    MaterialSurface surface;
    surface._albedo    = float4( context._user._outlineColor.rgb, alpha );
    surface._normal    = context._normal;
    surface._roughness = kRoughDielectricRoughness;
    surface._metallic  = kRoughDielectricMetallic;
    surface.setAlphaCutoff( context._user._alphaParams.y );
    return surface;
}

float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    // 빛 섞기 0 이면 색 그대로, 1 이면 직접광 + 환경광을 곱한다(MToon outlineLightingMixFactor). 1 을 넘는 빛은 잘라 외곽선이 밝아지지 않게 한다.
    const float3 lighting = saturate( computeDirectLighting( context._worldPosition, context._lightingChannels ) + computeAmbient() );
    return float4( context._user._outlineColor.rgb * lerp( float3( 1.0f, 1.0f, 1.0f ), lighting, context._user._outlineColor.a ), 1.0f );
}

#else

    #if defined( SW_MATERIAL_CUSTOM_VARYINGS )
MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    MaterialVaryings varyings;
    varyings._axisX = mul( float4( 1.0f, 0.0f, 0.0f, 0.0f ), context._instance._world ).xyz;
    varyings._axisZ = mul( float4( 0.0f, 0.0f, 1.0f, 0.0f ), context._instance._world ).xyz;
    return varyings;
}
    #endif

/** @brief 머티리얼과 물체 방향으로 ToonShading 을 채웁니다. */
ToonShading makeToonShading( PixelContext context, MaterialData material, float2 uv )
{
    ToonShading toon;
    toon._rampMap            = material._rampMap;
    toon._faceShadowMap      = kInvalidIndex;
    toon._faceShadowSoftness = material._faceShadowSoftness;
    toon._uv                 = uv;
    toon._faceForward        = float3( 0.0f, 0.0f, 1.0f );
    toon._faceRight          = float3( 1.0f, 0.0f, 0.0f );
    #if defined( SW_MATERIAL_CUSTOM_VARYINGS )
    const float3 forward = context._user._axisX * material._faceForward.x + context._user._axisZ * material._faceForward.z;
    const float2 flat    = forward.xz / max( length( forward.xz ), 1e-4f );
    toon._faceShadowMap  = material._faceShadowMap;
    toon._faceForward    = float3( flat.x, 0.0f, flat.y );
    toon._faceRight      = float3( flat.y, 0.0f, -flat.x ); // cross( 위, 앞 )
    #endif
    return toon;
}

MaterialSurface computeMaterialSurface( PixelContext context )
{
    // UV 애니메이션(MToon uvAnimation*)은 모든 머티리얼 텍스처에 같은 UV 로 적용한다 — 맷캡만 시선 UV 다.
    const float2    uv = computeAnimatedUV( context._material, context._uv );
    MaterialSurface surface;
    // 알파 컷오프의 알파는 깊이 패스와 같은 값(정점 색 × 기본색 × 기본 텍스처)이다 — 뼈대가 같은 값으로 오린다.
    surface._albedo    = context._color * context._material._baseColor * MaterialTexture::sampleIndex( context._material._baseColorMap, uv );
    surface._normal    = context.computeMappedNormal( context._material._normalMap, context._material._normalScale, uv );
    surface._roughness = kRoughDielectricRoughness;
    surface._metallic  = kRoughDielectricMetallic;
    surface.setAlphaCutoff( context._material._alphaCutoff );
    return surface;
}

/** @brief 발광 — 조명 훅이 색에 더하고, 보기 모드 Emissive 가 이것만 보인다. */
float3 computeMaterialEmissive( PixelContext context )
{
    const MaterialData material = context._material;
    return material._emissiveColor.rgb * material._emissiveStrength * MaterialTexture::sampleIndex( material._emissiveMap, computeAnimatedUV( material, context._uv ) ).rgb;
}

    #if SW_VIEW_MODE_SKIPS_LIGHTING
float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    return surface._albedo;
}
    #else
    // 보기 모드 LightingOnly 는 그늘색도 회색으로 바꾼다(기본색은 ViewMode::overrideLightingAlbedo). 계단 셰이딩은 그대로 둔다.
        #if defined( SW_VIEW_MODE_LIGHTING_ONLY )
float3 computeShadeColor( PixelContext context, MaterialData material, float2 uv )
{
    return SW_VIEW_MODE_LIGHTING_ONLY_ALBEDO;
}
        #else
float3 computeShadeColor( PixelContext context, MaterialData material, float2 uv )
{
    return context._color.rgb * material._shadeColor.rgb * MaterialTexture::sampleIndex( material._shadeMap, uv ).rgb;
}
        #endif

float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    const MaterialData material = context._material;
    const float2       uv       = computeAnimatedUV( material, context._uv );
    float4             litColor = surface._albedo;
    // 셰이딩 시프트는 마스크의 r 이다. 마스크가 없으면 더하지 않는다(흰색을 더하면 배율만큼 밀린다).
    const float shadingShift = material._shadingShift + ( ( material._maskMap == kInvalidIndex ) ? 0.0f : MaterialTexture::sampleIndex( material._maskMap, uv ).r * material._shadingShiftTextureScale );
    // 보기 모드 LightingOnly 는 계단 셰이딩은 그대로 두고 기본색 · 그늘색만 회색으로 바꾼다(Lighting::shadeLights 를 쓰지 않으므로 여기서).
    litColor.rgb            = ViewMode::overrideLightingAlbedo( litColor.rgb );
    const float3 shadeColor = computeShadeColor( context, material, uv );

    float3       directLighting;
    float3       color   = shadeToonLights( makeToonShading( context, material, uv ), litColor.rgb, shadeColor, context._worldPosition, surface._normal,
                                            shadingShift, material._shadingToony, material._shadowReceive, context._lightingChannels, directLighting );
    const float3 ambient = computeAmbient();
    color += litColor.rgb * ambient;

    // 림 = (프레넬 + 맷캡) × lerp( 1, 빛, rimLightingMix ) — MToon 1.0 과 같다. 맷캡은 텍스처가 있을 때만 더한다(없으면 흰색이 되어 화면이 바랜다).
    const float3 viewDirection = View::computeToView( context._worldPosition );
    const float  fresnelBase   = saturate( 1.0f - dot( surface._normal, viewDirection ) + material._rimLift );
    float3       rim           = pow( fresnelBase, max( material._rimFresnelPower, 1e-4f ) ) * material._rimColor.rgb;
    if ( material._matcapMap != kInvalidIndex )
        rim += material._matcapColor.rgb * MaterialTexture::sampleIndex( material._matcapMap, computeMatcapUV( surface._normal, viewDirection ) ).rgb;
    rim *= MaterialTexture::sampleIndex( material._rimMultiplyMap, uv ).rgb; // 림 곱 텍스처(rimMultiplyTexture) — 없으면 흰색이라 그대로
    color += rim * lerp( float3( 1.0f, 1.0f, 1.0f ), directLighting + ambient, material._rimLightingMix );

    // 머리카락 띠 — 시선 공간 노멀의 세로 성분이 같은 높이인 자리를 밝혀 카메라를 돌려도 고리가 따라온다(셀 애니메이션의 천사 고리).
    if ( material._hairBandColor.a > 0.0f )
    {
        const float height = 1.0f - 2.0f * computeMatcapUV( surface._normal, viewDirection ).y;
        const float band   = 1.0f - smoothstep( material._hairBandWidth * 0.5f, material._hairBandWidth + 1e-4f, abs( height - material._hairBandHeight ) );
        color += material._hairBandColor.rgb * ( material._hairBandColor.a * band ) * ( directLighting + ambient );
    }

    context.addEmissive( color );
    return float4( color, litColor.a );
}
    #endif

#endif // SW_PASS_MESH_OUTLINE

#include "material/material_shader_main.hlsli"
