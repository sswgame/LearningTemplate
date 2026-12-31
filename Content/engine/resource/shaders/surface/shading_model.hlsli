// shader-syntax-check: not-standalone — lighting.hlsli 가 SurfacePBR 뒤 · 빛 고리(shadeLights) 앞에서 include 하는 절이다
/**
 * shading_model.hlsli — 표면 BRDF(SurfaceBRDF). 기본은 금속도 · 거칠기 PBR 이고, `SW_SHADING_MODEL_LAYERED` 면 겹 셰이딩 모델의 칸 · 정의를 더한다(빛 고리는 lighting.hlsli 한 벌).
 *
 * 기본 PBR(SurfacePBR) 위에 엽을 얹는다. 엽마다 머티리얼 define 이 정의를 고르고(꺼지면 0 을 내는 정의), 켜진 엽도 무게 0 이면 기본 PBR 과 같다
 * (`makePBR` 이 모든 무게를 0 으로 둔다 — 이 셰이더 안에서 부른 Lighting::shadeLights 도 PBR 그대로다).
 *
 * | 엽 · define                     | 식                                                                  | 언리얼 대응(기억에 의존)               |
 * |---------------------------------|---------------------------------------------------------------------|----------------------------------------|
 * | 코트 MATERIAL_LOBE_COAT         | 둘째 GGX 반사(F0 0.04, 자기 거칠기) + 아래층 감쇠 1 - w·F(V·H), 반사 프로브도 코트 거칠기로 따로 | Clear Coat (피지 · 립글로스 · 니스 · 젖음) |
 * | 시엔 MATERIAL_LOBE_SHEEN        | Charlie 분포 × Neubelt 가시성, 반사를 lerp( GGX, 시엔, 무게 )        | Cloth(Fuzz Color · Cloth 값)            |
 * | 피부 MATERIAL_LOBE_SUBSURFACE   | 채널마다 감싼 확산(산란 반경 × 곡률)                                 | Preintegrated Skin 의 값싼 판           |
 * | 투과 MATERIAL_LOBE_TRANSMISSION | 뒤에서 오는 빛의 감싼 확산 × 투과색                                  | Two Sided Foliage · Thin Translucent    |
 * | 비등방 MATERIAL_LOBE_ANISOTROPY | Burley 비등방 GGX · Heitz 가시성, 반사 프로브는 굽힌 노멀로          | Anisotropy 핀                           |
 * | 박막 MATERIAL_LOBE_THIN_FILM    | 빛마다 V·H 에서 잰 에어리 반사율을 프레넬로(파장 셋), 환경은 N·V    | Substrate Thin Film                     |
 * | 홍채 MATERIAL_LOBE_IRIS         | 확산만 오목한 홍채 노멀로(각막 반사 · 코트는 표면 노멀)              | Eye 의 Iris Normal                      |
 * | 머리결 MATERIAL_LOBE_STRAND     | Marschner R · TT · TRT(hair_shading.hlsli — 머리카락과 한 식) — 털   | Hair(Marschner)                         |
 *
 * 엽을 더하면 칸 · 설정 함수 · 엽 함수 하나를 더하고 evaluateLight 에서 부른다. 머리결 엽(털)은 머리카락 셰이딩 모델의 Marschner 식(hair_shading.hlsli)을 부른다 — 같은 식을 두 벌 두지 않는다.
 * 디퍼드는 셰이딩 모델 번호 하나와 사용자 칸 네 채널로 엽 하나를 싣는다(shading_model_ids.hlsli 표, deferred_lighting.hlsl). 엽이 둘 이상 겹치거나 칸이 넷을 넘는
 * 머티리얼만 포워드 전용이다(MATERIAL_FORWARD_ONLY — 어느 것이 왜인지는 appearance_lit.hlsl 머리말).
 *
 * 언리얼이 셰이딩 모델마다 BxDF 를 고르고 빛 고리는 하나인 것과 같은 자리다(기억에 의존한 비교).
 */

#ifndef SW_ENGINE_SHADINGMODEL_HLSLI
#define SW_ENGINE_SHADINGMODEL_HLSLI

#if defined( SW_SHADING_MODEL_LAYERED )
    #include "surface/hair_shading.hlsli"

static const float kCoatF0              = 0.04f; // 코트(기름 · 니스 · 물) 층의 수직 반사율 — 굴절률 1.5 근처
static const float kIrisLightAcceptance = 0.35f; // 홍채 벽의 기울기만큼 표면 노멀의 그늘에서도 빛을 받는다
// 박막 간섭을 재는 파장(nm) — R · G · B 를 대표하는 셋(스펙트럼 적분 대신 값싼 판).
static const float3 kThinFilmWavelengthNm = float3( 650.0f, 532.0f, 450.0f );
#endif

/**
 * @brief 표면 BRDF — 금속도 · 거칠기 PBR(SurfacePBR)과, 겹 셰이딩 모델이면 엽마다의 값.
 * @details 엽 칸은 겹 모델에 늘 있고 꺼진 엽의 정의가 읽지 않는다(컴파일러가 버린다).
 */
struct SurfaceBRDF
{
    SurfacePBR _pbr;
    float3     _normal; ///< 월드 노멀(정규화)
    float3     _toView;
    float      _normalDotView;
    float      _occlusion;     ///< 방향 없는 가림(머티리얼 · SSAO) — 앰비언트 · 프로브 빛에만 곱한다(직접광은 그림자가 가린다). 기본 1
    float      _bentOcclusion; ///< 굽은 노멀 원뿔의 가림(GTAO). 확산에는 _occlusion 과 곱하고, 반사는 원뿔 겹침으로 가린다. 기본 1
    float3     _bentNormal;    ///< 가리지 않은 방향의 평균(GTAO). 간접 확산을 읽는 방향과 반사 가림의 가시 원뿔 축이다. 기본은 노멀
#if defined( SW_SHADING_MODEL_LAYERED )
    float _lightAcceptance; ///< N·L 이 -이 값보다 크면 빛을 받는다(기본 0 — 감싼 확산 · 투과가 넓힌다)

    float       _coatWeight;
    float       _coatAlpha;
    float3      _sheenColor;
    float       _sheenAlpha;
    float       _sheenWeight;
    float3      _subsurfaceWrap; ///< 채널마다 감쌈(0 이면 램버트)
    float3      _transmissionColor;
    float       _transmissionWrap;
    float3      _tangent;
    float3      _bitangent;
    float       _alphaTangent;
    float       _alphaBitangent;
    float       _anisotropy;      ///< -1..1 — 반사 프로브의 굽힌 노멀(getReflectionDirection)
    float       _filmThicknessNm; ///< 박막 두께(nm)
    float       _filmIor;         ///< 박막 굴절률
    float       _filmBaseIor;     ///< 막 아래 바탕 굴절률
    float       _filmWeight;      ///< 0 이면 막 없음
    float3      _irisNormal;      ///< 각막 아래 홍채의 노멀 — 확산만 이것으로 잰다
    float       _irisWeight;      ///< 0 이면 홍채 없음
    HairSurface _strand;          ///< 머리결 엽(털)의 Marschner 값 — 반사 배율 0 이면 꺼진다
#endif

    static SurfaceBRDF makePBR( float3 albedo, float3 worldPosition, float3 normal, float roughness, float metallic );
    bool               receivesLight( float normalDotLight );                      // 이 N·L(자르지 않은 값)의 빛이 응답을 내는지
    float3             evaluateLight( float3 toLight, float normalDotLight );      // 빛 하나의 응답(빛 색 · 감쇠 · 그림자를 곱하기 전)
    float3             getAmbientDiffuseColor();                                   // 앰비언트 · 라이트 프로브가 곱하는 확산색
    float3             computeEnvironmentSpecular();                               // 앰비언트 · 반사 프로브가 곱하는 반사 비율(바탕층)
    float              getReflectionRoughness();                                   // 반사 프로브 단계를 고르는 거칠기(바탕층)
    float3             getReflectionDirection();                                   // 반사 프로브를 읽는 방향(바탕층)
    bool               hasCoatLayer();                                             // 둘째 반사층(클리어 코트)이 있는지 — 있으면 프로브를 코트 거칠기로 한 번 더 읽는다
    float3             computeCoatEnvironmentSpecular();                           // 코트층의 반사 비율(코트 없으면 0)
    float              getCoatReflectionRoughness();                               // 코트층의 반사 프로브 거칠기
    float3             shadeLights( float3 worldPosition, uint receiverChannels ); // 모든 빛 — 아래 한 벌. receiverChannels 는 받는 쪽 조명 채널(LightCursor)
#if defined( SW_SHADING_MODEL_LAYERED )

    // 엽 설정 — 표면 훅의 값으로 부른다. 부르지 않은 엽은 무게 0 이다.
    void setCoat( float weight, float roughness );
    void setSheen( float3 color, float roughness, float weight );
    void setSubsurface( float3 wrap );
    void setTransmission( float3 color, float wrap );
    void setAnisotropy( float3 tangent, float anisotropy );
    void setThinFilm( float thicknessNm, float filmIor, float baseIor, float weight );
    void setStrand( float3 tangent, float shift, float roughness, float3 color );
    void setIris( float3 normal, float weight );

    // 엽 — define 이 정의를 고른다(꺼지면 0 · 그대로).
    float3 computeDiffuse( float normalDotLight );
    float  computeDiffuseNormalDotLight( float3 toLight, float normalDotLight );
    float3 computeBaseFresnel( float cosine );
    float3 computeBaseEnvironmentSpecular();
    float3 computeBaseSpecular( float3 toLight, float3 halfway, float normalDotLight, float normalDotHalf, float viewDotHalf );
    float3 computeSheenSpecular( float normalDotLight, float normalDotHalf );
    float3 computeTransmission( float normalDotLight );
    float3 computeStrandSpecular( float3 toLight, float normalDotLight );
    float3 applyCoat( float3 under, float normalDotLight, float normalDotHalf, float viewDotHalf );
    float  computeCoatAttenuation( float cosine );
#endif
};

static SurfaceBRDF SurfaceBRDF::makePBR( float3 albedo, float3 worldPosition, float3 normal, float roughness, float metallic )
{
    SurfaceBRDF brdf;
    brdf._pbr           = SurfacePBR::make( albedo, roughness, metallic );
    brdf._normal        = normal;
    brdf._toView        = View::computeToView( worldPosition );
    brdf._normalDotView = max( saturate( dot( normal, brdf._toView ) ), 1e-4f );
    brdf._occlusion     = 1.0f;
    brdf._bentOcclusion = 1.0f;
    brdf._bentNormal    = normal;
#if defined( SW_SHADING_MODEL_LAYERED )
    brdf._lightAcceptance   = 0.0f;
    brdf._coatWeight        = 0.0f;
    brdf._coatAlpha         = brdf._pbr._alpha;
    brdf._sheenColor        = float3( 0.0f, 0.0f, 0.0f );
    brdf._sheenAlpha        = 1.0f;
    brdf._sheenWeight       = 0.0f;
    brdf._subsurfaceWrap    = float3( 0.0f, 0.0f, 0.0f );
    brdf._transmissionColor = float3( 0.0f, 0.0f, 0.0f );
    brdf._transmissionWrap  = 0.0f;
    // 비등방이 꺼진 값 — 노멀에 수직인 아무 탄젠트, 두 α 가 같으면 등방 GGX 와 같다(ShadingMathTest).
    const float3 helper     = abs( normal.y ) < 0.99f ? float3( 0.0f, 1.0f, 0.0f ) : float3( 1.0f, 0.0f, 0.0f );
    brdf._tangent           = normalize( cross( helper, normal ) );
    brdf._bitangent         = cross( normal, brdf._tangent );
    brdf._alphaTangent      = brdf._pbr._alpha;
    brdf._alphaBitangent    = brdf._pbr._alpha;
    brdf._anisotropy        = 0.0f;
    brdf._filmThicknessNm   = 0.0f;
    brdf._filmIor           = 1.0f;
    brdf._filmBaseIor       = 1.0f;
    brdf._filmWeight        = 0.0f;
    brdf._irisNormal        = normal;
    brdf._irisWeight        = 0.0f;
    brdf._strand._baseColor = float3( 0.0f, 0.0f, 0.0f );
    brdf._strand._roughness = 1.0f;
    brdf._strand._shift     = 0.0f;
    brdf._strand._specular  = 0.0f;
    brdf._strand._scatter   = 0.0f;
    brdf._strand._tangent   = brdf._tangent;
#endif
    return brdf;
}

float SurfaceBRDF::getReflectionRoughness()
{
    return _pbr._roughness;
}

// 엽이 바꾸지 않는 정의 — 기본 PBR 과 그 엽을 끈 겹 모델이 함께 쓴다. 켠 정의는 아래 엽 블록에 있다.
#if !defined( SW_SHADING_MODEL_LAYERED ) || !defined( MATERIAL_LOBE_ANISOTROPY )
float3 SurfaceBRDF::getReflectionDirection()
{
    return reflect( -_toView, _normal );
}
#endif

#if !defined( SW_SHADING_MODEL_LAYERED ) || !defined( MATERIAL_LOBE_COAT )
bool SurfaceBRDF::hasCoatLayer()
{
    return false;
}

float3 SurfaceBRDF::computeCoatEnvironmentSpecular()
{
    return float3( 0.0f, 0.0f, 0.0f );
}
#endif

#if defined( SW_SHADING_MODEL_LAYERED )

void SurfaceBRDF::setCoat( float weight, float roughness )
{
    _coatWeight         = saturate( weight );
    const float clamped = max( saturate( roughness ), kMinRoughness );
    _coatAlpha          = clamped * clamped;
}

void SurfaceBRDF::setSheen( float3 color, float roughness, float weight )
{
    _sheenColor  = color;
    _sheenAlpha  = max( saturate( roughness ), 0.07f ); // 시엔 α — Charlie 는 거칠기를 그대로 α 로 쓴다(필라멘트와 같다)
    _sheenWeight = saturate( weight );
}

void SurfaceBRDF::setSubsurface( float3 wrap )
{
    _subsurfaceWrap  = max( wrap, float3( 0.0f, 0.0f, 0.0f ) );
    _lightAcceptance = max( _lightAcceptance, max( _subsurfaceWrap.r, max( _subsurfaceWrap.g, _subsurfaceWrap.b ) ) );
}

void SurfaceBRDF::setTransmission( float3 color, float wrap )
{
    _transmissionColor = color;
    _transmissionWrap  = max( wrap, 0.0f );
    _lightAcceptance   = 1.0f; // 뒤에서 오는 빛 모두
}

void SurfaceBRDF::setAnisotropy( float3 tangent, float anisotropy )
{
    // 탄젠트를 노멀에 다시 직교화한다(노멀 맵 뒤의 노멀).
    const float3 orthogonal = tangent - _normal * dot( _normal, tangent );
    const float  lengthSq   = dot( orthogonal, orthogonal );
    _tangent                = lengthSq > 1e-8f ? orthogonal * rsqrt( lengthSq ) : _tangent;
    _bitangent              = cross( _normal, _tangent );
    _anisotropy             = clamp( anisotropy, -0.95f, 0.95f );
    _alphaTangent           = ShadingMath::computeAlphaTangent( _pbr._alpha, _anisotropy );
    _alphaBitangent         = ShadingMath::computeAlphaBitangent( _pbr._alpha, _anisotropy );
}

/**
 * @brief 박막 — 막의 값을 싣는다. 에어리 반사율은 빛마다 V·H 에서(computeBaseFresnel), 환경은 N·V 에서 재어 슐릭 프레넬을 대신한다
 *        (Belcour · Barla 2017 — 반사율이 이미 각에 따라 바뀌는 프레넬이라 그 위에 슐릭을 다시 걸지 않는다).
 */
void SurfaceBRDF::setThinFilm( float thicknessNm, float filmIor, float baseIor, float weight )
{
    _filmThicknessNm = max( thicknessNm, 0.0f );
    _filmIor         = filmIor;
    _filmBaseIor     = baseIor;
    _filmWeight      = saturate( weight );
}

/**
 * @brief 털 — 가닥 방향 @p tangent(누운 털: 표면 탄젠트), 큐티클 기울기 @p shift(라디안), 세로 거칠기, 흡수 색 @p color 의 Marschner 값을 싣는다.
 * @details 반사 배율은 색의 가장 밝은 채널이다 — 털 색이 0 인 바탕 껍질은 R 갈래도 꺼진다. 다중 산란 확산은 바탕 PBR 확산이 맡으므로 0 이다.
 */
void SurfaceBRDF::setStrand( float3 tangent, float shift, float roughness, float3 color )
{
    const float3 orthogonal = tangent - _normal * dot( _normal, tangent );
    const float  lengthSq   = dot( orthogonal, orthogonal );
    _strand._tangent        = lengthSq > 1e-8f ? orthogonal * rsqrt( lengthSq ) : _tangent;
    _strand._shift          = shift;
    _strand._roughness      = saturate( roughness );
    _strand._baseColor      = max( color, float3( 0.0f, 0.0f, 0.0f ) );
    _strand._specular       = max( _strand._baseColor.r, max( _strand._baseColor.g, _strand._baseColor.b ) );
    _strand._scatter        = 0.0f;
}

/** @brief 홍채 — 각막 아래 오목한 면의 노멀 @p normal 과 그 무게(홍채 마스크)를 싣는다. 빛 쪽이 아닌 홍채 벽도 빛을 받으므로 빛 받는 범위를 넓힌다. */
void SurfaceBRDF::setIris( float3 normal, float weight )
{
    _irisNormal      = normal;
    _irisWeight      = saturate( weight );
    _lightAcceptance = max( _lightAcceptance, _irisWeight * kIrisLightAcceptance );
}

bool SurfaceBRDF::receivesLight( float normalDotLight )
{
    return normalDotLight > -_lightAcceptance;
}

    // ------------------------------------------------------------------------------
    // 엽 정의 — define 이 고른다. 꺼진 엽은 기본 PBR 의 값이나 0 을 낸다.
    // ------------------------------------------------------------------------------
    #if defined( MATERIAL_LOBE_SUBSURFACE )
/** @brief 피부 — 채널마다 감싼 확산. 붉은 채널이 가장 멀리 번져 그늘 경계가 붉다(Penner 2011 의 미리 적분한 피부를 감싼 확산으로 근사). */
float3 SurfaceBRDF::computeDiffuse( float normalDotLight )
{
    const float3 wrapped = float3( ShadingMath::computeWrappedDiffuse( normalDotLight, _subsurfaceWrap.r ), ShadingMath::computeWrappedDiffuse( normalDotLight, _subsurfaceWrap.g ),
                                   ShadingMath::computeWrappedDiffuse( normalDotLight, _subsurfaceWrap.b ) );
    return _pbr._diffuseColor * wrapped;
}
    #else
float3 SurfaceBRDF::computeDiffuse( float normalDotLight )
{
    return _pbr._diffuseColor * saturate( normalDotLight );
}
    #endif

    #if defined( MATERIAL_LOBE_IRIS )
/** @brief 확산이 쓰는 N·L — 홍채는 각막 노멀이 아니라 오목한 홍채 노멀로 잰다(빛 맞은편 홍채 벽이 밝다 — 언리얼 Eye 의 Iris Normal). */
float SurfaceBRDF::computeDiffuseNormalDotLight( float3 toLight, float normalDotLight )
{
    return lerp( normalDotLight, dot( _irisNormal, toLight ), _irisWeight );
}
    #else
float SurfaceBRDF::computeDiffuseNormalDotLight( float3 toLight, float normalDotLight )
{
    return normalDotLight;
}
    #endif

    #if defined( MATERIAL_LOBE_THIN_FILM )
/** @brief 바탕층 프레넬 — 슐릭과 각 @p cosine 에서 잰 박막 에어리 반사율(파장 셋)을 막 무게로 섞는다. */
float3 SurfaceBRDF::computeBaseFresnel( float cosine )
{
    const float3 schlick = _pbr._specularColor + ( 1.0f - _pbr._specularColor ) * ShadingMath::computeSchlickWeight( cosine );
    const float3 film    = float3( ShadingMath::computeThinFilmReflectance( cosine, _filmThicknessNm, _filmIor, _filmBaseIor, kThinFilmWavelengthNm.r ),
                                   ShadingMath::computeThinFilmReflectance( cosine, _filmThicknessNm, _filmIor, _filmBaseIor, kThinFilmWavelengthNm.g ),
                                   ShadingMath::computeThinFilmReflectance( cosine, _filmThicknessNm, _filmIor, _filmBaseIor, kThinFilmWavelengthNm.b ) );
    return lerp( schlick, film, _filmWeight );
}

/**
 * @brief 바탕층 환경 반사(박막). 프레넬 F 를 적분 밖으로 꺼내 N·V 의 F × F0 = 1 의 단일 산란 반사율 E × 다중 산란 배율(F)로 둔다
 *        (막 무게 0 이면 슐릭 판과 거의 같다). E 는 F0 = 1 배율의 역수다.
 */
float3 SurfaceBRDF::computeBaseEnvironmentSpecular()
{
    SurfacePBR filmSurface     = _pbr;
    filmSurface._specularColor = computeBaseFresnel( _normalDotView );
    const float3 film          = filmSurface._specularColor * filmSurface.computeEnergyCompensation() / ShadingMath::computeMultipleScatteringCompensation( 1.0f, _pbr._roughness );
    return _filmWeight > 0.0f ? film : _pbr.computeEnvironmentSpecular( _normalDotView );
}
    #else
float3 SurfaceBRDF::computeBaseFresnel( float cosine )
{
    return _pbr._specularColor + ( 1.0f - _pbr._specularColor ) * ShadingMath::computeSchlickWeight( cosine );
}

float3 SurfaceBRDF::computeBaseEnvironmentSpecular()
{
    return _pbr.computeEnvironmentSpecular( _normalDotView );
}
    #endif

    #if defined( MATERIAL_LOBE_ANISOTROPY )
/** @brief 비등방 GGX — 비단 · 공단 · 솔질 금속의 길게 끌린 하이라이트. */
float3 SurfaceBRDF::computeBaseSpecular( float3 toLight, float3 halfway, float normalDotLight, float normalDotHalf, float viewDotHalf )
{
    const float distributionTimesPi = ShadingMath::computeDistributionAnisotropicGGXTimesPi( normalDotHalf, dot( _tangent, halfway ), dot( _bitangent, halfway ), _alphaTangent, _alphaBitangent );
    const float visibility          = ShadingMath::computeVisibilityAnisotropicGGX( normalDotLight, _normalDotView, dot( _tangent, _toView ), dot( _bitangent, _toView ), dot( _tangent, toLight ),
                                                                                    dot( _bitangent, toLight ), _alphaTangent, _alphaBitangent );
    return distributionTimesPi * visibility * computeBaseFresnel( viewDotHalf ) * normalDotLight * _pbr.computeEnergyCompensation();
}

/**
 * @brief 비등방 반사 프로브 방향 — 노멀을 늘어나는 축을 품은 평면 쪽으로 굽혀 반사한다(언리얼 ModifyGGXAnisotropicNormalRoughness).
 *        늘어난 하이라이트가 프로브 반사에서도 결 방향으로 끌린다. 비등방 0 이면 굽히지 않는다.
 */
float3 SurfaceBRDF::getReflectionDirection()
{
    const float3 stretchAxis   = _anisotropy < 0.0f ? _tangent : _bitangent;
    const float3 bentTangent   = cross( stretchAxis, _toView );
    const float3 bentNormal    = cross( bentTangent, stretchAxis );
    const float  stretch       = ShadingMath::computeAnisotropicNormalStretch( _anisotropy, _pbr._roughness );
    const float3 reflectNormal = normalize( lerp( _normal, bentNormal, stretch ) );
    return reflect( -_toView, reflectNormal );
}
    #else
/** @brief 등방 GGX — SurfacePBR::evaluateSpecular 와 같은 D · Vis · 다중 산란 배율, 프레넬만 박막이 바꿀 수 있다. */
float3 SurfaceBRDF::computeBaseSpecular( float3 toLight, float3 halfway, float normalDotLight, float normalDotHalf, float viewDotHalf )
{
    const float distributionTimesPi = ShadingMath::computeDistributionGGXTimesPi( normalDotHalf, _pbr._alpha );
    const float visibility          = ShadingMath::computeVisibilitySmithGGX( normalDotLight, _normalDotView, _pbr._alpha );
    return distributionTimesPi * visibility * computeBaseFresnel( viewDotHalf ) * normalDotLight * _pbr.computeEnergyCompensation();
}
    #endif

    #if defined( MATERIAL_LOBE_SHEEN )
/** @brief 천 시엔 — Charlie 분포 × Neubelt 가시성. 프레넬은 시엔 색이 대신한다(천의 잔털은 스치는 각에서 밝다 — 분포가 그 모양이다). */
float3 SurfaceBRDF::computeSheenSpecular( float normalDotLight, float normalDotHalf )
{
    return _sheenColor * ShadingMath::computeDistributionCharlieTimesPi( normalDotHalf, _sheenAlpha ) * ShadingMath::computeVisibilityNeubelt( normalDotLight, _normalDotView ) *
           normalDotLight;
}
    #else
float3 SurfaceBRDF::computeSheenSpecular( float normalDotLight, float normalDotHalf )
{
    return float3( 0.0f, 0.0f, 0.0f );
}
    #endif

    #if defined( MATERIAL_LOBE_TRANSMISSION )
/** @brief 얇은 면의 투과 — 뒤에서 오는 빛이 투과색으로 비친다(커튼 · 잎 · 귀). */
float3 SurfaceBRDF::computeTransmission( float normalDotLight )
{
    return _transmissionColor * ShadingMath::computeDiffuseTransmission( normalDotLight, _transmissionWrap );
}
    #else
float3 SurfaceBRDF::computeTransmission( float normalDotLight )
{
    return float3( 0.0f, 0.0f, 0.0f );
}
    #endif

    #if defined( MATERIAL_LOBE_STRAND )
/** @brief 털 — 머리카락과 같은 Marschner R · TT · TRT(hair_shading.hlsli). 털은 몸에 붙어 있어 빛을 받는 쪽만(N·L) — 몸이 뒤의 빛을 가린다. */
float3 SurfaceBRDF::computeStrandSpecular( float3 toLight, float normalDotLight )
{
    return HairShading::evaluateLobes( _strand, _toView, toLight ) * normalDotLight;
}
    #else
float3 SurfaceBRDF::computeStrandSpecular( float3 toLight, float normalDotLight )
{
    return float3( 0.0f, 0.0f, 0.0f );
}
    #endif

    #if defined( MATERIAL_LOBE_COAT )
/** @brief 아래층이 코트를 지나며 잃는 몫 — 1 - 무게 × 코트 프레넬(각 @p cosine). 언리얼 ClearCoat 의 LayerAttenuation 과 같다(빛은 V·H, 환경은 N·V). */
float SurfaceBRDF::computeCoatAttenuation( float cosine )
{
    return 1.0f - _coatWeight * ShadingMath::computeFresnelSchlick( kCoatF0, cosine );
}

/** @brief 코트 — 아래층을 감쇠하고 코트 자신의 GGX 반사를 더한다(피지 · 립글로스 · 니스 · 젖은 면). 코트 노멀은 표면 노멀이다. */
float3 SurfaceBRDF::applyCoat( float3 under, float normalDotLight, float normalDotHalf, float viewDotHalf )
{
    const float coat = ShadingMath::computeDistributionGGXTimesPi( normalDotHalf, _coatAlpha ) * ShadingMath::computeVisibilitySmithGGX( normalDotLight, _normalDotView, _coatAlpha ) *
                       ShadingMath::computeFresnelSchlick( kCoatF0, viewDotHalf ) * normalDotLight;
    return under * computeCoatAttenuation( viewDotHalf ) + coat * _coatWeight;
}

bool SurfaceBRDF::hasCoatLayer()
{
    return _coatWeight > 0.0f;
}

/** @brief 코트층의 환경 반사 비율 — F0 0.04 · 코트 거칠기의 EnvBRDF 근사 × 무게(언리얼 ClearCoat 반사 환경과 같다). */
float3 SurfaceBRDF::computeCoatEnvironmentSpecular()
{
    SurfacePBR coat     = _pbr;
    coat._specularColor = float3( kCoatF0, kCoatF0, kCoatF0 );
    coat._roughness     = sqrt( _coatAlpha );
    return coat.computeEnvironmentSpecular( _normalDotView ) * _coatWeight;
}
    #else
float SurfaceBRDF::computeCoatAttenuation( float cosine )
{
    return 1.0f;
}

float3 SurfaceBRDF::applyCoat( float3 under, float normalDotLight, float normalDotHalf, float viewDotHalf )
{
    return under;
}
    #endif

/** @brief 빛 하나의 응답 — 확산(피부 감쌈) + lerp( 반사, 시엔, 천 무게 ) + 머리결, 그 위를 코트가 덮고, 뒤에서 오는 빛은 투과로 더한다. */
float3 SurfaceBRDF::evaluateLight( float3 toLight, float normalDotLight )
{
    const float  clampedNormalDotLight = saturate( normalDotLight );
    const float3 halfway               = normalize( _toView + toLight );
    const float  normalDotHalf         = saturate( dot( _normal, halfway ) );
    const float  viewDotHalf           = saturate( dot( _toView, halfway ) );
    const float3 specular              = lerp( computeBaseSpecular( toLight, halfway, clampedNormalDotLight, normalDotHalf, viewDotHalf ),
                                               computeSheenSpecular( clampedNormalDotLight, normalDotHalf ), _sheenWeight );
    const float3 under                 = computeDiffuse( computeDiffuseNormalDotLight( toLight, normalDotLight ) ) + specular + computeStrandSpecular( toLight, clampedNormalDotLight );
    return applyCoat( under, clampedNormalDotLight, normalDotHalf, viewDotHalf ) + computeTransmission( normalDotLight );
}

float3 SurfaceBRDF::getAmbientDiffuseColor()
{
    // 투과 면은 뒤쪽 하늘빛도 받는다 — 앰비언트에 투과색의 절반을 더한다(반구 평균의 값싼 판).
    return ( _pbr._diffuseColor + _transmissionColor * 0.5f ) * computeCoatAttenuation( _normalDotView );
}

float3 SurfaceBRDF::computeEnvironmentSpecular()
{
    // 천은 반사 비율을 시엔 색으로 옮긴다(시엔의 반구 평균 ≈ 색 × 0.25, 값싼 판). 코트가 덮으면 바탕층은 코트를 지나며 잃는 몫만큼 어둡고,
    // 코트 자신의 반사는 코트층(computeCoatEnvironmentSpecular)이 코트 거칠기의 프로브로 따로 낸다.
    const float3 base = lerp( computeBaseEnvironmentSpecular(), _sheenColor * 0.25f, _sheenWeight );
    return base * computeCoatAttenuation( _normalDotView );
}

float SurfaceBRDF::getCoatReflectionRoughness()
{
    return sqrt( _coatAlpha );
}

#else // !SW_SHADING_MODEL_LAYERED

bool SurfaceBRDF::receivesLight( float normalDotLight )
{
    return normalDotLight > 0.0f;
}

float3 SurfaceBRDF::evaluateLight( float3 toLight, float normalDotLight )
{
    const float clampedNormalDotLight = saturate( normalDotLight );
    return _pbr._diffuseColor * clampedNormalDotLight + _pbr.evaluateSpecular( _normal, _toView, toLight, clampedNormalDotLight, _normalDotView );
}

float3 SurfaceBRDF::getAmbientDiffuseColor()
{
    return _pbr._diffuseColor;
}

float3 SurfaceBRDF::computeEnvironmentSpecular()
{
    return _pbr.computeEnvironmentSpecular( _normalDotView );
}

float SurfaceBRDF::getCoatReflectionRoughness()
{
    return _pbr._roughness;
}

#endif // SW_SHADING_MODEL_LAYERED

#endif // SW_ENGINE_SHADINGMODEL_HLSLI
