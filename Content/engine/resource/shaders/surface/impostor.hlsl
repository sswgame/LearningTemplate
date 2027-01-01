/**
 * impostor.hlsl — 팔면체 임포스터(octahedral impostor). 식생의 먼 셀이 메시 대신 인스턴스마다 카메라를 보는 쿼드 하나를 그리고, 구운 아틀라스(알베도 · 노멀)에서
 * 시선에 가까운 세 프레임을 무게 중심 좌표로 섞는다(FoliageComponent · C++ MeshImpostor). 메시 셰이더는 쓰지 않는다 — 인스턴스 쿼드 + 기존 간접 그리기라 DX11 · GL · 웹도 같다.
 *
 * 머티리얼 셰이더 뼈대(material_shader.hlsli)의 사용자다. 위치 오프셋 훅이 쿼드 꼭짓점을 카메라를 보는 판 위로 옮긴다(카드 메시의 꼭짓점은 구 상자의 모서리라 부호만 읽는다 —
 * 컬링 상자가 구를 덮게). 보간 칸 훅이 프레임 셋과 프레임마다의 UV(카메라 → 꼭짓점 광선이 프레임 그림 면과 만나는 자리)를 낸다.
 * 방향 사상 · 프레임 축 · 고르기는 에디터 굽기(MeshImpostorBaker)와 같은 파일(impostor_math.hlsli · impostor_packing.h)을 컴파일한다.
 * 머티리얼은 정점에서만 읽는다(GL 은 두 단계가 구조버퍼를 읽으면 링크를 거절한다) — 텍스처 번호 · 컷오프는 보간 칸으로 넘긴다.
 * 그림자도 드리운다. 판이 바라보는 눈은 지금 패스의 뷰-투영에서 구해(`Impostor::computeViewEye`) 그림자 패스에서는 판이 빛을 보고 프레임도 빛 방향으로 고른다
 * (언리얼 Impostor Baker 의 그림자와 같은 방식). 먼 셀도 그림자 거리 안에 들 수 있어 끄면 땅 그림자와 수관의 자기 그늘이 빠지고 메시 LOD 보다 밝아진다.
 * 판은 구운 깊이(노멀 아틀라스 a)로 자기 깊이를 낸다(픽셀 깊이 오프셋 — material_shader.hlsli 의 SW_MATERIAL_PIXEL_DEPTH_OFFSET). 판의 깊이를 그대로 쓰면 그림자 맵에는 빛을 보는 판이,
 * 조명에는 카메라를 보는 판이 들어가 두 판이 엇갈린 선을 따라 수관이 반으로 갈려 그늘진다. 두 패스가 같은 수관 표면을 내야 빛 쪽 면이 밝고 반대쪽이 그늘진다.
 * 그리는 판은 눈 쪽 구 끝에 서고 깊이는 뒤로만 민다 — 보수적 깊이라 앞 나무에 가려진 판의 픽셀은 셰이딩 전에 걸러진다.
 */
#include "lighting/lighting.hlsli"
#include "shared/surface/impostor_math.hlsli"
#include "surface/foliage_common.hlsli"

// impostor.material 의 프로퍼티와 같은 이름 · 타입 · 순서다.
SW_MATERIAL_BEGIN
{
    float4 _tint;
    float4 _fadeParams;     // x = 줄어들기 시작하는 거리, y = 다 사라지는 거리, z = 뿌리 그늘이 다 밝아지는 높이(foliage.hlsl 의 흔들림 높이 — 레이어 값)
    float4 _impostorSphere; // xyz = 메시 공간 경계 구 중심, w = 반지름
    float4 _impostorGrid;   // x = 한 축 프레임 수, y = log2( 프레임 한 변 텍셀 수 ), zw = 0
    float  _alphaCutoff;
    uint   _albedoMap;
    uint   _normalMap;
    // 원소 크기를 16 의 배수로 — DX 의 촘촘한 간격과 GL std430 배열 간격이 같아야 한다(ShaderBindingValidator::validateStructuredElementLayouts). 머티리얼 속성이 아니다
    SW_MATERIAL_PADDING( 0 );
}
SW_MATERIAL_END

#define SW_MATERIAL_READ_IN_VERTEX
#define SW_MATERIAL_DEFAULT_LIGHTING
#define SW_MATERIAL_PIXEL_DEPTH_OFFSET
#define SW_MATERIAL_CUSTOM_VARYINGS
struct MaterialVaryings
{
    float4                 _uv01       : TEXCOORD8;  // 프레임 0 · 1 의 프레임 안 UV
    float4                 _uv2Weights : TEXCOORD9;  // xy 프레임 2 의 UV, zw 프레임 0 · 1 의 무게(프레임 2 는 1 - 둘)
    nointerpolation uint4  _frames     : TEXCOORD10; // x 알베도 텍스처, y 노멀 · 깊이 텍스처, z 프레임 0 · 1 (x | y << 8 | x << 16 | y << 24), w 프레임 2 (x | y << 8) | 프레임 수 << 16 | log2 해상도 << 24
    nointerpolation float4 _tintCutoff : TEXCOORD11; // rgb 머티리얼 색 × 인스턴스 밝기, a 알파 컷오프
    nointerpolation float4 _axisX      : TEXCOORD12; // xyz 메시 공간 축의 월드 방향(정규화) — 아틀라스 노멀(메시 공간)을 월드로 옮긴다. w 구 중심 y / 그늘 높이
    nointerpolation float4 _axisY      : TEXCOORD13; // w 구 반지름 / 그늘 높이(뿌리 그늘 — `computeRootShade`)
    float4                 _pullBack   : TEXCOORD14; // xyz 그리는 판 위 점에서 프레임 UV 를 잰 판 위 점까지(월드 m — `ImpostorCard::_pullBack`), w 판의 월드 반지름 × 축 손잡이 부호(거울 변환 -)
};
#include "material/material_shader.hlsli"

struct Impostor
{
    static float3 decodeHemisphereOctahedral( float2 uv );
    static void   makeFrameBasis( float3 direction, out float3 outRight, out float3 outUp );
    static void   selectFrames( float3 localViewDirection, float framesPerAxis, out uint2 outFrame0, out uint2 outFrame1, out uint2 outFrame2, out float3 outWeight );
    static float2 projectToFrame( float3 eye, float3 worldPoint, float3 center, float3 direction, float3 right, float3 up, float radius );
    static float4 computeViewEye( float4x4 viewProj );
};

/**
 * @brief 지금 패스의 뷰-투영(본 패스는 카메라, 그림자 패스는 빛)이 보는 눈입니다. 원근이면 동차 눈 위치(w ≠ 0), 직교면 눈 쪽 방향(w = 0)입니다.
 * @details 클립 x · y · w 가 모두 0 인 점이 눈이라 세 열의 4 차원 외적으로 구한다. TAA 지터는 x · y 열에 w 열을 더할 뿐이라 답이 같다.
 *          직교(방향광)는 외적의 부호가 정해지지 않아 클립 z 가 줄어드는 쪽(깊이 규약: 가까울수록 작다)으로 맞춘다. 판이 그쪽 구 끝에 서므로 눈 반대쪽을 고르면 표면이 판 앞에 온다.
 */
static float4 Impostor::computeViewEye( float4x4 viewProj )
{
    const float4x4 m          = viewProj;
    const float4   a          = float4( m[0].x, m[1].x, m[2].x, m[3].x );
    const float4   b          = float4( m[0].y, m[1].y, m[2].y, m[3].y );
    const float4   c          = float4( m[0].w, m[1].w, m[2].w, m[3].w );
    float4         eye        = float4( dot( a.yzw, cross( b.yzw, c.yzw ) ), -dot( a.xzw, cross( b.xzw, c.xzw ) ), dot( a.xyw, cross( b.xyw, c.xyw ) ),
                                        -dot( a.xyz, cross( b.xyz, c.xyz ) ) );
    const bool     bDirection = abs( eye.w ) <= 1.0e-6f * length( eye.xyz );
    const float4   eyePoint   = eye / ( bDirection ? 1.0f : eye.w );
    const float3   depthAxis  = float3( m[0].z, m[1].z, m[2].z );
    return bDirection ? float4( normalize( eye.xyz ) * ( dot( eye.xyz, depthAxis ) > 0.0f ? -1.0f : 1.0f ), 0.0f ) : eyePoint;
}

/** @brief 팔면체 사상의 역 — `ImpostorPacking::decodeHemisphereOctahedral` 의 벡터 꼴. */
static float3 Impostor::decodeHemisphereOctahedral( float2 uv )
{
    const ImpostorDirection direction = ImpostorPacking::decodeHemisphereOctahedral( uv.x, uv.y );
    return float3( direction._x, direction._y, direction._z );
}

/** @brief 프레임 그림 축 — `ImpostorMath::makeFrameBasis` 의 벡터 꼴. */
static void Impostor::makeFrameBasis( float3 direction, out float3 outRight, out float3 outUp )
{
    const ImpostorBasis basis = ImpostorMath::makeFrameBasis( direction.x, direction.y, direction.z );
    outRight                  = float3( basis._rightX, 0.0f, basis._rightZ );
    outUp                     = float3( basis._upX, basis._upY, basis._upZ );
}

/** @brief 시선이 든 격자 칸의 세 프레임과 무게 — `ImpostorMath::selectFrames` 의 벡터 꼴. */
static void Impostor::selectFrames( float3 localViewDirection, float framesPerAxis, out uint2 outFrame0, out uint2 outFrame1, out uint2 outFrame2, out float3 outWeight )
{
    const ImpostorBlend blend = ImpostorMath::selectFrames( localViewDirection.x, localViewDirection.y, localViewDirection.z, framesPerAxis );
    outFrame0                 = uint2( blend._x0, blend._y0 );
    outFrame1                 = uint2( blend._x1, blend._y1 );
    outFrame2                 = uint2( blend._x2, blend._y2 );
    outWeight                 = float3( blend._w0, blend._w1, blend._w2 );
}

/**
 * @brief 카메라 @p eye 에서 판 위 점 @p worldPoint 로 가는 광선이 프레임 그림 면(구 중심을 지나고 프레임 방향에 수직)과 만나는 자리의 프레임 안 UV 입니다.
 * @details UV 규약은 굽기와 같다 — u = 오른쪽 성분 / 반지름 × 0.5 + 0.5, v = 0.5 - 위 성분 / 반지름 × 0.5(위 행이 +위). 광선이 면과 거의 나란하면 판 위 점을 그대로 투영한다.
 */
static float2 Impostor::projectToFrame( float3 eye, float3 worldPoint, float3 center, float3 direction, float3 right, float3 up, float radius )
{
    const float3 ray      = worldPoint - eye;
    const float  denom    = dot( ray, direction );
    const float  t        = abs( denom ) > 1.0e-6f ? dot( center - eye, direction ) / denom : 1.0f;
    const float3 offset   = eye + ray * t - center;
    const float  inverseR = 1.0f / max( radius, 1.0e-6f );
    return float2( dot( offset, right ) * inverseR * 0.5f + 0.5f, 0.5f - dot( offset, up ) * inverseR * 0.5f );
}

/** @brief 인스턴스 하나의 판 — 월드 구 중심 · 반지름(거리 페이드로 줄인 것)과 이 꼭짓점의 월드 자리입니다. 두 정점 훅이 같은 값을 쓴다. */
struct ImpostorCard
{
    float3 _center;
    float  _radius;
    float3 _vertex;      // 구 중심을 지나는 판 위의 꼭짓점 — 프레임 UV 를 재는 시선이 지나는 점
    float3 _frontVertex; // 그 꼭짓점을 제 시선을 따라 눈 쪽 구 끝의 판으로 당긴 자리 — 그리는 위치
    float3 _pullBack;    // _vertex - _frontVertex. 판 위에서 일차식이라 보간한 값이 픽셀마다 맞고, 픽셀 단계가 이만큼 되밀어 프레임 그림 면에 선다
    float3 _toEye;       // 구 중심에서 지금 패스의 눈(카메라 · 빛) 쪽 단위 방향
    float3 _eye;         // 이 꼭짓점으로 오는 시선의 출발점(직교 빛은 꼭짓점에서 빛 쪽으로 한 걸음)
    float3 _axisX;       // 메시 공간 축의 월드 방향(정규화)
    float3 _axisY;
    float3 _axisZ;

    static ImpostorCard make( VertexContext context );
};

static ImpostorCard ImpostorCard::make( VertexContext context )
{
    const MaterialData material = context._material;
    const float4x4     world    = context._instance._world;
    const float3       rowX     = world[0].xyz;
    const float3       rowY     = world[1].xyz;
    const float3       rowZ     = world[2].xyz;
    const float        scale    = sqrt( max( dot( rowX, rowX ), max( dot( rowY, rowY ), dot( rowZ, rowZ ) ) ) );
    const float3       origin   = world[3].xyz;
    const float3       center   = Transform::computeWorldPosition( material._impostorSphere.xyz, world ).xyz;

    // 거리 페이드 — foliage.hlsl 과 같이 페이드 구간에서 인스턴스 원점(뿌리) 쪽으로 줄인다.
    const float  viewDistance = length( g_MaterialGlobalEnvironment.xyz - origin );
    const float  fadeRange    = max( material._fadeParams.y - material._fadeParams.x, 1e-3f );
    const float  fade         = saturate( ( material._fadeParams.y - viewDistance ) / fadeRange );
    ImpostorCard card;
    card._center = lerp( origin, center, fade );
    card._radius = material._impostorSphere.w * scale * fade;
    card._axisX  = normalize( rowX );
    card._axisY  = normalize( rowY );
    card._axisZ  = normalize( rowZ );

    // 판은 지금 패스의 눈(본 패스는 카메라, 그림자 패스는 빛)을 본다. 카드 꼭짓점(구 상자 모서리)의 x · y 부호가 판의 모서리다.
    // 거리 페이드는 위에서 카메라 거리로 정해 그림자 판도 보이는 판과 같이 줄어든다.
    const float4 viewEye = Impostor::computeViewEye( context._viewProj );
    card._toEye          = viewEye.w > 0.0f ? normalize( viewEye.xyz - card._center ) : viewEye.xyz;
    float3 right         = float3( 1.0f, 0.0f, 0.0f );
    float3 up            = float3( 0.0f, 1.0f, 0.0f );
    Impostor::makeFrameBasis( card._toEye, right, up );
    const float2 corner = sign( context._localPosition.xy - material._impostorSphere.xy );
    card._vertex        = card._center + ( right * corner.x + up * corner.y ) * card._radius;
    card._eye           = viewEye.w > 0.0f ? viewEye.xyz : card._vertex + card._toEye;
    // 그리는 판은 구 중심이 아니라 눈 쪽 구 끝에 세운다. 표면이 늘 그 뒤라 픽셀 깊이 오프셋이 멀어지는 쪽으로만 밀고(SW_MATERIAL_PIXEL_DEPTH_OFFSET 의 계약),
    // 가려진 판은 이른 깊이 시험이 거른다(언리얼 임포스터도 판을 카메라 쪽으로 당기고 Pixel Depth Offset 으로 민다). 꼭짓점을 제 시선을 따라 당기므로 화면 자리와 프레임 UV 는 그대로다.
    // 원근은 눈까지의 ( 반지름 / 중심 거리 ) 만큼, 직교는 반지름만큼이다. 눈이 구 가까이 오면(임포스터로 그리지 않는 거리) 절반까지만 당긴다.
    const float eyeDistance = viewEye.w > 0.0f ? max( length( viewEye.xyz - card._center ), max( card._radius * 2.0f, 1.0e-6f ) ) : 1.0f;
    card._pullBack          = ( card._vertex - card._eye ) * ( card._radius / eyeDistance );
    card._frontVertex       = card._vertex - card._pullBack;
    return card;
}

float3 computeWorldPositionOffset( VertexContext context )
{
    return ImpostorCard::make( context )._frontVertex - context._worldPosition;
}

MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    const MaterialData material = context._material;
    const ImpostorCard card     = ImpostorCard::make( context );
    const float3       eye      = card._eye;
    const float3       toEye    = card._toEye;
    // 시선을 메시 공간으로 — 회전 + 고른 스케일이라 축 방향과의 내적이 곧 메시 공간 성분이다.
    const float3 localView = normalize( float3( dot( toEye, card._axisX ), dot( toEye, card._axisY ), dot( toEye, card._axisZ ) ) );
    uint2        frame0;
    uint2        frame1;
    uint2        frame2;
    float3       weight;
    Impostor::selectFrames( localView, material._impostorGrid.x, frame0, frame1, frame2, weight );

    const uint2 arrFrame[3] = { frame0, frame1, frame2 };
    float2      arrUV[3];
    SW_UNROLL for ( uint slot = 0u; slot < 3u; ++slot )
    {
        const float  last     = material._impostorGrid.x - 1.0f;
        const float3 localDir = Impostor::decodeHemisphereOctahedral( float2( arrFrame[slot] ) / last );
        float3       localRight;
        float3       localUp;
        Impostor::makeFrameBasis( localDir, localRight, localUp );
        // 프레임 축을 월드로 옮긴다(메시 공간 → 월드는 축 방향의 합).
        const float3 direction = localDir.x * card._axisX + localDir.y * card._axisY + localDir.z * card._axisZ;
        const float3 right     = localRight.x * card._axisX + localRight.y * card._axisY + localRight.z * card._axisZ;
        const float3 up        = localUp.x * card._axisX + localUp.y * card._axisY + localUp.z * card._axisZ;
        arrUV[slot]            = Impostor::projectToFrame( eye, card._vertex, card._center, direction, right, up, card._radius );
    }

    MaterialVaryings varyings;
    varyings._uv01          = float4( arrUV[0], arrUV[1] );
    varyings._uv2Weights    = float4( arrUV[2], weight.x, weight.y );
    varyings._frames        = uint4( material._albedoMap, material._normalMap, frame0.x | ( frame0.y << 8u ) | ( frame1.x << 16u ) | ( frame1.y << 24u ),
                                     frame2.x | ( frame2.y << 8u ) | ( uint( material._impostorGrid.x ) << 16u ) | ( uint( material._impostorGrid.y ) << 24u ) );
    varyings._tintCutoff    = float4( material._tint.rgb * context._instance.computeTint().rgb, material._alphaCutoff );
    const float shadeHeight = max( material._fadeParams.z, 1.0e-3f );
    varyings._axisX         = float4( card._axisX, material._impostorSphere.y / shadeHeight );
    varyings._axisY         = float4( card._axisY, material._impostorSphere.w / shadeHeight );
    // 축 Z 는 픽셀 단계가 cross( X, Y ) 로 되살린다(보간 칸이 다 찼다). 거울 변환이면 반대라 부호를 반지름에 싣는다.
    const float handedness = dot( cross( card._axisX, card._axisY ), card._axisZ ) < 0.0f ? -1.0f : 1.0f;
    varyings._pullBack     = float4( card._pullBack, card._radius * handedness );
    return varyings;
}

/**
 * @brief 뿌리 그늘입니다. foliage.hlsl 과 같은 `computeFoliageRootShade`( 메시 공간 높이 / 그늘 높이 ) 라 메시 LOD 와 밝기가 맞는다.
 * @param surfaceOffsetY 프레임 그림 면에서 표면까지의 오프셋(반지름 단위, 메시 공간)의 y 다 — 구운 깊이에서 온다.
 * @details 높이는 프레임 그림 면 위 점의 메시 공간 y 를 세 프레임 무게로 섞고 표면까지의 오프셋을 더한 값이다. 프레임 위 축의 y 는 프레임 방향의 수평 길이고(`makeFrameBasis`),
 *          위 성분 / 반지름 = 1 - 2v 다(`projectToFrame` 의 UV 규약).
 */
float computeRootShade( MaterialVaryings user, float3 arrFrameDirection[3], float2 arrUV[3], float3 weight, float surfaceOffsetY )
{
    float heightOverRadius = surfaceOffsetY;
    SW_UNROLL for ( uint slot = 0u; slot < 3u; ++slot )
    {
        heightOverRadius += weight[slot] * length( arrFrameDirection[slot].xz ) * ( 1.0f - 2.0f * arrUV[slot].y );
    }
    return computeFoliageRootShade( user._axisX.w + user._axisY.w * heightOverRadius );
}

/** @brief 프레임 하나(@p frame)의 프레임 안 UV @p uv 를 아틀라스 UV 로 — 프레임 밖은 반 텍셀 안쪽으로 눌러 이웃 프레임을 끌어오지 않는다. */
float2 toAtlasUV( uint2 frame, float2 uv, float framesPerAxis, float halfTexel )
{
    return ( float2( frame ) + clamp( uv, halfTexel, 1.0f - halfTexel ) ) / framesPerAxis;
}

MaterialSurface computeMaterialSurface( PixelContext context )
{
    const MaterialVaryings user          = context._user;
    const float            framesPerAxis = float( ( user._frames.w >> 16u ) & 0xFFu );
    // 프레임 테두리 여유는 밉 0 텍셀 하나(밉 1 의 반 텍셀)다 — 먼 밉은 테두리가 비어 있어(덮임 0) 이웃 프레임이 섞여도 컷오프가 오린다.
    const float  halfTexel = 1.0f / float( 1u << ( user._frames.w >> 24u ) );
    const uint2  frame0    = uint2( user._frames.z & 0xFFu, ( user._frames.z >> 8u ) & 0xFFu );
    const uint2  frame1    = uint2( ( user._frames.z >> 16u ) & 0xFFu, user._frames.z >> 24u );
    const uint2  frame2    = uint2( user._frames.w & 0xFFu, ( user._frames.w >> 8u ) & 0xFFu );
    const float3 weight    = float3( user._uv2Weights.z, user._uv2Weights.w, saturate( 1.0f - user._uv2Weights.z - user._uv2Weights.w ) );
    const float2 atlas0    = toAtlasUV( frame0, user._uv01.xy, framesPerAxis, halfTexel );
    const float2 atlas1    = toAtlasUV( frame1, user._uv01.zw, framesPerAxis, halfTexel );
    const float2 atlas2    = toAtlasUV( frame2, user._uv2Weights.xy, framesPerAxis, halfTexel );

    const float4 albedo = MaterialTexture::sampleIndex( user._frames.x, atlas0 ) * weight.x + MaterialTexture::sampleIndex( user._frames.x, atlas1 ) * weight.y +
                          MaterialTexture::sampleIndex( user._frames.x, atlas2 ) * weight.z;
    // 아틀라스 노멀은 메시 공간이고 밉이 정규화하지 않은 평균이다(C++ MeshImpostorBakerInternal::downsample). a 는 구운 깊이다(`ImpostorPacking::encodeDepth`).
    const float4 normalDepth0 = MaterialTexture::sampleIndex( user._frames.y, atlas0 );
    const float4 normalDepth1 = MaterialTexture::sampleIndex( user._frames.y, atlas1 );
    const float4 normalDepth2 = MaterialTexture::sampleIndex( user._frames.y, atlas2 );
    const float3 localNormal0 = normalDepth0.rgb * 2.0f - 1.0f;
    const float3 localNormal1 = normalDepth1.rgb * 2.0f - 1.0f;
    const float3 localNormal2 = normalDepth2.rgb * 2.0f - 1.0f;
    const float3 localNormal  = localNormal0 * weight.x + localNormal1 * weight.y + localNormal2 * weight.z;
    const float3 axisZ        = cross( user._axisX.xyz, user._axisY.xyz ) * ( user._pullBack.w < 0.0f ? -1.0f : 1.0f );
    const float3 worldNormal  = normalize( localNormal.x * user._axisX.xyz + localNormal.y * user._axisY.xyz + localNormal.z * axisZ );
    // 평균 노멀의 길이로 확산을 줄인다. 클램프 없는 램버트에서 잎마다의 N·L 평균은 평균 노멀 · L 이라(Toksvig 2004, LEAN mapping 2010 의 확산 필터링),
    // 정규화한 노멀은 길이의 역수만큼 밝다. 길이는 프레임마다 재서 섞는다(다른 프레임의 노멀을 섞어 짧아진 것은 잎의 갈림이 아니다).
    // shortcut: G버퍼가 정규화한 노멀만 실어 길이를 알베도에 곱한다(앰비언트도 같이 준다). 확산 배율 칸이 G버퍼에 생기면 직접광에만 곱한다.
    const float  normalLength = saturate( length( localNormal0 ) * weight.x + length( localNormal1 ) * weight.y + length( localNormal2 ) * weight.z );
    const float2 arrUV[3]     = { user._uv01.xy, user._uv01.zw, user._uv2Weights.xy };
    // 구운 깊이는 프레임 그림 면에서 그 프레임 방향(카메라 쪽)으로 잰 표면 높이다. 세 프레임의 높이를 제 방향으로 섞은 것이 판 위 점에서 표면까지의 오프셋이다(메시 공간, 반지름 단위).
    // 프레임은 지금 패스의 눈으로 골랐으므로 그림자 패스에서는 오프셋이 빛 쪽을 향한다. 빈 텍셀의 깊이는 높이 0 이라 판 위에 남는다.
    const float     lastFrame            = framesPerAxis - 1.0f;
    const float3    arrFrameDirection[3] = { Impostor::decodeHemisphereOctahedral( float2( frame0 ) / lastFrame ), Impostor::decodeHemisphereOctahedral( float2( frame1 ) / lastFrame ),
                                             Impostor::decodeHemisphereOctahedral( float2( frame2 ) / lastFrame ) };
    const float3    localOffset          = arrFrameDirection[0] * ( weight.x * ImpostorPacking::decodeDepth( normalDepth0.a ) ) + arrFrameDirection[1] * ( weight.y * ImpostorPacking::decodeDepth( normalDepth1.a ) ) +
                                           arrFrameDirection[2] * ( weight.z * ImpostorPacking::decodeDepth( normalDepth2.a ) );
    const float     rootShade            = computeRootShade( user, arrFrameDirection, arrUV, weight, localOffset.y );
    MaterialSurface surface;
    // 빈 텍셀의 rgb 도 굽기가 이웃 표면 색으로 채웠다(미리 곱한 알파가 아니다). 덮임(a)은 프레임 셋의 섞임이고 컷오프가 모양을 오린다.
    surface._albedo    = float4( albedo.rgb * user._tintCutoff.rgb * rootShade * normalLength, albedo.a );
    surface._normal    = worldNormal;
    surface._roughness = kRoughDielectricRoughness;
    surface._metallic  = kRoughDielectricMetallic;
    surface.setAlphaCutoff( user._tintCutoff.a );
    // 그리는 판 위 점에서 정점이 당긴 만큼 되밀고(`ImpostorCard::_pullBack`) 구운 높이를 얹는다. 눈이 구에서 반지름의 두 배 밖이면 당김이 반지름 이상이라 눈에서 멀어지는 쪽이다.
    const float3 surfaceOffset = localOffset.x * user._axisX.xyz + localOffset.y * user._axisY.xyz + localOffset.z * axisZ;
    surface.setPixelDepthOffset( user._pullBack.xyz + surfaceOffset * abs( user._pullBack.w ) );
    return surface;
}

#include "material/material_shader_main.hlsli"
