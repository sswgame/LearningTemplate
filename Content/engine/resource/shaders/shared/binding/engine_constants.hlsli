/**
 * engine_constants.hlsli — 엔진 상수 버퍼(FrameCB · ViewCB · PassCB) 칸의 **유일한 정본**. HLSL 과 C++ 가 같은 파일을 include 한다.
 *
 * 한 줄이 칸 하나다: X( 형식, 이름 ). 목록 하나가 버퍼 하나이고, 칸이 드는 버퍼는 그 줄이 적힌 목록이 정한다(FrameCB 에는 전역 머티리얼 값의 두 목록이 뒤에 붙는다). 여기서 나오는 것 —
 *   HLSL 그 버퍼의 필드 `형식 g_<이름>`(binding.hlsli 1 절)
 *   C++  열거 `EngineConstant`(열거자 = 이름, 차례는 Frame → View → Pass 목록의 줄 차례) · 이름과 버퍼의 표 `shaderslot::kEngineConstants`(ShaderBindingSlots.h)
 * 칸을 더할 때는 C++ 가 그 값을 쓰는 때에 맞는 목록에 한 줄을 더한다: 프레임 시드(FrameRenderer::updateEngineConstants)만 쓰면 Frame, 뷰 시드(FrameRecorder::applyView*)만 쓰면 View,
 * 패스 기록 중에 고쳐 쓰면 Pass 다. View · Frame 버퍼는 뷰 · 프레임마다 한 번만 올라가므로 패스가 고쳐 쓰는 값을 거기 두면 반영되지 않는다(개발 구성의 바인더가 바이트를 견줘 알린다).
 * 드로우마다 바뀌는 값은 상수 버퍼가 아니라 루트 상수 · 인스턴스 버퍼에 둔다(binding.hlsli 2 · 3 절).
 *
 * 번호가 붙은 칸(SkyLightAmbient0..6 · MaterialGlobalFoliageInfluencer0..3 · ShadowCascade0..3 · GradeWhiteBalance0..2 · 그레이딩 범위)은 줄을 이어 적는다. C++ 가 첫 열거자와 서수로
 * 고른다(EngineConstantNames::get( first, offset )). 배열로 선언하지 않는 까닭: C++ 가 리플렉션 이름으로 채우는데 배열 멤버의 이름이 백엔드마다 다르다(GL 은 `[0]` 이 붙는다).
 * 엔진 텍스처 번호 칸(`g_<역할>Index`)은 engine_texture_roles.hlsli 가, 구조 버퍼 번호 칸(`g_Sw<이름>Index`)은 engine_structured_buffers.hlsli 가 펴고 여기 없다.
 *
 * FXC 는 함수형 매크로의 이름을 다른 매크로의 몸통 안에서 넘기지 못한다(X1516). 이 목록은 쓰는 자리의 소스에서 바로 부른다.
 */
#ifndef SW_ENGINE_CONSTANTS_HLSLI
#define SW_ENGINE_CONSTANTS_HLSLI

// 목록은 서식기에서 뺀다. 서식기는 가장 긴 줄에 맞춰 모든 줄의 줄 이음을 다시 밀어, 한 줄을 더해도 목록 전체가 바뀐다(갈래마다 한 줄씩 더하면 병합이 충돌한다).
// clang-format off

// FrameCB — b4. 프레임 시드가 프레임마다 한 번 채우고 모든 뷰 · 패스가 같은 버퍼를 읽는다(유니티 UnityPerFrame 자리).
#define SW_ENGINE_FRAME_CONSTANTS( X ) \
    X( float4, KeyLightDirIntensity ) \
    X( float4, KeyLightColor ) \
    /* 하늘 그러데이션(스카이 패스 sky.hlsl, C++ SkyGradient). 씬에 하늘이 없으면 스카이 패스가 돌지 않는다 */ \
    X( float4, SkyZenith )  /* 천정(rgb), w 지평선 지수 */ \
    X( float4, SkyHorizon ) /* 지평선(rgb) */ \
    X( float4, SkyGround )  /* 땅(rgb), w 세기 */ \
    /* 대기 산란 하늘(sky.hlsl, C++ SkyAtmosphere). 해 방향 · 색은 키 라이트 상수(g_KeyLightDirIntensity · g_KeyLightColor)에서 읽는다 */ \
    X( float4, SkyAtmosphereRayleigh ) /* 레일리 산란 계수(rgb 1/km), w 대기 모드 1 · 그러데이션 0 */ \
    X( float4, SkyAtmosphereMie )      /* 미 산란 계수(1/km), 미 규모 높이(km), 미 이방성, 해 복사휘도 배율 */ \
    X( float4, SkyAtmosphereGeometry ) /* 행성 반지름(km), 대기 두께(km), 눈 고도(km), 해 원반 각 반지름(rad) */ \
    /* 구름 층(sky.hlsl · volumetric_clouds.hlsl, C++ SkyClouds). 볼륨 구름의 층 · 걸음 칸 SkyCloudVolume 은 패스가 고쳐 써 PassCB 다 */ \
    X( float4, SkyCloudShape )   /* 덮는 비율, 층 고도(km), 노이즈 배율(1/km), 최대 불투명도 */ \
    X( float4, SkyCloudWind )    /* 바람 방향(xz 단위 벡터), 바람 속도(km/s), 경계 부드러움 */ \
    X( float4, SkyCloudColor )   /* 구름 색(rgb), 종류(0 없음 · 1 평면 · 2 볼륨) */ \
    X( float4, SkyCloudSun )     /* 해 복사휘도에 곱할 배율(rgb — 투과율 · 대기 모드의 해 배율), 산란 옥타브 수 */ \
    X( float4, SkyCloudAmbient ) /* 구름이 받는 하늘빛(rgb), 층 바닥에서 가리는 비율 */ \
    X( float4, SkyCloudGround )  /* 땅에서 반사해 올라오는 빛(rgb), 산란 옥타브마다 이어지는 몫 */ \
    /* 스카이 라이트(lighting.hlsli SkyLight, C++ SkyLightData — 하늘을 거칠기 단계마다 거른 환경광, 배치는 binding_slots.hlsli 8 절)가 g_SwLightProbes(t13)에서 차지한 자리: */ \
    /* 옥타헤드럴 한 변 텍셀 수, 거칠기 단계 수, 첫 원소 번호, 0. 씬에 하늘이 없으면 모두 0 이고 환경광은 앰비언트 색이다 */ \
    X( float4, SkyLight ) \
    /* 스카이 라이트의 확산 SH9 원소 일곱(C++ SH9Color::makeGPUElement). 씬에 하나라 픽셀마다 버퍼를 읽지 않는다(언리얼 SkyIrradianceEnvironmentMap · 유니티 unity_SHAr) */ \
    X( float4, SkyLightAmbient0 ) \
    X( float4, SkyLightAmbient1 ) \
    X( float4, SkyLightAmbient2 ) \
    X( float4, SkyLightAmbient3 ) \
    X( float4, SkyLightAmbient4 ) \
    X( float4, SkyLightAmbient5 ) \
    X( float4, SkyLightAmbient6 ) \
    /* 높이 · 거리 지수 안개(안개 패스 fog.hlsl, C++ FogSettings). 씬에 안개가 없으면 안개 패스가 돌지 않는다. 볼륨 안개 칸 FogVolumeParams 는 패스가 고쳐 써 PassCB 다 */ \
    X( float4, FogColorDensity ) /* 안개 색(rgb), 밀도 */ \
    X( float4, FogHeightParams ) /* 높이 감쇠, 기준 높이, 시작 거리, 최대 불투명도 */ \
    X( float4, FogInscatter )    /* 방향광 산란 색 × 세기(rgb), 지수 */ \
    /* 표면 변형 층의 창(C++ SurfaceDeformBinding::_params): 창 최소 x, 창 최소 z, 1 / 창 너비, 깊이 범위. z 가 0 이면 층이 없다. 텍스처는 엔진 칸 SurfaceDeform. */ \
    /* 지면 · 지형의 정점 셰이더와 그림자 패스가 같은 값을 읽는다 */ \
    X( float4, SurfaceDeformParams ) \
    /* 물 잔물결 층(C++ WaterRippleRenderer, water/water_ripple.hlsli). 텍스처는 엔진 칸 WaterRipple */ \
    X( float4, WaterRippleParams )  /* 창 최소 x, 창 최소 z, 1 / 창 너비, 켬 1. w 가 0 이면 층이 없고 물 셰이더가 읽지 않는다 */ \
    X( float4, WaterRippleControl ) /* 텍셀 크기(m), 0, 0, 0 */ \
    /* 비 가림 맵(C++ FrameRainOcclusion). 텍스처는 엔진 칸 RainOcclusion */ \
    X( float4x4, RainOcclusionViewProj ) /* 위에서 내려다본 정사영 뷰-투영 */ \
    X( float4, RainOcclusionParams )     /* 깊이 바이어스(NDC), 노멀 오프셋(m), 1 / 한 변, 켬 1. 맵이 없는 프레임은 w 가 0 이다 */ \
    /* 지난번 그린 프레임의 환경 시간(초, g_MaterialGlobalEnvironment.w 의 지난 값 — C++ MaterialGlobals::selectPreviousEnvironmentTime). */ \
    /* 화면 속도가 위치 오프셋 훅을 이 시간으로 한 번 더 푼다(VertexContext::computePreviousWorldPosition) */ \
    X( float, PreviousEnvironmentTime )

// 전역 머티리얼 값 — FrameCB 의 `float4 g_MaterialGlobal<이름>` 이다. 머티리얼마다 같은 값을 원소에 들지 않고 여기서 읽어, 값이 바뀌어도 머티리얼을 다시 패킹하지 않는다.
// 한 줄이 값 하나다: X( 이름 ). 여기서 C++ 열거 `MaterialGlobal`(값은 `MaterialGlobals::_arrValue`) · 엔진 상수 `EngineConstant::MaterialGlobal<이름>` · 셰이더 필드가 나오고,
// 프레임 시드(FrameRenderer::updateEngineConstants)가 열거를 돌며 쓴다. 값을 더할 때는 그 값을 대는 쪽에 맞는 목록에 한 줄을 더한다.

// 파라미터 묶음(*.matparams.xml)의 값이 `_global="<이름>"` 으로 먹이는 값 — 줄을 더하면 데이터가 적는 C++ 열거 `MaterialGlobalSlot` 에도 같은 차례로 열거자를 더한다
// (그 열거는 데이터 이름 검사가 읽어 목록으로 펴지 않는다. 빠뜨리면 MaterialGlobals.h 의 단언이 컴파일을 멈춘다). 엔진 기본 묶음
// (engine/materials/nature/weather.matparams.xml)이 줄마다 값을 하나씩 대야 한다(빠지면 MaterialParameterCollection::writeGlobals 가 알린다).
#define SW_MATERIAL_COLLECTION_GLOBALS( X ) \
    X( Weather ) /* x 젖음(0..1), y 웅덩이(0..1), z 눈(0..1), w 설선 높이(m) */ \
    X( Rain )    /* x 비 세기(0..1 — 웅덩이 빗방울 링), yzw 0(예비) */

// 씬이 프레임마다 모으는 값(C++ SceneEnvironmentSubsystem::collectMaterialGlobals).
#define SW_MATERIAL_SCENE_GLOBALS( X ) \
    X( Environment ) /* xyz 환경의 기준 시점(게임 카메라 위치 — 식생 거리 페이드), w 환경 시간(초 — 바람, 결정적 사진은 멈춘다) */ \
    X( Wind )        /* xy 바람 방향(xz), z 풍속(m/s), w 흔들림 세기(m) — 씬의 WindComponent. 없으면 0 */ \
    /* 시점에 가까운 식생을 눕히는 구 넷(xyz 중심, w 반지름 — 0 이면 빈 칸, C++ MaterialGlobals::getFoliageInfluencer). 모든 식생이 같은 넷을 읽는다(foliage.hlsl computeBend) */ \
    X( FoliageInfluencer0 ) \
    X( FoliageInfluencer1 ) \
    X( FoliageInfluencer2 ) \
    X( FoliageInfluencer3 )

// ViewCB — b3. 뷰 시드(C++ FrameRecorder::applyViewProjection · applyViewEngineConstants · applyViewShadowConstants)가 뷰마다 한 번 채운다.
// CCTV 같은 추가 뷰는 제 ViewCB 를 받는다(언리얼 View 유니폼 버퍼 · 유니티 UnityPerCamera 자리).
#define SW_ENGINE_VIEW_CONSTANTS( X ) \
    X( float4x4, ViewProj ) \
    /* 뷰-투영의 역행렬 — 디퍼드 조명이 깊이에서 월드 위치를 복원한다(G버퍼에 위치를 따로 두지 않아 첨부 하나를 아낀다. 언리얼도 깊이에서 복원한다). */ \
    /* 점광은 위치가 있어야 거리 감쇠를 계산하므로 이게 없으면 디퍼드에 점광을 넣을 수 없다 */ \
    X( float4x4, InvViewProj ) \
    /* 지난번 이 뷰를 그린 뷰-투영(지터 없음) — 모션 블러가 깊이로 복원한 월드 위치를 다시 투영해 화면 속도를 구한다(motion_blur.hlsl). 처음 · 컷 프레임은 g_ViewProj 와 같다 */ \
    X( float4x4, PreviousViewProj ) \
    /* 지난번 이 뷰를 그린 눈의 월드 위치(xyz, w 0). 처음 · 컷 프레임은 이번 눈이다 — 볼륨 안개가 지난 froxel 의 거리 조각을 찾는다(volumetric_fog.hlsl) */ \
    X( float4, PreviousViewPosition ) \
    /* 이번에 이 뷰를 그리는 눈의 월드 위치(xyz, w 0). 머티리얼 그래프의 CameraPosition 노드가 읽는다. 시선 방향은 직교 카메라 때문에 View::computeToView 로 구한다 */ \
    X( float4, ViewPosition ) \
    /* 이번 프레임의 TAA 투영 지터 — xy 는 NDC 오프셋(g_ViewProj · g_InvViewProj 에만 들었다, g_PreviousViewProj 에는 없다 — 화면 속도가 뺀다), */ \
    /* z 는 디더 문턱 오프셋(0 ~ 1, Appearance::clipDither), w 는 0. TAA 가 돌지 않는 뷰는 모두 0 이다(C++ TemporalJitterSequence) */ \
    X( float4, TemporalJitter ) \
    /* 머티리얼 텍스처의 밉 바이어스 — x = log2(렌더 높이 / 출력 높이)(배율 1 이면 0, 업스케일하면 음수, C++ FrameRecorder::computeTextureMipBias). */ \
    /* 픽셀 단계 머티리얼 샘플만 더한다(binding_texture.hlsli MaterialTexture::sampleIndexTexture) */ \
    X( float4, TextureMipBias ) \
    X( float4, ShadowParams ) \
    /* 방향광 캐스케이드(C++ ViewShadowData::_cascadeLayout) — x 수, y 칸 배율(1 = 아틀라스 전체, 0.5 = 사분면), z 경계 섞기 폭(캐스케이드 깊이 구간의 비율), */ \
    /* w 그림자 거리 끝에서 옅어지기 시작하는 뷰 깊이(m, 1e30 이면 옅어지지 않음). 칸 c 의 원점은 사분면 c 다(lighting.hlsli) */ \
    X( float4, ShadowCascadeLayout ) \
    /* 캐스케이드마다 (배율, 이동 x, 이동 y, 깊이 끝) — 기준 NDC(g_LightViewProj) xy 를 그 캐스케이드 NDC 로 옮긴다. 줄 수는 SW_SHADOW_CASCADE_MAX 다 */ \
    X( float4, ShadowCascade0 ) \
    X( float4, ShadowCascade1 ) \
    X( float4, ShadowCascade2 ) \
    X( float4, ShadowCascade3 ) \
    /* 그림자 필터(C++ ShadowFilter::makeShaderParams) — x 품질(SW_SHADOW_FILTER_*). PCF · PCSS: y 방향광 반그림자 배율(기준 볼륨 텍셀 / NDC 깊이 1), z · w 커널 반지름 상한 · 하한(텍셀). */ \
    /* 지수: y 깊이 구간(m), z 지수(1/m). 분산: y 깊이 구간(m), z 분산 하한(m²), w 빛 번짐 줄이기(0 ~ 1) */ \
    X( float4, ShadowFilter ) \
    X( float4, ContactShadowLights ) /* 접촉 그림자 채널 넷의 빛 원소 번호(C++ FrameShadowData::_contactShadowLights, -1 = 빈 채널) — 접촉 그림자 패스(contact_shadow.hlsl)만 읽는다 */ \
    X( float4, BloomParams )         /* 블룸(post_bloom.hlsli, C++ PostProcessSettings) — x 문턱, y 세기, z 무릎, w 피라미드 업 단계의 산란 */ \
    X( float4, CameraGrade )         /* 카메라별 색 보정(PostProcessSettings, post_grade.hlsli) — x 노출 배율(2^EV), y 채도, z 대비, w 비네트 세기 */ \
    /* 카메라별 화면 틀(post_grade.hlsli) — x 레터박스로 남길 가로/세로 비율(0 = 없음), y 지금 뷰의 가로/세로 비율, z 색각 보정 방식(color_vision.hlsli, 렌더 텍스처 뷰는 0) */ \
    X( float4, CameraFrame ) \
    /* 화면 출력(display_encode.hlsli, C++ FrameDisplayEncode) — x 톤 곡선 어깨(SDR 1, HDR 출력에 그리는 뷰는 최대 휘도 / 종이 흰색), y 톤 곡선 번호(C++ ToneCurve), */ \
    /* z 렌더 텍스처 뷰면 1(선형으로 쓴다), w 보기 모드가 고른 화면 버퍼(C++ RenderViewScreenBuffer, post_grade.hlsli kScreenBuffer*). 톤맵 · Present 패스만 읽는다 */ \
    X( float4, DisplayOutput ) \
    /* 컬러 그레이딩(post_grade.hlsli, C++ PostGradeConstants). 톤맵하는 패스만 읽는다. 화이트 밸런스 3x3 의 행 셋(xyz, _arrWhiteBalance) */ \
    X( float4, GradeWhiteBalance0 ) \
    X( float4, GradeWhiteBalance1 ) \
    X( float4, GradeWhiteBalance2 ) \
    /* 범위(그림자 · 중간 · 밝은 부분)마다 채도 · 대비 · 감마 · 게인 · 오프셋(rgb, 전역을 미리 합쳤다). PostGradeConstants::_arrRange 와 같은 차례다 */ \
    X( float4, GradeShadowsSaturation ) \
    X( float4, GradeShadowsContrast ) \
    X( float4, GradeShadowsGamma ) \
    X( float4, GradeShadowsGain ) \
    X( float4, GradeShadowsOffset ) \
    X( float4, GradeMidtonesSaturation ) \
    X( float4, GradeMidtonesContrast ) \
    X( float4, GradeMidtonesGamma ) \
    X( float4, GradeMidtonesGain ) \
    X( float4, GradeMidtonesOffset ) \
    X( float4, GradeHighlightsSaturation ) \
    X( float4, GradeHighlightsContrast ) \
    X( float4, GradeHighlightsGamma ) \
    X( float4, GradeHighlightsGain ) \
    X( float4, GradeHighlightsOffset ) \
    X( float4, GradeParams ) /* 그림자 끝 휘도, 밝은 부분 시작 휘도, 켬 1 · 끔 0, 0(PostGradeConstants::_params) */ \
    X( float4, GradeLUT )    /* LUT 한 변 N(0 이면 없음), LUT 세기, 0, 0(PostGradeConstants::_lut) */ \
    /* 렌즈 · 필름(post_grade.hlsli CameraGrade::applyLens · applyFilmGrain, C++ PostProcessSettings). 톤맵하는 패스만 읽는다 */ \
    X( float4, LensParams )  /* 색수차 세기, 색수차 시작 반경, 렌즈 왜곡, 선명화 */ \
    X( float4, GrainParams ) /* 필름 그레인 세기, 그레인 크기(px), 0, 0 */ \
    /* 블룸 렌즈(post_bloom.hlsli Bloom::computeLensFlare · applyDirt, C++ PostProcessSettings). 블룸을 더하는 패스만 읽는다 */ \
    X( float4, BloomLens ) /* 먼지 마스크 세기(마스크가 없으면 0), 플레어 세기, 고스트 간격, 헤일로 반지름 */ \
    X( float4, FlareTint ) /* 플레어 색(rgb), 플레어 문턱 */ \
    X( float4, SSRParams ) /* 화면 공간 반사(screen_space_reflection.hlsl, C++ PostProcessSettings) — 세기, 최대 거리(m), 두께(m), 최대 거칠기. ScreenSpaceReflection 패스만 읽는다 */ \
    /* 카메라별 피사계 심도(depth_of_field.hlsl) — x 초점 거리(m), y 착란원 반지름 배율(px, 반지름 = y · |1 - x / 깊이|), z 반지름 상한(px), w 켬 1 · 끔 0 */ \
    X( float4, CameraLens ) \
    /* 카메라 가림 구멍(C++ CameraComponent::setOcclusionHole) — xy 원 중심(뷰 사각형 UV), z 반지름 · w 가장자리 폭(화면 높이 비율). 반지름 0 이면 구멍이 없다(binding.hlsli 8-1 절) */ \
    X( float4, CameraOcclusionHole ) \
    X( float4, OutlineParams ) \
    /* 뷰 사각형(C++ FrameRendererUtil::makeViewRectConstants) — 첨부 풀 안에서 이 뷰가 그리는 구간(원점 0,0). 자동 렌더 배율은 풀을 다시 만들지 않고 이 구간만 줄인다(언리얼 ViewRect). */ \
    /* UV 변환은 PassTexture 한 곳이다(binding.hlsli 11-3 절) */ \
    X( float4, ViewRectScale ) /* xy 이번 사각형 / 풀 배율, zw 지난 프레임의 그 배율(TAA 히스토리) */ \
    X( float4, ViewRectSize )  /* xy 사각형 픽셀, zw 1 / 풀 픽셀 */ \
    /* 출력 해상도 공간(시간 업스케일 뒤 — C++ TransientAttachmentPool::getOutputWidth)의 사각형: xy 사각형 픽셀, zw 1 / 출력 풀 픽셀. 사각형 배율은 렌더 공간과 같다(g_ViewRectScale). */ \
    /* 업스케일하지 않으면 g_ViewRectSize 와 같다. TAA 기록(출력 공간)을 읽는 자리 · 출력 픽셀 단위를 쓰는 자리가 읽는다 */ \
    X( float4, OutputRectSize ) \
    /* 시간 업스케일(TAAU — taa.hlsl): x 업스케일하면 1 · 아니면 0, y 렌더 / 출력 배율(가로), zw 0. 0 이면 TAA 가 업스케일 없는 경로와 같은 값을 낸다 */ \
    X( float4, TemporalUpscale )

// PassCB — b0. 패스마다 올라가는 값이다(언리얼 패스 유니폼 버퍼 자리). 패스 기록 중에 고쳐 쓰는 칸은 모두 여기 둔다.
#define SW_ENGINE_PASS_CONSTANTS( X ) \
    X( float4x4, LightViewProj ) \
    /* 화면 공간 반사의 HZB(hzb.hlsli) — xy 지은 깊이 사각형 px, z 밉 수, w 0. ScreenSpaceReflection 패스만 읽는다(C++ FrameRecorder::executeScreenSpaceReflectionPass) */ \
    X( float4, ReflectionHZBParams ) \
    X( float4, OutlineColor ) /* 확장 패스가 빌려 패스마다 고쳐 쓴다(나머지 외곽선 칸 OutlineParams 는 ViewCB 다) */ \
    X( float4, SourceTexel )  /* xy = 1 / 원본(SourceColor 역할 입력) 크기, zw = 그 크기. 원본이 없는 패스는 프레임 크기 — 반해상도 첨부를 읽는 패스가 비켜 읽는 거리 */ \
    /* 볼륨 구름(volumetric_clouds.hlsl, C++ SkyClouds) — 층 두께(km), 소멸 계수(1/km), 기록 비율(기록이 없으면 0), 걸음 수. 나머지 구름 칸은 FrameCB 다 */ \
    X( float4, SkyCloudVolume ) \
    /* 시간 누적 표본(기록 첨부를 첫 출력으로 쓰는 패스마다, C++ FrameRecorder::bindOutputHistory) — 텍셀 안 자리 xy(텍셀 단위 ±0.5), 걸음 시작(0..1), 첨부 나눗수. */ \
    /* 기록을 버리면 0 번 표본부터 */ \
    X( float4, TemporalSample ) \
    /* 볼륨 안개(안개 패스 fog.hlsl) — 볼륨 안개 켬 1, 볼륨 거리, 산란 배율, 이방성. 켬은 이 뷰에서 froxel 패스가 돈 프레임만 1 이다(FrameRecorder::executeFogPass 가 고쳐 쓴다) */ \
    X( float4, FogVolumeParams ) \
    /* 볼륨 안개 froxel 패스(C++ FrameFog::makeTemporalParams) — 기록 비율(기록이 없으면 0), 방향광 그림자 표본 수(0 이면 읽지 않음), 지역 안개 볼륨 수, 연막 구멍 수 */ \
    X( float4, FogVolumeTemporal ) \
    /* 안개 진단 보기(C++ FrameFog::makeDebugParams) — x 보기(0 없음 · 1 비교 · 2 산란 단면 · 3 투과율 단면), y 단면 조각, z 비교 경계 uv.x. 안개 패스만 읽는다 */ \
    X( float4, FogDebugParams ) \
    X( uint, DecalCount )           /* 데칼 구조 버퍼 g_SwDecals(decal.hlsl)의 원소 수 — 범위 밖 원소를 막는다. 묶음의 첫 원소는 루트 상수 g_SwDrawFirst 다 */ \
    X( uint, DeferredTileCapacity ) /* 디퍼드 조명 타일 목록의 종류 하나 칸 수(deferred_lighting.hlsl VSTile — 타일 그리기만 쓴다) */ \
    /* 마스크 볼륨(binding_slots.hlsli 10 절 SW_MASK_*, mask_volume.hlsli MaskVolume::isMasked) */ \
    X( uint, SwMaskVolumeFirst ) /* 라이트 버퍼 안 첫 원소(그림자 타일 뒤, C++ GPULightBuffer::getMaskVolumeFirst) */ \
    X( uint, SwMaskVolumeCount ) /* 원소 수. 0 이면 읽지 않는다 */ \
    X( uint, Flags )             /* 패스 플래그(binding_slots.hlsli 9 절 SW_PASS_FLAG_*) */ \
    /* 엔진 구조 버퍼의 원소 수 — 셰이더가 그 밖을 읽지 않는다. 버퍼가 걸렸는지는 PassCB 의 번호 칸(g_Sw<이름>Index — engine_structured_buffers.hlsli)이 말한다 */ \
    X( uint, SwInstanceCount )              /* 인스턴스 버퍼 원소 수(DX12 루트 SRV 는 경계 검사가 없다, InstanceData::load) */ \
    X( uint, SwVisibleSlotCount )           /* 가시 인스턴스 ID 목록의 칸 수(가시 구간의 합 — LOD 그룹이 없으면 인스턴스 수, InstanceData::resolveID) */ \
    X( uint, SwVisiblePerSlot )             /* 컬링 슬롯 하나의 가시 목록 칸 수(C++ GPUCullLayout::_visiblePerSlot). 인스턴스 슬롯 ÷ 이 값이 그 인스턴스의 컬링 슬롯이다(그림자 패스의 타일 고르기) */ \
    X( uint, SwShadowTileCount )            /* 그림자 타일 표(g_SwShadowTiles)의 원소 수. 머티리얼 데이터 원소 수는 드로우 그룹마다 달라 루트 상수(g_SwMaterialCount)에 있다 */ \
    X( uint, SwMorphVertexCount )           /* 변형 정점 풀(g_SwMorphVertices)의 원소 수 */ \
    X( uint, SwSkinResultOffsetCount )      /* 스킨 칸 → 결과 시작 표(g_SwSkinResultOffsets)의 칸 수 */ \
    X( uint, SwSkinResultShift )            /* 스킨 결과의 이번 벌 이동(정점) — 스킨 구간은 두 벌이고 표의 시작은 앞 벌 기준이다(C++ GPUDeformPool::getSkinCurrentShift) */ \
    X( uint, SwSkinPreviousShift )          /* 지난 프레임 스킨 결과가 든 벌의 이동(정점). kInvalidIndex 면 기록이 없다(배치가 바뀐 프레임) — 화면 속도의 지난 위치가 이번 위치다 */ \
    X( uint, SwPreviousInstanceWorldCount ) /* 지난 월드 행렬 버퍼(g_SwPreviousInstanceWorlds)의 원소 수(인스턴스 수) */ \
    X( uint, SwLightCount )                 /* 씬 라이트 버퍼의 빛 원소 수. 0 이면 빛 없음 — 앰비언트만 받는다 */ \
    X( uint, SwLightElementCount )          /* 씬 라이트 버퍼의 전체 원소 수(빛 + 뒤에 붙은 그림자 타일 원소, LightBuffer::loadElement) */ \
    X( uint, SwLightGridBase )              /* 지금 뷰의 라이트 그리드 첫 단어(g_SwLightGrid 안). kInvalidIndex 면 그리드 없이 목록 전체를 돈다(gv_lightCulling 0) */ \
    X( uint, SwLightGridWordCount )         /* 라이트 그리드 버퍼의 단어 수(LightGrid::loadWord) */ \
    X( uint, SwLightProbeElementCount )     /* 라이트 프로브 버퍼의 원소(float4) 수(LightProbe::readElement) */ \
    X( uint, SwBatchCount )                 /* 씬 배치 표(g_SwBatches)의 원소 수 */ \
    X( uint, SwVertexAnimationCount )       /* 정점 애니메이션(VAT) 표(g_SwVertexAnimation)의 단어(uint32) 수 */ \
    X( float, SwVertexAnimationTime )       /* VAT 시계(초) — 게임 스레드의 군중 시계를 EngineConfig _shaderTimeRollover 주기로 접은 값(인스턴스 위상도 같은 접힌 시계로 잰다) */ \
    X( float, SwMaterialTime )              /* 머티리얼 애니메이션 시계(초, 툰 UV 애니메이션) — VAT 시계와 같은 값이지만 VAT 표가 없어도 늘 걸린다 */ \
    X( uint, VirtualShadowElement )         /* g_SwLights 의 빛 뒤에서 가상 그림자 머리 원소의 자리 + 1. 0 이면 끔(lighting.hlsli Shadow::sampleVirtualPages) */

// clang-format on

#endif // SW_ENGINE_CONSTANTS_HLSLI
