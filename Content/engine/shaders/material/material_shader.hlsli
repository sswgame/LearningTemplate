// shader-syntax-check: not-standalone — 진입점이 조명 · 보간 훅 매크로(SW_MATERIAL_*_LIGHTING · SW_MATERIAL_*_VARYINGS)와 SW_MATERIAL_BEGIN 머티리얼 칸을 먼저 정의한다
/**
 * material_shader.hlsli — 머티리얼 셰이더 뼈대의 1단: 훅이 주고받는 형식과 훅 선택 검사.
 *
 * 엔진이 정점 · 픽셀 진입점(VSMain / PSMain)을 가지고(material_shader_main.hlsli), 머티리얼 셰이더 파일은 **훅만 정의한다**.
 * 위치를 만드는 코드는 뼈대 한 곳뿐이다 — 훅이 클립 위치를 직접 만들 수 없으므로 깊이 프리패스 · 그림자 · 본 패스의 깊이가 같은 비트로 남는다.
 *
 * 셰이더 파일의 순서(순서가 계약이다)
 *   1. `#include "lighting.hlsli"`
 *   2. `SW_MATERIAL_BEGIN { … } SW_MATERIAL_END`        머티리얼 구조체(.material 의 프로퍼티와 이름 · 순서가 같다)
 *   3. 선택 매크로                                       아래 "훅 선택" 표
 *   4. 사용자 보간 칸 구조체 `MaterialVaryings`          SW_MATERIAL_CUSTOM_VARYINGS 일 때만
 *   5. `#include "material/material_shader.hlsli"`                 이 파일 — 훅의 입출력 형식
 *   6. 훅 정의
 *   7. `#include "material/material_shader_main.hlsli"`            진입점 뼈대
 *
 * 훅 다섯 — 있으면 쓰고 없으면 기본이라는 폴백은 없다. 훅마다 정의하거나 기본을 명시해 고른다.
 *   표면      `MaterialSurface computeMaterialSurface( PixelContext context )`         기본 없음 — 머티리얼마다 정의한다
 *   조명 모델 `float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )`
 *             rgb 는 조명을 받은 색, a 는 알파다(알파를 쓰는지는 뼈대가 MATERIAL_BLEND_TRANSLUCENT 로 정한다).
 *             SW_MATERIAL_CUSTOM_LIGHTING(훅 정의) · SW_MATERIAL_DEFAULT_LIGHTING(PBR) · SW_MATERIAL_UNLIT(표면 색 그대로) 중 하나.
 *             SW_MATERIAL_EMISSIVE 는 기본 PBR 에 `float3 computeMaterialEmissive( PixelContext context )` 훅의 빛을 더한다(덧붙임 — G버퍼 패스는 장면 색에 미리 적어 디퍼드로도 그린다).
 *   셰이딩 값 `SurfaceShading computeMaterialShading( PixelContext context, MaterialSurface surface )`  G버퍼 패스에서만 부른다(덧붙임 — SW_MATERIAL_CUSTOM_SHADING).
 *             셰이딩 모델 번호 · 번호마다의 사용자 칸 · 반사율 · 발광을 낸다(shading_model_ids.hlsli 표). 정의하지 않은 셰이더는 조명 훅이 정한 번호(Unlit · 기본 PBR)다.
 *             언리얼 머티리얼의 Shading Model 과 CustomData 핀 자리다 — 겹 셰이딩(appearance_lit.hlsl)이 엽 하나를 디퍼드로 싣는다.
 *   월드 위치 오프셋 `float3 computeWorldPositionOffset( VertexContext context )`        MATERIAL_VERTEX_DEFORM 퍼뮤테이션에서만 부른다
 *   사용자 보간 칸  `MaterialVaryings computeMaterialVaryings( VertexContext context )`
 *             SW_MATERIAL_CUSTOM_VARYINGS(구조체 + 훅 정의) · SW_MATERIAL_DEFAULT_VARYINGS(칸 없음) 중 하나. 시맨틱은 TEXCOORD8 ~ TEXCOORD14.
 *   외곽선    `OutlineOffset computeMaterialOutline( VertexContext context )`  메시 외곽선 패스(SW_PASS_MESH_OUTLINE)에서만 부른다.
 *   왜곡      `float2 computeMaterialDistortion( PixelContext context, MaterialSurface surface )`  화면 UV 오프셋. 왜곡 누적 패스(SW_PASS_DISTORTION)에서만 부른다 —
 *             그 패스는 머티리얼 define MATERIAL_DISTORTION 이 있는 배치만 그리므로 그 define 을 적는 셰이더만 SW_MATERIAL_CUSTOM_DISTORTION 으로 정의한다(본보기 distortion.hlsl).
 * 선택이 없거나 겹치면 이 파일의 `#error` 가 멈춘다. 훅 정의가 없는데 선택했으면 컴파일러가 미선언 식별자로 멈춘다.
 *
 * 표면 모델 — 머티리얼 데이터(`.material` 의 필수 칸 surfaceModel, C++ `MaterialSurfaceModel`)가 정하고 define `MATERIAL_SURFACE_MODEL_<이름>` 으로 온다.
 * 조명 훅과의 짝(어긋나면 1 절 `#error`):
 *   | 모델      | 조명 훅                                                            | G버퍼                                        |
 *   |-----------|--------------------------------------------------------------------|----------------------------------------------|
 *   | Lit       | SW_MATERIAL_DEFAULT_LIGHTING, 또는 CUSTOM_LIGHTING + CUSTOM_SHADING | 기본 PBR 번호, 또는 셰이딩 훅이 고른 번호     |
 *   | Unlit     | SW_MATERIAL_UNLIT                                                  | Unlit 번호                                   |
 *   | Emissive  | SW_MATERIAL_DEFAULT_LIGHTING + SW_MATERIAL_EMISSIVE                | 기본 PBR 번호 + 발광 칸                      |
 *   | Toon · Hair · CustomLit | SW_MATERIAL_CUSTOM_LIGHTING(셰이딩 훅 없음)          | 없음 — 모델이 MATERIAL_FORWARD_ONLY 를 낸다  |
 * 표면 훅이 내는 표면 값(MaterialSurface — 언리얼 FMaterialPixelParameters 를 채운 GetMaterialPixelParameters 의 결과 · 유니티 SurfaceData 자리)은 패스와 무관하다.
 * 패스마다의 출력(포워드 색 · G버퍼 인코딩 · 왜곡)은 뼈대의 `PixelContext::storeSurface` 한 곳이 가른다(material_shader_main.hlsli 2 절).
 *
 * 머티리얼은 **한 단계에서만 읽는다**(GL 은 구조버퍼를 정점 · 픽셀 두 단계가 읽으면 링크를 거절한다 — binding.hlsli 9 절).
 * 읽는 단계는 형식이 정한다. 기본은 픽셀이고, `SW_MATERIAL_READ_IN_VERTEX` 를 정의하면 정점이다. 안 읽는 단계의 문맥에는 `material` 멤버가 없어서
 * 거기서 머티리얼을 읽으려는 코드는 컴파일이 안 된다. 정점에서 읽는 셰이더는 픽셀이 쓸 값을 사용자 보간 칸으로 넘긴다.
 *
 * 셰이더 안의 기능 스위치(외부 define 이 아니다 — 쿠킹 퍼뮤테이션 수가 늘지 않는다)
 *   SW_MATERIAL_READ_IN_VERTEX   머티리얼을 정점에서 읽는다
 *   SW_MATERIAL_USES_TANGENT     정점 탄젠트를 월드로 옮겨 `PixelContext._tangent` 로 넘긴다(노멀 맵)
 *   SW_MATERIAL_OCCLUSION        표면 훅이 머티리얼 가림(AO 맵)을 `MaterialSurface::setOcclusion` 으로 싣는다 — 앰비언트 · 프로브 빛에만 곱한다
 *                                (언리얼 Ambient Occlusion 핀 · 유니티 Occlusion 맵 · Godot AO 와 같은 자리). 없으면 가림 1
 *   SW_MATERIAL_OWN_WEATHER      뼈대의 날씨 단계(`MaterialSurface::applyWeather` — 젖음 · 눈)를 받지 않는다. 표면 훅이 날씨를 직접 얹거나(지형 · 환경 표면 · 물 ·
 *                                캐릭터 젖음 채널) 날씨가 뜻이 없는 셰이더(2D 스프라이트)만 쓴다. 머티리얼 하나만 끄려면 데이터의 `_alwaysDefines` 에 MATERIAL_WEATHER_OFF 를 적는다
 *   SW_MATERIAL_PIXEL_DEPTH_OFFSET  표면 훅이 픽셀의 표면이 지오메트리에서 떨어진 월드 오프셋을 `MaterialSurface::setPixelDepthOffset` 으로 싣는다(임포스터 판의 구운 깊이).
 *                                뼈대가 그 자리의 깊이를 쓰고 조명 · 날씨도 그 자리에서 한다(`PixelContext::applyPixelDepthOffset`) — 그림자 맵과 받는 쪽이 같은 표면을 봐
 *                                판의 자기 그림자가 맞는다. 언리얼 Pixel Depth Offset 자리다(거기는 시선 쪽 스칼라, 여기는 그림자 패스의 방향도 훅이 정하게 벡터).
 *                                오프셋은 눈에서 멀어지는 쪽이어야 한다 — 가까워지는 몫은 지오메트리 깊이로 잘린다(지오메트리를 표면 앞에 둔다). 그래서 보수적 깊이로 낼 수 있고,
 *                                그 형식에서는 가려진 픽셀을 이른 깊이 시험이 거른다(WGSL 은 그냥 깊이 — 1 절 SW_MATERIAL_PIXEL_DEPTH_SEMANTIC). 받지 않는 조합은 1 절의 `#error` 가 멈춘다
 *   SW_MATERIAL_NONE             머티리얼이 없는 사용자(gbuffer · shadow_depth — 머티리얼 없는 배치의 패스 셰이더). 머티리얼 구조체 · 읽기 · 위치 오프셋 훅이 없고,
 *                                알파 컷오프(MATERIAL_ALPHA_CUTOFF)는 쓸 수 없다. 그림자 패스에서는 그림자를 끈 머티리얼(MATERIAL_SHADOW_CAST_OFF)의 배치를
 *                                뼈대가 빼 준다. 모양을 바꾸는 머티리얼(컷오프 · 변위 · 정점 변형)은 깊이 패스도 머티리얼 셰이더가 그린다.
 *
 * 깊이 패스(SW_PASS_SHADOW · SW_PASS_DEPTH_PREPASS)에서 알파 컷오프가 아니면 정점 → 픽셀 칸은 위치(와 등장 디더)뿐이다 — 그림자 맵은 패스마다 모든 메시를 그리므로
 * 쓰이지 않는 색 · 노멀 · 사용자 칸을 정점 단계가 내보내지 않는다.
 *
 * 훅 안에서 이른 반환(중간 `return`)을 쓰지 않는다. 뼈대는 출구가 하나이고 훅이 인라인되어도 그래야 한다 — VFX V5 에서 드라이버가 이른 반환 모양을 틀리게
 * 컴파일했을 가능성이 있다. 형식으로 막지 못하는 틈이라 리뷰가 본다.
 */

#ifndef SW_ENGINE_MATERIALSHADER_HLSLI
#define SW_ENGINE_MATERIALSHADER_HLSLI

#include "lighting.hlsli"
#include "normal_map.hlsli"

// 웹은 머티리얼 변형이 가진 텍스처 칸만 선언한다 — 칸 수(MATERIAL_TEXTURE_COUNT)는 머티리얼 정의(Material::computeShaderDefines)나 씬 메시 패스 define(0 — 머티리얼 없는 배치)이 낸다.
// 둘 다 없는 컴파일은 쿠킹 요청의 결함이다 — 기본 칸 수로 대신하지 않는다(binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT).
#if defined( SW_STAGE_TEXTURE_LIMIT_16 ) && !defined( MATERIAL_TEXTURE_COUNT )
    #error "WebGPU material shader compiled without MATERIAL_TEXTURE_COUNT - the material defines (Material::computeShaderDefines) or the scene-mesh pass define (RenderPassKindInfo::selectShader) must provide it"
#endif

// ------------------------------------------------------------------------------
// 1) 패스 종류와 훅 선택 검사
// ------------------------------------------------------------------------------
#if defined( SW_PASS_SHADOW ) || defined( SW_PASS_DEPTH_PREPASS )
    #define SW_MATERIAL_DEPTH_PASS 1
#endif

#if defined( SW_PASS_SHADOW ) && defined( SW_PASS_DEPTH_PREPASS )
    #error "SW_PASS_SHADOW and SW_PASS_DEPTH_PREPASS are exclusive pass kinds"
#endif

// 그림자를 끈 머티리얼(풀 · 꽃 카드)의 그림자는 패스 셰이더가 그린다 — 뼈대가 배치를 한 점으로 모아 버리므로(`excludeFromDepthPass`) 오릴 표면이 없다.
// 그 머티리얼이 알파 컷오프도 가지면(잎 카드) 컷오프를 지운다 — 남기면 머티리얼 없는 셰이더가 표면을 읽으려다 컴파일이 안 된다(아래 검사).
#if defined( SW_MATERIAL_NONE ) && defined( SW_PASS_SHADOW ) && defined( MATERIAL_SHADOW_CAST_OFF )
    #undef MATERIAL_ALPHA_CUTOFF
#endif

#if defined( SW_MATERIAL_DEPTH_PASS ) && !defined( MATERIAL_ALPHA_CUTOFF )
    #define SW_MATERIAL_DEPTH_ONLY 1 // 깊이만 쓰고 픽셀이 읽을 것이 없다 — 보간 칸이 위치뿐이다
#endif

// 위치 스트림만 읽는 변형(언리얼의 위치 전용 정점 스트림) — 깊이만 쓰고 정점 변형 훅도 없으면 위치 말고 읽을 속성이 없다. DX 는 선언한 정점 입력을 모두
// 입력 레이아웃에 넣으므로 `VertexInput` 을 받으면 쓰지 않아도 속성 스트림(슬롯 2)을 읽는다 — 그래서 입력 구조를 바꾼다. 정점 변형 훅(지형 지오모프 ·
// 바람 · 파도)은 깊이 패스에서도 색 · UV · 탄젠트를 읽으므로 전체 입력을 받는다(그림자가 본 패스와 같은 자리여야 한다).
// 변위(MATERIAL_DISPLACEMENT)는 깊이 패스에서도 노멀 · UV 로 표면을 옮기므로 전체 입력을 받는다.
#if defined( SW_MATERIAL_DEPTH_ONLY ) && !defined( MATERIAL_VERTEX_DEFORM ) && !defined( MATERIAL_DISPLACEMENT )
    #define SW_MATERIAL_POSITION_ONLY 1
#endif

// 변위 머티리얼(material_displacement.hlsli)이 받지 않는 조합 — 정점 출력이 보간 칸이 아니라 제어점이라 아래 셋은 그 자리에 칸이 없다.
#if defined( MATERIAL_DISPLACEMENT ) && defined( SW_MATERIAL_NONE )
    #error "MATERIAL_DISPLACEMENT is drawn by the material shader in every pass (FrameRendererUtil::usesMaterialShaderForDepth) - a material-less shader cannot displace"
#endif
#if defined( MATERIAL_DISPLACEMENT ) && defined( SW_MATERIAL_CUSTOM_VARYINGS )
    #error "MATERIAL_DISPLACEMENT does not carry custom varyings through the hull and domain stages - use SW_MATERIAL_DEFAULT_VARYINGS"
#endif
#if defined( MATERIAL_DISPLACEMENT ) && defined( SW_PASS_MESH_OUTLINE )
    #error "MATERIAL_DISPLACEMENT has no outline offset in the domain stage - do not enable MATERIAL_OUTLINE on a displaced material"
#endif

// 픽셀 깊이 오프셋(SW_MATERIAL_PIXEL_DEPTH_OFFSET)이 받지 않는 조합 — 셋 다 깊이가 오류 없이 어긋나는 자리라 컴파일을 멈춘다.
//   머티리얼 없는 셰이더: 오프셋을 실을 표면 훅이 없다.
//   변위: 보간 칸을 도메인 스테이지가 만들어(material_displacement.hlsli) 그림자 패스의 뷰-투영 열(2 절 MaterialInterpolants)을 싣지 않는다.
//   알파 컷오프가 없는 깊이 패스: C++ 가 깊이 패스에 픽셀 단계를 붙이지 않아(RenderPassKindInfo::hasMaterialDepthPixelStage) 그림자 맵만 지오메트리 깊이로 남는다.
#if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET )
    #if defined( SW_MATERIAL_NONE )
        #error "SW_MATERIAL_PIXEL_DEPTH_OFFSET needs a surface hook: SW_MATERIAL_NONE is invalid"
    #endif
    #if defined( MATERIAL_DISPLACEMENT )
        #error "SW_MATERIAL_PIXEL_DEPTH_OFFSET is not carried through the hull and domain stages - do not enable MATERIAL_DISPLACEMENT on a pixel depth offset material"
    #endif
    #if defined( SW_MATERIAL_DEPTH_PASS ) && !defined( MATERIAL_ALPHA_CUTOFF )
        #error "SW_MATERIAL_PIXEL_DEPTH_OFFSET needs the depth pass pixel stage: the material must be alphaMode Mask (RenderPassKindInfo::hasMaterialDepthPixelStage)"
    #endif

    // 픽셀 깊이를 내는 시맨틱. 보수적 깊이(래스터 깊이 이상 — 깊이 규약은 가까울수록 작다)면 가려진 픽셀을 이른 깊이 시험이 거른다(언리얼 Pixel Depth Offset 과 같다).
    // WGSL 은 보수적 깊이가 없어(tint: "ExecutionMode DepthGreater is not supported in WGSL") 그 형식은 그냥 깊이로 낸다 — 값은 같고 이른 깊이 시험만 꺼진다.
    // shortcut: 형식을 저장 버퍼 한도 표지로 가른다(지금은 웹만 가진다). 셰이더가 받는 형식별 define 이 바인딩 한도뿐이라서다. 표지가 어긋나면 보수적 깊이를 못 쓰는 형식은
    // 쿠킹이 컴파일 오류로 멈추고, 쓸 수 있는 형식은 이른 깊이 시험만 잃는다(그림은 같다). 형식 능력 define 이 CookContract 에 생기면 그것으로 바꾼다.
    #if defined( SW_STAGE_STORAGE_BUFFER_LIMIT_8 )
        #define SW_MATERIAL_PIXEL_DEPTH_SEMANTIC SV_Depth
    #else
        #define SW_MATERIAL_PIXEL_DEPTH_SEMANTIC              SV_DepthGreaterEqual
        #define SW_MATERIAL_PIXEL_DEPTH_SEMANTIC_CONSERVATIVE 1
    #endif
#endif

#if defined( SW_MATERIAL_NONE )
    #if defined( SW_MATERIAL_READ_IN_VERTEX )
        #error "SW_MATERIAL_NONE has no material to read: SW_MATERIAL_READ_IN_VERTEX is invalid"
    #endif
    #if defined( MATERIAL_ALPHA_CUTOFF )
        #error "SW_MATERIAL_NONE has no material alpha: MATERIAL_ALPHA_CUTOFF must be drawn by the material shader (FrameRendererUtil::usesMaterialShaderForDepth)"
    #endif
    #if !defined( SW_PASS_GBUFFER ) && !defined( SW_MATERIAL_DEPTH_PASS )
        #error "a material-less shader draws only the G-buffer or a depth pass (SW_PASS_GBUFFER, SW_PASS_SHADOW, SW_PASS_DEPTH_PREPASS)"
    #endif
#endif

// 조건식 안의 `defined` 산술은 컴파일러마다 다르므로(FXC) 조합을 풀어 쓴다.
#if !defined( SW_MATERIAL_DEFAULT_LIGHTING ) && !defined( SW_MATERIAL_UNLIT ) && !defined( SW_MATERIAL_CUSTOM_LIGHTING )
    #error "pick one lighting hook: SW_MATERIAL_CUSTOM_LIGHTING (define computeMaterialLighting), SW_MATERIAL_DEFAULT_LIGHTING or SW_MATERIAL_UNLIT"
#endif
#if ( defined( SW_MATERIAL_DEFAULT_LIGHTING ) && defined( SW_MATERIAL_UNLIT ) ) || ( defined( SW_MATERIAL_DEFAULT_LIGHTING ) && defined( SW_MATERIAL_CUSTOM_LIGHTING ) ) || \
    ( defined( SW_MATERIAL_UNLIT ) && defined( SW_MATERIAL_CUSTOM_LIGHTING ) )
    #error "pick exactly one lighting hook: SW_MATERIAL_CUSTOM_LIGHTING, SW_MATERIAL_DEFAULT_LIGHTING and SW_MATERIAL_UNLIT are exclusive"
#endif

#if !defined( SW_MATERIAL_DEFAULT_VARYINGS ) && !defined( SW_MATERIAL_CUSTOM_VARYINGS )
    #error "pick one varyings hook: SW_MATERIAL_CUSTOM_VARYINGS (define MaterialVaryings and computeMaterialVaryings) or SW_MATERIAL_DEFAULT_VARYINGS"
#endif
#if defined( SW_MATERIAL_DEFAULT_VARYINGS ) && defined( SW_MATERIAL_CUSTOM_VARYINGS )
    #error "pick exactly one varyings hook: SW_MATERIAL_CUSTOM_VARYINGS and SW_MATERIAL_DEFAULT_VARYINGS are exclusive"
#endif
#if defined( SW_PASS_DISTORTION ) && !defined( SW_MATERIAL_CUSTOM_DISTORTION )
    #error "the distortion pass draws MATERIAL_DISTORTION materials only: define SW_MATERIAL_CUSTOM_DISTORTION and computeMaterialDistortion in a shader whose material lists MATERIAL_DISTORTION"
#endif

// G버퍼는 표면 값과 셰이딩 모델 번호만 싣는다 — 조명 식을 직접 정의한 셰이더가 번호를 고르는 셰이딩 훅(SW_MATERIAL_CUSTOM_SHADING)도 없으면 담을 자리가 없다.
// 그런 표면 모델(툰 · 머리카락 · 자체 조명)은 모델이 MATERIAL_FORWARD_ONLY 를 내 G버퍼 패스가 빼므로, 이 변형을 요청한 것은 쿠킹 요청의 결함이다(기본 PBR 번호로 대신 칠하지 않는다).
#if defined( SW_PASS_GBUFFER ) && defined( SW_MATERIAL_CUSTOM_LIGHTING ) && !defined( SW_MATERIAL_CUSTOM_SHADING )
    #error "a custom lighting hook without SW_MATERIAL_CUSTOM_SHADING has no G-buffer encoding: its material surfaceModel must be forward-only (Toon, Hair, CustomLit)"
#endif

// 표면 모델(머티리얼 칸 surfaceModel → MATERIAL_SURFACE_MODEL_*, Material::computeShaderDefines)과 이 셰이더가 고른 조명 훅이 같은 모델을 말하는지 본다 — 언리얼 Shading Model 과
// 머티리얼 출력 핀의 짝, 유니티 SurfaceData 와 패스 태그의 짝 자리다. 모델 define 이 없는 컴파일(머티리얼 상수 레이아웃 리플렉션 — Material::reflectMaterialSchema)은 보지 않는다.
// 머티리얼 없는 패스 셰이더(SW_MATERIAL_NONE)는 배치 머티리얼의 define 을 받지만 자기 훅으로 그리므로 보지 않는다.
#if !defined( SW_MATERIAL_NONE )
    #if defined( MATERIAL_SURFACE_MODEL_LIT )
        #if defined( SW_MATERIAL_UNLIT ) || defined( SW_MATERIAL_EMISSIVE ) || ( defined( SW_MATERIAL_CUSTOM_LIGHTING ) && !defined( SW_MATERIAL_CUSTOM_SHADING ) )
            #error "surfaceModel Lit needs SW_MATERIAL_DEFAULT_LIGHTING, or SW_MATERIAL_CUSTOM_LIGHTING with SW_MATERIAL_CUSTOM_SHADING (no SW_MATERIAL_EMISSIVE - that is surfaceModel Emissive)"
        #endif
    #elif defined( MATERIAL_SURFACE_MODEL_UNLIT )
        #if !defined( SW_MATERIAL_UNLIT )
            #error "surfaceModel Unlit needs the SW_MATERIAL_UNLIT lighting hook"
        #endif
    #elif defined( MATERIAL_SURFACE_MODEL_EMISSIVE )
        #if !defined( SW_MATERIAL_DEFAULT_LIGHTING ) || !defined( SW_MATERIAL_EMISSIVE )
            #error "surfaceModel Emissive needs SW_MATERIAL_DEFAULT_LIGHTING with SW_MATERIAL_EMISSIVE (computeMaterialEmissive)"
        #endif
    #elif defined( MATERIAL_SURFACE_MODEL_TOON ) || defined( MATERIAL_SURFACE_MODEL_HAIR ) || defined( MATERIAL_SURFACE_MODEL_CUSTOMLIT )
        #if !defined( SW_MATERIAL_CUSTOM_LIGHTING ) || defined( SW_MATERIAL_CUSTOM_SHADING )
            #error "forward-only surfaceModel (Toon, Hair, CustomLit) needs SW_MATERIAL_CUSTOM_LIGHTING without SW_MATERIAL_CUSTOM_SHADING"
        #endif
    #endif
#endif

// ------------------------------------------------------------------------------
// 2) 사용자 보간 칸 — 기본이면 이 파일이 빈 `MaterialVaryings` 를 둔다(FXC · DXC DXIL · DXC SPIR-V 가 빈 구조체 · 중첩 구조체 보간 칸을 받는다, 확인함).
//    사용자 보간 칸 셰이더(SW_MATERIAL_CUSTOM_VARYINGS)는 같은 이름의 구조체를 직접 둔다 — 타입 별칭 매크로가 없다.
// ------------------------------------------------------------------------------
#if defined( SW_MATERIAL_DEFAULT_VARYINGS )
struct MaterialVaryings
{
};
#endif

#if defined( SW_MATERIAL_POSITION_ONLY )
typedef VertexPositionInput MaterialVertexInput; // 위치 스트림만 — 1 절
#else
typedef VertexInput MaterialVertexInput;
#endif

// ------------------------------------------------------------------------------
// 3) 문맥 — 훅이 읽는 값. 정점 문맥에는 입력 스트림 · 인스턴스 · 변형이 끝난 위치와 노멀이 있다.
// ------------------------------------------------------------------------------
struct VertexContext
{
    VertexInput  _input; ///< 입력 스트림 그대로(색 · UV · 탄젠트)
    InstanceData _instance;
    uint         _vertexID;
    float3       _localPosition; ///< 모프 · 스킨 · VAT 가 적용된 로컬 위치
    float3       _localNormal;
    float3       _worldPosition; ///< 뼈대가 만든 월드 위치(월드 위치 오프셋을 더하기 전)
    float3       _worldNormal;
    float4       _clipPosition; ///< 월드 위치 오프셋 · 외곽선이 반영된 최종 클립 위치. **사용자 보간 칸 훅에서만 채워진다**(다른 훅에서는 0). 읽기만 한다 — 위치는 뼈대가 만든다
    float4x4     _viewProj;     ///< 이 인스턴스를 그리는 뷰-투영(View::getInstanceViewProjection). 타일을 묶어 그리는 그림자 패스는 인스턴스마다 타일이 다르다
    /// 환경 시간(초 — 바람). 위치 오프셋 훅은 시간을 이 칸으로 읽는다. 보통은 g_MaterialGlobalEnvironment.w 이고, 화면 속도의 지난 위치를 다시 풀 때는
    /// 지난 프레임 시간(g_PrevEnvironmentTime)이다. 전역을 직접 읽으면 지난 위치가 이번 시각의 오프셋을 받아 흔들림이 속도에서 빠진다
    float _environmentTime;
#if defined( SW_MATERIAL_READ_IN_VERTEX )
    MaterialData _material; ///< 머티리얼을 정점에서 읽는 셰이더에만 있다
#endif

    // 정점 진입점의 단계(material_shader_main.hlsli). 패스 · 기능 스위치마다 다른 정의를 파일 수준 `#if` 가 고른다 — 진입점 본문에는 `#if` 가 없다.
    void          load( MaterialVertexInput input, uint instanceSlot, uint vertexID, out float4 outWorldPosition ); // 입력 · 인스턴스 · 변형 정점으로 문맥을 채운다(두 VSMain 이 함께 쓴다)
    void          readMaterial();                                                                                   // 정점에서 읽는 셰이더만 읽는다
    float4        applyWorldPositionOffset( float4 worldPosition );                                                 // 위치 오프셋 훅(MATERIAL_VERTEX_DEFORM)
    static float4 computePreviousWorldPosition( VertexContext context, uint instanceSlot );                         // 화면 속도의 지난 월드 위치(지난 행렬 · 정점 · 시간으로 훅을 다시 푼다)
    float4        computeClipPosition( inout float4 inoutWorldPosition );                                           // 오프셋 · 외곽선을 더하고 클립 위치를 만든다
    static float4 excludeFromDepthPass( float4 clipPosition );                                                      // 깊이 패스에서 그리지 않을 배치(그림자를 끈 머티리얼)를 뺀다
};

#if defined( SW_PASS_MESH_OUTLINE )
/** @brief 외곽선 훅의 결과 — 월드 위치에 더할 오프셋과, 클립 위치를 만든 뒤 xy 에 더할 오프셋(화면 두께). 훅은 위치를 직접 만들지 못하고 오프셋만 준다. */
struct OutlineOffset
{
    float3 _worldOffset;
    float2 _clipOffset;
};
#endif

/** @brief 정점 → 픽셀 보간 칸. 모든 패스가 같은 칸을 쓴다(훅이 패스마다 다른 문맥을 받지 않게). 위치는 뼈대 한 곳이 만든다. */
struct MaterialInterpolants
{
#if defined( SW_MATERIAL_PIXEL_DEPTH_SEMANTIC_CONSERVATIVE )
    // 보수적 깊이를 내는 픽셀 단계는 위치 입력이 centroid 여야 한다(D3D 의 바이트코드 검사가 거절한다 — FXC X8000 · DXC validation).
    linear noperspective centroid float4 _position : SV_POSITION;
#else
    float4 _position : SV_POSITION;
#endif
#if !defined( SW_MATERIAL_DEPTH_ONLY )
    float4 _color         : COLOR;
    float2 _uv            : TEXCOORD0;
    float3 _normal        : TEXCOORD1;
    float3 _worldPosition : TEXCOORD2;
    #if defined( SW_MATERIAL_USES_TANGENT )
    float4 _tangent : TEXCOORD3; // xyz 월드 탄젠트 · w 바이탄젠트 부호(정점 탄젠트 그대로)
    #endif
    // x 머티리얼 원소(픽셀에서 머티리얼을 읽는 셰이더만, 나머지는 0), y 받는 쪽 조명 채널 비트(InstanceData::getLightingChannels).
    // 두 값을 한 칸에 묶는다 — 칸(location)을 하나 더 쓰면 모바일 하한(정점 출력 16 칸)에 닿는 셰이더가 있다.
    nointerpolation uint2 _instanceWords : TEXCOORD4;
    MaterialVaryings      _user; // 사용자 보간 칸(시맨틱은 사용자 구조체가 정한다)
    #if SW_WRITES_VELOCITY
    float4 _velocityClip     : TEXCOORD5; // 이번 클립 위치(화면 속도의 이번 자리 — SV_POSITION 은 픽셀 단계에서 화면 좌표라 따로 넘긴다)
    float4 _velocityPrevClip : TEXCOORD6; // 지난 클립 위치(VertexContext::computePreviousWorldPosition · g_PrevViewProj)
    #endif
    #if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET ) && defined( SW_PASS_SHADOW )
    // 그림자 패스의 뷰-투영은 인스턴스마다 타일이 달라(VertexContext::_viewProj) 픽셀 단계가 상수로 읽지 못한다 — 클립 z · w 를 구할 두 열만 넘긴다.
    // 다른 패스는 g_ViewProj 를 읽는다(computeClipDepth). 본 패스는 칸이 모자라 넘기지 않는다(모바일 하한 16 칸).
    nointerpolation float4 _depthClipZ : DEPTHCLIPZ;
    nointerpolation float4 _depthClipW : DEPTHCLIPW;
    #endif
#endif
    SW_APPEARANCE_VARYING   // 등장 디더 변형만 등장 비율을 넘긴다(binding.hlsli 8-1)
        SW_LODDEBUG_VARYING // 보기 모드 LODLevel · LODFade 만 가시 항목을 넘긴다(binding.hlsli 보기 모드 절)

        // 정점 진입점이 칸을 채우는 단계와 픽셀 진입점의 본문(material_shader_main.hlsli). 패스 · 기능 스위치에 맞는 정의만 있다.
        void
                  storeVaryings( VertexContext context, float4 vertexWorldPosition, float4 vertexClipPosition );
    void          storeTangent( VertexContext context );
    void          storeMaterialIndex( VertexContext context );
    void          storeUserVaryings( VertexContext context, float4 vertexClipPosition );
    void          storeVelocity( VertexContext context, uint instanceSlot, float4 vertexClipPosition ); // 화면 속도의 이번 · 지난 클립 위치
    void          storePixelDepthColumns( VertexContext context );                                      // 그림자 패스의 픽셀 깊이 오프셋 셰이더만 뷰-투영의 z · w 열을 넘긴다(아니면 아무것도 하지 않는다)
    float2        computeSurfaceVelocity();                                                             // 픽셀 단계 — 보간한 두 위치로 구한 화면 속도(PixelContext::_surfaceVelocity)
    float2        computeClipDepth( float4 worldVector );                                               // 픽셀 단계 — 월드 벡터의 클립 z · w(픽셀 깊이 오프셋 셰이더에만 정의가 있다)
    SurfaceOutput shadePixel( bool bFrontFace, out float outPixelDepth );                               // 본 패스 · G버퍼. 픽셀 깊이는 픽셀 깊이 오프셋 셰이더의 진입점만 낸다
    void          shadeDepthPixel( bool bFrontFace, out float outPixelDepth );                          // 깊이 패스
};

/**
 * @brief 표면 훅의 결과 — 알베도 · 노멀 · 거칠기 · 금속도(보기 모드 Roughness · Metallic 과 G버퍼 머티리얼 칸이 읽는다).
 * @details 알파 컷오프 머티리얼(MATERIAL_ALPHA_CUTOFF)은 `alphaCutoff` 도 채운다 — 깊이 패스와 본 패스가 같은 값으로 오린다(뼈대가 clip 한다).
 *          가림 셰이더(SW_MATERIAL_OCCLUSION)는 `occlusion` 도 채운다 — 포워드는 SurfaceBRDF::_occlusion, G버퍼는 머티리얼 칸 a 로 간다.
 *          픽셀 깊이 오프셋 셰이더(SW_MATERIAL_PIXEL_DEPTH_OFFSET)는 `pixelDepthOffset` 도 채운다 — 뼈대가 깊이와 조명 자리를 옮긴다(PixelContext::applyPixelDepthOffset).
 */
struct MaterialSurface
{
    float4 _albedo;
    float3 _normal;
    float  _roughness;
    float  _metallic;
#if defined( MATERIAL_ALPHA_CUTOFF )
    float _alphaCutoff;
#endif
#if defined( SW_MATERIAL_OCCLUSION )
    float _occlusion;
#endif
#if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET )
    float3 _pixelDepthOffset; // 지오메트리(보간한 월드 위치)에서 표면까지의 월드 오프셋(눈에서 멀어지는 쪽)
#endif

    void  setAlphaCutoff( float cutoff );       // 알파 컷오프 머티리얼만 컷오프를 싣는다(아니면 아무것도 하지 않는다)
    void  applyAlphaCutoff();                   // 알파 컷오프 머티리얼만 오린다(아니면 아무것도 하지 않는다)
    void  setPixelDepthOffset( float3 offset ); // 픽셀 깊이 오프셋 셰이더만 싣는다(아니면 아무것도 하지 않는다)
    void  setOcclusion( float occlusion );      // 가림 셰이더만 싣는다(아니면 아무것도 하지 않는다)
    float getOcclusion();                       // 가림 셰이더가 실은 값, 아니면 1
    void  applyDBuffer( float2 pixelPosition ); // DBuffer 데칼을 받는 패스(G버퍼 · 포워드 불투명)만 섞는다(아니면 아무것도 하지 않는다 — material_shader_main.hlsli)
    void  applyWeather( float3 worldPosition ); // 날씨(젖음 · 눈)를 받는 표면만 얹는다(받지 않는 조합은 material_shader_main.hlsli)
    void  applySpecularAntiAliasing();          // 노멀의 화면 미분으로 거칠기를 올린다(픽셀 단계 본 패스 · G버퍼만 부른다 — material_shader_main.hlsli)
};

#if defined( SW_MATERIAL_OCCLUSION )
void MaterialSurface::setOcclusion( float occlusion )
{
    _occlusion = saturate( occlusion );
}
float MaterialSurface::getOcclusion()
{
    return _occlusion;
}
#else
void MaterialSurface::setOcclusion( float occlusion )
{
}
float MaterialSurface::getOcclusion()
{
    return 1.0f;
}
#endif

#if defined( MATERIAL_ALPHA_CUTOFF )
/** @brief 알파 컷오프 머티리얼 — 표면 훅이 컷오프를 싣는다. */
void MaterialSurface::setAlphaCutoff( float cutoff )
{
    _alphaCutoff = cutoff;
}
#else
void MaterialSurface::setAlphaCutoff( float cutoff )
{
}
#endif

#if defined( SW_MATERIAL_PIXEL_DEPTH_OFFSET )
/** @brief 픽셀 깊이 오프셋 셰이더 — 표면 훅이 지오메트리에서 표면까지의 월드 오프셋을 싣는다. */
void MaterialSurface::setPixelDepthOffset( float3 offset )
{
    _pixelDepthOffset = offset;
}
#else
void MaterialSurface::setPixelDepthOffset( float3 offset )
{
}
#endif

/** @brief 픽셀 문맥 — 보간된 값과 머티리얼. 양면 머티리얼(MATERIAL_TWO_SIDED)의 뒷면은 `normal` 이 이미 뒤집혀 있다. */
struct PixelContext
{
    float4 _position; ///< SV_POSITION(화면 픽셀 좌표 · 깊이)
    float4 _color;    ///< 정점 색
    float2 _uv;
    float3 _normal; ///< 정규화한 월드 노멀
    float3 _worldPosition;
#if defined( SW_MATERIAL_USES_TANGENT )
    float4 _tangent;
#endif
    MaterialVaryings _user;
#if !defined( SW_MATERIAL_READ_IN_VERTEX ) && !defined( SW_MATERIAL_NONE )
    MaterialData _material; ///< 머티리얼을 픽셀에서 읽는 셰이더에만 있다
#endif
    uint   _lightingChannels; ///< 이 인스턴스의 조명 채널 비트. 조명 고리(LightCursor)와 G버퍼(SurfaceShading)가 받는 쪽 조명 채널로 넘긴다
    float2 _surfaceVelocity;  ///< 화면 속도(속도를 쓰지 않는 패스는 0). storeSurface 가 SurfaceShading::_velocity 로 넘긴다
    uint   _lodEntry;         ///< 보기 모드 LODLevel · LODFade 의 가시 항목(SW_LODDEBUG_READ). storeSurface 가 SurfaceShading::_lodEntry 로 넘긴다

    static PixelContext make( MaterialInterpolants input, bool bFrontFace );
    void                fillPixelValues( inout SurfaceShading inoutShading ); // 픽셀 값(화면 속도 · LOD 항목)을 출력에 실을 셰이딩 값에 옮긴다
    static float3       faceNormal( float3 normal, bool bFrontFace );         // 양면 머티리얼의 뒷면은 노멀을 뒤집는다
    void                copyTangent( MaterialInterpolants input );
    void                readMaterial( MaterialInterpolants input );                                   // 픽셀에서 읽는 셰이더만 읽는다
    float               applyPixelDepthOffset( MaterialSurface surface, MaterialInterpolants input ); // 표면이 실은 오프셋만큼 _worldPosition 을 옮기고 그 자리의 깊이를 낸다(픽셀 깊이 오프셋 셰이더가 아니면 옮기지 않고 래스터 깊이)
    void                addEmissive( inout float3 inoutLit );                                         // SW_MATERIAL_EMISSIVE 의 단계(포워드 빛 · G버퍼 셰이딩 값)
    static uint         getShadingModel();                                                            // G버퍼에 적을 셰이딩 모델 번호
    SurfaceShading      makeShading( MaterialSurface surface );                                       // G버퍼에 적을 셰이딩 값(SW_MATERIAL_CUSTOM_SHADING 이면 훅)
    float4              computeSelectedLighting( MaterialSurface surface );                           // 조명 훅의 선택(훅 정의 · 기본 PBR · 조명 없음)을 푼다
    SurfaceOutput       storeSurface( MaterialSurface surface );                                      // 패스가 원하는 출력(포워드 색 · G버퍼 셋)으로 낸다
    float3              computeMappedNormal( uint normalMap, float normalScale, float2 uv );          // 노멀 맵을 얹은 노멀(정점 탄젠트가 없는 변형은 노멀 그대로)
};

// 노멀 맵은 정점 탄젠트가 있는 변형(SW_MATERIAL_USES_TANGENT)만 읽는다. 깊이 · 그림자 패스처럼 탄젠트를 넘기지 않는 변형은 맵을 읽지 않는다.
#if defined( SW_MATERIAL_USES_TANGENT )
float3 PixelContext::computeMappedNormal( uint normalMap, float normalScale, float2 uv )
{
    return applyNormalMap( normalMap, normalScale, uv, _normal, _tangent );
}
#else
float3 PixelContext::computeMappedNormal( uint normalMap, float normalScale, float2 uv )
{
    return _normal;
}
#endif

#endif // SW_ENGINE_MATERIALSHADER_HLSLI
