// shader-syntax-check: not-standalone — 머티리얼 셰이더 뼈대의 진입점 몸통이라 진입점이 material_shader.hlsli 와 표면 훅을 먼저 둔다
/**
 * material_shader_main.hlsli — 머티리얼 셰이더 뼈대의 2단: 정점 · 픽셀 진입점(VSMain · PSMain).
 *
 * 셰이더 파일이 훅을 정의한 **뒤에** include 한다(순서는 material_shader.hlsli 머리말). 훅의 형식 · 선택 규칙은 거기에 있다.
 *
 * 패스마다 다른 점은 이 파일 한 곳에 있다 — 셰이더 파일은 패스를 가르는 `#if` 를 쓰지 않는다.
 *   본 패스(포워드)   `SurfaceOutput` 하나: 표면 훅 → 픽셀 깊이 오프셋 → DBuffer 데칼 → 날씨 → 스페큘러 AA → 조명 훅 → 보기 모드 → SurfaceOutput::store
 *   G버퍼(SW_PASS_GBUFFER)  조명 훅을 컴파일 아웃하고 표면만 적는다(셰이딩은 디퍼드 조명 패스가 한다)
 *   깊이(SW_PASS_SHADOW · SW_PASS_DEPTH_PREPASS · SW_PASS_MESH_OUTLINE_DEPTH)  위치만 만든다. 픽셀은 알파 컷오프 머티리얼만 오린다
 *   머티리얼 없는 사용자(SW_MATERIAL_NONE)  위치 오프셋 훅이 없다
 * 클립 위치는 정점 단계의 한 곳에서만 만든다(`Transform::computeWorldPosition` → 훅의 오프셋 → `Transform::computeClipPosition`). 그림자는 빛 행렬, 나머지는 카메라 행렬이다
 * (`View::getViewProjection`).
 *
 * **진입점 본문에는 `#if` 가 없다.** 패스 · 기능 스위치마다 달라지는 단계는 멤버 함수 하나씩이고, 파일 수준의 `#if` 가 그 정의 하나를 고른다
 * (스위치가 꺼지면 아무것도 하지 않는 정의). 새 스위치는 단계 함수를 더하고 진입점에서 부른다 — 진입점 본문에 `#if` 를 들이지 않는다.
 *
 * 출구가 하나다 — 진입점과 도우미 모두 마지막에 한 번만 반환한다.
 */

#ifndef SW_ENGINE_MATERIALSHADERMAIN_HLSLI
#define SW_ENGINE_MATERIALSHADERMAIN_HLSLI

// ------------------------------------------------------------------------------
// 1) 정점 단계
// ------------------------------------------------------------------------------
#if defined( SW_MATERIAL_READ_IN_VERTEX )
void VertexContext::readMaterial()
{
    _material = SW_MATERIAL( _instance._materialIndex );
}
#else
void VertexContext::readMaterial()
{
    // 머티리얼은 픽셀 단계에서 읽는다(2 절 PixelContext::readMaterial).
}
#endif

#if defined( MATERIAL_VERTEX_DEFORM )
/**
 * @brief 정점 셰이더가 정점을 옮기는 머티리얼(바람 · 파도) — 훅에서 오프셋만 받고 위치는 여기서 만든다.
 * @details precise 다: 깊이 프리패스(깊이 전용 퍼뮤테이션)와 기본 패스가 이 오프셋을 비트까지 같게 내야 LessEqual 을 통과한다(Transform::computeWorldPosition 과 같은 까닭).
 */
float4 VertexContext::applyWorldPositionOffset( float4 worldPosition )
{
    precise float3 offset   = computeWorldPositionOffset( this );
    precise float4 deformed = float4( worldPosition.xyz + offset, worldPosition.w );
    return deformed;
}
#else
float4 VertexContext::applyWorldPositionOffset( float4 worldPosition )
{
    return worldPosition;
}
#endif

/**
 * @brief 화면 속도의 지난 월드 위치 — 지난 월드 행렬(binding.hlsli 8-2) · 스킨 결과의 지난 벌(MorphPool::loadPreviousPosition) · 지난 환경 시간으로 같은 위치 오프셋 훅을 한 번 더 푼다.
 * @details 언리얼 WPO 머티리얼의 속도 출력과 같은 자리다(지난 변환 · PrevFrameGameTime 으로 WPO 를 다시 계산한다). 이번 오프셋을 그대로 더하면 바람처럼 시간으로 움직이는
 *          정점의 속도가 0 이 되어 TAA 가 흔들리는 잎을 서 있는 것으로 보고 기록을 섞는다(잔상). 기준 시점(g_MaterialGlobalEnvironment.xyz — 거리 페이드)은 이번 값을 쓴다.
 *          속도를 쓰는 패스(G버퍼 · 포워드 속도)는 외곽선 훅이 없으므로 지난 위치에 외곽선 오프셋을 더하지 않는다.
 *          문맥을 값 인자로 받아 그 사본을 지난 값으로 바꾼다(DXC 는 멤버 함수 안에서 `this` 를 지역 변수에 복사하지 못한다).
 */
static float4 VertexContext::computePreviousWorldPosition( VertexContext previous, uint instanceSlot )
{
    previous._instance._world = InstanceData::loadPreviousWorld( instanceSlot, previous._instance._world );
    previous._localPosition   = MorphPool::loadPreviousPosition( previous._instance._meshBatchIndex, previous._instance._skinSlot, previous._vertexID, previous._localPosition );
    previous._environmentTime = g_PreviousEnvironmentTime;
    const float4 restPosition = Transform::computeWorldPosition( previous._localPosition, previous._instance._world );
    previous._worldPosition   = restPosition.xyz;
    return previous.applyWorldPositionOffset( restPosition );
}

#if defined( SW_PASS_MESH_OUTLINE )
/** @brief 외곽선 패스 — 외곽선 훅의 월드 오프셋을 위치 오프셋 뒤에 더하고, 클립 위치를 만든 뒤 화면 두께를 더한다. */
float4 VertexContext::computeClipPosition( inout float4 inoutWorldPosition )
{
    inoutWorldPosition          = applyWorldPositionOffset( inoutWorldPosition );
    const OutlineOffset outline = computeMaterialOutline( this );
    inoutWorldPosition.xyz += outline._worldOffset;
    float4 clipPosition = Transform::computeClipPosition( inoutWorldPosition, _viewProj );
    clipPosition.xy += outline._clipOffset;
    return clipPosition;
}
#else
float4 VertexContext::computeClipPosition( inout float4 inoutWorldPosition )
{
    inoutWorldPosition = applyWorldPositionOffset( inoutWorldPosition );
    return Transform::computeClipPosition( inoutWorldPosition, _viewProj );
}
#endif

#if defined( SW_MATERIAL_DEPTH_ONLY )
void MaterialInterpolants::storeVaryings( VertexContext context, float4 vertexWorldPosition, float4 vertexClipPosition )
{
    // 깊이만 쓴다 — 위치 말고 넘길 칸이 없다(그림자 맵은 패스마다 모든 메시를 그리므로 쓰이지 않는 칸을 내보내지 않는다).
}
#else
    #if defined( SW_MATERIAL_USES_TANGENT )
/** @brief 탄젠트는 표면을 따라가는 방향이라 노멀(여인수 행렬)과 달리 월드 행렬 그대로 곱한다. 스킨 · 모프 메시는 컴퓨트가 돌린 탄젠트다. */
void MaterialInterpolants::storeTangent( VertexContext context )
{
    const float4 localTangent = MorphPool::loadTangent( context._instance._meshBatchIndex, context._instance._skinSlot, context._vertexID, context._input._tangent );
    _tangent                  = float4( mul( float4( localTangent.xyz, 0.0f ), context._instance._world ).xyz, localTangent.w );
}
    #else
void MaterialInterpolants::storeTangent( VertexContext context )
{
}
    #endif

    #if !defined( SW_MATERIAL_READ_IN_VERTEX ) && !defined( SW_MATERIAL_NONE )
void MaterialInterpolants::storeMaterialIndex( VertexContext context )
{
    _instanceWords = uint2( context._instance._materialIndex, context._instance.getLightingChannels() );
}
    #else
void MaterialInterpolants::storeMaterialIndex( VertexContext context )
{
    // 머티리얼을 정점에서 읽거나(사용자 보간 칸으로 넘긴다) 머티리얼이 없다. 조명 채널 비트는 넘긴다.
    _instanceWords = uint2( 0u, context._instance.getLightingChannels() );
}
    #endif

    #if defined( SW_MATERIAL_CUSTOM_VARYINGS )
void MaterialInterpolants::storeUserVaryings( VertexContext context, float4 vertexClipPosition )
{
    context._clipPosition = vertexClipPosition;
    _user                 = computeMaterialVaryings( context );
}
    #else
void MaterialInterpolants::storeUserVaryings( VertexContext context, float4 vertexClipPosition )
{
}
    #endif

    #if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET ) && defined( SW_PASS_SHADOW )
/** @brief 이 인스턴스를 그리는 뷰-투영의 z · w 열을 넘긴다(행 벡터 규약이라 클립 z = 월드 벡터 · z 열). */
void MaterialInterpolants::storePixelDepthColumns( VertexContext context )
{
    _depthClipZ = float4( context._viewProj[0].z, context._viewProj[1].z, context._viewProj[2].z, context._viewProj[3].z );
    _depthClipW = float4( context._viewProj[0].w, context._viewProj[1].w, context._viewProj[2].w, context._viewProj[3].w );
}
    #else
void MaterialInterpolants::storePixelDepthColumns( VertexContext context )
{
}
    #endif

void MaterialInterpolants::storeVaryings( VertexContext context, float4 vertexWorldPosition, float4 vertexClipPosition )
{
    _worldPosition = vertexWorldPosition.xyz;
    _color         = context._input._color;
    // UV 는 정점 속성이다. 위치로 지어내면(`position.xy * 0.5 + 0.5`) 원점 중심 단위 도형이 아닐 때 텍스처가 엉뚱하게 붙는다.
    _uv     = context._input._uv;
    _normal = context._worldNormal;
    storeTangent( context );
    storeMaterialIndex( context );
    storeUserVaryings( context, vertexClipPosition );
    storePixelDepthColumns( context );
}
#endif // SW_MATERIAL_DEPTH_ONLY

/** @brief 입력 · 인스턴스 · 변형 정점으로 문맥을 채우고 월드 위치(오프셋 전)를 낸다 — 보간 칸 VSMain 과 변위 제어점 VSMain(material_displacement.hlsli)이 같은 함수로 만든다. */
void VertexContext::load( MaterialVertexInput input, uint instanceSlot, uint vertexID, out float4 outWorldPosition )
{
    _input    = toVertexInput( input );
    _vertexID = vertexID;
    // 인스턴스는 슬롯 스트림이 준 자리에서, 배치는 인스턴스에서 — 모프 풀 시작 · 정점 풀 시작이 배치 표에 있다.
    _instance = InstanceData::load( instanceSlot );
    // GPU 가 변형한 정점(VAT · 모프 · 스킨)이 있으면 그걸 쓴다(아니면 입력 스트림 그대로). 위치와 노멀이 같이 온다.
    _instance.loadAnimatedVertex( vertexID, _input._position, _input._normal, _localPosition, _localNormal );
    // 위치는 깊이 프리패스 · 그림자와 **같은 함수**로 만든다 — 프리패스가 쓴 깊이와 비트까지 같아야 본 패스의 LessEqual 을 통과한다(binding.hlsli 7 절).
    outWorldPosition = Transform::computeWorldPosition( _localPosition, _instance._world );
    _worldPosition   = outWorldPosition.xyz;
    // 월드 노멀은 월드 행렬이 아니라 그 3x3 의 여인수 행렬로 옮긴다(binding.hlsli Transform::computeWorldNormal) — 비균등 스케일에서도 조명이 맞는다.
    _worldNormal     = Transform::computeWorldNormal( _localNormal, _instance._world );
    _clipPosition    = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    _viewProj        = View::getInstanceViewProjection( instanceSlot );
    _environmentTime = g_MaterialGlobalEnvironment.w;
    readMaterial();
}

#if SW_WRITES_VELOCITY
/** @brief 화면 속도의 이번 · 지난 클립 위치를 넘긴다. 지난 위치(VertexContext::computePreviousWorldPosition)는 지난 뷰-투영으로 옮긴다. */
void MaterialInterpolants::storeVelocity( VertexContext context, uint instanceSlot, float4 vertexClipPosition )
{
    _velocityClip         = vertexClipPosition;
    _velocityPreviousClip = Transform::computeClipPosition( VertexContext::computePreviousWorldPosition( context, instanceSlot ), g_PreviousViewProj );
}
#else
void MaterialInterpolants::storeVelocity( VertexContext context, uint instanceSlot, float4 vertexClipPosition )
{
    // 화면 속도를 쓰지 않는 패스다.
}
#endif

#if defined( MATERIAL_DISPLACEMENT )
    #include "material/material_displacement.hlsli" // 정점 출력이 제어점이고 헐 · 도메인이 보간 칸을 만든다
#else
MaterialInterpolants VSMain( MaterialVertexInput input, SW_INSTANCE_SLOT_INPUT( instanceSlot ), uint vertexID : SV_VertexID )
{
    MaterialInterpolants output;
    VertexContext        context;
    float4               worldPosition;
    context.load( input, instanceSlot, vertexID, worldPosition );
    const float4 clipPosition = context.computeClipPosition( worldPosition );
    output._position          = clipPosition;
    output.storeVaryings( context, worldPosition, clipPosition );
    output.storeVelocity( context, instanceSlot, clipPosition );
    SW_APPEARANCE_WRITE( output, Appearance::makeVarying( context._instance._appearance, context._instance._cameraFade ) )
    SW_LOD_DEBUG_WRITE( output, instanceSlot )
    return output;
}
#endif // MATERIAL_DISPLACEMENT

// ------------------------------------------------------------------------------
// 2) 픽셀 단계
// ------------------------------------------------------------------------------
#if !defined( SW_MATERIAL_DEPTH_ONLY )
    #if defined( MATERIAL_TWO_SIDED )
/** @brief 양면 머티리얼의 뒷면은 노멀이 반대다 — 뒤집지 않으면 안쪽이 바깥 빛으로 칠해진다. */
static float3 PixelContext::faceNormal( float3 normal, bool bFrontFace )
{
    return bFrontFace ? normal : -normal;
}
    #else
static float3 PixelContext::faceNormal( float3 normal, bool bFrontFace )
{
    return normal;
}
    #endif

    #if defined( SW_MATERIAL_USES_TANGENT )
void PixelContext::copyTangent( MaterialInterpolants input )
{
    _tangent = input._tangent;
}
    #else
void PixelContext::copyTangent( MaterialInterpolants input )
{
}
    #endif

    #if !defined( SW_MATERIAL_READ_IN_VERTEX ) && !defined( SW_MATERIAL_NONE )
/** @brief 머티리얼은 인스턴스의 materialIndex 로 버퍼에서 읽는다 — 드로우별 바인딩 없음. 픽셀 단계에서만 읽는다(binding.hlsli 9 절). */
void PixelContext::readMaterial( MaterialInterpolants input )
{
    _material = SW_MATERIAL( input._instanceWords.x );
}
    #else
void PixelContext::readMaterial( MaterialInterpolants input )
{
    // 머티리얼을 정점에서 읽었거나(1 절 VertexContext::readMaterial) 머티리얼이 없다.
}
    #endif

    #if SW_WRITES_VELOCITY
/**
 * @brief 보간한 이번 · 지난 클립 위치로 화면 속도(이번 UV - 지난 UV)를 정한다 — 나누기는 픽셀마다 한다(정점에서 나누면 큰 삼각형에서 틀린다).
 * @details 지난 위치가 카메라 뒤(w ≤ 0)면 속도를 0 으로 둔다 — 재투영할 자리가 없다(읽는 쪽은 이번 자리의 기록을 쓴다). UV 의 y 는 NDC 와 반대다(motion_blur.hlsl 과 같은 식).
 *          이번 위치는 TAA 지터를 실은 래스터 행렬의 것이라 지터(g_TemporalJitter.xy)를 뺀다 — 지난 위치(g_PreviousViewProj)는 지터가 없다. 빼지 않으면 서 있는 화면도 속도가 흔들린다.
 */
float2 MaterialInterpolants::computeSurfaceVelocity()
{
    const float2 currentNdc  = _velocityClip.xy / _velocityClip.w - g_TemporalJitter.xy;
    const float2 previousNdc = _velocityPreviousClip.xy / max( _velocityPreviousClip.w, 1e-5f );
    return ( _velocityPreviousClip.w > 0.0f ) ? ( currentNdc - previousNdc ) * float2( 0.5f, -0.5f ) : float2( 0.0f, 0.0f );
}
    #else
float2 MaterialInterpolants::computeSurfaceVelocity()
{
    return float2( 0.0f, 0.0f ); // 화면 속도를 쓰지 않는 패스다.
}
    #endif

/** @brief 보간된 값(과 픽셀에서 읽는 셰이더의 머티리얼)으로 픽셀 문맥을 만든다. */
static PixelContext PixelContext::make( MaterialInterpolants input, bool bFrontFace )
{
    PixelContext context;
    context._lodEntry        = SW_LOD_DEBUG_READ( input );
    context._surfaceVelocity = input.computeSurfaceVelocity();
    context._position        = input._position;
    context._color           = input._color;
    context._uv              = input._uv;
    context._normal          = PixelContext::faceNormal( normalize( input._normal ), bFrontFace );
    context._worldPosition   = input._worldPosition;
    context.copyTangent( input );
    context._user             = input._user;
    context._lightingChannels = input._instanceWords.y;
    context.readMaterial( input );
    return context;
}

void PixelContext::fillPixelValues( inout SurfaceShading inoutShading )
{
    inoutShading._velocity = _surfaceVelocity;
    inoutShading._lodEntry = _lodEntry;
    fillViewDepth( inoutShading );
}

    #if defined( SW_PASS_WEIGHTED_TRANSPARENT )
/** @brief 가중 누적의 무게가 읽는 뷰 깊이 — SV_Position.w 는 백엔드마다 w 이거나 1/w 라 월드 위치로 구한다. */
void PixelContext::fillViewDepth( inout SurfaceShading inoutShading )
{
    inoutShading._viewDepth = Transform::computeClipPosition( float4( _worldPosition, 1.0f ), g_ViewProj ).w;
}
    #else
void PixelContext::fillViewDepth( inout SurfaceShading inoutShading )
{
}
    #endif

    // 자체 발광 — 포워드 조명은 빛에 더하고, G버퍼는 셰이딩 값에 싣는다(장면 색에 미리 적힌다). G버퍼에 발광 칸이 있어 발광 머티리얼도 디퍼드로 그린다.
    #if defined( SW_MATERIAL_EMISSIVE )
void PixelContext::addEmissive( inout float3 inoutLit )
{
    inoutLit += computeMaterialEmissive( this );
}
    #else
void PixelContext::addEmissive( inout float3 inoutLit )
{
}
    #endif

    // G버퍼에 적을 셰이딩 모델 번호 — 조명 없는 머티리얼은 Unlit, 나머지는 기본 PBR(디퍼드 조명이 그 번호로 푼다).
    #if defined( SW_MATERIAL_UNLIT )
static uint PixelContext::getShadingModel()
{
    return SW_SHADING_MODEL_ID_UNLIT;
}
    #else
static uint PixelContext::getShadingModel()
{
    return SW_SHADING_MODEL_ID_DEFAULT_LIT;
}
    #endif

    // G버퍼에 적을 셰이딩 값 — 셰이더가 SW_MATERIAL_CUSTOM_SHADING 으로 훅을 정의하면 그 번호 · 사용자 칸 · 반사율 · 발광, 아니면 위 번호의 기본값이다.
    #if defined( SW_MATERIAL_CUSTOM_SHADING )
SurfaceShading PixelContext::makeShading( MaterialSurface surface )
{
    return computeMaterialShading( this, surface );
}
    #else
SurfaceShading PixelContext::makeShading( MaterialSurface surface )
{
    return SurfaceShading::make( PixelContext::getShadingModel(), _lightingChannels );
}
    #endif

    // 조명 훅의 선택을 풀어 색을 낸다 — 훅 정의 · 기본 PBR · 조명 없음 중 셰이더가 고른 하나다.
    #if defined( SW_MATERIAL_CUSTOM_LIGHTING )
float4 PixelContext::computeSelectedLighting( MaterialSurface surface )
{
    return computeMaterialLighting( this, surface );
}
    #elif defined( SW_MATERIAL_UNLIT )
float4 PixelContext::computeSelectedLighting( MaterialSurface surface )
{
    return surface._albedo;
}
    #elif SW_VIEW_MODE_SKIPS_LIGHTING
/** @brief 보기 모드 Unlit 등 — 조명 · 그림자를 컴파일 아웃하고 알베도 그대로. */
float4 PixelContext::computeSelectedLighting( MaterialSurface surface )
{
    return surface._albedo;
}
    #else
/** @brief 기본 PBR — 조명 식은 디퍼드와 **같은 함수**다(lighting.hlsli). 두 벌로 두면 두 경로의 그림이 갈라진다. */
float4 PixelContext::computeSelectedLighting( MaterialSurface surface )
{
    float occlusion = surface.getOcclusion();
        #if !defined( MATERIAL_BLEND_TRANSLUCENT ) && defined( SW_SURFACE_READS_AMBIENT_OCCLUSION )
    // 포워드 불투명은 깊이 프리패스 뒤 SSAO 패스가 쓴 화면 가림을 머티리얼 가림에 곱한다(디퍼드 조명과 같은 자리라 앰비언트 · 프로브 빛에만 든다). 패스가 걸지 않았으면 1 이다.
    // 반투명은 뒤 불투명의 깊이로 잰 가림이라 받지 않는다.
    const float4 clip = mul( float4( _worldPosition, 1.0f ), g_ViewProj );
    occlusion *= PassTexture::sampleAmbientOcclusionTexel( clip.xy / max( clip.w, 1e-4f ) * float2( 0.5f, -0.5f ) + 0.5f ).r;
        #endif
    float3 lit = Lighting::shadeLights( surface._albedo.rgb, _worldPosition, surface._normal, surface._roughness, surface._metallic, occlusion, _lightingChannels );
    addEmissive( lit );
    return float4( lit, surface._albedo.a );
}
    #endif
#endif // !SW_MATERIAL_DEPTH_ONLY

#if defined( MATERIAL_ALPHA_CUTOFF )
/** @brief 알파 컷오프 머티리얼 — 깊이 패스와 본 패스가 같은 표면 훅의 같은 알파 · 컷오프로 오려 같은 자리를 버린다. */
void MaterialSurface::applyAlphaCutoff()
{
    clip( _albedo.a - _alphaCutoff );
}
#else
void MaterialSurface::applyAlphaCutoff()
{
}
#endif

#if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET )
    #if defined( SW_PASS_SHADOW )
/** @brief 월드 벡터(w = 1 위치, w = 0 방향)의 클립 z · w — 그림자 패스는 정점 단계가 넘긴 인스턴스 뷰-투영의 두 열로 구한다(MaterialInterpolants::storePixelDepthColumns). */
float2 MaterialInterpolants::computeClipDepth( float4 worldVector )
{
    return float2( dot( worldVector, _depthClipZ ), dot( worldVector, _depthClipW ) );
}
    #else
/** @brief 월드 벡터(w = 1 위치, w = 0 방향)의 클립 z · w — 카메라 패스는 뷰-투영을 상수로 읽는다(TAA 지터는 x · y 열만 바꾼다). */
float2 MaterialInterpolants::computeClipDepth( float4 worldVector )
{
    return mul( worldVector, View::getViewProjection() ).zw;
}
    #endif

    // 깊이 프리패스가 쓴 깊이를 본 패스 · G버퍼가 LessEqual 로 다시 견준다(RenderState 의 기본 비교 — 가까울수록 작다). 두 변형의 픽셀 깊이는 몇 ulp 안에서만 같으므로
    // 다시 견주는 쪽을 16 ulp 가깝게 낸다. 깊이를 쓰는 패스에서는 그만큼 가까운 깊이가 남을 뿐이다.
    #if defined( SW_MATERIAL_DEPTH_PASS )
static const float kPixelDepthRetestScale = 1.0f;
    #else
static const float kPixelDepthRetestScale = 1.0f - 16.0f * 1.1920929e-7f;
    #endif

/**
 * @brief 표면 훅이 실은 오프셋만큼 월드 위치를 옮기고(뒤 단계의 날씨 · 조명 · G버퍼가 그 자리에서 한다) 그 자리의 깊이를 낸다.
 * @details 깊이는 래스터가 낸 깊이(SV_Position.z)에 오프셋이 바꾸는 클립 z · w 만 얹어 구한다: ( 깊이 × w + Δz ) / ( w + Δw ). 옮긴 위치를 통째로 다시 투영하면 월드 좌표 크기의
 *          항이 서로 지워져 변형마다 수십 ulp 가 달라진다. 래스터 깊이는 깊이 프리패스와 본 패스가 비트까지 같고(Transform::computeClipPosition 의 precise), 이 식은 w 의 오차에
 *          둔해( ∂/∂w ≈ 오프셋 / w² ) 차이가 몇 ulp 에 머문다. 직교 투영(방향광 그림자)은 w 가 1 이라 깊이에 Δz 를 더한 값이다.
 *          진입점이 보수적 깊이로 내는 형식이 있으므로(SW_MATERIAL_PIXEL_DEPTH_SEMANTIC) 래스터 깊이보다 가까운 값은 래스터 깊이로 자른다 — 약속을 어긴 값의 깊이 시험은
 *          GL · Vulkan 에서 정해져 있지 않다. 그냥 깊이로 내는 형식도 같은 값을 내 형식마다 그림이 같다.
 */
float PixelContext::applyPixelDepthOffset( MaterialSurface surface, MaterialInterpolants input )
{
    const float  clipW      = input.computeClipDepth( float4( _worldPosition, 1.0f ) ).y;
    const float2 clipOffset = input.computeClipDepth( float4( surface._pixelDepthOffset, 0.0f ) );
    _worldPosition += surface._pixelDepthOffset;
    const float depth = saturate( ( _position.z * clipW + clipOffset.x ) / max( clipW + clipOffset.y, 1e-6f ) ) * kPixelDepthRetestScale;
    return max( depth, _position.z );
}
#else
float PixelContext::applyPixelDepthOffset( MaterialSurface surface, MaterialInterpolants input )
{
    return _position.z;
}
#endif

#if defined( SW_MATERIAL_DEPTH_PASS )

    #if defined( MATERIAL_ALPHA_CUTOFF )
/**
 * @brief 깊이 패스의 픽셀 — 등장 디더와 알파 컷오프를 오린다(본 패스와 같은 표면 훅이라 같은 자리를 버린다).
 * @details 오리기는 표면 훅(텍스처 읽기) **뒤**다. Vulkan 1.2 타깃에서 `clip` 은 OpKill 이라 버린 픽셀이 쿼드 이웃의 미분에 끼지 않는다 —
 *          미분을 쓰는 읽기가 모두 끝난 뒤 버려야 이웃의 밉 선택이 맞다(1.3 의 demote 없이 같은 그림, 언리얼 · 유니티도 clip 을 표면 계산 뒤에 둔다).
 */
void MaterialInterpolants::shadeDepthPixel( bool bFrontFace, out float outPixelDepth )
{
    PixelContext          context = PixelContext::make( this, bFrontFace );
    const MaterialSurface surface = computeMaterialSurface( context );
    outPixelDepth                 = context.applyPixelDepthOffset( surface, this );
    SW_APPEARANCE_CLIP( this )
    surface.applyAlphaCutoff();
}
    #else
/** @brief 깊이 패스의 픽셀 — 등장 디더만 오린다(알파 컷오프가 아니면 표면을 읽지 않는다). */
void MaterialInterpolants::shadeDepthPixel( bool bFrontFace, out float outPixelDepth )
{
    outPixelDepth = _position.z;
    SW_APPEARANCE_CLIP( this )
}
    #endif

    // 픽셀 깊이 오프셋 셰이더의 진입점만 깊이를 낸다 — 다른 셰이더에 붙이면 이른 깊이 시험을 잃는다. 시맨틱은 형식이 고른다(material_shader.hlsli 1 절).
    #if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET )
void PSMain( MaterialInterpolants input, out float outPixelDepth : SW_MATERIAL_PIXEL_DEPTH_SEMANTIC )
{
    input.shadeDepthPixel( true, outPixelDepth );
}
    #else
void PSMain( MaterialInterpolants input )
{
    float rasterDepth;
    input.shadeDepthPixel( true, rasterDepth );
}
    #endif

#else

    /**
     * 표면을 패스가 원하는 출력으로 낸다. 반환 타입이 패스에 따라 갈린다(binding.hlsli 12 절 `SurfaceOutput`) — 포워드는 색 하나, G버퍼는 알베도 · 노멀 · 머티리얼 셋이다.
     * G버퍼 패스는 조명을 계산하지 않는다 — 조명 코드가 통째로 컴파일 아웃되므로 런타임 분기가 아니다.
     * 알파를 쓰는지는 퍼뮤테이션이 정한다: 반투명 머티리얼만 MATERIAL_BLEND_TRANSLUCENT 를 가져 불투명 변형에서 머티리얼 알파가 새지 않는다.
     */
    #if defined( SW_PASS_GBUFFER ) || SW_VIEW_MODE_SKIPS_LIGHTING
/** @brief 출력에 실을 셰이딩 값 — G버퍼가 적고, 색을 덮는 보기 모드(Emissive · MaterialAmbientOcclusion · ShaderComplexity)가 포워드에서도 같은 값을 보인다. */
SurfaceShading PixelContext::computeOutputShading( MaterialSurface surface )
{
    SurfaceShading shading = makeShading( surface );
    shading._occlusion *= surface.getOcclusion(); // 디퍼드 조명이 화면 공간 가림과 곱해 앰비언트 · 프로브에만 쓴다
    addEmissive( shading._emissive );
    fillPixelValues( shading );
    return shading;
}
    #else
/** @brief 포워드 — 조명이 발광 · 가림을 이미 색에 넣었으므로 픽셀 값(화면 속도 · 뷰 깊이)만 싣는다. */
SurfaceShading PixelContext::computeOutputShading( MaterialSurface surface )
{
    SurfaceShading shading = SurfaceShading::make( PixelContext::getShadingModel(), _lightingChannels );
    fillPixelValues( shading );
    return shading;
}
    #endif

    #if defined( SW_PASS_GBUFFER )
/** @brief G버퍼 — 조명 없이 표면과 셰이딩 값(번호 · 발광)을 적는다. 발광은 장면 색에 미리 적혀 디퍼드 조명이 더한다(발광 머티리얼도 디퍼드다). */
SurfaceOutput PixelContext::storeSurface( MaterialSurface surface )
{
    const SurfaceShading shading = computeOutputShading( surface );
    return SurfaceOutput::store( float4( 0.0f, 0.0f, 0.0f, 0.0f ), surface._albedo, surface._normal, _worldPosition, surface._roughness, surface._metallic, shading );
}
    #elif defined( SW_PASS_DISTORTION )
/** @brief 왜곡 누적 패스 — 조명 없이 왜곡 훅의 화면 UV 오프셋만 낸다. 보기 모드는 받지 않는다(패스가 값 보기에서 돌지 않는다). */
SurfaceOutput PixelContext::storeSurface( MaterialSurface surface )
{
    SurfaceShading shading = SurfaceShading::make( PixelContext::getShadingModel(), _lightingChannels );
    shading._distortion    = computeMaterialDistortion( this, surface );
    return SurfaceOutput::pack( float4( 0.0f, 0.0f, 0.0f, 0.0f ), surface._albedo, surface._normal, surface._roughness, surface._metallic, shading );
}
    #elif defined( MATERIAL_BLEND_TRANSLUCENT )
/**
 * @brief 반투명 — 깊이를 쓰지 않아 안개 패스가 못 입히는 안개를 자기 거리로 입는다(sky/scene_fog.hlsli).
 * @details 굴절(MATERIAL_REFRACTION)은 조명 훅이 이미 안개를 입은 장면 색 사본을 섞으므로, 여기서 덮으면 두 번이다 — 훅이 표면 몫에만 입힌다.
 */
SurfaceOutput PixelContext::storeSurface( MaterialSurface surface )
{
    const SurfaceShading shading = computeOutputShading( surface );
    float4               lit     = computeSelectedLighting( surface );
        #if !defined( MATERIAL_REFRACTION )
    lit = SceneFog::applyToSurface( lit, SceneFog::computeSurface( _worldPosition ) );
        #endif
    return SurfaceOutput::store( lit, surface._albedo, surface._normal, _worldPosition, surface._roughness, surface._metallic, shading );
}
    #else
SurfaceOutput PixelContext::storeSurface( MaterialSurface surface )
{
    float4 lit                   = computeSelectedLighting( surface );
    lit.a                        = 1.0f;
    const SurfaceShading shading = computeOutputShading( surface );
    return SurfaceOutput::store( lit, surface._albedo, surface._normal, _worldPosition, surface._roughness, surface._metallic, shading );
}
    #endif

    // DBuffer 데칼을 받는 패스 — G버퍼와 포워드 불투명이다(언리얼 DBuffer 처럼 반투명 · 왜곡 · 외곽선은 받지 않는다). 그 패스가 DBuffer 를 걸지 않았으면 읽기가 "덮지 않음" 이다.
    // 포워드는 단계 텍스처 예산에 들 때만 읽는다(common.hlsli SW_SURFACE_READS_DBUFFER). G버퍼는 그림자 · 쿠키를 읽지 않아 늘 든다.
    #if defined( SW_PASS_GBUFFER ) || ( !defined( MATERIAL_BLEND_TRANSLUCENT ) && !defined( SW_PASS_DISTORTION ) && !defined( SW_PASS_MESH_OUTLINE ) && defined( SW_SURFACE_READS_DBUFFER ) )
/** @brief DBuffer 를 셰이딩 전에 표면에 섞는다 — 값 × 남은 비율 + 덮인 값(언리얼 ApplyDBufferData). 노멀은 rgb × 2 - (1 - a) 가 덮인 노멀의 합이다. */
void MaterialSurface::applyDBuffer( float2 pixelPosition )
{
    const float4 color    = PassTexture::loadDBufferA( pixelPosition );
    const float4 normal   = PassTexture::loadDBufferB( pixelPosition );
    const float4 material = PassTexture::loadDBufferC( pixelPosition );
    _albedo.rgb           = _albedo.rgb * color.a + color.rgb;
    _normal               = normalize( _normal * normal.a + ( normal.rgb * 2.0f - ( 1.0f - normal.a ) ) );
    _roughness            = saturate( _roughness * material.a + material.r );
    _metallic             = saturate( _metallic * material.a + material.g );
}
    #else
void MaterialSurface::applyDBuffer( float2 pixelPosition )
{
}
    #endif

    // 날씨(젖음 · 눈 쌓임)를 받는 표면 — 조명을 받는 머티리얼은 셰이더가 따로 부르지 않아도 받는다(언리얼은 머티리얼마다 날씨 함수를 끼워야 해서 빠지는 머티리얼이 생긴다).
    // 받지 않는 것: 조명 없는 머티리얼(UI · 스프라이트 · 왜곡), 외곽선 껍질, 표면 훅이 날씨를 직접 얹는 셰이더(SW_MATERIAL_OWN_WEATHER),
    // 머티리얼 데이터가 끈 것(_alwaysDefines 의 MATERIAL_WEATHER_OFF — 실내 · 툰 연출). 조건식 안의 `defined` 조합은 FXC 때문에 풀어 쓴다.
    #if defined( SW_MATERIAL_UNLIT ) || defined( SW_MATERIAL_OWN_WEATHER ) || defined( MATERIAL_WEATHER_OFF ) || defined( SW_PASS_DISTORTION ) || defined( SW_PASS_MESH_OUTLINE )
void MaterialSurface::applyWeather( float3 worldPosition )
{
}
    #else
        #include "material/material_functions.hlsli"
// 날씨 단계의 다공성 — 일반 머티리얼은 다공성 칸이 없어 비금속을 중간값으로 둔다(금속은 0: 어두워지지 않고 번들거리기만 한다, Lagarde "Water drop" 2 단계).
static const float kWeatherDielectricPorosity = 0.5f;

/**
 * @brief 데칼까지 섞인 표면에 전역 날씨(g_MaterialGlobalWeather — x 젖음, z 눈, w 설선 m)를 얹는다. 지붕 아래는 비 가림 맵의 노출만큼 줄어든다.
 * @details 맑은 날은 균일 분기 하나로 끝나 그림이 비트까지 그대로다. 웅덩이 · 빗방울 링은 땅의 일이라 지형 · 환경 표면 셰이더만 얹는다.
 */
void MaterialSurface::applyWeather( float3 worldPosition )
{
    SW_BRANCH if ( g_MaterialGlobalWeather.x > 0.0f || g_MaterialGlobalWeather.z > 0.0f )
    {
        const float exposure = SurfaceFunction::computeRainExposure( worldPosition, _normal );
        float3      albedo   = _albedo.rgb;
        SurfaceFunction::applyWetness( albedo, _roughness, kWeatherDielectricPorosity * ( 1.0f - saturate( _metallic ) ), g_MaterialGlobalWeather.x * exposure );
        const float snow = SurfaceFunction::computeSnowMask( worldPosition, _normal, g_MaterialGlobalWeather.z * exposure, g_MaterialGlobalWeather.w );
        SurfaceFunction::applySnow( albedo, _roughness, _metallic, _normal, snow );
        _albedo.rgb = albedo;
    }
}
    #endif

/**
 * @brief 스페큘러 AA(ShadingMath::computeSpecularAntiAliasingRoughness). 데칼 · 날씨까지 섞은 마지막 노멀 · 거칠기로 재서 G버퍼에는 거른 거칠기를 적는다.
 * @details 디퍼드 조명 패스에서 G버퍼 노멀의 미분을 재면 물체 경계마다 거칠기가 뛰므로 본 패스에서 한다(언리얼 NormalCurvatureToRoughness 도 본 패스다).
 *          그래서 포워드와 디퍼드가 같은 값을 받는다. 미분은 쿼드가 모두 도는 자리(오리기 앞)에서 읽는다.
 */
void MaterialSurface::applySpecularAntiAliasing()
{
    const float3 normalDx = ddx( _normal );
    const float3 normalDy = ddy( _normal );
    _roughness            = ShadingMath::computeSpecularAntiAliasingRoughness( _roughness, dot( normalDx, normalDx ) + dot( normalDy, normalDy ) );
}

/**
 * @brief 본 패스 · G버퍼 패스의 픽셀 — 표면 훅 → 픽셀 깊이 오프셋 → DBuffer 데칼 → 날씨 → 스페큘러 AA → (G버퍼가 아니면) 조명 훅 → 출력 → 등장 디더 · 알파 컷오프.
 * @details 오리기는 출력을 다 만든 **뒤**다(깊이 패스와 같은 까닭). 표면 · 조명 훅의 미분 읽기가 모두 끝난 뒤 버리므로 `clip` 이 OpKill 이어도
 *          이웃 픽셀의 미분이 맞다. 남는 픽셀의 값은 앞에서 버릴 때와 같다.
 */
SurfaceOutput MaterialInterpolants::shadePixel( bool bFrontFace, out float outPixelDepth )
{
    PixelContext    context = PixelContext::make( this, bFrontFace );
    MaterialSurface surface = computeMaterialSurface( context );
    outPixelDepth           = context.applyPixelDepthOffset( surface, this );
    surface.applyDBuffer( context._position.xy );
    surface.applyWeather( context._worldPosition );
    surface.applySpecularAntiAliasing(); // 날씨가 낮춘 젖은 거칠기도 노멀 분산만큼 다시 올린다
    const SurfaceOutput output = context.storeSurface( surface );
    SW_APPEARANCE_CLIP( this )
    surface.applyAlphaCutoff();
    return output;
}

    // 픽셀 깊이 오프셋 셰이더의 진입점만 깊이를 낸다(깊이 패스의 진입점과 같은 시맨틱).
    #if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET )
        #if defined( MATERIAL_TWO_SIDED )
SurfaceOutput PSMain( MaterialInterpolants input, bool bFrontFace : SV_IsFrontFace, out float outPixelDepth : SW_MATERIAL_PIXEL_DEPTH_SEMANTIC )
{
    return input.shadePixel( bFrontFace, outPixelDepth );
}
        #else
SurfaceOutput PSMain( MaterialInterpolants input, out float outPixelDepth : SW_MATERIAL_PIXEL_DEPTH_SEMANTIC )
{
    return input.shadePixel( true, outPixelDepth );
}
        #endif
    #elif defined( MATERIAL_TWO_SIDED )
SurfaceOutput PSMain( MaterialInterpolants input, bool bFrontFace : SV_IsFrontFace )
{
    float rasterDepth;
    return input.shadePixel( bFrontFace, rasterDepth );
}
    #else
SurfaceOutput PSMain( MaterialInterpolants input )
{
    float rasterDepth;
    return input.shadePixel( true, rasterDepth );
}
    #endif

#endif // SW_MATERIAL_DEPTH_PASS

#endif // SW_ENGINE_MATERIALSHADERMAIN_HLSLI
