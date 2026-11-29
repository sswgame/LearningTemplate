// shader-syntax: not-standalone — material_shader_main.hlsli 가 테셀레이션 갈래 안에서 include 하는 절이다
/**
 * material_displacement.hlsli — 머티리얼 변위(MATERIAL_DISPLACEMENT)의 정점 · 헐 · 도메인 진입점(VSMain · HSMain · DSMain).
 *
 * material_shader_main.hlsli 가 MATERIAL_DISPLACEMENT 일 때 보간 칸 VSMain 대신 이 파일을 include 한다. 렌더러가 그 머티리얼의 변형 PSO 에 헐 · 도메인 진입점과
 * 패치 토폴로지를 붙인다(`FrameRendererUtil::isMaterialTessellated` — 본 · G버퍼 패스와 머티리얼 셰이더로 갈아탄 그림자 · 깊이 프리패스).
 *
 *   정점   문맥은 보간 칸 VSMain 과 같은 함수(`VertexContext::load`)로 만들고 위치 오프셋 훅까지 더한 월드 위치를 제어점으로 낸다(클립 위치는 아직 없다).
 *   헐     변 계수를 변의 두 끝점(월드 위치 · 카메라 뷰 깊이)만으로 정한다 — 변을 나누는 두 패치가 같은 값을 내어 틈이 없다. 안쪽은 세 변의 최댓값이다.
 *   도메인 무게 중심으로 보간하고 높이 맵을 읽어 노멀 방향으로 옮긴 뒤 클립 위치를 만든다(그림자는 빛의 뷰-투영 — View::getViewProjection).
 *
 * 머티리얼 칸(셰이더의 SW_MATERIAL 구조체에 이 이름이 있어야 한다 — 없으면 컴파일이 멈춘다):
 *   _displacementMap(텍스처 번호, R 채널 높이 0 ~ 1) · _displacementScale(m) · _displacementMidLevel(변위 0 인 높이) · _tessellationDensity(각 1 rad 당 분할 수) ·
 *   _tessellationMaxFactor(변 계수 상한, 64 이하) · _normalMap(노멀 맵 번호 — 없으면 kInvalidIndex)
 * 식의 C++ 짝은 `MaterialDisplacement`(MaterialDisplacement.h)이고 단위 테스트가 성질을 지킨다 — 한쪽을 고치면 다른 쪽도 고친다.
 *
 * 뷰 깊이는 늘 카메라의 뷰-투영(g_ViewProj)에서 읽는다 — 그림자 패스도 같은 값이라 그림자와 본 패스가 같은 계수 · 같은 변위로 같은 윤곽을 그린다.
 * 높이는 정점 간격에 맞춘 밉으로 읽는다 — 도메인에는 화면 미분이 없어, 정점이 담지 못하는 주파수를 걸러 먼 표면의 읽기가 흩어지지 않는다.
 * 밉은 변마다 그 변의 두 끝점 UV · 변 계수만으로 정하고(Displacement::computeEdgeHeightMipLevel) 패치 안은 세 변의 밉을 섞는다(blendEdgeHeightMipLevels) —
 * 변을 나누는 두 패치가 그 변 위에서 같은 밉으로 읽어 틈이 없다(변 계수와 같은 규칙). 원래 꼭짓점은 여러 패치가 나누므로 변이 아니라 그 꼭짓점의 뷰 깊이와
 * 메시 하나에 같은 값(UV 밀도 · 평균 변 길이 — 배치 표)으로 고른다(computeVertexHeightMipLevel). 정점에는 칸을 더하지 않는다.
 * 셰이딩 노멀: 노멀 맵이 없으면 변위가 만든 기울기로 다시 구한다(표면 기울기 — Mikkelsen 2020 · HDRP, Displacement::computeDisplacementNormal).
 * 노멀 맵이 있으면 그 맵이 높이 맵과 짝이라 보고 메시 노멀에 맵을 얹는다 — 둘을 함께 쓰면 같은 디테일이 두 번 든다(언리얼 · HDRP 변위도 노멀 맵으로 셰이딩한다).
 * 이음매(같은 위치에 노멀 · UV 가 다른 정점이 둘 이상 — 정점 탄젠트 w 의 크기)에서는 변위를 0 으로 눌러 양쪽이 같은 자리에 온다(Displacement::computeSeamFade). 누르는 폭은
 * 테셀레이션 한 칸이고, 변 위의 값은 그 변의 두 끝점 표시 · 변 계수만으로 정해 변을 나누는 두 패치가 같다. 양쪽이 다른 높이를 읽어 틈이 나던 자리다 —
 * 언리얼 Nanite 변위는 이 제약을 데이터에 맡긴다(기억에 의존). 변은 두 끝점의 변 묶음이 겹치면 이음매다(C++ MeshVertex::isSeamEdge) — 두 끝이 이음매여도
 * 안쪽 변(큐브 면의 대각선)은 눌리지 않는다. 런타임에 지은 메시는 변을 가르지 않아 그런 변도 눌린다.
 * 헐 · 도메인은 머티리얼 버퍼를 읽는다 — OpenGL 은 그 링크를 거절해(binding.hlsli 9 절) 이 변형을 만들지 않는다(`RHICapabilities::_bMaterialTessellation`).
 */

#ifndef SW_ENGINE_MATERIALDISPLACEMENT_HLSLI
#define SW_ENGINE_MATERIALDISPLACEMENT_HLSLI
#if defined( SW_MATERIAL_CUSTOM_VARYINGS )
    #error "MATERIAL_DISPLACEMENT with custom varyings (SW_MATERIAL_CUSTOM_VARYINGS) is not supported - the domain stage cannot rebuild the material's own interpolants"
#endif

static const float kDisplacementMaxTessFactor = SW_DISPLACEMENT_MAX_TESS_FACTOR;        // MaterialDisplacement::kMaxTessFactor 와 같다
static const float kDisplacementMinViewDepth  = SW_DISPLACEMENT_MIN_VIEW_DEPTH;         // MaterialDisplacement::kMinViewDepth 와 같다
static const float kDisplacementMinUVArea     = SW_DISPLACEMENT_MIN_UV_AREA;            // MaterialDisplacement::kMinUVArea 와 같다
static const float kDisplacementMinWeight     = SW_DISPLACEMENT_MIN_BARYCENTRIC_WEIGHT; // MaterialDisplacement::kMinBarycentricWeight 와 같다

/**
 * @brief 정점 → 헐 → 도메인 제어점. 위치는 SV_POSITION 이 아니라 일반 값이다(내장 위치는 GL 이 패치 사이에서 잃는다 — optional_stages.hlsl).
 *        나누는 값(머티리얼 · 인스턴스 · 등장)은 보간하지 않고 첫 제어점의 값을 쓴다 — 한 드로우의 패치는 같은 인스턴스다.
 */
struct MaterialControlPoint
{
    float3 _worldPosition : TEXCOORD2; ///< 위치 오프셋 훅까지 더한 월드 위치(변위 전)
    float3 _normal : TEXCOORD1;
    float2 _uv : TEXCOORD0;
    float4 _color : COLOR;
    float4 _tangent : TEXCOORD3;   ///< 탄젠트를 쓰지 않는 셰이더는 0
    float  _seam : TEXCOORD7;      ///< 이음매 꼭짓점이면 1 + 변 묶음, 아니면 0(정점 탄젠트 w 의 크기)
    float  _viewDepth : TEXCOORD6; ///< 카메라 뷰 깊이(카메라 뷰-투영의 w) — 변 계수와 꼭짓점 밉이 읽는다
    float2 _meanEdge : TEXCOORD9;  ///< 배치 메시의 평균 변 — x 월드 길이, y UV 길이(UV 가 없으면 0)
    uint   _materialIndex : TEXCOORD4;
    uint   _instanceSlot : TEXCOORD5;
    float  _appearance : TEXCOORD15;
#if SW_WRITES_VELOCITY && !defined( SW_MATERIAL_DEPTH_ONLY )
    float3 _previousWorldPosition : TEXCOORD8; ///< 화면 속도의 지난 월드 위치(지난 월드 행렬 · 스킨 결과의 지난 벌 + 이번 오프셋 훅) — 도메인이 같은 변위를 더해 지난 클립 위치를 만든다
#endif
};

/** @brief 헐의 패치 상수 — 변 i 는 꼭짓점 i 의 맞은편(SV_DomainLocation 의 i 성분이 0 인 변)이다. */
struct DisplacementPatchConstants
{
    float _arrEdge[3] : SV_TessFactor;
    float _inside : SV_InsideTessFactor;
};

/** @brief 변위의 식(C++ 짝 MaterialDisplacement). */
struct Displacement
{
    static float computeEdgeFactor( float3 position0, float3 position1, float viewDepth0, float viewDepth1, float density, float maxFactor );
    static float computeOffset( float height, float scale, float midLevel );
    static float computeEdgeHeightMipLevel( float2 uvA, float2 uvB, float edgeFactor, float2 textureSize );
    static float computeVertexHeightMipLevel( float viewDepth, float2 meanEdge, float density, float maxFactor, float2 textureSize );
    static float blendEdgeHeightMipLevels( float3 barycentric, float edgeMip0, float edgeMip1, float edgeMip2, float3 vertexMip );
    static void computeUVTangentFrame( float3 position0, float3 position1, float3 position2, float2 uv0, float2 uv1, float2 uv2, out float3 outTangent, out float3 outBitangent );
    static float readSeamCode( float tangentW );
    static float computeEdgeSeam( float seamCodeA, float seamCodeB );
    static float computeSeamFade( float3 barycentric, float3 seam, float3 edgeSeam, float edgeFactor0, float edgeFactor1, float edgeFactor2 );
    static float blendEdges( float3 barycentric, float edge0, float edge1, float edge2 );
    static float3 computeDisplacementNormal( float3 normal, float3 tangent, float3 bitangent, float heightSlopeU, float heightSlopeV, float scale );
};

/** @brief 변 하나의 계수 — 월드 길이 / 평균 뷰 깊이(각 크기) × 밀도를 [1, 상한] 으로. 두 끝점만 읽고 순서를 바꿔도 같은 값이다. */
static float Displacement::computeEdgeFactor( float3 position0, float3 position1, float viewDepth0, float viewDepth1, float density, float maxFactor )
{
    const float edgeLength = length( position1 - position0 );
    const float viewDepth  = max( ( viewDepth0 + viewDepth1 ) * 0.5f, kDisplacementMinViewDepth );
    const float upper      = clamp( maxFactor, 1.0f, kDisplacementMaxTessFactor );
    return clamp( edgeLength / viewDepth * density, 1.0f, upper );
}

/** @brief 노멀 방향 변위 길이 — 기준 높이에서 0. */
static float Displacement::computeOffset( float height, float scale, float midLevel )
{
    return ( height - midLevel ) * scale;
}

/** @brief 변 하나의 높이 밉 — 정점 간격(UV 변 / 변 계수)이 걸치는 텍셀 수의 log2(0 이상). 두 끝점 · 변 계수만 읽어 이웃 패치와 같은 값이다. */
static float Displacement::computeEdgeHeightMipLevel( float2 uvA, float2 uvB, float edgeFactor, float2 textureSize )
{
    const float texelSpan = length( ( uvB - uvA ) * textureSize ) / max( edgeFactor, 1.0f );
    return log2( max( texelSpan, 1.0f ) );
}

/**
 * @brief 원래 꼭짓점의 높이 밉 — 그 꼭짓점의 뷰 깊이에서 메시의 평균 변을 나눈 정점 간격이 걸치는 텍셀 수의 log2(0 이상, 변의 밉과 같은 식).
 * @details 꼭짓점의 뷰 깊이와 배치 하나에 같은 값만 읽어 꼭짓점을 나누는 어느 패치에서나 같다(틈이 없다). @p meanEdge 는 x 월드 길이, y UV 길이다.
 */
static float Displacement::computeVertexHeightMipLevel( float viewDepth, float2 meanEdge, float density, float maxFactor, float2 textureSize )
{
    const float upper     = clamp( maxFactor, 1.0f, kDisplacementMaxTessFactor );
    const float factor    = clamp( meanEdge.x / max( viewDepth, kDisplacementMinViewDepth ) * density, 1.0f, upper );
    const float texelSpan = meanEdge.y * max( textureSize.x, textureSize.y ) / factor;
    return log2( max( texelSpan, 1.0f ) );
}

/** @brief 한 점의 높이 밉 — 세 변의 밉을 b1·b2 · b2·b0 · b0·b1 로 섞는다. 변 위에서는 그 변의 밉 하나, 원래 꼭짓점은 그 꼭짓점의 밉(@p vertexMip — 어느 패치에서나 같다). */
static float Displacement::blendEdgeHeightMipLevels( float3 barycentric, float edgeMip0, float edgeMip1, float edgeMip2, float3 vertexMip )
{
    const float3 weight = barycentric.yzx * barycentric.zxy;
    const bool   bEdges = weight.x + weight.y + weight.z > kDisplacementMinWeight;
    return bEdges ? Displacement::blendEdges( barycentric, edgeMip0, edgeMip1, edgeMip2 ) : dot( barycentric, vertexMip );
}

/** @brief 세 변의 값을 b1·b2 · b2·b0 · b0·b1 로 섞는다 — 변 위에서는 그 변의 값 하나, 원래 꼭짓점은 0. */
static float Displacement::blendEdges( float3 barycentric, float edge0, float edge1, float edge2 )
{
    const float3 weight = barycentric.yzx * barycentric.zxy;
    const float  sum    = weight.x + weight.y + weight.z;
    return sum > kDisplacementMinWeight ? dot( weight, float3( edge0, edge1, edge2 ) ) / sum : 0.0f;
}

/** @brief 정점 탄젠트 w 의 이음매 표시(1 + 변 묶음). 이음매가 아니면 0. */
static float Displacement::readSeamCode( float tangentW )
{
    const float magnitude = abs( tangentW );
    return magnitude < kSeamTangentThreshold ? round( magnitude * kSeamCodeScale ) : 0.0f;
}

/** @brief 두 끝점의 변 묶음이 겹치면 1(이음매 변). */
static float Displacement::computeEdgeSeam( float seamCodeA, float seamCodeB )
{
    const uint edgeMaskA = (uint)max( seamCodeA - 0.5f, 0.0f ); // 1 + 묶음 → 묶음(내림)
    const uint edgeMaskB = (uint)max( seamCodeB - 0.5f, 0.0f );
    return ( edgeMaskA & edgeMaskB ) != 0u ? 1.0f : 0.0f;
}

/**
 * @brief 이음매 누름 — 이음매 꼭짓점과 이음매 변에서 0, 테셀레이션 한 칸 안쪽부터 1.
 * @details 변 위의 값은 그 변의 두 끝점 표시와 변 계수만 읽는다 — 변을 나누는 두 패치가 같은 값이라 틈이 없다.
 * @param seam 꼭짓점마다 이음매면 1.
 * @param edgeSeam 변마다(변 i 는 꼭짓점 i 의 맞은편) 이음매면 1.
 */
static float Displacement::computeSeamFade( float3 barycentric, float3 seam, float3 edgeSeam, float edgeFactor0, float edgeFactor1, float edgeFactor2 )
{
    const float  factor     = Displacement::blendEdges( barycentric, edgeFactor0, edgeFactor1, edgeFactor2 );
    const float3 vertexFade = saturate( ( 1.0f - barycentric ) * factor );
    const float3 edgeFade   = saturate( barycentric * factor );
    const float3 vertexTerm = lerp( float3( 1.0f, 1.0f, 1.0f ), vertexFade, seam );
    const float3 edgeTerm   = lerp( float3( 1.0f, 1.0f, 1.0f ), edgeFade, edgeSeam );
    const float3 term       = min( vertexTerm, edgeTerm );
    return min( term.x, min( term.y, term.z ) );
}

/** @brief 패치의 탄젠트 dP/du · 바이탄젠트 dP/dv(2x2 풀이, 정규화하지 않는다). UV 가 퇴화하면 둘 다 0 이다. */
static void Displacement::computeUVTangentFrame( float3 position0, float3 position1, float3 position2, float2 uv0, float2 uv1, float2 uv2, out float3 outTangent, out float3 outBitangent )
{
    const float3 edge1   = position1 - position0;
    const float3 edge2   = position2 - position0;
    const float2 uvEdge1 = uv1 - uv0;
    const float2 uvEdge2 = uv2 - uv0;
    const float  det     = uvEdge1.x * uvEdge2.y - uvEdge2.x * uvEdge1.y;
    const float  invDet  = abs( det ) >= kDisplacementMinUVArea ? 1.0f / det : 0.0f;
    outTangent           = ( edge1 * uvEdge2.y - edge2 * uvEdge1.y ) * invDet;
    outBitangent         = ( edge2 * uvEdge1.x - edge1 * uvEdge2.x ) * invDet;
}

/** @brief 변위 기울기로 다시 구한 노멀 — N - scale × 표면 기울기(h). det ≈ 0 이면 N 그대로. */
static float3 Displacement::computeDisplacementNormal( float3 normal, float3 tangent, float3 bitangent, float heightSlopeU, float heightSlopeV, float scale )
{
    const float  det             = dot( normal, cross( tangent, bitangent ) );
    const bool   bValid          = abs( det ) >= kDisplacementMinUVArea;
    const float3 surfaceGradient = ( cross( bitangent, normal ) * heightSlopeU + cross( normal, tangent ) * heightSlopeV ) * ( bValid ? scale / det : 0.0f );
    return normalize( normal - surfaceGradient );
}

// ------------------------------------------------------------------------------
// 1) 정점 — 제어점을 낸다
// ------------------------------------------------------------------------------
#if defined( SW_MATERIAL_USES_TANGENT )
/** @brief 탄젠트는 월드 행렬 그대로 곱한다(보간 칸 storeTangent 와 같다). */
float4 computeControlPointTangent( VertexContext context )
{
    const float4 localTangent = MorphPool::loadTangent( context._instance._meshBatchIndex, context._instance._skinSlot, context._vertexID, context._input._tangent );
    return float4( mul( float4( localTangent.xyz, 0.0f ), context._instance._world ).xyz, localTangent.w );
}
#else
float4 computeControlPointTangent( VertexContext context )
{
    return float4( 0.0f, 0.0f, 0.0f, 0.0f );
}
#endif

/** @brief 배치 메시의 평균 변 — x 월드 길이(인스턴스 배율 포함), y UV 길이(UV 가 없으면 0). */
float2 computeMeanEdge( VertexContext context )
{
    const BatchData batch = BatchData::load( context._instance._meshBatchIndex );
    const float4x4  world = context._instance._world;
    const float     scale = pow( abs( dot( cross( world[0].xyz, world[1].xyz ), world[2].xyz ) ), 1.0f / 3.0f );
    return float2( batch._meanEdgeLength * scale, batch._uvDensity > 0.0f ? batch._meanEdgeLength / batch._uvDensity : 0.0f );
}

MaterialControlPoint VSMain( MaterialVertexInput input, SW_INSTANCE_SLOT_INPUT( instanceSlot ), uint vertexID : SV_VertexID )
{
    MaterialControlPoint output;
    VertexContext        context;
    float4               worldPosition;
    context.load( input, instanceSlot, vertexID, worldPosition );
    const float4 restWorldPosition = worldPosition; // 훅의 오프셋 전 — 화면 속도의 지난 위치가 같은 오프셋을 더한다(storeVelocity 와 같다)
    worldPosition                  = context.applyWorldPositionOffset( worldPosition );
    output._worldPosition          = worldPosition.xyz;
    output._normal                 = context._worldNormal;
    output._uv                     = context._input._uv;
    output._color                  = context._input._color;
    output._tangent                = computeControlPointTangent( context );
    output._viewDepth              = mul( worldPosition, g_ViewProj ).w;
    output._meanEdge               = computeMeanEdge( context );
    output._seam                   = Displacement::readSeamCode( context._input._tangent.w );
    output._materialIndex          = context._instance._materialIndex;
    output._instanceSlot           = instanceSlot;
    output._appearance             = context._instance._appearance;
#if SW_WRITES_VELOCITY && !defined( SW_MATERIAL_DEPTH_ONLY )
    const float4x4 previousWorld         = InstanceData::loadPreviousWorld( instanceSlot, context._instance._world );
    const float3   previousLocalPosition = MorphPool::loadPreviousPosition( context._instance._meshBatchIndex, context._instance._skinSlot, context._vertexID, context._localPosition );
    output._previousWorldPosition        = Transform::computeWorldPosition( previousLocalPosition, previousWorld ).xyz + ( worldPosition.xyz - restWorldPosition.xyz );
#endif
    return output;
}

// ------------------------------------------------------------------------------
// 2) 헐 — 변 계수(틈 없음)
// ------------------------------------------------------------------------------
DisplacementPatchConstants DisplacementPatchConstantMain( InputPatch<MaterialControlPoint, 3> patch )
{
    const MaterialData         material  = SW_MATERIAL( patch[0]._materialIndex );
    const float                density   = material._tessellationDensity;
    const float                maxFactor = material._tessellationMaxFactor;
    DisplacementPatchConstants constants;
    constants._arrEdge[0] = Displacement::computeEdgeFactor( patch[1]._worldPosition, patch[2]._worldPosition, patch[1]._viewDepth, patch[2]._viewDepth, density, maxFactor );
    constants._arrEdge[1] = Displacement::computeEdgeFactor( patch[2]._worldPosition, patch[0]._worldPosition, patch[2]._viewDepth, patch[0]._viewDepth, density, maxFactor );
    constants._arrEdge[2] = Displacement::computeEdgeFactor( patch[0]._worldPosition, patch[1]._worldPosition, patch[0]._viewDepth, patch[1]._viewDepth, density, maxFactor );
    constants._inside     = max( max( constants._arrEdge[0], constants._arrEdge[1] ), constants._arrEdge[2] );
    return constants;
}

// 출력 감김은 입력 패치와 같은 시계 방향이다 — 엔진의 앞면은 시계 방향(FrontFace::Clockwise 기본)이라 뒷면 컬링이 그대로 맞는다.
// fractional_odd: 거리에 따라 계수가 바뀔 때 새 정점이 한 번에 튀지 않고 미끄러져 나온다(언리얼 테셀레이션 기본과 같다, 기억에 의존).
[domain( "tri" )]
    [partitioning( "fractional_odd" )]
    [outputtopology( "triangle_cw" )]
    [outputcontrolpoints( 3 )]
    [patchconstantfunc( "DisplacementPatchConstantMain" )]
    [maxtessfactor( 64.0f )] MaterialControlPoint
    HSMain( InputPatch<MaterialControlPoint, 3> patch, uint pointIndex : SV_OutputControlPointID )
{
    return patch[pointIndex];
}

// ------------------------------------------------------------------------------
// 3) 도메인 — 보간 → 변위 → 클립 위치 → 보간 칸
// ------------------------------------------------------------------------------
/** @brief 세 제어점을 무게 중심으로 섞는다. 나누는 값은 첫 제어점의 것이다. */
MaterialControlPoint interpolateControlPoint( MaterialControlPoint point0, MaterialControlPoint point1, MaterialControlPoint point2, float3 barycentric )
{
    MaterialControlPoint controlPoint;
    controlPoint._worldPosition = point0._worldPosition * barycentric.x + point1._worldPosition * barycentric.y + point2._worldPosition * barycentric.z;
    controlPoint._normal        = point0._normal * barycentric.x + point1._normal * barycentric.y + point2._normal * barycentric.z;
    controlPoint._uv            = point0._uv * barycentric.x + point1._uv * barycentric.y + point2._uv * barycentric.z;
    controlPoint._color         = point0._color * barycentric.x + point1._color * barycentric.y + point2._color * barycentric.z;
    controlPoint._tangent       = float4( point0._tangent.xyz * barycentric.x + point1._tangent.xyz * barycentric.y + point2._tangent.xyz * barycentric.z, point0._tangent.w );
    controlPoint._viewDepth     = point0._viewDepth * barycentric.x + point1._viewDepth * barycentric.y + point2._viewDepth * barycentric.z;
    controlPoint._meanEdge      = point0._meanEdge;
    controlPoint._seam          = point0._seam;
    controlPoint._materialIndex = point0._materialIndex;
    controlPoint._instanceSlot  = point0._instanceSlot;
    controlPoint._appearance    = point0._appearance;
#if SW_WRITES_VELOCITY && !defined( SW_MATERIAL_DEPTH_ONLY )
    controlPoint._previousWorldPosition = point0._previousWorldPosition * barycentric.x + point1._previousWorldPosition * barycentric.y + point2._previousWorldPosition * barycentric.z;
#endif
    return controlPoint;
}

#if defined( SW_MATERIAL_DEPTH_ONLY )
void storeDisplacedVaryings( inout MaterialInterpolants output, MaterialControlPoint controlPoint, float3 worldPosition )
{
    // 깊이만 쓴다 — 위치 말고 넘길 칸이 없다.
}
#else
    #if defined( SW_MATERIAL_USES_TANGENT )
void storeDisplacedTangent( inout MaterialInterpolants output, MaterialControlPoint controlPoint )
{
    output._tangent = controlPoint._tangent;
}
    #else
void storeDisplacedTangent( inout MaterialInterpolants output, MaterialControlPoint controlPoint )
{
}
    #endif

    #if !defined( SW_MATERIAL_READ_IN_VERTEX )
void storeDisplacedMaterialIndex( inout MaterialInterpolants output, MaterialControlPoint controlPoint )
{
    output._instanceWords = uint2( controlPoint._materialIndex, InstanceData::load( controlPoint._instanceSlot ).getLightingChannels() );
}
    #else
void storeDisplacedMaterialIndex( inout MaterialInterpolants output, MaterialControlPoint controlPoint )
{
    output._instanceWords = uint2( 0u, InstanceData::load( controlPoint._instanceSlot ).getLightingChannels() );
}
    #endif

void storeDisplacedVaryings( inout MaterialInterpolants output, MaterialControlPoint controlPoint, float3 worldPosition )
{
    output._worldPosition = worldPosition;
    output._color         = controlPoint._color;
    output._uv            = controlPoint._uv;
    output._normal        = controlPoint._normal;
    storeDisplacedTangent( output, controlPoint );
    storeDisplacedMaterialIndex( output, controlPoint );
}
#endif // SW_MATERIAL_DEPTH_ONLY

[domain( "tri" )] MaterialInterpolants DSMain( DisplacementPatchConstants constants, float3 barycentric : SV_DomainLocation, const OutputPatch<MaterialControlPoint, 3> patch )
{
    MaterialControlPoint controlPoint = interpolateControlPoint( patch[0], patch[1], patch[2], barycentric );
    const MaterialData   material     = SW_MATERIAL( controlPoint._materialIndex );
    // 도메인 스테이지에는 화면 미분이 없다 — 정점 간격에 맞춘 밉으로 읽는다. 변 i 는 꼭짓점 i 의 맞은편이다(헐의 변 계수와 같은 짝).
    const float2 heightSize    = MaterialTexture::computeSize( material._displacementMap );
    const float  edgeMip0      = Displacement::computeEdgeHeightMipLevel( patch[1]._uv, patch[2]._uv, constants._arrEdge[0], heightSize );
    const float  edgeMip1      = Displacement::computeEdgeHeightMipLevel( patch[2]._uv, patch[0]._uv, constants._arrEdge[1], heightSize );
    const float  edgeMip2      = Displacement::computeEdgeHeightMipLevel( patch[0]._uv, patch[1]._uv, constants._arrEdge[2], heightSize );
    const float  density       = material._tessellationDensity;
    const float  maxFactor     = material._tessellationMaxFactor;
    const float3 vertexMip     = float3( Displacement::computeVertexHeightMipLevel( patch[0]._viewDepth, patch[0]._meanEdge, density, maxFactor, heightSize ),
                                         Displacement::computeVertexHeightMipLevel( patch[1]._viewDepth, patch[1]._meanEdge, density, maxFactor, heightSize ),
                                         Displacement::computeVertexHeightMipLevel( patch[2]._viewDepth, patch[2]._meanEdge, density, maxFactor, heightSize ) );
    const float  heightMip     = Displacement::blendEdgeHeightMipLevels( barycentric, edgeMip0, edgeMip1, edgeMip2, vertexMip );
    const float  height        = MaterialTexture::sampleLevel( material._displacementMap, controlPoint._uv, heightMip ).r;
    const float3 seam          = saturate( float3( patch[0]._seam, patch[1]._seam, patch[2]._seam ) );
    const float3 edgeSeam      = float3( Displacement::computeEdgeSeam( patch[1]._seam, patch[2]._seam ), Displacement::computeEdgeSeam( patch[2]._seam, patch[0]._seam ),
                                         Displacement::computeEdgeSeam( patch[0]._seam, patch[1]._seam ) );
    const float  seamFade      = Displacement::computeSeamFade( barycentric, seam, edgeSeam, constants._arrEdge[0], constants._arrEdge[1], constants._arrEdge[2] );
    const float  offset        = Displacement::computeOffset( height, material._displacementScale, material._displacementMidLevel ) * seamFade;
    const float3 meshNormal    = normalize( controlPoint._normal );
    const float4 worldPosition = float4( controlPoint._worldPosition + meshNormal * offset, 1.0f );
    if ( material._normalMap == kInvalidIndex )
    {
        // 노멀 맵이 없으면 높이 기울기로 노멀을 다시 구한다 — 그 밉의 한 텍셀 간격 중앙 차분.
        float3 tangent;
        float3 bitangent;
        Displacement::computeUVTangentFrame( patch[0]._worldPosition, patch[1]._worldPosition, patch[2]._worldPosition, patch[0]._uv, patch[1]._uv,
                                             patch[2]._uv, tangent, bitangent );
        const float2 step         = exp2( heightMip ) / heightSize;
        const float  heightSlopeU = ( MaterialTexture::sampleLevel( material._displacementMap, controlPoint._uv + float2( step.x, 0.0f ), heightMip ).r -
                                     MaterialTexture::sampleLevel( material._displacementMap, controlPoint._uv - float2( step.x, 0.0f ), heightMip ).r ) /
                                   ( 2.0f * step.x );
        const float heightSlopeV = ( MaterialTexture::sampleLevel( material._displacementMap, controlPoint._uv + float2( 0.0f, step.y ), heightMip ).r -
                                     MaterialTexture::sampleLevel( material._displacementMap, controlPoint._uv - float2( 0.0f, step.y ), heightMip ).r ) /
                                   ( 2.0f * step.y );
        controlPoint._normal = Displacement::computeDisplacementNormal( meshNormal, tangent, bitangent, heightSlopeU, heightSlopeV, material._displacementScale * seamFade );
    }

    // 0 으로 시작한다 — 칸 채우기(storeDisplaced*)가 inout 으로 받아 일부만 쓰므로 FXC(DX11)는 덜 채운 구조체를 넘긴다고 거절한다(X3508).
    MaterialInterpolants output = (MaterialInterpolants)0;
    output._position            = Transform::computeClipPosition( worldPosition, View::getInstanceViewProjection( controlPoint._instanceSlot ) );
    storeDisplacedVaryings( output, controlPoint, worldPosition.xyz );
#if SW_WRITES_VELOCITY && !defined( SW_MATERIAL_DEPTH_ONLY )
    // 화면 속도 — 지난 위치에도 같은 변위를 더한다(높이 맵은 시간에 따라 바뀌지 않는다). 픽셀 단계가 두 클립 위치로 속도를 만든다.
    output._velocityClip     = output._position;
    output._velocityPrevClip = Transform::computeClipPosition( float4( controlPoint._previousWorldPosition + meshNormal * offset, 1.0f ), g_PrevViewProj );
#endif
    SW_APPEARANCE_WRITE( output, controlPoint )
    SW_LODDEBUG_WRITE( output, controlPoint._instanceSlot )
    return output;
}

#endif // SW_ENGINE_MATERIALDISPLACEMENT_HLSLI
