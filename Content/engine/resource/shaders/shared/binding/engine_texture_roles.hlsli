/**
 * engine_texture_roles.hlsli — 엔진 텍스처 역할의 **유일한 정본**. HLSL 과 C++ 가 같은 파일을 include 한다.
 *
 * 한 줄이 역할 하나다: X( 역할, 칸 ). 여기서 나오는 것 —
 *   C++  열거 `EngineTextureRole`(열거자 = 역할, 값 = 칸 - SW_SLOT_ENGINE_TEX0) · 칸 이름 표(ShaderBindingSlots.h)
 *   HLSL PassCB 의 `uint g_<역할>Index`(binding.hlsli) · 에뮬 칸 상수 `SW_EMU_SLOT_<역할>` · 텍스처 선언 `g_SwEngineTex<역할>` · 칸 분기(binding_texture.hlsli)
 * 역할을 더할 때는 끝에 한 줄을 더한다. 칸은 `register( t# )` 와 `case` 에 토큰으로 붙으므로 매크로 · 식이 아니라 십진 숫자이고 빈틈없이 잇는다(ShaderBindingSlots.h 가 확인한다).
 *
 * 에뮬 백엔드(DX11 · GL · WebGPU)는 **역할 하나가 칸 하나**다. 칸을 나눠 쓰면 한 패스가 같은 칸의 두 역할을 함께 읽을 때 하나가 빠지고, 선언 밖에서 거는 텍스처(쿠키 · 노출)는
 * 로드 검증으로도 막을 수 없었다. 칸 번호는 논리 번호라 단계 한도(DX11 128 · GL 32 · WebGPU 16)와 무관하다 — 한도는 셰이더 하나가 실제로 읽는 수에 걸리고 쿠킹이 센다.
 * DX12 · Vulkan 은 bindless 라 칸을 쓰지 않는다(PassCB 의 번호만 읽는다).
 *
 * FXC 는 함수형 매크로의 이름을 다른 매크로의 몸통 안에서 넘기지 못한다(X1516). 이 목록은 쓰는 자리의 소스에서 바로 부른다.
 */
#ifndef SW_ENGINE_TEXTUREROLES_HLSLI
#define SW_ENGINE_TEXTUREROLES_HLSLI

#define SW_ENGINE_TEXTURE_ROLES( X )                                                                                                                                                                                 \
    X( ShadowMap, 32 )            /* 그림자 깊이 */                                                                                                                                                                  \
    X( SourceColor, 33 )          /* 패스가 가공할 컬러(직전 패스의 출력) */                                                                                                                                         \
    X( GBufferAlbedo, 34 )        /* G버퍼 알베도 */                                                                                                                                                                 \
    X( AmbientOcclusion, 35 )     /* SSAO 결과(AOColor). 없으면 kInvalidIndex — AO 1 */                                                                                                                              \
    X( SceneColorCopy, 36 )       /* 반투명 앞에 떠 둔 장면 색 사본 — 반투명 패스가 선언했을 때만(water.hlsl 굴절) */                                                                                                \
    X( SceneDepthCopy, 37 )       /* 반투명 앞에 떠 둔 장면 깊이 사본(R32 실수) — 반투명 패스가 선언했을 때만(water.hlsl 두께) */                                                                                    \
    X( GBufferNormal, 38 )        /* G버퍼 노멀 */                                                                                                                                                                   \
    X( BloomBright, 39 )          /* 반해상도 블룸 밝은 부분(BloomDownsample 출력). 없으면 원본에서 직접 구한다 */                                                                                                   \
    X( SceneDepth, 40 )           /* 씬 깊이 */                                                                                                                                                                      \
    X( GBufferMaterial, 41 )      /* G버퍼 머티리얼 칸(금속도 · 거칠기) — 디퍼드 조명(PassTexture::loadGbufferMaterial) */                                                                                           \
    X( LightCookieAtlas, 42 )     /* 빛 쿠키 아틀라스(2D · 3D 빛 공용) — 쿠키를 쓴 빛이 있는 프레임에만 */                                                                                                           \
    X( AutoExposure, 43 )         /* 자동 노출의 이번 EV(1x1 R32) — 톤맵하는 패스에만(post_grade.hlsli). 없으면 EV 0 */                                                                                              \
    X( Velocity, 44 )             /* 화면 속도(SceneVelocity, R16G16 실수) — TAA · 모션 블러가 선언했을 때만 */                                                                                                      \
    X( Distortion, 45 )           /* 화면 왜곡 오프셋(SceneDistortion, R16G16 실수) — 왜곡 적용 패스가 선언했을 때만 */                                                                                              \
    X( ColorGradingLUT, 46 )      /* 컬러 그레이딩 LUT(가로 N² × 세로 N 띠, PostProcessSettings::_colorGradingLUT) — 톤맵하는 패스에, 읽힌 LUT 가 있는 뷰만 */                                                       \
    X( BloomDirtMask, 47 )        /* 블룸 먼지 마스크(PostProcessSettings::_bloomDirtMask) — 블룸을 더하는 패스에, 읽힌 마스크가 있는 뷰만 */                                                                        \
    X( ContactShadow, 48 )        /* 접촉 그림자 마스크(ContactShadow 패스 출력, 채널 넷 = 빛 넷) — 조명 · 포워드 불투명이 선언했을 때만. 없으면 1(가림 없음) */                                                     \
    X( GBufferCustomData, 49 )    /* G버퍼 사용자 칸(셰이딩 모델 번호마다의 값) — 디퍼드 조명(PassTexture::sampleGbufferCustomData) */                                                                               \
    X( SurfaceDeform, 50 )        /* 표면 변형 층의 높이 텍스처(SurfaceDeformSubsystem, 창은 g_SurfaceDeformParams) — 씬 지오메트리 패스에, 찍은 적이 있는 씬만. 지면 · 지형은 정점 단계, 물은 픽셀 단계가 읽는다 */ \
    X( LocalShadowMap, 51 )       /* 점광 · 스폿 그림자 아틀라스(방향광 ShadowMap 과 다른 텍스처 — 감사 RN-4). 그림자 캐시 복원 드로우 동안은 캐시 층 */                                                             \
    X( ColorGradingLUTBlend, 52 ) /* 겹친 볼륨이 섞는 둘째 컬러 그레이딩 LUT(PostProcessSettings::_colorGradingLUTBlend) — 톤맵하는 패스에, 두 LUT 가 다 읽힌 뷰만 */                                                \
    X( VelocityNeighborMax, 53 )  /* 모션 블러 이웃 최대 속도(MotionBlurNeighborMax 출력, 16² 픽셀 타일) — 모션 블러가 선언했을 때만 */                                                                              \
    X( DBufferA, 54 )             /* DBuffer 데칼 색(rgb 덮인 색, a 남은 비율, Decal 패스 출력). 베이스 패스(G버퍼 · 포워드 불투명)가 선언했고 이번 뷰에 데칼이 있을 때만 */                                         \
    X( DBufferB, 55 )             /* DBuffer 데칼 노멀(rgb 덮인 월드 노멀 × 0.5 + 0.5, a 남은 비율) */                                                                                                               \
    X( DBufferC, 56 )             /* DBuffer 데칼 거칠기 · 금속도(r · g 덮인 값, a 남은 비율) */                                                                                                                     \
    X( SkyClouds, 57 )            /* 볼륨 구름(VolumetricClouds 출력, 저해상도, 산란 rgb · 불투명도 a). 스카이 패스가 선언했고 이번 뷰에 볼륨 구름이 있을 때만 */                                                    \
    X( RainOcclusion, 58 )        /* 비 가림 맵의 깊이(FrameRainOcclusion) — 젖는 표면(지형 · 환경 표면 · 변형 지면 · 물)이 읽는다. 씬이 켜고 날씨가 있는 프레임만 */                                                \
    X( SkyTransmittance, 59 )     /* 대기 전달률 LUT(SkyTransmittanceLUT 패스 출력) — 다중 산란 · 하늘 보기 · 공중 원근 LUT 패스와 스카이 패스(해 원반 · 평면 구름)가 읽는다. 대기 모드인 뷰만 */                    \
    X( SkyView, 60 )              /* 하늘 보기 LUT(SkyViewLUT 패스 출력, 해 방위 기준 위도 · 경도) — 스카이 패스가 읽는다. 대기 모드인 뷰만 */                                                                       \
    X( SkyAerialPerspective, 61 ) /* 공중 원근 LUT(SkyAerialPerspective 패스 출력, 깊이 조각을 가로로 이은 2D) — 안개 패스가 읽는다. 대기 모드인 뷰만 */                                                             \
    X( CloudShadow, 62 )          /* 구름 그림자 맵(CloudShadow 패스 출력, 해 쪽 전달률) — 조명 · 포워드 불투명이 방향광에 곱한다. 볼륨 구름이 있고 gv_cloudShadows 가 켠 뷰만 */                                    \
    X( FogVolume, 63 )            /* 볼륨 안개의 누적 froxel(VolumetricFogIntegrate 출력) — 안개 패스가 선언했고 이번 뷰에 볼륨 안개 패스가 돌았을 때만 */                                                           \
    X( WaterRipple, 64 )          /* 물 잔물결 층의 상태(WaterRippleRenderer — 높이 m · 수직 속도 · 거품) — 물 픽셀이 읽는다. 항적이 남은 프레임만 */                                                                \
    X( ShadowMoment, 65 )         /* 방향광 그림자의 모멘트 맵(ShadowMoment 패스 출력, RG32F) — 걸렸으면 조명이 깊이(ShadowMap) 대신 읽는다. gv_shadowFilter 가 지수 · 분산일 때만 */                                \
    X( VirtualShadowPool, 66 )    /* 방향광 가상 그림자의 페이지 풀(FrameVirtualShadow, 깊이) — 조명이 페이지 표로 칸을 골라 읽는다. 페이지가 있는 프레임만. 단계 한도가 모자란 웹은 읽지 않는다 */

#endif // SW_ENGINE_TEXTUREROLES_HLSLI
