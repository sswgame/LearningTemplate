/**
 * @file ShaderBindingSlots.h
 * @brief 셰이더 바인딩 계약의 C++ 쪽입니다. `Content/engine/shaders/binding_slots.hlsli` 를 그대로 include 합니다.
 * @details 번호는 이 파일에 없다. HLSL 과 C++ 가 같은 파일을 읽으므로 "수동 동기" 가 없다.
 *          백엔드 4개는 여기 constexpr 로만 바인딩 위치를 정하고, ShaderBindingValidatorIssue 가 쿠킹된 바이너리의
 *          리플렉션을 이 값과 대조한다(런타임 로드 시와 테스트).
 *
 *          모델은 언리얼 GPUScene 방식이다. 셰이더 선언은 네 백엔드에서 같고(register b#/t#/u#), 드로우별 데이터는
 *          바인딩이 아니라 버퍼(인스턴스 t4, 머티리얼 t5)에서 인덱스로 읽는다. 백엔드는 리플렉션이 준 슬롯을
 *          각자의 방식으로 바인딩한다. DX12 는 루트 CBV 와 디스크립터 테이블, Vulkan 은 세트 0 의 시프트된 binding,
 *          DX11 과 GL 은 슬롯이다. 텍스처만 DX12 와 Vulkan 이 무제한 배열(`bindless::`)이고 DX11 과 GL 은 고정 슬롯이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "batch_data.hlsli"
#include "binding_slots.hlsli"
#include "canvas_quad.hlsli"
#include "decal_data.hlsli"
#include "instance_data.hlsli"
#include "lens_flare_sprite.hlsli"
#include "light_data.hlsli"
#include "local_fog_volume_data.hlsli"
#include "scene_compute_params.hlsli"
#include "vfx_simulate.hlsli"

#include "sw/config/CookContract.gen.h"

namespace sw
{
    /**
     * @brief 엔진 텍스처 역할입니다. 에뮬 백엔드(DX11 · GL)의 엔진 텍스처 칸 하나가 역할 하나이고, 칸 번호가 열거자 순서입니다(`shaderslot::emulated::getSlot`).
     * @details 칸을 이름 문자열로 고르면 실행 식으로 넘긴 이름을 컴파일이 막지 못한다. 열거자로만 고르므로 표에 없는 역할은 쓸 수 없다.
     *          이름(`g_<이름>Index` 의 `<이름>`)은 `shaderslot::emulated::kEngineTextureNames` 가 줄마다 열거자를 적어 든다.
     */
    enum class EngineTextureRole : uint8
    {
        ShadowMap,            ///< 그림자 깊이
        SourceColor,          ///< 패스가 가공할 컬러(직전 패스의 출력)
        GBufferAlbedo,        ///< G버퍼 알베도
        AmbientOcclusion,     ///< SSAO 결과(AOColor). 없으면 kInvalidIndex — AO 1
        SceneColorCopy,       ///< 반투명 앞에 떠 둔 장면 색 사본 — 반투명 패스가 선언했을 때만(water.hlsl 굴절)
        SceneDepthCopy,       ///< 반투명 앞에 떠 둔 장면 깊이 사본(R32 실수) — 반투명 패스가 선언했을 때만(water.hlsl 두께)
        GBufferNormal,        ///< G버퍼 노멀
        BloomBright,          ///< 반해상도 블룸 밝은 부분(BloomDownsample 출력). 없으면 원본에서 직접 구한다
        SceneDepth,           ///< 씬 깊이
        GBufferMaterial,      ///< G버퍼 머티리얼 칸(금속도 · 거칠기) — 디퍼드 조명(PassTexture::loadGbufferMaterial)
        LightCookieAtlas,     ///< 빛 쿠키 아틀라스(2D · 3D 빛 공용) — 쿠키를 쓴 빛이 있는 프레임에만
        AutoExposure,         ///< 자동 노출의 이번 EV(1x1 R32) — 톤맵하는 패스에만(post_grade.hlsli). 없으면 EV 0
        Velocity,             ///< 화면 속도(SceneVelocity, R16G16 실수) — TAA · 모션 블러가 선언했을 때만
        Distortion,           ///< 화면 왜곡 오프셋(SceneDistortion, R16G16 실수) — 왜곡 적용 패스가 선언했을 때만
        ColorGradingLUT,      ///< 컬러 그레이딩 LUT(가로 N² × 세로 N 띠, PostProcessValues::_colorGradingLUT) — 톤맵하는 패스에, 읽힌 LUT 가 있는 뷰만
        BloomDirtMask,        ///< 블룸 먼지 마스크(PostProcessValues::_bloomDirtMask) — 블룸을 더하는 패스에, 읽힌 마스크가 있는 뷰만
        ContactShadow,        ///< 접촉 그림자 마스크(ContactShadow 패스 출력, 채널 넷 = 빛 넷) — 조명 · 포워드 불투명이 선언했을 때만. 없으면 1(가림 없음)
        GBufferCustomData,    ///< G버퍼 사용자 칸(셰이딩 모델 번호마다의 값) — 디퍼드 조명(PassTexture::sampleGbufferCustomData)
        SurfaceDeform,        ///< 표면 변형 층의 높이 텍스처(SurfaceDeformSubsystem, 창은 g_SurfaceDeformParams) — 씬 지오메트리 패스에, 찍은 적이 있는 씬만. 정점 단계가 읽는다
        LocalShadowMap,       ///< 점광 · 스폿 그림자 아틀라스(방향광 ShadowMap 과 다른 텍스처 — 감사 RN-4). 그림자 캐시 복원 드로우 동안은 캐시 층
        ColorGradingLUTBlend, ///< 겹친 볼륨이 섞는 둘째 컬러 그레이딩 LUT(PostProcessValues::_colorGradingLUTBlend) — 톤맵하는 패스에, 두 LUT 가 다 읽힌 뷰만
        VelocityNeighborMax,  ///< 모션 블러 이웃 최대 속도(MotionBlurNeighborMax 출력, 16² 픽셀 타일) — 모션 블러가 선언했을 때만
        DBufferA,             ///< DBuffer 데칼 색(rgb 덮인 색, a 남은 비율, Decal 패스 출력). 베이스 패스(G버퍼 · 포워드 불투명)가 선언했고 이번 뷰에 데칼이 있을 때만
        DBufferB,             ///< DBuffer 데칼 노멀(rgb 덮인 월드 노멀 × 0.5 + 0.5, a 남은 비율)
        DBufferC,             ///< DBuffer 데칼 거칠기 · 금속도(r · g 덮인 값, a 남은 비율)
        SkyClouds,            ///< 볼륨 구름(VolumetricClouds 출력, 저해상도, 산란 rgb · 불투명도 a). 스카이 패스가 선언했고 이번 뷰에 볼륨 구름이 있을 때만
        RainOcclusion,        ///< 비 가림 맵의 깊이(FrameRainOcclusion) — 젖는 표면(지형 · 환경 표면 · 변형 지면 · 물)이 읽는다. 씬이 켜고 날씨가 있는 프레임만(웹은 읽지 않는다)
        SkyTransmittance,     ///< 대기 전달률 LUT(SkyTransmittanceLUT 패스 출력) — 다중 산란 · 하늘 보기 · 공중 원근 LUT 패스와 스카이 패스(해 원반 · 평면 구름)가 읽는다. 대기 모드인 뷰만
        SkyView,              ///< 하늘 보기 LUT(SkyViewLUT 패스 출력, 해 방위 기준 위도 · 경도) — 스카이 패스가 읽는다. 대기 모드인 뷰만
        SkyAerialPerspective, ///< 공중 원근 LUT(SkyAerialPerspective 패스 출력, 깊이 조각을 가로로 이은 2D) — 안개 패스가 읽는다. 대기 모드인 뷰만
        CloudShadow,          ///< 구름 그림자 맵(CloudShadow 패스 출력, 해 쪽 전달률) — 조명 · 포워드 불투명이 방향광에 곱한다. 볼륨 구름이 있고 gv_cloudShadows 가 켠 뷰만(웹은 읽지 않는다)
        FogVolume,            ///< 볼륨 안개의 누적 froxel(VolumetricFogIntegrate 출력) — 안개 패스가 선언했고 이번 뷰에 볼륨 안개 패스가 돌았을 때만
        Count,
        /// 역할 없음(첨부 · 기록 칸이 비었다). 칸 번호가 0 부터 열거자 순서라 0 을 비울 수 없어 칸 밖(Count 뒤)에 둔다. `getSlot` 에 넘기지 않는다.
        Invalid = 0xFF,
    };

    /**
     * @brief 에뮬 백엔드(DX11 · GL)의 컴퓨트 RW 텍스처 칸(u5..u7, 셰이더의 `g_SwRWSlot<n>`)입니다. 열거자 값이 셰이더가 받는 서수(`Bindless::loadRwTexture2D` 의 index)입니다.
     * @details 칸은 이 열거자로만 고른다(`EngineTextureRole` 과 같은 꼴). 이름은 `shaderslot::emulated::kRWTextureNames` 가 든다.
     */
    enum class ComputeRWTextureSlot : uint8
    {
        Slot0,
        Slot1,
        Slot2,
        Count,
    };

    /**
     * @brief 에뮬 백엔드(DX11 · GL)의 머티리얼 텍스처 칸(t16..t31, 셰이더의 `g_SwMaterialTex<n>`)입니다. 열거자 값이 머티리얼 데이터에 실리는 서수입니다.
     * @details 이름은 `shaderslot::emulated::kMaterialTextureNames` 가 든다(`ComputeRWTextureSlot` 과 같은 꼴). 칸 수는 binding_slots.hlsli 의 SW_MATERIAL_TEXTURE_SLOT_COUNT 다.
     */
    enum class MaterialTextureSlot : uint8
    {
        Slot0,
        Slot1,
        Slot2,
        Slot3,
        Slot4,
        Slot5,
        Slot6,
        Slot7,
        Slot8,
        Slot9,
        Slot10,
        Slot11,
        Slot12,
        Slot13,
        Slot14,
        Slot15,
        Count,
    };

    /**
     * @brief 정적 샘플러 배열의 칸입니다(SW_SAMPLER_*, 비교 샘플러는 빠진다). 열거자 값이 셰이더가 고르는 샘플러 번호입니다(binding_slots.hlsli 4).
     * @details DX12 정적 샘플러의 선언 이름(`g_SwSampler<n>`)은 `shaderslot::kStaticSamplerNames` 가 든다. 값이 셰이더 번호와 같은지는 아래 static_assert 가 본다.
     */
    enum class StaticSampler : uint8
    {
        LinearWrap,
        LinearClamp,
        PointWrap,
        PointClamp,
        LinearMirror,
        AnisoWrap,
        PointBorder,
        Count,
    };
    static_assert( static_cast<uint32>( StaticSampler::LinearWrap ) == SW_SAMPLER_LINEAR_WRAP && static_cast<uint32>( StaticSampler::LinearClamp ) == SW_SAMPLER_LINEAR_CLAMP &&
                       static_cast<uint32>( StaticSampler::PointWrap ) == SW_SAMPLER_POINT_WRAP && static_cast<uint32>( StaticSampler::PointClamp ) == SW_SAMPLER_POINT_CLAMP &&
                       static_cast<uint32>( StaticSampler::LinearMirror ) == SW_SAMPLER_LINEAR_MIRROR && static_cast<uint32>( StaticSampler::AnisoWrap ) == SW_SAMPLER_ANISO_WRAP &&
                       static_cast<uint32>( StaticSampler::PointBorder ) == SW_SAMPLER_POINT_BORDER,
                   "정적 샘플러 열거자 값이 셰이더 번호(binding_slots.hlsli SW_SAMPLER_*)와 다르다" );

    /**
     * @brief 엔진이 거는 구조 버퍼(셰이더의 `g_Sw<이름>` 선언)입니다. 선언 이름은 `shaderslot::kEngineStructuredBufferNames` 가 든다.
     * @details 같은 이름을 렌더러의 등록 키와 굽기 검사의 예약 목록이 따로 적으면 한쪽만 바뀌어도 컴파일된다(등록한 버퍼를 셰이더가 못 찾는다).
     *          그래서 둘 다 이 열거자로 표에서 꺼낸다. 프레임 레지스트리의 버퍼 칸도 이 열거자가 열쇠다(`FrameResourceRegistry::registerBuffer`).
     */
    enum class EngineStructuredBuffer : uint8
    {
        Instances,              ///< t4. GPUScene 인스턴스
        Materials,              ///< t5. 배치의 머티리얼 데이터. 배치마다 등록한다
        VisibleInstanceIDs,     ///< t6. 컬링이 만든 가시 인스턴스 ID 목록
        MorphVertices,          ///< t7. GPU 가 변형한 정점 풀
        Lights,                 ///< t8. 씬 라이트(lighting.hlsli). 패스당 한 번 건다
        Batches,                ///< t9. 씬 배치 표. 패스당 한 번 걸고 드로우는 배치 번호만 넘긴다
        VertexAnimation,        ///< t10. 정점 애니메이션(VAT) 표
        ShadowTiles,            ///< t11(그림자 패스가 타일을 묶어 그릴 때). 타일마다의 뷰-투영(binding.hlsli ShadowTileView)
        LightGrid,              ///< t12. 뷰마다의 라이트 그리드 단어. CPU · GPU 생산자 공통
        LightProbes,            ///< t13. 라이트 프로브 SH9(프로브 하나가 float4 일곱 개). 볼륨이 있는 프레임에만 건다
        SkinResultOffsets,      ///< t14. 스킨 칸 → 결과 시작 표
        PreviousInstanceWorlds, ///< t15. 인스턴스마다의 지난 월드 행렬
        Decals,                 ///< decal.hlsl 패스 SRV. 원소 DecalData(decal_data.hlsli)
        LocalFogVolumes,        ///< volumetric_fog.hlsl 패스 SRV. 원소 LocalFogVolumeData(local_fog_volume_data.hlsli)
        Count,
    };

    /**
     * @brief 엔진 상수 버퍼입니다. 갱신 빈도로 나눈다(binding_slots.hlsli 1 절 — 언리얼 View · 패스 유니폼 버퍼, 유니티 SRP UnityPerFrame · UnityPerCamera).
     * @details 선언 이름 · 레지스터는 `shaderslot::kEngineConstantBuffers` 가 든다. 바인더는 셰이더 리플렉션의 버퍼 이름으로 칸을 이 열거자에 나눈다(`ShaderBindingLayout::getEngineCbPlan`).
     */
    enum class EngineConstantBuffer : uint8
    {
        Pass,  ///< b0. 패스마다 올린다
        View,  ///< b3. 뷰마다 한 번 올리고 그 뷰의 패스가 같은 슬롯을 건다
        Frame, ///< b4. 프레임마다 한 번 올리고 모든 뷰 · 패스가 같은 슬롯을 건다
        Count,
    };

    /**
     * @brief 엔진이 채우는 상수 버퍼 필드입니다(binding.hlsli 1 절의 FrameCB · ViewCB · PassCB). 이름(`g_<열거자>`)은 `shaderslot::kEngineConstantNames` 가,
     *        드는 버퍼는 `EngineConstantInfo::getBuffer` 가 든다.
     * @details 이름 문자열을 곳곳에 적으면 셰이더 필드와 어긋나도 값이 조용히 빠진다(바인더가 모르는 이름은 건너뛴다). 그래서 열거자로만 고르고,
     *          쿠킹의 계약 검사가 PassCB 를 읽는 셰이더마다 표의 이름이 모두 필드로 있는지와 필드마다 표에 있는지를 본다(ShaderBindingValidatorIssue). 번호가 붙은 필드(캐스케이드 ·
     *          그레이딩)는 열거자가 이어져 있어 첫 열거자와 서수로 고르고, 묶음 크기는 `EngineConstantInfo::getRunLength` 로 맞춘다. `g_<역할>Index` 는 엔진 텍스처 표에서 나와 여기 없다.
     */
    enum class EngineConstant : uint8
    {
        LightViewProj,
        ViewProj,
        InvViewProj,          ///< 뷰-투영의 역행렬. 디퍼드 조명이 깊이에서 월드 위치를 복원한다
        PreviousViewProj,     ///< 지난번 이 뷰를 그린 뷰-투영(모션 블러가 화면 속도를 구한다, motion_blur.hlsl). 처음 · 컷 프레임은 이번 것과 같다
        PreviousViewPosition, ///< 지난번 이 뷰를 그린 눈의 월드 위치(xyz). 처음 · 컷 프레임은 이번 것과 같다(볼륨 안개가 지난 froxel 의 거리 조각을 찾는다)
        ViewPosition,         ///< 이번에 이 뷰를 그리는 눈의 월드 위치(xyz, 머티리얼 그래프 CameraPosition 노드)
        TemporalJitter,       ///< 이번 프레임 투영 지터(xy, NDC — 화면 속도가 뺀다)와 디더 문턱 오프셋(z, `TemporalJitterSequence::getDitherOffset`)
        TextureMipBias,       ///< 머티리얼 텍스처 밉 바이어스(x = log2(렌더 높이 / 출력 높이), `FrameRecorder::computeTextureMipBias`)
        KeyLightDirIntensity,
        KeyLightColor,
        SkyZenith, ///< 하늘 그러데이션(스카이 패스, 배치는 `SkyGradient` 머리 주석): 천정(rgb, w 지수) · 지평선(rgb) · 땅(rgb, w 세기)
        SkyHorizon,
        SkyGround,
        SkyAtmosphereRayleigh, ///< 대기 산란과 구름 층(스카이 패스). 배치는 `FrameRenderer::FrameSkyState` 주석
        SkyAtmosphereMie,
        SkyAtmosphereGeometry,
        SkyCloudShape,
        SkyCloudWind,
        SkyCloudColor,
        SkyCloudVolume,
        SkyCloudSun,
        SkyCloudAmbient,
        SkyCloudGround,
        TemporalSample,  ///< 기록 첨부를 쓰는 패스마다 그 기록의 시간 표본(`FrameRecorder::bindOutputHistory`)
        SkyLight,        ///< 스카이 라이트의 프로브 버퍼 자리(lighting.hlsli `SkyLight`). 배치는 `LightProbeElementBuilder::getSkyLight`
        FogColorDensity, ///< 높이 · 거리 지수 안개(안개 패스, 배치는 `FogSettings` 머리 주석): 색 · 밀도 / 높이 감쇠 · 기준 높이 · 시작 거리 · 최대 불투명도 / 방향광 산란 / 볼륨 안개
        FogHeightParams,
        FogInscatter,
        FogVolumeParams,
        FogVolumeTemporal,     ///< 볼륨 안개 froxel 패스의 (기록 비율, 그림자 표본 수, 0, 0). 기록이 없으면 비율 0(`FrameFog::makeTemporalParams`)
        SurfaceDeformParams,   ///< 표면 변형 층의 창(`SurfaceDeformBinding::_params`). 지면 · 지형의 정점 셰이더와 그림자 패스가 같은 값을 읽는다
        MaterialGlobalWeather, ///< 전역 머티리얼 값(`MaterialGlobals`)
        MaterialGlobalRain,
        MaterialGlobalEnvironment,
        PreviousEnvironmentTime, ///< 지난번 그린 프레임의 환경 시간(`MaterialGlobals::selectPreviousEnvironmentTime`). 정점 변형의 화면 속도가 지난 위치를 다시 푼다
        RainOcclusionViewProj,   ///< 비 가림 맵의 뷰-투영과 (깊이 바이어스 NDC, 노멀 오프셋 m, 1 / 한 변, 켬)(`FrameRainOcclusion`)
        RainOcclusionParams,
        FogDebugParams,       ///< 안개 패스의 진단 보기(`FrameFog::makeDebugParams`, fog.hlsl)
        DecalCount,           ///< 데칼 구조 버퍼의 원소 수. 셰이더가 그 밖을 읽지 않는다(묶음의 첫 원소는 그리기마다라 루트 상수 `DrawRootConstants::_first`)
        DeferredTileCapacity, ///< 디퍼드 조명 타일 목록의 종류 하나 칸 수(타일 그리기, deferred_lighting.hlsl VSTile)
        ShadowParams,
        ShadowCascadeLayout, ///< 방향광 캐스케이드 배치: x 수, y 칸 배율, z 경계 섞기 폭, w 거리 끝에서 옅어지기 시작하는 깊이(`ViewShadowData::_cascadeLayout`)
        ShadowCascade0,      ///< 캐스케이드마다 (배율, 이동 x, 이동 y, 깊이 끝). 필드가 넷인 까닭은 배열 멤버의 리플렉션 이름이 백엔드마다 달라서다(GL 은 `[0]` 이 붙는다)
        ShadowCascade1,
        ShadowCascade2,
        ShadowCascade3,
        ShadowFilter,        ///< 그림자 필터: x 품질(0 PCF 3x3, 1 PCSS), y 방향광 반그림자 배율, z · w 커널 반지름 상한 · 하한(텍셀). `ShadowFilter::makeShaderParams`
        ContactShadowLights, ///< 접촉 그림자 채널 넷의 빛 원소 번호(-1 = 빈 채널). `FrameShadowData::_contactShadowLights`, contact_shadow.hlsl
        BloomParams,         ///< 블룸 문턱(x) · 세기(y) · 무릎(z) · 피라미드 업 단계의 산란(w). `PostProcessValues`, post_bloom.hlsli
        CameraGrade,         ///< 카메라별 색 보정: x 노출 배율(2^EV), y 채도, z 대비, w 비네트 세기. `PostProcessValues`, post_grade.hlsli
        CameraFrame,         ///< 카메라별 화면 틀: x 레터박스로 남길 가로/세로 비율(0 = 없음), y 지금 뷰의 가로/세로 비율, z 색각 보정 방식(화면 출력 뷰만). post_grade.hlsli
        DisplayOutput,       ///< 화면 출력: x 톤 곡선 어깨(SDR 1, HDR 출력은 `FrameDisplayEncode::getToneShoulder`), y 톤 곡선 번호(`ToneCurve`), z 렌더 텍스처 뷰면 1, w 보기 모드가 고른 화면 버퍼(`RenderViewScreenBuffer`). display_encode.hlsli
        CameraLens,          ///< 카메라별 피사계 심도: x 초점 거리(m), y 착란원 반지름 배율(px), z 반지름 상한(px), w 켬(1) · 끔(0). depth_of_field.hlsl
        CameraOcclusionHole, ///< 카메라 가림 구멍: xy 원 중심(뷰 사각형 UV), z 반지름 · w 가장자리 폭(화면 높이 비율), 반지름 0 이면 없음. `CameraComponent::getOcclusionHole`, binding.hlsli 8-1 절
        GradeWhiteBalance0,  ///< 컬러 그레이딩 화이트 밸런스 행 셋(`PostGradeConstants::_arrWhiteBalance`, post_grade.hlsli)
        GradeWhiteBalance1,
        GradeWhiteBalance2,
        GradeShadowsSaturation, ///< 컬러 그레이딩 범위(그림자 · 중간 · 밝은 부분)마다 채도 · 대비 · 감마 · 게인 · 오프셋. `PostGradeConstants::_arrRange` 와 같은 차례다
        GradeShadowsContrast,
        GradeShadowsGamma,
        GradeShadowsGain,
        GradeShadowsOffset,
        GradeMidtonesSaturation,
        GradeMidtonesContrast,
        GradeMidtonesGamma,
        GradeMidtonesGain,
        GradeMidtonesOffset,
        GradeHighlightsSaturation,
        GradeHighlightsContrast,
        GradeHighlightsGamma,
        GradeHighlightsGain,
        GradeHighlightsOffset,
        GradeParams, ///< 컬러 그레이딩 범위 경계 · 켬(`PostGradeConstants::_params`)과 LUT 크기 · 세기(`_lut`)
        GradeLUT,
        LensParams, ///< 렌즈 효과(색수차 세기 · 시작 반경 · 렌즈 왜곡 · 선명화)와 필름 그레인(세기 · 크기 px). post_grade.hlsli `CameraGrade::applyLens` · `applyFilmGrain`
        GrainParams,
        BloomLens, ///< 블룸 렌즈(먼지 마스크 세기 · 플레어 세기 · 고스트 간격 · 헤일로 반지름)와 플레어 색. post_bloom.hlsli `Bloom::computeLensFlare` · `applyDirt`
        FlareTint,
        SSRParams,           ///< 화면 공간 반사(세기 · 최대 거리 · 두께 · 최대 거칠기). screen_space_reflection.hlsl
        ReflectionHZBParams, ///< 화면 공간 반사의 HZB(xy 지은 깊이 사각형 px, z 밉 수). screen_space_reflection.hlsl 의 hi-z trace
        OutlineColor,
        OutlineParams,
        SourceTexel,
        ViewRectScale,                ///< 뷰 사각형 배율(xy 이번, zw 지난 프레임). `FrameRendererUtil::makeViewRectConstants`
        ViewRectSize,                 ///< 뷰 사각형 크기(xy 픽셀)와 풀 텍셀(zw = 1 / 풀 픽셀)
        OutputRectSize,               ///< 출력 해상도 공간(시간 업스케일 뒤)의 사각형 크기(xy 픽셀)와 출력 풀 텍셀(zw). 업스케일하지 않으면 `ViewRectSize` 와 같다
        TemporalUpscale,              ///< 시간 업스케일(x 켬 1 · 끔 0, y 렌더 / 출력 배율). taa.hlsl
        Flags,                        ///< 패스 플래그(`shaderslot::kPassFlag*`)
        SwInstanceCount,              ///< 인스턴스 버퍼 원소 수. 셰이더 InstanceData::load 가 범위를 제한한다
        SwVisibleSlotCount,           ///< 가시 인스턴스 ID 목록의 칸 수(가시 구간의 합). 셰이더 InstanceData::resolveID 가 슬롯 범위를 제한한다
        SwVisiblePerSlot,             ///< 컬링 슬롯 하나의 가시 목록 칸 수(`GPUCullLayout::_visiblePerSlot`). 그림자 패스가 인스턴스의 컬링 슬롯으로 타일을 고른다
        SwShadowTileCount,            ///< 그림자 타일 표(g_SwShadowTiles)의 원소 수. 머티리얼 데이터 원소 수는 드로우 그룹마다 달라 루트 상수(binding.hlsli g_SwMaterialCount)에 있다
        SwMorphVertexCount,           ///< 변형 정점 풀(g_SwMorphVertices)의 원소 수
        SwSkinResultOffsetCount,      ///< 스킨 칸 → 결과 시작 표(g_SwSkinResultOffsets)의 칸 수
        SwSkinResultShift,            ///< 스킨 결과의 이번 벌 이동(정점, `GPUMeshMorphPool::getSkinCurrentShift`)
        SwSkinPreviousShift,          ///< 지난 프레임 스킨 결과가 든 벌의 이동(정점, 없으면 무효)
        SwPreviousInstanceWorldCount, ///< 지난 월드 행렬 버퍼(g_SwPrevInstanceWorlds)의 원소 수
        SwBatchCount,                 ///< 씬 배치 표(g_SwBatches)의 원소 수
        SwLightCount,                 ///< 씬 라이트 버퍼의 빛 원소 수. 0 이면 셰이더가 빛을 돌지 않는다(앰비언트만)
        SwLightElementCount,          ///< 씬 라이트 버퍼의 전체 원소 수(빛 + 그림자 타일 원소). 셰이더가 그 밖을 읽지 않는다(LightBuffer::loadElement)
        SwMaskVolumeFirst,            ///< 라이트 버퍼 안 마스크 볼륨의 첫 원소(그림자 타일 뒤, `GPULightBuffer::getMaskVolumeFirst`)
        SwMaskVolumeCount,            ///< 마스크 볼륨 원소 수. 0 이면 셰이더가 읽지 않는다(mask_volume.hlsli MaskVolume::isMasked)
        SwLightGridBase,              ///< 지금 뷰의 라이트 그리드 첫 단어. 없으면 constant::invalid_index::kUint32 이고 셰이더는 목록 전체를 돈다
        SwLightGridWordCount,         ///< 라이트 그리드 버퍼의 단어 수. 셰이더가 그 밖을 읽지 않는다(LightGrid::loadWord)
        SwLightProbeElementCount,     ///< 라이트 프로브 버퍼의 원소(float4) 수. 셰이더가 그 밖을 읽지 않는다
        SwVertexAnimationCount,       ///< VAT 표(g_SwVertexAnimation)의 원소 수
        SwVertexAnimationTime,        ///< VAT 시계(초)
        SwMaterialTime,               ///< 머티리얼 애니메이션 시계(초). VAT 표가 없어도 패스마다 건다(툰 UV 애니메이션)
        Count,
    };

    /** @brief `EngineConstant` 의 값 도우미입니다. */
    struct SW_API EngineConstantInfo
    {
        /** @brief 이어진 열거자 [@p first, @p last] 의 수입니다. 번호가 붙은 필드 묶음의 크기를 static_assert 로 맞출 때 쓴다. */
        [[nodiscard]] static constexpr uint32 getRunLength( EngineConstant first, EngineConstant last ) { return static_cast<uint32>( last ) - static_cast<uint32>( first ) + 1u; }
        /**
         * @brief 칸이 드는 엔진 상수 버퍼입니다. binding.hlsli 의 선언 자리와 같아야 한다(굽기 검사 ShaderBindingValidatorIssue 가 대조한다).
         * @details 값을 쓰는 때로 고른다. 프레임 시드(`FrameRenderer::updateEngineConstants`)만 쓰면 Frame, 뷰 시드(`FrameRecorder::applyView*`)만 쓰면 View 이고,
         *          패스 기록 중에 고쳐 쓰는 칸(플래그 · 원본 텍셀 · 볼륨 안개 · 볼륨 구름 · 기록 표본 · 확장 패스가 빌리는 외곽선 색)은 Pass 다.
         *          View · Frame 버퍼는 뷰 · 프레임마다 한 번만 올라가므로 패스가 쓴 값은 반영되지 않는다(개발 구성의 바인더가 바이트를 견줘 알린다).
         *          `default:` 가 없어 열거자를 더하면 여기서 컴파일이 멈춘다(`-Werror=switch`) — 버퍼를 고르지 않은 칸이 생기지 않는다.
         */
        [[nodiscard]] static constexpr EngineConstantBuffer getBuffer( EngineConstant constant )
        {
            switch ( constant )
            {
                case EngineConstant::KeyLightDirIntensity:
                case EngineConstant::KeyLightColor:
                case EngineConstant::SkyZenith:
                case EngineConstant::SkyHorizon:
                case EngineConstant::SkyGround:
                case EngineConstant::SkyAtmosphereRayleigh:
                case EngineConstant::SkyAtmosphereMie:
                case EngineConstant::SkyAtmosphereGeometry:
                case EngineConstant::SkyCloudShape:
                case EngineConstant::SkyCloudWind:
                case EngineConstant::SkyCloudColor:
                case EngineConstant::SkyCloudSun:
                case EngineConstant::SkyCloudAmbient:
                case EngineConstant::SkyCloudGround:
                case EngineConstant::SkyLight:
                case EngineConstant::FogColorDensity:
                case EngineConstant::FogHeightParams:
                case EngineConstant::FogInscatter:
                case EngineConstant::SurfaceDeformParams:
                case EngineConstant::MaterialGlobalWeather:
                case EngineConstant::MaterialGlobalRain:
                case EngineConstant::MaterialGlobalEnvironment:
                case EngineConstant::PreviousEnvironmentTime:
                case EngineConstant::RainOcclusionViewProj:
                case EngineConstant::RainOcclusionParams:
                    return EngineConstantBuffer::Frame;
                case EngineConstant::ViewProj:
                case EngineConstant::InvViewProj:
                case EngineConstant::PreviousViewProj:
                case EngineConstant::PreviousViewPosition:
                case EngineConstant::ViewPosition:
                case EngineConstant::TemporalJitter:
                case EngineConstant::TextureMipBias:
                case EngineConstant::ShadowParams:
                case EngineConstant::ShadowCascadeLayout:
                case EngineConstant::ShadowCascade0:
                case EngineConstant::ShadowCascade1:
                case EngineConstant::ShadowCascade2:
                case EngineConstant::ShadowCascade3:
                case EngineConstant::ShadowFilter:
                case EngineConstant::ContactShadowLights:
                case EngineConstant::BloomParams:
                case EngineConstant::CameraGrade:
                case EngineConstant::CameraFrame:
                case EngineConstant::DisplayOutput:
                case EngineConstant::CameraLens:
                case EngineConstant::CameraOcclusionHole:
                case EngineConstant::GradeWhiteBalance0:
                case EngineConstant::GradeWhiteBalance1:
                case EngineConstant::GradeWhiteBalance2:
                case EngineConstant::GradeShadowsSaturation:
                case EngineConstant::GradeShadowsContrast:
                case EngineConstant::GradeShadowsGamma:
                case EngineConstant::GradeShadowsGain:
                case EngineConstant::GradeShadowsOffset:
                case EngineConstant::GradeMidtonesSaturation:
                case EngineConstant::GradeMidtonesContrast:
                case EngineConstant::GradeMidtonesGamma:
                case EngineConstant::GradeMidtonesGain:
                case EngineConstant::GradeMidtonesOffset:
                case EngineConstant::GradeHighlightsSaturation:
                case EngineConstant::GradeHighlightsContrast:
                case EngineConstant::GradeHighlightsGamma:
                case EngineConstant::GradeHighlightsGain:
                case EngineConstant::GradeHighlightsOffset:
                case EngineConstant::GradeParams:
                case EngineConstant::GradeLUT:
                case EngineConstant::LensParams:
                case EngineConstant::GrainParams:
                case EngineConstant::BloomLens:
                case EngineConstant::FlareTint:
                case EngineConstant::SSRParams:
                case EngineConstant::OutlineParams:
                case EngineConstant::ViewRectScale:
                case EngineConstant::ViewRectSize:
                case EngineConstant::OutputRectSize:
                case EngineConstant::TemporalUpscale:
                    return EngineConstantBuffer::View;
                case EngineConstant::LightViewProj:
                case EngineConstant::OutlineColor:
                case EngineConstant::SourceTexel:
                case EngineConstant::SkyCloudVolume:
                case EngineConstant::TemporalSample:
                case EngineConstant::FogVolumeParams:
                case EngineConstant::FogVolumeTemporal:
                case EngineConstant::FogDebugParams:
                case EngineConstant::DecalCount:
                case EngineConstant::DeferredTileCapacity:
                case EngineConstant::ReflectionHZBParams:
                case EngineConstant::Flags:
                case EngineConstant::SwInstanceCount:
                case EngineConstant::SwVisibleSlotCount:
                case EngineConstant::SwVisiblePerSlot:
                case EngineConstant::SwShadowTileCount:
                case EngineConstant::SwMorphVertexCount:
                case EngineConstant::SwSkinResultOffsetCount:
                case EngineConstant::SwSkinResultShift:
                case EngineConstant::SwSkinPreviousShift:
                case EngineConstant::SwPreviousInstanceWorldCount:
                case EngineConstant::SwBatchCount:
                case EngineConstant::SwLightCount:
                case EngineConstant::SwLightElementCount:
                case EngineConstant::SwMaskVolumeFirst:
                case EngineConstant::SwMaskVolumeCount:
                case EngineConstant::SwLightGridBase:
                case EngineConstant::SwLightGridWordCount:
                case EngineConstant::SwLightProbeElementCount:
                case EngineConstant::SwVertexAnimationCount:
                case EngineConstant::SwVertexAnimationTime:
                case EngineConstant::SwMaterialTime:
                case EngineConstant::Count:
                    return EngineConstantBuffer::Pass;
            }
            return EngineConstantBuffer::Pass;
        }
    };
    static_assert( EngineConstantInfo::getRunLength( EngineConstant::ShadowCascade0, EngineConstant::ShadowCascade3 ) == SW_SHADOW_CASCADE_MAX,
                   "캐스케이드 상수 열거자 수가 캐스케이드 상한(SW_SHADOW_CASCADE_MAX)과 다르다" );

    namespace shaderslot
    {
        // ------------------------------------------------------------------------------
        // 1) 상수 버퍼(b#, space0)
        // ------------------------------------------------------------------------------
        inline constexpr uint32 kPassConstantBuffer      = SW_SLOT_PASS_CB;
        inline constexpr uint32 kMaterialConstantBuffer  = SW_SLOT_MATERIAL_CB;
        inline constexpr uint32 kViewConstantBuffer      = SW_SLOT_VIEW_CB;
        inline constexpr uint32 kFrameConstantBuffer     = SW_SLOT_FRAME_CB;
        inline constexpr uint32 kComputeConstantBuffer   = SW_SLOT_COMPUTE_CB;
        inline constexpr uint32 kConstantBufferSlotCount = SW_CB_SLOT_COUNT;
        /// @brief setComputeRootConstants 전용 루트/푸시 상수입니다. DX12 는 b0 space2, Vulkan 은 푸시 상수, DX11 과 GL 은 UBO 로 에뮬레이션합니다.
        inline constexpr uint32 kRootConstantRegister = SW_SLOT_ROOT_CB;
        inline constexpr uint32 kRootConstantSpace    = SW_SPACE_ROOT_CB;
        inline constexpr uint32 kRootConstantDwords   = SW_ROOT_DWORD_COUNT;
        /// @brief 루트 상수 블록 바이트입니다(Vulkan 은 파이프라인 레이아웃의 푸시 상수 범위).
        inline constexpr uint32 kRootConstantBytes = kRootConstantDwords * static_cast<uint32>( sizeof( uint32 ) );
        /// @brief Vulkan `maxPushConstantsSize` 명세 최솟값(= Android Baseline 2022)입니다.
        inline constexpr uint32 kMinPushConstantBytes = 128;
        // 이 안이면 모든 장치가 받는다. 넘기면 장치 고르기(`VulkanPhysicalDeviceProbe::findMissingRequirement`)가 장치를 건너뛰기 시작한다.
        static_assert( kRootConstantBytes <= kMinPushConstantBytes, "루트 상수 블록이 Vulkan maxPushConstantsSize 명세 최솟값(128 B)을 넘는다" );
        /// @brief DX11 과 GL 이 루트 상수를 담는 상수 버퍼 슬롯입니다(b#, space0). setComputeRootConstants 가 여기에 바인딩합니다.
        inline constexpr uint32 kRootConstantEmulationSlot = SW_SLOT_ROOT_CB_EMUL;

        // ------------------------------------------------------------------------------
        // 2) SRV(t#, space0): 네 백엔드 공통 슬롯
        // ------------------------------------------------------------------------------
        /**
         * @brief 에뮬 백엔드(DX11 · GL)의 엔진 텍스처 칸 레지스터 t32..t63 입니다 — 역할 하나가 칸 하나(`emulated::kEngineTextureNames` 의 순서)입니다.
         * @details GL 텍스처 유닛은 레지스터 번호 그대로다(머티리얼 칸과 같은 규칙 — 유닛 t32..). DX12 · Vulkan 은 선언하지 않는다.
         */
        inline constexpr uint32 kEngineTexture0     = SW_SLOT_ENGINE_TEX0;
        inline constexpr uint32 kEngineTextureCount = SW_ENGINE_TEXTURE_COUNT;
        /**
         * @brief 엔진 텍스처 칸(풀스크린 입력, G버퍼, 깊이, 그림자 맵 …)을 읽는 샘플러(SW_SAMPLER_*)입니다. 선형 필터와 클램프 주소를 씁니다.
         * @details 네이티브 bindless(DX12, Vulkan)와 DX11(정적 세트)은 셰이더가 이 번호로 고르고, 결합 샘플러뿐인 GL 은 엔진이 엔진 텍스처 유닛에
         *          같은 샘플러를 바인딩한다(언리얼 후처리 입력의 Bilinear, Clamp 정적 샘플러). 랩이면 화면 가장자리의 탭이 반대편을 읽는다.
         */
        inline constexpr uint32 kEngineTextureSampler = SW_ENGINE_TEXTURE_SAMPLER;
        inline constexpr uint32 kInstanceBuffer       = SW_SLOT_INSTANCE_SRV;
        /**
         * @brief 네이티브 bindless 가 없는 백엔드(DX11, GL)의 머티리얼 텍스처 슬롯 t16..t31(16 칸)입니다. 머티리얼 하나가 받는 텍스처 수의 상한이기도 합니다(네 백엔드 공통).
         * @details 그 두 백엔드는 머티리얼이 준 전역 인덱스를 셰이더에서 해석할 수 없다. DX11 은 SM5.0 이라
         *          리소스 배열 동적 인덱싱이 없고(그건 SM5.1, 곧 D3D12), GL 은 SPIR-V 로 먹이므로
         *          ARB_bindless_texture 를 쓸 수 없다. 그래서 엔진이 머티리얼 텍스처를 이 고정 슬롯에
         *          바인딩하고 머티리얼 데이터에는 서수를 넣는다. 16 은 언리얼 머티리얼 샘플러 한도와 같다.
         *          슬롯은 Vulkan t 밴드(`vk::kRangeSize`) 전체의 뒤에 있다 — DX12 테이블과 Vulkan t 밴드는 이 슬롯을 모르고(선언도 에뮬 백엔드뿐이다),
         *          SRV 띠(`kSRVSlotCount`)가 밴드 끝까지 자라도 이 슬롯은 움직이지 않는다.
         */
        inline constexpr uint32 kMaterialTexture0     = SW_SLOT_MATERIAL_TEX0;
        inline constexpr uint32 kMaterialTextureCount = SW_MATERIAL_TEXTURE_SLOT_COUNT;
        /**
         * @brief 머티리얼 데이터의 텍스처 번호에 얹어 "표시 신호를 담은 렌더 타깃이니 샘플한 뒤 sRGB 를 풀라" 고 알리는 비트입니다(`Texture2D::getMaterialTextureIndex`).
         * @details 언리얼 UWidgetComponent 는 렌더 타깃을 sRGB 로 두어 샘플러가 푼다. 이 엔진은 sRGB 형식을 렌더 타깃으로 만들지 않고, UNORM 을 sRGB 뷰로 읽으려면
         *          다섯 백엔드가 모두 형식 캐스팅(D3D TYPELESS · Vulkan MUTABLE_FORMAT · GL 텍스처 뷰 · WebGPU viewFormats)을 가져야 해서 셰이더가 푼다(binding_texture.hlsli).
         */
        inline constexpr uint32 kMaterialTextureDisplaySignalBit = SW_MATERIAL_TEXTURE_DISPLAY_SIGNAL_BIT;
        /** @brief 캔버스(UI) 배치 하나가 쓰는 텍스처 수입니다. 머티리얼 텍스처 슬롯의 앞 칸을 빌려 쓰고, 루트 상수 예산 때문에 머티리얼 칸 수와 따로 둡니다. */
        inline constexpr uint32 kCanvasTextureCount = SW_CANVAS_TEXTURE_COUNT;
        /**
         * @brief 머티리얼 텍스처를 읽는 샘플러(binding_slots.hlsli 4 의 SW_SAMPLER_*)입니다. 선형 필터와 랩 주소를 씁니다.
         * @details 네이티브 bindless(DX12, Vulkan)는 `MaterialTexture::sampleIndex` 가 이 샘플러로 읽는다. 슬롯 결합 샘플러를 쓰는
         *          GL 은 셰이더가 고르지 못하므로 엔진이 머티리얼 유닛 16..31 에 같은 샘플러를 바인딩하고, DX11 은 셰이더가 정적 세트의 이 번호로 읽는다
         *          (샘플러 슬롯이 16 개뿐이라 머티리얼 슬롯마다 짝을 둘 수 없다). 언리얼 머티리얼 텍스처의 기본 Wrap 샘플러다.
         */
        inline constexpr uint32 kMaterialTextureSampler = SW_MATERIAL_TEXTURE_SAMPLER;
        /// @brief GPUScene 머티리얼 데이터 구조 버퍼(g_SwMaterials)입니다. 인스턴스의 materialIndex 로 읽습니다.
        inline constexpr uint32 kMaterialBuffer = SW_SLOT_MATERIAL_BUFFER;
        /**
         * @brief GPU 컬링이 만든 가시 인스턴스 ID 목록(g_SwVisibleInstanceIDs)입니다.
         * @details 컬링 컴퓨트가 살아남은 인스턴스 번호를 배치 구간에 압축해 넣고, 정점 셰이더가 이 순서로
         *          읽는다. 언리얼 FInstanceCullingContext 의 InstanceIDBuffer 에 해당한다.
         */
        inline constexpr uint32 kVisibleInstanceBuffer = SW_SLOT_VISIBLE_INSTANCE_SRV;
        inline constexpr uint32 kMorphVertexBuffer     = SW_SLOT_MORPH_VERTEX_SRV;
        /**
         * @brief 씬의 라이트 목록(g_SwLights)입니다. 방향광과 점광이 한 버퍼에 섞여 있습니다.
         * @details 포워드와 디퍼드가 같은 버퍼를 같은 루프로 읽는다. 상수 버퍼가 아닌 이유는
         *          인스턴스와 머티리얼 때와 같다. 개수가 씬마다 다르고, 패스당 한 번 바인딩하면 드로우 사이에
         *          바인딩이 바뀌지 않는다.
         */
        inline constexpr uint32 kLightBuffer = SW_SLOT_LIGHT_SRV;
        /**
         * @brief 씬 배치 테이블(g_SwBatches)입니다. 배치마다 인스턴스 시작, 모프 풀 시작, 정점 풀 시작을 담습니다.
         * @details 정점 셰이더가 자기 배치 번호로 읽는다. 배치마다 바뀌는 값이 모두 여기 있어 루트 상수를 배치마다
         *          다시 바인딩할 필요가 없고, 그래서 같은 PSO 의 배치들이 멀티 드로우 하나로 나간다. 컬링 컴퓨트의 t1 과 같은 버퍼다.
         */
        inline constexpr uint32 kBatchBuffer = SW_SLOT_BATCH_SRV;
        /**
         * @brief 정점 애니메이션(VAT) 테이블(g_SwVertexAnimation)입니다. 먼 군중의 메시마다 첫 원소와 프레임 × 정점 데이터를 담습니다.
         * @details 정점 셰이더가 배치 테이블의 VAT 시작과 인스턴스의 시간 오프셋으로 읽는다(binding.hlsli `InstanceData::loadAnimatedVertex`).
         */
        inline constexpr uint32 kVertexAnimationBuffer = SW_SLOT_VERTEX_ANIMATION_SRV;
        /**
         * @brief 패스 전용 구조 버퍼 슬롯입니다. 캔버스 패스는 사각형(g_SwCanvasQuads)을, 투명 패스의 입자 그리기는 입자(g_SwParticles)를 겁니다.
         * @details 정점 셰이더가 원소 하나를 인스턴스 하나로 읽고 `SV_VertexID` 로 모서리를 만든다(동적 정점 버퍼는 없다). 두 그리기는 같은 패스에서 겹치지 않으므로
         *          슬롯을 나눠 쓴다.
         */
        inline constexpr uint32 kPassBuffer = SW_SLOT_PASS_SRV;
        /// @brief 입자 순서 목록(particle.hlsl 의 g_SwParticleOrder)입니다. 비어 있던 t0..t3 의 칸이라 띠(t4..)와 겹치지 않는다.
        inline constexpr uint32 kParticleOrderBuffer = SW_SLOT_PARTICLE_ORDER_SRV;
        /**
         * @brief 지금 뷰의 라이트 그리드(g_SwLightGrid, `uint` 단어 배열)입니다. 뷰마다의 그리드가 이어 붙어 있고 PassCB `g_SwLightGridBase` 가 첫 단어입니다.
         * @details CPU 생산자(`LightGrid`)는 동적 버퍼로, GPU 생산자(light_grid.hlsl)는 기본 힙 UAV 버퍼로 같은 슬롯에 바인딩한다. 셰이더는 생산자를 모른다.
         */
        inline constexpr uint32 kLightGridBuffer = SW_SLOT_LIGHT_GRID_SRV;
        /**
         * @brief 라이트 프로브의 SH9(g_SwLightProbes, float4 배열)입니다. 프로브 하나가 `kLightProbeFloat4Count` 원소입니다.
         * @details 볼륨은 라이트 목록의 `kLightTypeProbeVolume` 원소이고 그 원소가 이 버퍼의 첫 프로브 번호를 싣는다(binding_slots.hlsli 8절).
         */
        inline constexpr uint32 kLightProbeBuffer      = SW_SLOT_LIGHT_PROBE_SRV;
        inline constexpr uint32 kLightProbeFloat4Count = SW_LIGHT_PROBE_FLOAT4_COUNT;
        /// @brief 프로브 가시성(거리 모먼트) 옥타헤드럴 한 변 텍셀 수와 프로브 하나의 모먼트 원소 수(float4 하나에 텍셀 둘)입니다 — binding_slots.hlsli 8 절.
        inline constexpr uint32 kProbeVisibilityResolution  = SW_PROBE_VISIBILITY_RESOLUTION;
        inline constexpr uint32 kProbeVisibilityFloat4Count = SW_PROBE_VISIBILITY_FLOAT4_COUNT;
        /// @brief 실시간 프로브 갱신이 읽는 라이트의 상한(목록 앞에서부터)입니다 — probe_update.hlsl.
        inline constexpr uint32 kProbeMaxDirectLights = SW_PROBE_MAX_DIRECT_LIGHTS;
        static_assert( kProbeVisibilityResolution * kProbeVisibilityResolution == kProbeVisibilityFloat4Count * 2u, "모먼트 텍셀 둘이 float4 하나다" );
        /**
         * @brief 스킨 칸 → 결과 시작 표(g_SwSkinResultOffsets, `uint` 배열)입니다. 칸마다 모프 풀 안 그 스킨 결과의 첫 원소(못 든 칸은 무효)입니다.
         * @details 인스턴스의 `GPUInstance::_skinSlot` 으로 읽는다(binding.hlsli `MorphPool::loadSkinResultOffset`). RT 의 모프 풀이 스킨 집합이 바뀐 프레임에만 올린다.
         */
        inline constexpr uint32 kSkinResultOffsetBuffer = SW_SLOT_SKIN_RESULT_OFFSET_SRV;
        /**
         * @brief 인스턴스마다의 지난 월드 행렬(g_SwPrevInstanceWorlds, `float4x4` 배열 — 인스턴스 번호 순서)입니다. 정점 셰이더가 화면 속도의 지난 위치를 만든다.
         * @details 렌더 쪽 움직임 기록(`GPUInstanceMotionHistory`)이 프레임마다 채우고 `GPUScene` 이 올린다. 기록이 없는 칸은 모두 0 이다(binding.hlsli `InstanceData::loadPreviousWorld`).
         */
        inline constexpr uint32 kPreviousInstanceWorldBuffer = SW_SLOT_PREV_INSTANCE_WORLD_SRV;
        inline constexpr uint32 kSRVSlotCount                = SW_SRV_SLOT_COUNT;

        // ------------------------------------------------------------------------------
        // 2-1) 라이트 원소의 타입 값. binding_slots.hlsli 가 기준이다(셰이더와 같은 파일).
        // ------------------------------------------------------------------------------
        inline constexpr uint32 kLightTypeDirectional = SW_LIGHT_TYPE_DIRECTIONAL;
        inline constexpr uint32 kLightTypePoint       = SW_LIGHT_TYPE_POINT;
        inline constexpr uint32 kLightTypeSpot        = SW_LIGHT_TYPE_SPOT;
        inline constexpr uint32 kLightTypePoint2D     = SW_LIGHT_TYPE_POINT2D;
        inline constexpr uint32 kLightTypeGlobal2D    = SW_LIGHT_TYPE_GLOBAL2D;
        inline constexpr uint32 kLightTypeFreeform2D  = SW_LIGHT_TYPE_FREEFORM2D;
        inline constexpr uint32 kLightTypeRect        = SW_LIGHT_TYPE_RECT;
        inline constexpr uint32 kLightTypeCount       = SW_LIGHT_TYPE_COUNT;
        /// @brief 면광원 LTC 표의 한 변 칸 수와 칸 하나의 원소(float4) 수입니다(binding_slots.hlsli 8 절, `LTCTable`).
        inline constexpr uint32 kLTCTableSize     = SW_LTC_TABLE_SIZE;
        inline constexpr uint32 kLTCFloat4PerCell = SW_LTC_FLOAT4_PER_CELL;
        /// @brief IES 광도 표의 수직각 · 수평각 칸 수입니다(binding_slots.hlsli 8 절, `IESProfile::bakeTable`).
        inline constexpr uint32 kLightProfileVerticalCount   = SW_LIGHT_PROFILE_VERTICAL_COUNT;
        inline constexpr uint32 kLightProfileHorizontalCount = SW_LIGHT_PROFILE_HORIZONTAL_COUNT;
        /// @brief 자유 모양 2D 빛의 변 원소 종류입니다. 빛 종류가 아니라서 `kLightTypeCount` 밖입니다.
        inline constexpr uint32 kLightTypeFreeform2DEdge = SW_LIGHT_TYPE_FREEFORM2D_EDGE;
        /// @brief 3D 빛의 확장 원소(조명 채널 · 쿠키 · IES) 종류입니다. 빛 종류가 아니라서 `kLightTypeCount` 밖이고, 배치는 `GPULightExtension`(binding_slots.hlsli 8 절)입니다.
        inline constexpr uint32 kLightTypeExtension = SW_LIGHT_TYPE_EXTENSION;
        /// @brief 확장 원소의 IES 프로필 자리가 비었다는 값입니다.
        inline constexpr int32 kLightNoProfile = SW_LIGHT_NO_PROFILE;
        /// @brief 렌더 레이어 수와 기본 마스크(레이어 0) · 모든 레이어 마스크입니다(binding_slots.hlsli 12 절). 카메라 · 캡처가 그릴 것을 고르는 비트다.
        inline constexpr uint32 kInstanceLayerCount       = SW_INSTANCE_LAYER_COUNT;
        inline constexpr uint32 kInstanceLayerDefaultMask = SW_INSTANCE_LAYER_DEFAULT_MASK;
        inline constexpr uint32 kInstanceLayerAllMask     = SW_INSTANCE_LAYER_ALL_MASK;
        static_assert( kInstanceLayerAllMask == ( 1u << kInstanceLayerCount ) - 1u, "SW_INSTANCE_LAYER_ALL_MASK must cover SW_INSTANCE_LAYER_COUNT bits" );
        /// @brief 조명 채널의 기본 마스크(채널 0)와 모든 채널 마스크입니다(binding_slots.hlsli 12 절). 빛이 비출 것을 고르는 비트이고 렌더 레이어와 다른 칸이다. 확장 원소가 없는 빛은 기본 마스크입니다.
        inline constexpr uint32 kLightingChannelDefaultMask = SW_LIGHTING_CHANNEL_DEFAULT_MASK;
        inline constexpr uint32 kLightingChannelAllMask     = SW_LIGHTING_CHANNEL_ALL_MASK;
        static_assert( ( kLightingChannelDefaultMask & kLightingChannelAllMask ) == kLightingChannelDefaultMask, "the default lighting channel must be one of the channels" );
        /// @brief 자유 모양 2D 빛 하나의 변 수 상한입니다(셰이더 루프의 끝).
        inline constexpr uint32 kLight2DMaxFreeformEdges = SW_LIGHT2D_MAX_FREEFORM_EDGES;
        /// @brief 2D 빛의 섞는 방식 값입니다(GPU `extra.y`).
        inline constexpr uint32 kLight2DBlendAdditive    = SW_LIGHT2D_BLEND_ADDITIVE;
        inline constexpr uint32 kLight2DBlendMultiply    = SW_LIGHT2D_BLEND_MULTIPLY;
        inline constexpr uint32 kLight2DBlendSubtractive = SW_LIGHT2D_BLEND_SUBTRACTIVE;
        /// @brief 빛 쿠키 아틀라스(2D · 3D 공용)의 한 변(텍셀)과 한 줄의 칸 수, 칸 수 전체, 쿠키 없음 값(빛 원소 `_extra.w`)입니다.
        inline constexpr uint32 kLightCookieAtlasSize   = SW_LIGHT_COOKIE_ATLAS_SIZE;
        inline constexpr uint32 kLightCookieCellsPerRow = SW_LIGHT_COOKIE_CELLS_PER_ROW;
        inline constexpr uint32 kLightCookieCellCount   = SW_LIGHT_COOKIE_CELLS_PER_ROW * SW_LIGHT_COOKIE_CELLS_PER_ROW;
        inline constexpr int32  kLightNoCookieCell      = SW_LIGHT_NO_COOKIE_CELL;

        // 패스 플래그: PassCB `g_Flags` 의 비트(binding_slots.hlsli 9).
        inline constexpr uint32 kPassFlagNativeBindless = SW_PASS_FLAG_NATIVE_BINDLESS;
        inline constexpr uint32 kPassFlagSkipPost       = SW_PASS_FLAG_SKIP_POST;
        inline constexpr uint32 kPassFlagSkipTonemap    = SW_PASS_FLAG_SKIP_TONEMAP;
        inline constexpr uint32 kPassFlagPointUpscale   = SW_PASS_FLAG_POINT_UPSCALE;
        inline constexpr uint32 kPassFlagOutputSpace    = SW_PASS_FLAG_OUTPUT_SPACE; ///< 패스가 출력 해상도 공간에 그린다(`FrameRecorder::beginColorPassMrt` 가 타깃마다 정한다)
        inline constexpr uint32 kPassFlagFXAA           = SW_PASS_FLAG_FXAA;         ///< 뷰가 FXAA 를 건다(`RenderFrameSettings::resolveAntiAliasing`)
        /// @brief 2D 그림자 가림막 토막 원소의 종류입니다. 빛 종류가 아니라서(레지스트리 슬롯이 없다) `kLightTypeCount` 밖에 있습니다.
        inline constexpr uint32 kLightTypeShadow2D = SW_LIGHT_TYPE_SHADOW2D;
        /// @brief 라이트 프로브 볼륨 원소의 종류입니다. 빛 종류가 아니라서 `kLightTypeCount` 밖이고, 라이트 그리드는 경계 구로 클러스터에 넣습니다.
        inline constexpr uint32 kLightTypeProbeVolume = SW_LIGHT_TYPE_PROBE_VOLUME;
        /// @brief 반사 프로브 원소의 종류입니다. 빛 종류가 아니라서 `kLightTypeCount` 밖이고, 텍셀은 라이트 프로브 버퍼(t13)에 SH9 원소와 함께 붙습니다.
        inline constexpr uint32 kLightTypeReflectionProbe = SW_LIGHT_TYPE_REFLECTION_PROBE;
        /// @brief 라이트 그리드가 경계 구로 클러스터에 넣는 타입의 비트(1 << 타입)입니다. CPU · GPU 생산자가 이 하나를 봅니다.
        inline constexpr uint32 kLightGridLocalTypeMask = SW_LIGHT_GRID_LOCAL_TYPE_MASK;
        static_assert( kLightGridLocalTypeMask == ( ( 1u << SW_LIGHT_TYPE_POINT ) | ( 1u << SW_LIGHT_TYPE_SPOT ) | ( 1u << SW_LIGHT_TYPE_RECT ) |
                                                    ( 1u << SW_LIGHT_TYPE_REFLECTION_PROBE ) | ( 1u << SW_LIGHT_TYPE_PROBE_VOLUME ) ),
                       "라이트 그리드의 지역 타입 비트가 타입 값과 맞지 않는다 (binding_slots.hlsli SW_LIGHT_GRID_LOCAL_TYPE_MASK)" );
        /// @brief 한 프레임에 GPU 로 보내는 라이트 수의 상한입니다. 넘으면 엔진이 잘라서 보내고 경고합니다.
        inline constexpr uint32 kMaxFrameLight = SW_MAX_FRAME_LIGHT;

        // ------------------------------------------------------------------------------
        // 2-2) 버퍼 배치와 식 상수. binding_slots.hlsli 10절이 기준이다(셰이더와 같은 파일).
        // ------------------------------------------------------------------------------
        /// @brief 모프 · 스킨 레스트 정점 하나의 원소(float4) 수입니다.
        inline constexpr uint32 kMorphFloat4PerVertex = SW_MORPH_FLOAT4_PER_VERTEX;
        /// @brief 변형 결과 정점 하나의 단어(uint) 수입니다(위치 셋 + 옥타헤드럴 노멀 · 탄젠트).
        inline constexpr uint32 kMorphResultWordsPerVertex = SW_MORPH_RESULT_WORDS_PER_VERTEX;
        /// @brief 스킨 원본 정점 하나의 가중치 버퍼 원소(float4) 수입니다.
        inline constexpr uint32 kSkinFloat4PerVertex = SW_SKIN_FLOAT4_PER_VERTEX;
        /// @brief 스킨 팔레트 본 하나의 원소(float4) 수입니다.
        inline constexpr uint32 kSkinFloat4PerBone = SW_SKIN_FLOAT4_PER_BONE;
        /// @brief 스킨 인스턴스 프레임 값의 머리 float 수입니다([0] 스키닝 방식). 모프 가중치가 그 뒤에 온다.
        inline constexpr uint32 kSkinFrameHeaderFloats = SW_SKIN_FRAME_HEADER_FLOATS;
        /// @brief 프레임 값 머리의 스키닝 방식 — 선형 · 듀얼 쿼터니언입니다(mesh_skin.hlsl 가 본 행을 읽는 방식).
        inline constexpr float32 kSkinMethodLinear         = static_cast<float32>( SW_SKIN_METHOD_LINEAR );
        inline constexpr float32 kSkinMethodDualQuaternion = static_cast<float32>( SW_SKIN_METHOD_DUAL_QUATERNION );
        /// @brief 스킨 인스턴스 표 한 줄의 원소(uint4) 수입니다.
        inline constexpr uint32 kSkinUint4PerInstance = SW_SKIN_UINT4_PER_INSTANCE;
        /// @brief VAT 표에서 메시 하나의 머리 단어(uint32) 수입니다.
        inline constexpr uint32 kVertexAnimationHeaderWords = SW_VERTEX_ANIMATION_HEADER_WORDS;
        /// @brief VAT 표에서 정점 하나의 한 프레임이 차지하는 단어(uint32) 수입니다(8 B).
        inline constexpr uint32 kVertexAnimationWordsPerElement = SW_VERTEX_ANIMATION_WORDS_PER_ELEMENT;
        /// @brief 거스트너 파도의 항 수입니다(진폭이 0인 항은 비어 있는 항입니다).
        inline constexpr uint32 kGerstnerWaveCount = SW_GERSTNER_WAVE_COUNT;
        /// @brief 방향광 캐스케이드의 상한입니다(PassCB `g_ShadowCascade0..3`). 그림자 아틀라스의 네 사분면에 하나씩 듭니다.
        inline constexpr uint32 kShadowCascadeMax = SW_SHADOW_CASCADE_MAX;
        /// @brief 점광 · 스폿 그림자 타일 하나의 라이트 버퍼 원소 수입니다([0] 뷰-투영 행 넷, [1] 칸 사각형 · 바이어스).
        inline constexpr uint32 kShadowTileElementCount = SW_SHADOW_TILE_ELEMENT_COUNT;
        /// @brief 점광 그림자의 면 수입니다(+X −X +Y −Y +Z −Z 순 — 셰이더의 면 고르기와 같은 순서).
        inline constexpr uint32 kPointShadowFaceCount = SW_POINT_SHADOW_FACE_COUNT;

        /**
         * @brief 라이트 그리드(클러스터드 라이팅)의 단어 배치입니다. 원본은 binding_slots.hlsli 10절이고, C++ `LightGrid`, 셰이더 `LightCursor::begin`, 컴퓨트 light_grid.hlsl 이 같은 값을 읽습니다.
         * @details 그리드는 32 비트 단어 배열(g_SwLightGrid)입니다. 헤더, 클러스터마다 단어 두 개, 라이트 번호 목록 순서로 놓입니다.
         */
        namespace lightgrid
        {
            inline constexpr uint32 kHeaderWordCount = SW_LIGHT_GRID_HEADER_WORD_COUNT;
            inline constexpr uint32 kWordsPerCluster = SW_LIGHT_GRID_WORDS_PER_CLUSTER;
            inline constexpr uint32 kDimX            = SW_LIGHT_GRID_DIM_X;
            inline constexpr uint32 kDimY            = SW_LIGHT_GRID_DIM_Y;
            inline constexpr uint32 kDimZ            = SW_LIGHT_GRID_DIM_Z;
            inline constexpr uint32 kClusterCount    = kDimX * kDimY * kDimZ;
            /// @brief 라이트 번호 목록이 시작하는 단어(그리드 첫 단어 기준)입니다. 헤더와 클러스터 단어 뒤입니다.
            inline constexpr uint32 kIndexBase = kHeaderWordCount + kClusterCount * kWordsPerCluster;
            /// @brief GPU 생산자가 뷰 하나에 담는 목록 항목의 상한과 그 뷰가 차지하는 단어 수입니다.
            inline constexpr uint32 kGPUMaxEntryCount     = SW_LIGHT_GRID_GPU_MAX_ENTRY_COUNT;
            inline constexpr uint32 kGPUWordsPerView      = kIndexBase + kGPUMaxEntryCount;
            inline constexpr uint32 kGPUThreadCount       = SW_LIGHT_GRID_GPU_THREAD_COUNT;
            inline constexpr uint32 kGPUViewFloat4Count   = SW_LIGHT_GRID_VIEW_FLOAT4_COUNT;
            inline constexpr uint32 kWordDimX             = SW_LIGHT_GRID_WORD_DIM_X;
            inline constexpr uint32 kWordDimY             = SW_LIGHT_GRID_WORD_DIM_Y;
            inline constexpr uint32 kWordDimZ             = SW_LIGHT_GRID_WORD_DIM_Z;
            inline constexpr uint32 kWordPerspective      = SW_LIGHT_GRID_WORD_PERSPECTIVE;
            inline constexpr uint32 kWordNearDepth        = SW_LIGHT_GRID_WORD_NEAR_DEPTH;
            inline constexpr uint32 kWordSliceScale       = SW_LIGHT_GRID_WORD_SLICE_SCALE;
            inline constexpr uint32 kWordGlobalCount      = SW_LIGHT_GRID_WORD_GLOBAL_COUNT;
            inline constexpr uint32 kWordClusterBase      = SW_LIGHT_GRID_WORD_CLUSTER_BASE;
            inline constexpr uint32 kWordIndexBase        = SW_LIGHT_GRID_WORD_INDEX_BASE;
            inline constexpr uint32 kWordEntryCount       = SW_LIGHT_GRID_WORD_ENTRY_COUNT;
            inline constexpr uint32 kGroupSharedByteLimit = 32768; ///< DX11 cs_5_0 · DX12 · Vulkan 최소 보장 · GL 최소 보장의 그룹 공유 메모리
            /// @brief 라이트 범위의 여유(NDC, 깊이 조각)와 카메라 면 판정 클립 w 입니다. CPU 생산자 · GPU 생산자가 같은 값을 씁니다.
            inline constexpr float32 kNdcPad         = SW_LIGHT_GRID_NDC_PAD;
            inline constexpr float32 kSlicePad       = SW_LIGHT_GRID_SLICE_PAD;
            inline constexpr float32 kMinCornerClipW = SW_LIGHT_GRID_MIN_CORNER_CLIP_W;
            static_assert( kWordEntryCount < kHeaderWordCount, "헤더 단어 번호가 헤더 안에 있어야 한다" );
            static_assert( kClusterCount * sizeof( uint32 ) + kGPUThreadCount * sizeof( uint32 ) * 2 < kGroupSharedByteLimit,
                           "컴퓨트 생산자가 클러스터마다의 개수와 스레드마다의 합을 그룹 공유 메모리에 둔다 — 칸 수를 줄이거나 생산자를 나눈다" );
            static_assert( kGPUThreadCount * 4 >= SW_MAX_FRAME_LIGHT, "컴퓨트 생산자의 스레드는 라이트를 넷 이하씩 돈다" );
        } // namespace lightgrid

        // ------------------------------------------------------------------------------
        // 3) 컴퓨트와 샘플러
        // ------------------------------------------------------------------------------
        inline constexpr uint32 kComputeSRVSlotCount = SW_COMPUTE_SRV_SLOT_COUNT;
        inline constexpr uint32 kComputeUAVSlotCount = SW_COMPUTE_UAV_SLOT_COUNT;
        /// @brief 컴퓨트 셰이더가 제 쓰기 버퍼로 쓰는 슬롯 수입니다(u0..u3).
        inline constexpr uint32 kComputeShaderUAVSlotCount = SW_COMPUTE_SHADER_UAV_SLOT_COUNT;
        /// @brief 셰이더 메시지 링의 쓰기 슬롯(u4)입니다 — 셰이더 소유 슬롯 바로 뒤, RW 텍스처 슬롯 바로 앞이라 어느 컴퓨트와도 겹치지 않습니다. 그래픽스 단계도 같은 번호다(`IRHICommandList::bindGraphicsUAV`).
        inline constexpr uint32 kGPUMessageUAV = SW_SLOT_GPU_MESSAGE_UAV;
        /// @brief 컴퓨트 RW 텍스처 슬롯 u5..u7 입니다. DX11 과 GL 만 실제 슬롯이고, DX12 와 Vulkan 은 배열 인덱스라 리플렉션에 칸이 없어 컴퓨트 매개변수 구조체가 걸지 않습니다(`EngineComputeShaders.h`).
        inline constexpr uint32 kComputeTextureUAV0         = SW_SLOT_COMPUTE_TEXUAV0;
        inline constexpr uint32 kComputeTextureUAVSlotCount = SW_COMPUTE_TEXUAV_SLOT_COUNT;
        inline constexpr uint32 kStaticSamplerCount         = SW_STATIC_SAMPLER_COUNT;
        inline constexpr uint32 kStaticSamplerArrayCount    = SW_STATIC_SAMPLER_ARRAY_COUNT;
        inline constexpr uint32 kSamplerShadowCmp           = SW_SAMPLER_SHADOW_CMP;

        /// @brief 네이티브 bindless 텍스처 배열(DX12, Vulkan)의 위치입니다. 슬롯 리소스와 분리되어 있습니다.
        namespace bindless
        {
            inline constexpr uint32 kTextureSpace           = SW_SPACE_BINDLESS_TEX;        ///< DX12: t0 space1
            inline constexpr uint32 kVkTextureSet           = SW_VK_TEXTURE_SET;            ///< Vulkan set 1
            inline constexpr uint32 kVkTextureBinding       = SW_VK_TEXTURE_BINDING;        ///< set 1 binding 0은 텍스처 배열이다.
            inline constexpr uint32 kVkSamplerBinding       = SW_VK_SAMPLER_BINDING;        ///< set 1 binding 1은 immutable sampler 배열이다.
            inline constexpr uint32 kVkShadowSamplerBinding = SW_VK_SHADOW_SAMPLER_BINDING; ///< set 1 binding 2는 비교 샘플러다.
            inline constexpr uint32 kVkRwTextureBinding     = SW_VK_RWTEXTURE_BINDING;      ///< set 1 binding 3은 STORAGE_IMAGE 배열이다.
            /// @brief 배열 칸 수입니다. 셰이더가 첨자를 (칸 수 - 1) 로 마스크하므로(binding.hlsli Bindless::textureSlot) 2 의 거듭제곱이고, 백엔드는 이 크기로 만든다.
            inline constexpr uint32 kDx12DescriptorHeapSize = SW_DX12_DESCRIPTOR_HEAP_SIZE;       ///< DX12 셰이더 가시 힙(텍스처 · RW 텍스처 공용)
            inline constexpr uint32 kVkTextureCount         = SW_VK_BINDLESS_TEXTURE_COUNT;       ///< Vulkan set 1 binding 0
            inline constexpr uint32 kVkStorageImageCount    = SW_VK_BINDLESS_STORAGE_IMAGE_COUNT; ///< Vulkan set 1 binding 3
            static_assert( ( kDx12DescriptorHeapSize & ( kDx12DescriptorHeapSize - 1 ) ) == 0 && ( kVkTextureCount & ( kVkTextureCount - 1 ) ) == 0 &&
                               ( kVkStorageImageCount & ( kVkStorageImageCount - 1 ) ) == 0,
                           "bindless 배열 칸 수는 2 의 거듭제곱이어야 한다 (셰이더가 첨자를 마스크한다)" );
            static_assert( kDx12DescriptorHeapSize <= kMaterialTextureDisplaySignalBit && kVkTextureCount <= kMaterialTextureDisplaySignalBit,
                           "머티리얼 텍스처 번호의 표시 신호 비트가 bindless 첨자 마스크 밖에 있어야 한다" );
        } // namespace bindless

        /// @brief Vulkan 슬롯 세트(set 0)입니다. binding 은 종류별 시프트에 레지스터 번호를 더한 값입니다(DXC -fvk-*-shift 와 같은 값).
        namespace vk
        {
            inline constexpr uint32 kBShift           = SW_VK_B_SHIFT;
            inline constexpr uint32 kTShift           = SW_VK_T_SHIFT;
            inline constexpr uint32 kUShift           = SW_VK_U_SHIFT;
            inline constexpr uint32 kRangeSize        = SW_VK_SLOT_RANGE_SIZE;
            inline constexpr uint32 kSlotBindingCount = SW_VK_SLOT_BINDING_COUNT;
        } // namespace vk

        /**
         * @brief DX11 정적 샘플러 세트 s9..s15 입니다. 디바이스가 초기화할 때 바인딩하고 셰이더가 samplerID 로 고릅니다.
         * @details DX11 이 SW_SAMPLER_* 를 존중하는 유일한 방법이다(SM5.0 은 샘플러 배열 동적 인덱싱이 없어 리터럴 분기를 쓴다). GL 은 없다.
         */
        namespace dx11
        {
            inline constexpr uint32 kStaticSampler0      = SW_DX11_STATIC_SAMPLER0;
            inline constexpr uint32 kMaxSamplerSlotCount = SW_DX11_MAX_SAMPLER_SLOT_COUNT;
            static_assert( SW_DX11_STATIC_SAMPLER1 == SW_DX11_STATIC_SAMPLER0 + 1 && SW_DX11_STATIC_SAMPLER2 == SW_DX11_STATIC_SAMPLER0 + 2 &&
                               SW_DX11_STATIC_SAMPLER3 == SW_DX11_STATIC_SAMPLER0 + 3 && SW_DX11_STATIC_SAMPLER4 == SW_DX11_STATIC_SAMPLER0 + 4 &&
                               SW_DX11_STATIC_SAMPLER5 == SW_DX11_STATIC_SAMPLER0 + 5 && SW_DX11_STATIC_SAMPLER6 == SW_DX11_STATIC_SAMPLER0 + 6,
                           "DX11 정적 샘플러 슬롯은 연속이어야 한다 (PSSetSamplers 한 번에 건다)" );
            static_assert( kStaticSampler0 + kStaticSamplerArrayCount <= kMaxSamplerSlotCount, "DX11 정적 샘플러가 샘플러 슬롯 수(16)를 넘는다" );
        } // namespace dx11

        /**
         * @brief DX12 루트 시그니처 예산입니다. 언리얼 FD3D12RootSignature 와 같은 배치로, CB 는 루트 CBV 이고 t/u 슬롯은 디스크립터 테이블입니다.
         * @details 루트 시그니처는 64 dword 다. 루트 디스크립터는 2, 테이블은 1, 루트 상수는 dword 수만큼 든다.
         *          CB 다섯(5×2) + 테이블 셋(3×1) + 루트 상수(32) = 45 다(https://learn.microsoft.com/en-us/windows/win32/direct3d12/root-signature-limits). t/u 슬롯 수는 테이블 안에서 늘어나므로 예산에 들지 않는다
         *          (t/u 를 루트 디스크립터로 두면 슬롯 하나가 2 dword 라 슬롯을 늘릴 여지가 없다).
         */
        namespace dx12
        {
            inline constexpr uint32 kRootBudgetDwords     = 64;
            inline constexpr uint32 kRootDescriptorDwords = 2;
            inline constexpr uint32 kRootTableDwords      = 1;
            inline constexpr uint32 kRootCBVCount         = kConstantBufferSlotCount; ///< b0..b(N-1) 루트 CBV
            inline constexpr uint32 kRootTableCount       = 3;                        ///< t 슬롯 테이블, u 슬롯 테이블, 텍스처 배열 테이블
            inline constexpr uint32 kRootSignatureDwords  = kRootCBVCount * kRootDescriptorDwords + kRootTableCount * kRootTableDwords + kRootConstantDwords;
            static_assert( kRootSignatureDwords <= kRootBudgetDwords, "DX12 루트 시그니처가 64 dword 예산을 넘는다" );
        } // namespace dx12

        /// @brief OpenGL SSBO 번호입니다. u# 는 t# 와 겹치지 않게 SW_GL_UAV_BINDING0 부터 셉니다(DXC -fvk-u-shift 값이기도 합니다).
        namespace gl
        {
            inline constexpr uint32 kUAVBinding0      = SW_GL_UAV_BINDING0;
            inline constexpr uint32 kImageUnit0       = SW_GL_IMAGE_UNIT0; ///< 컴퓨트 RW 텍스처 u5..u7이 이미지 유닛 0..2 에 대응한다.
            inline constexpr uint32 kTextureUnitLimit = 64;                ///< GL 백엔드가 묶고 추적하는 텍스처 유닛 수(유닛 = 레지스터 — 엔진 칸 끝이 이 안이어야 한다)

            /// @brief 결합 샘플러를 쓰는 유닛 번호의 끝(머티리얼 t16..t31 · 엔진 t32..)입니다. GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS 가 이 이상이어야 한다.
            inline constexpr uint32 kCombinedTextureUnitCount = kEngineTexture0 + kEngineTextureCount;
            /// @brief 칸 계약이 한 프래그먼트 셰이더에 허용하는 결합 샘플러 수 — 머티리얼 칸 + 엔진 칸입니다(t0..t15 띠는 GL 에서 SSBO 라 유닛을 쓰지 않는다).
            inline constexpr uint32 kFragmentTextureUnitCount = kMaterialTextureCount + kEngineTextureCount;
            /**
             * @brief 한 프래그먼트 셰이더가 실제로 선언해도 되는 결합 샘플러 수(GL_MAX_TEXTURE_IMAGE_UNITS 의 요구치)입니다.
             * @details 데스크톱 드라이버(NVIDIA · AMD)와 Mesa(d3d12 · llvmpipe) 모두 단계당 32 다. 계약 전체(kFragmentTextureUnitCount)는 이보다 커서
             *          셰이더 하나가 모든 칸을 함께 선언하면 Mesa 의 SPIR-V 링크가 "Too many fragment shader texture samplers" 로 진다 — 장치 검사를 계약 전체로
             *          올리면 32 인 모든 드라이버에서 GL 이 꺼지므로, 장치는 이 예산으로 검사하고 셰이더가 예산 안에 머문다.
             *          값은 Config/Engine/CookContract.json 의 OpenGL stage_texture_unit_limit 하나다 — 쿠킹의 계약 검사(ShaderBindingValidatorIssue)가 같은 값으로
             *          예산을 넘는 바이너리를 오류로 멈춰, Windows(NVIDIA 는 넘겨도 링크한다)에서 쿠킹할 때 드러난다.
             */
#if !defined( SW_STAGE_TEXTURE_UNIT_LIMIT_OpenGL )
    #error "Config/Engine/CookContract.json: the OpenGL row needs stage_texture_unit_limit (the GL fragment texture unit budget)"
#endif
            inline constexpr uint32 kFragmentTextureUnitBudget = SW_STAGE_TEXTURE_UNIT_LIMIT_OpenGL;
            static_assert( kMaterialTextureCount <= kFragmentTextureUnitBudget && kCombinedTextureUnitCount <= kTextureUnitLimit, "GL 텍스처 유닛 예산이 칸 계약보다 작다" );

            /** @brief 드라이버 한도가 모자란 쪽입니다. */
            enum class TextureUnitCheck : uint8
            {
                None,     ///< 둘 다 충분하다
                Combined, ///< 결합 유닛 수가 엔진 칸 끝(kCombinedTextureUnitCount)에 못 미친다
                Fragment, ///< 프래그먼트 유닛 수가 셰이더 예산(kFragmentTextureUnitBudget)에 못 미친다
            };

            /** @brief GL 이 보고한 프래그먼트 · 결합 텍스처 유닛 수로 이 백엔드를 쓸 수 있는지 봅니다(OpenGLRHIDevice 초기화 — 단위 테스트가 같은 함수를 부른다). */
            [[nodiscard]] constexpr TextureUnitCheck validateTextureUnits( int32 maxFragmentTextureUnit, int32 maxCombinedTextureUnit )
            {
                if ( maxCombinedTextureUnit < static_cast<int32>( kCombinedTextureUnitCount ) )
                    return TextureUnitCheck::Combined;
                if ( maxFragmentTextureUnit < static_cast<int32>( kFragmentTextureUnitBudget ) )
                    return TextureUnitCheck::Fragment;
                return TextureUnitCheck::None;
            }
        } // namespace gl

        /**
         * @brief WebGPU 바인드 그룹 0 의 번호입니다. binding = 레지스터 종류별 시프트 + 번호(DXC -fvk-b/t/s/u-shift 와 같은 값)이고 그룹은 하나다.
         * @details 셰이더는 이 값을 읽지 않는다 — DXC 인자(ShaderCompiler)와 백엔드의 바인드 그룹(WebGPURHICommandContext)과 리플렉션의 번호 되돌림(ShaderReflectionData)만 쓴다.
         *          t 띠가 엔진 텍스처 칸(t32..t63)까지 가므로 t 폭이 가장 넓다. 샘플러가 따로 있다 — WGSL 은 텍스처 · 샘플러를 나눠 받는다(DX11 과 같은 모양, GL 의 결합 샘플러가 아니다).
         */
        namespace wgpu
        {
            inline constexpr uint32 kBShift    = 0;
            inline constexpr uint32 kBRange    = 16;
            inline constexpr uint32 kTShift    = 64;
            inline constexpr uint32 kTRange    = 64;
            inline constexpr uint32 kSShift    = 128;
            inline constexpr uint32 kSRange    = 32;
            inline constexpr uint32 kUShift    = 160;
            inline constexpr uint32 kURange    = 32;
            inline constexpr uint32 kGroupSize = kUShift + kURange; ///< 바인딩 번호의 끝(그룹 하나 — WebGPU 기본 한도 maxBindingsPerBindGroup 1000 안)
            static_assert( kBShift + kBRange <= kTShift && kTShift + kTRange <= kSShift && kSShift + kSRange <= kUShift, "WebGPU 시프트 띠가 겹친다" );
            static_assert( kConstantBufferSlotCount <= kBRange && kEngineTexture0 + kEngineTextureCount <= kTRange && dx11::kMaxSamplerSlotCount <= kSRange,
                           "WebGPU 띠가 슬롯 계약(b · t · s)을 다 담지 못한다" );

            /**
             * @brief 셰이더 단계 하나가 선언해도 되는 샘플 텍스처 수 — 장치가 어댑터에 요구하는 maxSampledTexturesPerShaderStage 의 하한입니다.
             * @details 값은 Config/Engine/CookContract.json 의 WebGPU stage_texture_unit_limit 하나다(WebGPU 명세의 기본 한도 16 — 모든 어댑터가 준다).
             *          칸 에뮬 전체(머티리얼 16 + 엔진 32)는 이보다 커서 셰이더가 쓰는 칸만 남는 것이 전제다 — 쿠킹의 계약 검사가 넘는 바이너리를
             *          오류로 멈추고(ShaderBindingValidatorIssue), 장치 생성이 한도가 이보다 작은 어댑터를 거절한다(WebGPURHIDevice). GL 의 kFragmentTextureUnitBudget 과 같은 모양이다.
             */
#if !defined( SW_STAGE_TEXTURE_UNIT_LIMIT_WebGPU )
    #error "Config/Engine/CookContract.json: the WebGPU row needs stage_texture_unit_limit (maxSampledTexturesPerShaderStage the cooked shaders fit in)"
#endif
            inline constexpr uint32 kStageTextureBudget = SW_STAGE_TEXTURE_UNIT_LIMIT_WebGPU;
            static_assert( kMaterialTextureCount <= kStageTextureBudget, "WebGPU 단계 텍스처 예산이 머티리얼 칸 수보다 작다" );
            /** @brief 셰이더 단계 하나가 선언해도 되는 저장 버퍼 수입니다. 장치가 어댑터의 maxStorageBuffersPerShaderStage 와 대조한다(값은 CookContract.json 의 WebGPU stage_storage_buffer_limit, 명세 기본 한도 8). */
#if !defined( SW_STAGE_STORAGE_BUFFER_LIMIT_WebGPU )
    #error "Config/Engine/CookContract.json: the WebGPU row needs stage_storage_buffer_limit (maxStorageBuffersPerShaderStage the cooked shaders fit in)"
#endif
            inline constexpr uint32 kStageStorageBufferBudget = SW_STAGE_STORAGE_BUFFER_LIMIT_WebGPU;
            /**
             * @brief 웹에서 머티리얼 변형 하나가 가질 수 있는 텍스처 칸 수입니다. 단계 텍스처 예산에서 패스 엔진 텍스처 몫을 뺀 값이고, 셰이더도 같은 식으로 넘는 변형을 #error 로 멈춘다(binding_texture.hlsli).
             * @details 웹 에뮬 셰이더는 머티리얼 변형이 가진 칸(MATERIAL_TEXTURE_COUNT)만 선언하고, 같은 단계에 패스의 엔진 텍스처(그림자 아틀라스 둘, 접촉 그림자,
             *          장면 색, 깊이 사본, 2D 쿠키 — binding_slots.hlsli SW_MATERIAL_STAGE_ENGINE_TEXTURE_RESERVE)가 함께 든다.
             */
            inline constexpr uint32 kMaterialStageEngineTextureReserve = SW_MATERIAL_STAGE_ENGINE_TEXTURE_RESERVE;
            static_assert( kMaterialStageEngineTextureReserve < kStageTextureBudget, "패스 엔진 텍스처 몫이 단계 텍스처 예산을 다 먹는다" );
            inline constexpr uint32 kMaterialTextureBudget = kStageTextureBudget - kMaterialStageEngineTextureReserve;
            static_assert( kMaterialTextureBudget <= kMaterialTextureCount, "웹 머티리얼 칸 예산이 머티리얼 칸 수보다 크다" );
        } // namespace wgpu

        /// @brief 엔진 예약 CB 이름입니다(리플렉션 매칭 키).
        namespace cbname
        {
            inline constexpr const utf8* kPass      = "PassCB";
            inline constexpr const utf8* kView      = "ViewCB";
            inline constexpr const utf8* kFrame     = "FrameCB";
            inline constexpr const utf8* kMaterial  = "MaterialCB";
            inline constexpr const utf8* kCull      = "CullParams";
            inline constexpr const utf8* kAnimation = "AnimationParams"; ///< instance_animation.hlsl 의 컴퓨트 CB(b0)
            inline constexpr const utf8* kSort      = "SortParams";      ///< instance_sort.hlsl 의 컴퓨트 CB(b0)
            /// @brief SW_ROOT_CONSTANTS_BEGIN/END 가 선언하는 루트/푸시 상수 블록입니다(DX12 b0 space2, Vulkan 푸시 상수, DX11 과 GL 의 b2).
            inline constexpr const utf8* kRootConstants = "SwRootConstants";
        } // namespace cbname

        /** @brief 엔진 상수 버퍼 하나의 선언 이름(리플렉션 매칭 키)과 레지스터 b# 입니다. */
        struct EngineConstantBufferRow
        {
            const utf8* _pName;
            uint32      _slot;
        };
        inline constexpr EnumArray<EngineConstantBuffer, EngineConstantBufferRow> kEngineConstantBuffers = makeKeyedEnumTable<EngineConstantBuffer, EngineConstantBufferRow>( {
            { EngineConstantBuffer::Pass,   { cbname::kPass, kPassConstantBuffer }},
            { EngineConstantBuffer::View,   { cbname::kView, kViewConstantBuffer }},
            {EngineConstantBuffer::Frame, { cbname::kFrame, kFrameConstantBuffer }},
        } );
        /** @brief cbuffer 이름 @p name 이 엔진 상수 버퍼면 그 열거자를 @p outBuffer 에 담고 true 입니다(바인딩 계획 · 굽기 검사가 같은 대조를 쓴다). */
        [[nodiscard]] inline bool findEngineConstantBuffer( string_view name, EngineConstantBuffer& outBuffer )
        {
            for ( const EngineConstantBuffer buffer : EnumRange<EngineConstantBuffer>{} )
            {
                if ( name == string_view( kEngineConstantBuffers[buffer]._pName ) )
                {
                    outBuffer = buffer;
                    return true;
                }
            }
            return false;
        }

        /**
         * @brief 풀스크린 패스가 PassCB 끝에 덧붙이는 칸(`SW_PASS_CB_USER_PARAMS`) 바로 앞의 표지 필드입니다. C++ 는 채우지 않습니다.
         * @details 굽기 검사는 PassCB 필드마다 C++ 가 채우는지 보는데, 덧붙인 칸은 패스 정의가 이름으로 채우므로 이 필드의 오프셋부터 뺀다.
         *          덧붙인 칸이 없는 셰이더에는 표지도 없어서, 엔진 칸 어디에 필드를 더하든 표에 없으면 걸린다.
         */
        inline constexpr const utf8* kPassUserParamsBegin = "g_PassUserParamsBegin";

        /** @brief PassCB 필드의 셰이더 이름입니다(binding.hlsli `PassCB` 의 선언과 같아야 한다. 쿠킹의 계약 검사가 양쪽으로 본다). */
        inline constexpr EnumArray<EngineConstant, const utf8*> kEngineConstantNames = makeKeyedEnumTable<EngineConstant, const utf8*>( {
            {               EngineConstant::LightViewProj,             "g_LightViewProj"},
            {                    EngineConstant::ViewProj,                  "g_ViewProj"},
            {                 EngineConstant::InvViewProj,               "g_InvViewProj"},
            {            EngineConstant::PreviousViewProj,              "g_PrevViewProj"},
            {        EngineConstant::PreviousViewPosition,          "g_PrevViewPosition"},
            {                EngineConstant::ViewPosition,              "g_ViewPosition"},
            {              EngineConstant::TemporalJitter,            "g_TemporalJitter"},
            {              EngineConstant::TextureMipBias,            "g_TextureMipBias"},
            {        EngineConstant::KeyLightDirIntensity,      "g_KeyLightDirIntensity"},
            {               EngineConstant::KeyLightColor,             "g_KeyLightColor"},
            {                   EngineConstant::SkyZenith,                 "g_SkyZenith"},
            {                  EngineConstant::SkyHorizon,                "g_SkyHorizon"},
            {                   EngineConstant::SkyGround,                 "g_SkyGround"},
            {       EngineConstant::SkyAtmosphereRayleigh,     "g_SkyAtmosphereRayleigh"},
            {            EngineConstant::SkyAtmosphereMie,          "g_SkyAtmosphereMie"},
            {       EngineConstant::SkyAtmosphereGeometry,     "g_SkyAtmosphereGeometry"},
            {               EngineConstant::SkyCloudShape,             "g_SkyCloudShape"},
            {                EngineConstant::SkyCloudWind,              "g_SkyCloudWind"},
            {               EngineConstant::SkyCloudColor,             "g_SkyCloudColor"},
            {              EngineConstant::SkyCloudVolume,            "g_SkyCloudVolume"},
            {                 EngineConstant::SkyCloudSun,               "g_SkyCloudSun"},
            {             EngineConstant::SkyCloudAmbient,           "g_SkyCloudAmbient"},
            {              EngineConstant::SkyCloudGround,            "g_SkyCloudGround"},
            {              EngineConstant::TemporalSample,            "g_TemporalSample"},
            {                    EngineConstant::SkyLight,                  "g_SkyLight"},
            {             EngineConstant::FogColorDensity,           "g_FogColorDensity"},
            {             EngineConstant::FogHeightParams,           "g_FogHeightParams"},
            {                EngineConstant::FogInscatter,              "g_FogInscatter"},
            {             EngineConstant::FogVolumeParams,           "g_FogVolumeParams"},
            {           EngineConstant::FogVolumeTemporal,         "g_FogVolumeTemporal"},
            {         EngineConstant::SurfaceDeformParams,       "g_SurfaceDeformParams"},
            {       EngineConstant::MaterialGlobalWeather,     "g_MaterialGlobalWeather"},
            {          EngineConstant::MaterialGlobalRain,        "g_MaterialGlobalRain"},
            {   EngineConstant::MaterialGlobalEnvironment, "g_MaterialGlobalEnvironment"},
            {     EngineConstant::PreviousEnvironmentTime,       "g_PrevEnvironmentTime"},
            {       EngineConstant::RainOcclusionViewProj,     "g_RainOcclusionViewProj"},
            {         EngineConstant::RainOcclusionParams,       "g_RainOcclusionParams"},
            {              EngineConstant::FogDebugParams,            "g_FogDebugParams"},
            {                  EngineConstant::DecalCount,                "g_DecalCount"},
            {        EngineConstant::DeferredTileCapacity,      "g_DeferredTileCapacity"},
            {                EngineConstant::ShadowParams,              "g_ShadowParams"},
            {         EngineConstant::ShadowCascadeLayout,       "g_ShadowCascadeLayout"},
            {              EngineConstant::ShadowCascade0,            "g_ShadowCascade0"},
            {              EngineConstant::ShadowCascade1,            "g_ShadowCascade1"},
            {              EngineConstant::ShadowCascade2,            "g_ShadowCascade2"},
            {              EngineConstant::ShadowCascade3,            "g_ShadowCascade3"},
            {                EngineConstant::ShadowFilter,              "g_ShadowFilter"},
            {         EngineConstant::ContactShadowLights,       "g_ContactShadowLights"},
            {                 EngineConstant::BloomParams,               "g_BloomParams"},
            {                 EngineConstant::CameraGrade,               "g_CameraGrade"},
            {                 EngineConstant::CameraFrame,               "g_CameraFrame"},
            {               EngineConstant::DisplayOutput,             "g_DisplayOutput"},
            {                  EngineConstant::CameraLens,                "g_CameraLens"},
            {         EngineConstant::CameraOcclusionHole,       "g_CameraOcclusionHole"},
            {          EngineConstant::GradeWhiteBalance0,        "g_GradeWhiteBalance0"},
            {          EngineConstant::GradeWhiteBalance1,        "g_GradeWhiteBalance1"},
            {          EngineConstant::GradeWhiteBalance2,        "g_GradeWhiteBalance2"},
            {      EngineConstant::GradeShadowsSaturation,    "g_GradeShadowsSaturation"},
            {        EngineConstant::GradeShadowsContrast,      "g_GradeShadowsContrast"},
            {           EngineConstant::GradeShadowsGamma,         "g_GradeShadowsGamma"},
            {            EngineConstant::GradeShadowsGain,          "g_GradeShadowsGain"},
            {          EngineConstant::GradeShadowsOffset,        "g_GradeShadowsOffset"},
            {     EngineConstant::GradeMidtonesSaturation,   "g_GradeMidtonesSaturation"},
            {       EngineConstant::GradeMidtonesContrast,     "g_GradeMidtonesContrast"},
            {          EngineConstant::GradeMidtonesGamma,        "g_GradeMidtonesGamma"},
            {           EngineConstant::GradeMidtonesGain,         "g_GradeMidtonesGain"},
            {         EngineConstant::GradeMidtonesOffset,       "g_GradeMidtonesOffset"},
            {   EngineConstant::GradeHighlightsSaturation, "g_GradeHighlightsSaturation"},
            {     EngineConstant::GradeHighlightsContrast,   "g_GradeHighlightsContrast"},
            {        EngineConstant::GradeHighlightsGamma,      "g_GradeHighlightsGamma"},
            {         EngineConstant::GradeHighlightsGain,       "g_GradeHighlightsGain"},
            {       EngineConstant::GradeHighlightsOffset,     "g_GradeHighlightsOffset"},
            {                 EngineConstant::GradeParams,               "g_GradeParams"},
            {                    EngineConstant::GradeLUT,                  "g_GradeLUT"},
            {                  EngineConstant::LensParams,                "g_LensParams"},
            {                 EngineConstant::GrainParams,               "g_GrainParams"},
            {                   EngineConstant::BloomLens,                 "g_BloomLens"},
            {                   EngineConstant::FlareTint,                 "g_FlareTint"},
            {                   EngineConstant::SSRParams,                 "g_SSRParams"},
            {         EngineConstant::ReflectionHZBParams,              "g_SSRHZBParams"},
            {                EngineConstant::OutlineColor,              "g_OutlineColor"},
            {               EngineConstant::OutlineParams,             "g_OutlineParams"},
            {                 EngineConstant::SourceTexel,               "g_SourceTexel"},
            {               EngineConstant::ViewRectScale,             "g_ViewRectScale"},
            {                EngineConstant::ViewRectSize,              "g_ViewRectSize"},
            {              EngineConstant::OutputRectSize,            "g_OutputRectSize"},
            {             EngineConstant::TemporalUpscale,           "g_TemporalUpscale"},
            {                       EngineConstant::Flags,                     "g_Flags"},
            {             EngineConstant::SwInstanceCount,           "g_SwInstanceCount"},
            {          EngineConstant::SwVisibleSlotCount,        "g_SwVisibleSlotCount"},
            {            EngineConstant::SwVisiblePerSlot,          "g_SwVisiblePerSlot"},
            {           EngineConstant::SwShadowTileCount,         "g_SwShadowTileCount"},
            {          EngineConstant::SwMorphVertexCount,        "g_SwMorphVertexCount"},
            {     EngineConstant::SwSkinResultOffsetCount,   "g_SwSkinResultOffsetCount"},
            {           EngineConstant::SwSkinResultShift,         "g_SwSkinResultShift"},
            {         EngineConstant::SwSkinPreviousShift,       "g_SwSkinPreviousShift"},
            {EngineConstant::SwPreviousInstanceWorldCount,  "g_SwPrevInstanceWorldCount"},
            {                EngineConstant::SwBatchCount,              "g_SwBatchCount"},
            {                EngineConstant::SwLightCount,              "g_SwLightCount"},
            {         EngineConstant::SwLightElementCount,       "g_SwLightElementCount"},
            {           EngineConstant::SwMaskVolumeFirst,         "g_SwMaskVolumeFirst"},
            {           EngineConstant::SwMaskVolumeCount,         "g_SwMaskVolumeCount"},
            {             EngineConstant::SwLightGridBase,           "g_SwLightGridBase"},
            {        EngineConstant::SwLightGridWordCount,      "g_SwLightGridWordCount"},
            {    EngineConstant::SwLightProbeElementCount,  "g_SwLightProbeElementCount"},
            {      EngineConstant::SwVertexAnimationCount,    "g_SwVertexAnimationCount"},
            {       EngineConstant::SwVertexAnimationTime,     "g_SwVertexAnimationTime"},
            {              EngineConstant::SwMaterialTime,            "g_SwMaterialTime"},
        } );

        /** @brief 엔진 구조 버퍼의 셰이더 선언 이름입니다(binding.hlsli · lighting.hlsli · decal.hlsl · volumetric_fog.hlsl). 굽기 검사의 예약 목록, 렌더러의 등록 키, PassCB 번호 칸(`BindlessIndexField`)이 함께 읽는다. */
        inline constexpr EnumArray<EngineStructuredBuffer, const utf8*> kEngineStructuredBufferNames = makeKeyedEnumTable<EngineStructuredBuffer, const utf8*>( {
            {             EngineStructuredBuffer::Instances,          "g_SwInstances"},
            {             EngineStructuredBuffer::Materials,          "g_SwMaterials"},
            {    EngineStructuredBuffer::VisibleInstanceIDs, "g_SwVisibleInstanceIDs"},
            {         EngineStructuredBuffer::MorphVertices,      "g_SwMorphVertices"},
            {                EngineStructuredBuffer::Lights,             "g_SwLights"},
            {               EngineStructuredBuffer::Batches,            "g_SwBatches"},
            {       EngineStructuredBuffer::VertexAnimation,    "g_SwVertexAnimation"},
            {           EngineStructuredBuffer::ShadowTiles,        "g_SwShadowTiles"},
            {             EngineStructuredBuffer::LightGrid,          "g_SwLightGrid"},
            {           EngineStructuredBuffer::LightProbes,        "g_SwLightProbes"},
            {     EngineStructuredBuffer::SkinResultOffsets,  "g_SwSkinResultOffsets"},
            {EngineStructuredBuffer::PreviousInstanceWorlds, "g_SwPrevInstanceWorlds"},
            {                EngineStructuredBuffer::Decals,             "g_SwDecals"},
            {       EngineStructuredBuffer::LocalFogVolumes,    "g_SwLocalFogVolumes"},
        } );

        /// @brief 엔진 예약 리소스 이름입니다. binding.hlsli 와 gpu_cull.hlsl 의 선언과 같아야 합니다(계약 검증 키). 엔진 구조 버퍼는 `kEngineStructuredBufferNames` 에 있다.
        namespace resname
        {
            inline constexpr const utf8* kBindlessTextures   = "g_SwBindlessTex2D";
            inline constexpr const utf8* kBindlessRwTextures = "g_SwBindlessRWTex2D";
            inline constexpr const utf8* kSamplers           = "g_SwSamplers";         ///< Vulkan: set 1 binding 1 immutable sampler 배열(s0..s6). DX12 칸마다의 이름은 `kStaticSamplerNames`
            inline constexpr const utf8* kShadowSampler      = "g_SwSamplerShadowCmp"; ///< s7 비교 샘플러
            inline constexpr const utf8* kGPUMessageRing     = "g_GPUMessageRW";       ///< 셰이더 메시지 링(쓰기 슬롯 u4, gpu_message.hlsli).
            inline constexpr const utf8* kCanvasQuads        = "g_SwCanvasQuads";      ///< t11(캔버스 패스). 화면 2D 사각형
            inline constexpr const utf8* kParticles          = "g_SwParticles";        ///< t11(투명 패스의 입자 그리기). 방출기 하나의 입자(particle.hlsl)
            inline constexpr const utf8* kParticleOrder      = "g_SwParticleOrder";    ///< t3(투명 패스의 입자 그리기). 정렬 모드가 있는 방출기의 입자 번호 순서(particle.hlsl)
            // 컴퓨트 셰이더 자원 이름은 셰이더 형식의 매개변수 표(GPUCullShader.h 의 kParameters)에만 둔다. 굽기 검사도 그 표를 읽는다.
        } // namespace resname

        /**
         * @brief 셰이더가 선언한 구조체 하나(구조 버퍼 원소는 버퍼 이름, 컴퓨트 상수 버퍼는 cbuffer 이름이 열쇠)와 C++ 형식의 바이트 수입니다. 줄은 `kGPUStructSizes` 에 둔다.
         * @details 굽기의 계약 검사(ShaderBindingValidatorIssue)가 줄마다 리플렉션 크기를 대조하고, 표에 없는 원소 구조체 · 상수 버퍼가 DX 리플렉션에 나오면 그것도 위반이다.
         *          새 구조체는 셰이더와 C++ 가 함께 컴파일하는 헤더(shader_shared.hlsli 뼈대, `sw::shadermath`)에 한 번 선언하고 줄의 바이트 수를 그 sizeof 로 채운다.
         *          그러면 구조체를 고칠 때 이 표를 손댈 일이 없고, 셰이더 쪽 실제 배치(16 바이트 칸 · std430)만 굽기 검사가 리플렉션으로 본다.
         *          언리얼 SHADER_PARAMETER_STRUCT 도 구조체를 한 곳(C++)에 적는다. 여기는 셰이더 글이 원본이라 C++ 가 같은 파일을 읽는다.
         *          루트 상수 블록(`cbname::kRootConstants`)은 셰이더마다 내용이 달라 셰이더 경로를 함께 적는다. 그 C++ 구조체가 Renderer · Editor 층이라 sizeof 를 못 읽어 숫자로 두고,
         *          C++ 쪽은 `static_assert( sizeof == findBytes( 셰이더, kRootConstants ) )`, 셰이더 쪽은 굽기 검사가 블록 마지막 멤버의 끝과 견준다.
         *          블록을 데이터로 정하는 셰이더(compute_pass · post_compute 의 패스 셰이더, binding.hlsli 의 머티리얼 셰이더)는 줄이 없고 개발 구성의 드로우별 검사(`RHIRootConstants::consumeForDraw`)가 본다.
         */
        struct SW_API GPUStructSize
        {
            const utf8* _pName;
            uint32      _bytes;              ///< `kLayoutFromReflection` 이면 C++ 가 리플렉션 오프셋으로 채워(PassCB · 머티리얼) 크기를 묻지 않는다
            const utf8* _pShader{ nullptr }; ///< 셰이더 소스 에셋 경로(`ShaderSourceID`). 루트 상수 줄만 적고, 비어 있으면 모든 셰이더의 같은 이름에 걸린다

            /** @brief C++ 가 리플렉션 오프셋으로 채우는 구조체의 `_bytes` 입니다. */
            static constexpr uint32 kLayoutFromReflection = 0;

            /** @brief 셰이더를 가리지 않는 줄 @p pName 입니다. 없으면 nullptr 입니다. */
            [[nodiscard]] static constexpr const GPUStructSize* find( const utf8* pName ) { return find( nullptr, pName ); }
            /** @brief 셰이더 @p pShader 의 줄 @p pName 입니다. @p pShader 가 nullptr 이면 셰이더를 가리지 않는 줄만 봅니다. 없으면 nullptr 입니다. */
            [[nodiscard]] static constexpr const GPUStructSize* find( const utf8* pShader, const utf8* pName );
            /** @brief 줄 @p pName 의 바이트 수입니다. 줄이 없거나 리플렉션 배치면 0 이라 어떤 sizeof 와도 맞지 않는다(C++ 형식의 static_assert 가 쓴다). */
            [[nodiscard]] static constexpr uint32 findBytes( const utf8* pName ) { return findBytes( nullptr, pName ); }
            /** @brief 셰이더 @p pShader 의 줄 @p pName 의 바이트 수입니다(루트 상수 구조체의 static_assert 가 쓴다). 줄이 없으면 0 입니다. */
            [[nodiscard]] static constexpr uint32 findBytes( const utf8* pShader, const utf8* pName )
            {
                const GPUStructSize* const pRow = find( pShader, pName );
                return pRow != nullptr ? pRow->_bytes : 0;
            }

        private:
            [[nodiscard]] static constexpr bool isSameText( const utf8* pLhs, const utf8* pRhs )
            {
                if ( pLhs == nullptr || pRhs == nullptr )
                    return pLhs == pRhs;
                while ( *pLhs != '\0' && *pLhs == *pRhs )
                {
                    ++pLhs;
                    ++pRhs;
                }
                return *pLhs == *pRhs;
            }
        };

        /** @brief 셰이더 구조체 → C++ 바이트 수 표입니다(`GPUStructSize`). 같은 구조체를 여러 이름으로 선언하면 이름마다 줄이 하나다. */
        inline constexpr GPUStructSize kGPUStructSizes[] = {
            // 인스턴스 원소(instance_data.hlsli, 두 언어 공유 선언 — C++ GPUInstance)
            { kEngineStructuredBufferNames[EngineStructuredBuffer::Instances], sizeof( shadermath::InstanceData ) },
            { "g_Instances", sizeof( shadermath::InstanceData ) }, // gpu_cull · instance_sort
            { "g_InstancesRW", sizeof( shadermath::InstanceData ) }, // instance_animation
            { "g_MarkerInstances", sizeof( shadermath::InstanceData ) }, // canvas_marker
            { "g_VFXInstancesRW", sizeof( shadermath::InstanceData ) }, // vfx_mesh_instance
            // 배치 · 빛 · 캔버스 사각형 · 데칼 · 지역 안개 원소(batch_data · light_data · canvas_quad · decal_data · local_fog_volume_data.hlsli, 두 언어 공유 선언)
            { kEngineStructuredBufferNames[EngineStructuredBuffer::Batches], sizeof( shadermath::BatchData ) },
            { "g_BatchInfo", sizeof( shadermath::BatchData ) }, // gpu_cull · instance_sort
            { kEngineStructuredBufferNames[EngineStructuredBuffer::Lights], sizeof( shadermath::LightData ) },
            { "g_LightGridLights", sizeof( shadermath::LightData ) }, // light_grid
            { "g_ProbeLights", sizeof( shadermath::LightData ) }, // probe_update
            { "g_VFXLightsRW", sizeof( shadermath::LightData ) }, // vfx_simulate
            { resname::kCanvasQuads, sizeof( shadermath::CanvasQuad ) },
            { "g_MarkerQuadsRW", sizeof( shadermath::CanvasQuad ) }, // canvas_marker
            { kEngineStructuredBufferNames[EngineStructuredBuffer::Decals], sizeof( shadermath::DecalData ) },
            { kEngineStructuredBufferNames[EngineStructuredBuffer::LocalFogVolumes], sizeof( shadermath::LocalFogVolumeData ) },
            // ShadowTileView · InstancePrevWorld(binding.hlsli) ↔ float4x4
            { kEngineStructuredBufferNames[EngineStructuredBuffer::ShadowTiles], sizeof( float4x4 ) },
            { kEngineStructuredBufferNames[EngineStructuredBuffer::PreviousInstanceWorlds], sizeof( float4x4 ) },
            // 입자 원소 · 그리기 기록(vfx_simulate.hlsli, 두 언어 공유 선언)
            { resname::kParticles, sizeof( shadermath::GPUParticle ) },
            { "g_VFXParticles", sizeof( shadermath::GPUParticle ) }, // vfx_mesh_instance · vfx_particle_sort
            { "g_VFXParticlesRW", sizeof( shadermath::GPUParticle ) }, // vfx_simulate
            { "g_VFXStateRW", sizeof( shadermath::VFXParticleState ) },
            { "g_SwParticleDraws", sizeof( shadermath::ParticleDrawData ) }, // particle
            // 렌즈 플레어 스프라이트(lens_flare_sprite.hlsli, 두 언어 공유 선언)
            { "g_LensFlareSprites", sizeof( shadermath::LensFlareSprite ) },
            // ComputeData(Content/common sample_compute.hlsl): 읽는 C++ 형식이 없는 예제 셰이더라 sizeof 로 채울 형식이 없어 숫자로 둔다
            { "g_OutputBuffer", 32 },
            // MaterialData — 머티리얼 패커가 리플렉션 오프셋으로 채운다
            { kEngineStructuredBufferNames[EngineStructuredBuffer::Materials], GPUStructSize::kLayoutFromReflection },
            // 상수 버퍼 — 엔진 상수 버퍼(kEngineConstantBuffers)는 표에 두지 않는다. 검사기가 필드 이름으로 따로 대조한다(validateEngineConstants). MaterialCB 는 리플렉션 오프셋으로 채운다
            { cbname::kMaterial, GPUStructSize::kLayoutFromReflection },
            // 컴퓨트 상수 버퍼(scene_compute_params.hlsli, 두 언어 공유 선언)
            { cbname::kCull, sizeof( shadermath::GPUCullParams ) },
            { cbname::kAnimation, sizeof( shadermath::GPUAnimationParams ) },
            { cbname::kSort, sizeof( shadermath::GPUSortParams ) },
            { "MorphParams", sizeof( shadermath::GPUMorphParams ) },
            { "SkinParams", sizeof( shadermath::GPUSkinParams ) },
            // 루트 상수 블록(셰이더마다 SW_ROOT_CONSTANTS_BEGIN 의 마지막 멤버 끝) — 같은 셰이더를 그리는 C++ 구조체가 static_assert 로 이 줄을 본다
            { cbname::kRootConstants, 36, "engine/shaders/fsr1.hlsl" }, // FrameUpscale
            { cbname::kRootConstants, 36, "engine/shaders/auto_exposure.hlsl" }, // FrameAutoExposure
            { cbname::kRootConstants, 24, "engine/shaders/hzb_build.hlsl" }, // HZBOcclusion
            { cbname::kRootConstants, 20, "engine/shaders/display_encode.hlsl" }, // FrameDisplayEncode
            { cbname::kRootConstants, 20, "engine/shaders/deferred_tile_classify.hlsl" }, // FrameRecorder::executeTiledLighting
            { cbname::kRootConstants, 12, "engine/shaders/instance_sort.hlsl" }, // FramePassRecorder::dispatchMultiPassSort
            { cbname::kRootConstants, 4, "engine/shaders/depth_history.hlsl" }, // FramePassRecorder::drawDepthCopy
            { cbname::kRootConstants, 44, "engine/shaders/layer_bake.hlsl" }, // TextureLayerBakeConstants
            { cbname::kRootConstants, 40, "engine/shaders/canvas.hlsl" }, // CanvasRenderer
            { cbname::kRootConstants, 4, "engine/shaders/canvas_marker.hlsl" }, // CanvasMarkerProjection
            { cbname::kRootConstants, 64, "engine/shaders/particle.hlsl" }, // VFXParticleRenderer
            { cbname::kRootConstants, 8, "engine/shaders/vfx_simulate.hlsl" }, // VFXGPUSimulation::recordEmitterPasses
            { cbname::kRootConstants, 4, "engine/shaders/vfx_particle_sort.hlsl" }, // VFXGPUSimulation::recordSort
            { cbname::kRootConstants, 4, "engine/shaders/vfx_mesh_instance.hlsl" }, // VFXGPUSimulation::recordMeshInstances
            { cbname::kRootConstants, 16, "engine/shaders/gpu_nan_check.hlsl" }, // GPUNanCheck
            { cbname::kRootConstants, 16, "engine/shaders/rhi_contract.hlsl" }, // RHIContractCheck
            { cbname::kRootConstants, 36, "editor/shaders/imgui.hlsl" }, // ImGuiRenderer
        };

        constexpr const GPUStructSize* GPUStructSize::find( const utf8* pShader, const utf8* pName )
        {
            for ( const GPUStructSize& row : kGPUStructSizes )
            {
                if ( isSameText( row._pShader, pShader ) && isSameText( row._pName, pName ) )
                    return &row;
            }
            return nullptr;
        }

        // 계약의 내부 일관성을 검사한다. 값을 바꾸면 여기서 먼저 걸린다.
        static_assert( kInstanceBuffer == 4, "t0..t3 은 비어 있고 띠는 인스턴스 버퍼 t4 부터다 — 띠를 내리면 DX12 테이블 · Vulkan 범위 · GL SSBO 번호가 함께 움직인다" );
        static_assert( kEngineTexture0 >= kMaterialTexture0 + kMaterialTextureCount && kEngineTexture0 >= vk::kRangeSize,
                       "엔진 텍스처 칸(에뮬)은 t 띠 · 머티리얼 칸 위다 — DX11 SRV 128 칸 안이고, GL 은 유닛을 칸 번호로 옮긴다" );
        static_assert( SW_SLOT_ENGINE_TEX31 == SW_SLOT_ENGINE_TEX0 + 31 && kEngineTextureCount == 32 && kEngineTexture0 + kEngineTextureCount <= gl::kTextureUnitLimit,
                       "엔진 텍스처 칸은 연속 32 칸이다. GL 텍스처 유닛은 머티리얼 칸처럼 레지스터 번호 그대로(t32..)라 GL 백엔드가 유닛 64 개 안에서 묶는다 (binding.hlsli 의 선언과 같다)" );
        static_assert( kMaterialBuffer == kInstanceBuffer + 1, "머티리얼 데이터 버퍼는 인스턴스 버퍼 바로 다음이어야 한다" );
        static_assert( kMaterialTexture0 == vk::kRangeSize && kSRVSlotCount <= kMaterialTexture0,
                       "머티리얼 텍스처 슬롯(에뮬)은 Vulkan t 밴드 바로 뒤에 둔다 — DX12 테이블 · Vulkan t 밴드 밖이고 SRV 띠가 자라도 겹치지 않는다" );
        static_assert( SW_SLOT_MATERIAL_TEX1 == SW_SLOT_MATERIAL_TEX0 + 1 && SW_SLOT_MATERIAL_TEX2 == SW_SLOT_MATERIAL_TEX0 + 2 &&
                           SW_SLOT_MATERIAL_TEX3 == SW_SLOT_MATERIAL_TEX0 + 3 && SW_SLOT_MATERIAL_TEX4 == SW_SLOT_MATERIAL_TEX0 + 4 &&
                           SW_SLOT_MATERIAL_TEX5 == SW_SLOT_MATERIAL_TEX0 + 5 && SW_SLOT_MATERIAL_TEX6 == SW_SLOT_MATERIAL_TEX0 + 6 &&
                           SW_SLOT_MATERIAL_TEX7 == SW_SLOT_MATERIAL_TEX0 + 7 && SW_SLOT_MATERIAL_TEX8 == SW_SLOT_MATERIAL_TEX0 + 8 &&
                           SW_SLOT_MATERIAL_TEX9 == SW_SLOT_MATERIAL_TEX0 + 9 && SW_SLOT_MATERIAL_TEX10 == SW_SLOT_MATERIAL_TEX0 + 10 &&
                           SW_SLOT_MATERIAL_TEX11 == SW_SLOT_MATERIAL_TEX0 + 11 && SW_SLOT_MATERIAL_TEX12 == SW_SLOT_MATERIAL_TEX0 + 12 &&
                           SW_SLOT_MATERIAL_TEX13 == SW_SLOT_MATERIAL_TEX0 + 13 && SW_SLOT_MATERIAL_TEX14 == SW_SLOT_MATERIAL_TEX0 + 14 &&
                           SW_SLOT_MATERIAL_TEX15 == SW_SLOT_MATERIAL_TEX0 + 15 && kMaterialTextureCount == 16,
                       "머티리얼 텍스처 슬롯은 연속 16 칸이어야 한다 (셰이더가 서수로 고른다 — binding.hlsli 의 선언 16 줄과 같다)" );
        static_assert( kCanvasTextureCount <= kMaterialTextureCount, "캔버스 텍스처는 머티리얼 텍스처 슬롯의 앞 칸을 빌려 쓴다" );
        static_assert( kVisibleInstanceBuffer == kMaterialBuffer + 1, "가시 인스턴스 ID 버퍼는 머티리얼 데이터 다음이어야 한다" );
        static_assert( kMorphVertexBuffer == kVisibleInstanceBuffer + 1, "모프 정점 버퍼는 가시 목록 다음이어야 한다" );
        static_assert( kLightBuffer == kMorphVertexBuffer + 1, "라이트 버퍼는 모프 정점 다음이다" );
        static_assert( kBatchBuffer == kLightBuffer + 1, "배치 표는 라이트 다음이다" );
        static_assert( kVertexAnimationBuffer == kBatchBuffer + 1, "VAT 표는 배치 표 다음이다" );
        static_assert( kPassBuffer == kVertexAnimationBuffer + 1, "패스 전용 버퍼는 VAT 표 다음이다" );
        static_assert( kLightGridBuffer == kPassBuffer + 1, "라이트 그리드는 패스 전용 버퍼 다음이다" );
        static_assert( kLightProbeBuffer == kLightGridBuffer + 1, "라이트 프로브는 라이트 그리드 다음이다" );
        static_assert( kSkinResultOffsetBuffer == kLightProbeBuffer + 1, "스킨 칸 표는 라이트 프로브 다음이다" );
        static_assert( kPreviousInstanceWorldBuffer == kSkinResultOffsetBuffer + 1 && kPreviousInstanceWorldBuffer + 1 == kSRVSlotCount, "지난 월드 행렬은 스킨 칸 표 다음이고 SRV 슬롯의 마지막이다" );
        static_assert( kLightTypeDirectional < kLightTypeCount && kLightTypePoint < kLightTypeCount &&
                           kLightTypeSpot < kLightTypeCount && kLightTypePoint2D < kLightTypeCount && kLightTypeGlobal2D < kLightTypeCount &&
                           kLightTypeFreeform2D < kLightTypeCount && kLightTypeRect < kLightTypeCount && kLightTypeShadow2D >= kLightTypeCount && kLightTypeProbeVolume >= kLightTypeCount &&
                           kLightTypeProbeVolume != kLightTypeShadow2D && kLightTypeReflectionProbe >= kLightTypeCount && kLightTypeReflectionProbe != kLightTypeShadow2D &&
                           kLightTypeReflectionProbe != kLightTypeProbeVolume && kLightTypeFreeform2DEdge >= kLightTypeCount &&
                           kLightTypeFreeform2DEdge != kLightTypeShadow2D && kLightTypeFreeform2DEdge != kLightTypeProbeVolume &&
                           kLightTypeFreeform2DEdge != kLightTypeReflectionProbe && kLightTypeExtension >= kLightTypeCount && kLightTypeExtension != kLightTypeShadow2D &&
                           kLightTypeExtension != kLightTypeProbeVolume && kLightTypeExtension != kLightTypeReflectionProbe && kLightTypeExtension != kLightTypeFreeform2DEdge,
                       "라이트 타입 값이 타입 수 안에 있어야 한다" );
        /**
         * @brief 에뮬 백엔드(DX11 · GL)의 엔진 텍스처 칸 표입니다 — 이 표가 유일한 원본이고, 이름 하나가 칸 하나입니다(칸 번호 = 표의 순서).
         * @details 이름은 `g_<이름>Index` 의 `<이름>` 이다(역할 이름 `getEngineTextureRoleName` 과 렌더러가 선언 밖에서 거는 쿠키 · 노출).
         *          칸을 나눠 쓰지 않으므로 한 패스가 어떤 역할을 함께 읽어도 겹치지 않는다(언리얼 D3D11 RHI 가 셰이더 매개변수마다 레지스터를 두는 것과 같다).
         *          셰이더 컴파일러가 항목마다 `SW_EMU_SLOT_<이름>=<칸>` 과 `SW_ENGINE_TEXTURE_INDEX_<칸>=g_<이름>Index` 매크로를 모든 컴파일에 넣는다
         *          (`ShaderCompiler::appendEngineDefines`). `binding.hlsli` 는 둘째 매크로로 PassCB 의 `uint g_<이름>Index` 필드(네 백엔드)와
         *          에뮬의 `Bindless::emulatedSlot` 비교를 칸 번호로 펼친다 — 셰이더에 손으로 맞춘 둘째 표가 없어, 셰이더가 읽을 수 있는 엔진 텍스처
         *          인덱스는 곧 이 표의 항목이다(언리얼 셰이더 매개변수 구조체처럼 한 정의에서 두 쪽이 나온다). 그래서 에뮬의 자홍(`kUnmappedEngineTextureColor`)은
         *          표 밖 값(루트 상수 등)을 `Bindless::sampleIndex` 에 넘긴 셰이더에서만 날 수 있다. 실행의 바인딩(`FrameRecorder::bindEngineTextures`)도 이 표를 돈다.
         */
        namespace emulated
        {
            inline constexpr const utf8* kSlotMacroPrefix  = "SW_EMU_SLOT_";
            inline constexpr const utf8* kIndexMacroPrefix = "SW_ENGINE_TEXTURE_INDEX_"; ///< 뒤에 칸 번호가 붙고 값은 `g_<이름>Index` 다(PassCB 필드 이름).

            inline constexpr EnumArray<EngineTextureRole, const utf8*> kEngineTextureNames = makeKeyedEnumTable<EngineTextureRole, const utf8*>( {
                {           EngineTextureRole::ShadowMap,            "ShadowMap"},
                {         EngineTextureRole::SourceColor,          "SourceColor"},
                {       EngineTextureRole::GBufferAlbedo,        "GBufferAlbedo"},
                {    EngineTextureRole::AmbientOcclusion,     "AmbientOcclusion"},
                {      EngineTextureRole::SceneColorCopy,       "SceneColorCopy"},
                {      EngineTextureRole::SceneDepthCopy,       "SceneDepthCopy"},
                {       EngineTextureRole::GBufferNormal,        "GBufferNormal"},
                {         EngineTextureRole::BloomBright,          "BloomBright"},
                {          EngineTextureRole::SceneDepth,           "SceneDepth"},
                {     EngineTextureRole::GBufferMaterial,      "GBufferMaterial"},
                {    EngineTextureRole::LightCookieAtlas,     "LightCookieAtlas"},
                {        EngineTextureRole::AutoExposure,         "AutoExposure"},
                {            EngineTextureRole::Velocity,             "Velocity"},
                {          EngineTextureRole::Distortion,           "Distortion"},
                {     EngineTextureRole::ColorGradingLUT,      "ColorGradingLUT"},
                {       EngineTextureRole::BloomDirtMask,        "BloomDirtMask"},
                {       EngineTextureRole::ContactShadow,        "ContactShadow"},
                {   EngineTextureRole::GBufferCustomData,    "GBufferCustomData"},
                {       EngineTextureRole::SurfaceDeform,        "SurfaceDeform"},
                {      EngineTextureRole::LocalShadowMap,       "LocalShadowMap"},
                {EngineTextureRole::ColorGradingLUTBlend, "ColorGradingLUTBlend"},
                { EngineTextureRole::VelocityNeighborMax,  "VelocityNeighborMax"},
                {            EngineTextureRole::DBufferA,             "DBufferA"},
                {            EngineTextureRole::DBufferB,             "DBufferB"},
                {            EngineTextureRole::DBufferC,             "DBufferC"},
                {           EngineTextureRole::SkyClouds,            "SkyClouds"},
                {       EngineTextureRole::RainOcclusion,        "RainOcclusion"},
                {    EngineTextureRole::SkyTransmittance,     "SkyTransmittance"},
                {             EngineTextureRole::SkyView,              "SkyView"},
                {EngineTextureRole::SkyAerialPerspective, "SkyAerialPerspective"},
                {         EngineTextureRole::CloudShadow,          "CloudShadow"},
                {           EngineTextureRole::FogVolume,            "FogVolume"},
            } );
            static_assert( kEnumCount<EngineTextureRole> == kEngineTextureCount, "엔진 텍스처 역할 수와 칸 수(SW_ENGINE_TEXTURE_COUNT)가 다르다" );

            /** @brief 역할의 HLSL 레지스터(t#)입니다. */
            [[nodiscard]] constexpr uint32 getSlot( EngineTextureRole role )
            {
                return kEngineTexture0 + static_cast<uint32>( role );
            }

            /**
             * @brief 정점 단계도 읽는 엔진 텍스처 칸(t#)입니다 — 표면 변형 층이 지면 · 지형의 정점을 내린다(언리얼 RVT 변위 · 유니티 `SetGlobalTexture` 자리).
             * @details 다른 칸은 픽셀 단계만 읽어 DX11 이 정점 단계에 걸지 않는다 — 렌더 타깃이 되는 칸을 정점 단계에 걸면 픽셀 SRV 하자드 추적 밖에 남는다.
             *          이 칸은 CPU 텍스처라 렌더 타깃이 되지 않는다. GL 유닛은 모든 단계가 보고, DX12 · Vulkan 은 bindless 다.
             */
            inline constexpr uint32 kVertexStageEngineTexture = getSlot( EngineTextureRole::SurfaceDeform );

            /** @brief 컴퓨트 RW 텍스처 칸의 셰이더 선언 이름입니다(binding_texture.hlsli 의 `SW_DECLARE_RW_TEXTURE2D` 셋). */
            inline constexpr EnumArray<ComputeRWTextureSlot, const utf8*> kRWTextureNames = makeKeyedEnumTable<ComputeRWTextureSlot, const utf8*>( {
                {ComputeRWTextureSlot::Slot0, "g_SwRWSlot0"},
                {ComputeRWTextureSlot::Slot1, "g_SwRWSlot1"},
                {ComputeRWTextureSlot::Slot2, "g_SwRWSlot2"},
            } );
            static_assert( kEnumCount<ComputeRWTextureSlot> == kComputeTextureUAVSlotCount, "컴퓨트 RW 텍스처 칸 열거자 수와 칸 수(SW_COMPUTE_TEXUAV_SLOT_COUNT)가 다르다" );

            /** @brief 칸의 셰이더 선언 이름입니다. 매개변수 표(상수 문맥)도 이것으로 이름을 적는다. */
            [[nodiscard]] constexpr const utf8* getRWTextureName( ComputeRWTextureSlot slot )
            {
                return kRWTextureNames.data()[static_cast<size_t>( slot )];
            }
            /** @brief @p name 이 컴퓨트 RW 텍스처 칸 이름인지 봅니다(리플렉션 이름 대조). */
            [[nodiscard]] inline bool isRWTextureName( string_view name )
            {
                for ( const utf8* pName : kRWTextureNames )
                {
                    if ( name == string_view( pName ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief 엔진 텍스처 칸의 셰이더 선언 이름입니다(common.hlsli `SW_DECLARE_ENGINE_TEXTURE` 가 칸 번호로 짓는 `g_SwEngineTex<n>`). 역할 하나가 칸 하나라 역할로 고른다.
             * @details 쿠킹의 계약 검사(ShaderBindingValidatorIssue)가 이 표로 예약 자리를 만들고, 그 자리를 표에 없는 이름이 차지하면 오류로 멈춘다(셰이더 쪽 이름이 바뀌면 거기서 걸린다).
             */
            inline constexpr EnumArray<EngineTextureRole, const utf8*> kEngineTextureSlotNames = makeKeyedEnumTable<EngineTextureRole, const utf8*>( {
                {           EngineTextureRole::ShadowMap,  "g_SwEngineTex0"},
                {         EngineTextureRole::SourceColor,  "g_SwEngineTex1"},
                {       EngineTextureRole::GBufferAlbedo,  "g_SwEngineTex2"},
                {    EngineTextureRole::AmbientOcclusion,  "g_SwEngineTex3"},
                {      EngineTextureRole::SceneColorCopy,  "g_SwEngineTex4"},
                {      EngineTextureRole::SceneDepthCopy,  "g_SwEngineTex5"},
                {       EngineTextureRole::GBufferNormal,  "g_SwEngineTex6"},
                {         EngineTextureRole::BloomBright,  "g_SwEngineTex7"},
                {          EngineTextureRole::SceneDepth,  "g_SwEngineTex8"},
                {     EngineTextureRole::GBufferMaterial,  "g_SwEngineTex9"},
                {    EngineTextureRole::LightCookieAtlas, "g_SwEngineTex10"},
                {        EngineTextureRole::AutoExposure, "g_SwEngineTex11"},
                {            EngineTextureRole::Velocity, "g_SwEngineTex12"},
                {          EngineTextureRole::Distortion, "g_SwEngineTex13"},
                {     EngineTextureRole::ColorGradingLUT, "g_SwEngineTex14"},
                {       EngineTextureRole::BloomDirtMask, "g_SwEngineTex15"},
                {       EngineTextureRole::ContactShadow, "g_SwEngineTex16"},
                {   EngineTextureRole::GBufferCustomData, "g_SwEngineTex17"},
                {       EngineTextureRole::SurfaceDeform, "g_SwEngineTex18"},
                {      EngineTextureRole::LocalShadowMap, "g_SwEngineTex19"},
                {EngineTextureRole::ColorGradingLUTBlend, "g_SwEngineTex20"},
                { EngineTextureRole::VelocityNeighborMax, "g_SwEngineTex21"},
                {            EngineTextureRole::DBufferA, "g_SwEngineTex22"},
                {            EngineTextureRole::DBufferB, "g_SwEngineTex23"},
                {            EngineTextureRole::DBufferC, "g_SwEngineTex24"},
                {           EngineTextureRole::SkyClouds, "g_SwEngineTex25"},
                {       EngineTextureRole::RainOcclusion, "g_SwEngineTex26"},
                {    EngineTextureRole::SkyTransmittance, "g_SwEngineTex27"},
                {             EngineTextureRole::SkyView, "g_SwEngineTex28"},
                {EngineTextureRole::SkyAerialPerspective, "g_SwEngineTex29"},
                {         EngineTextureRole::CloudShadow, "g_SwEngineTex30"},
                {           EngineTextureRole::FogVolume, "g_SwEngineTex31"},
            } );

            /** @brief 머티리얼 텍스처 칸의 셰이더 선언 이름입니다(binding_texture.hlsli 의 `SW_DECLARE_TEXTURE2D( g_SwMaterialTex<n>, SW_SLOT_MATERIAL_TEX<n> )` 16 줄). */
            inline constexpr EnumArray<MaterialTextureSlot, const utf8*> kMaterialTextureNames = makeKeyedEnumTable<MaterialTextureSlot, const utf8*>( {
                { MaterialTextureSlot::Slot0,  "g_SwMaterialTex0"},
                { MaterialTextureSlot::Slot1,  "g_SwMaterialTex1"},
                { MaterialTextureSlot::Slot2,  "g_SwMaterialTex2"},
                { MaterialTextureSlot::Slot3,  "g_SwMaterialTex3"},
                { MaterialTextureSlot::Slot4,  "g_SwMaterialTex4"},
                { MaterialTextureSlot::Slot5,  "g_SwMaterialTex5"},
                { MaterialTextureSlot::Slot6,  "g_SwMaterialTex6"},
                { MaterialTextureSlot::Slot7,  "g_SwMaterialTex7"},
                { MaterialTextureSlot::Slot8,  "g_SwMaterialTex8"},
                { MaterialTextureSlot::Slot9,  "g_SwMaterialTex9"},
                {MaterialTextureSlot::Slot10, "g_SwMaterialTex10"},
                {MaterialTextureSlot::Slot11, "g_SwMaterialTex11"},
                {MaterialTextureSlot::Slot12, "g_SwMaterialTex12"},
                {MaterialTextureSlot::Slot13, "g_SwMaterialTex13"},
                {MaterialTextureSlot::Slot14, "g_SwMaterialTex14"},
                {MaterialTextureSlot::Slot15, "g_SwMaterialTex15"},
            } );
            static_assert( kEnumCount<MaterialTextureSlot> == kMaterialTextureCount, "머티리얼 텍스처 칸 열거자 수와 칸 수(SW_MATERIAL_TEXTURE_SLOT_COUNT)가 다르다" );

            /** @brief 칸의 HLSL 레지스터(t#)입니다. */
            [[nodiscard]] constexpr uint32 getSlot( MaterialTextureSlot slot )
            {
                return kMaterialTexture0 + static_cast<uint32>( slot );
            }
        } // namespace emulated

        /**
         * @brief 엔진 상수 버퍼의 bindless 번호 칸 하나의 선언입니다. 패스가 값을 넣지 않으면 바인더가 프레임 레지스트리에서 찾은 번호를 쓴다(텍스처는 `_key`, 구조 버퍼는 `_ordinal` 열거자).
         * @details 칸은 엔진 텍스처 역할(`emulated::kEngineTextureNames`)과 엔진 구조 버퍼(`kEngineStructuredBufferNames`)마다 하나씩이고, 이 두 표에 없는 필드는 대상이 아니다.
         *          셰이더는 필드를 컴파일러가 같은 표로 넣는 매크로(`SW_ENGINE_TEXTURE_INDEX_<칸>` · `SW_ENGINE_BUFFER_INDEX_<선언 이름>`)로만 선언해 이름이 표와 어긋나지 않는다.
         *          표 밖 필드를 엔진 버퍼에 두면 채우는 쪽이 없어 굽기 검사(`validateEngineConstants`)가 멈춘다. 언리얼 `SHADER_PARAMETER_*` 처럼 C++ 선언이 칸을 정한다.
         *          셰이더 형식(`typedef uint BindlessIndex`)으로 가르지 않는 까닭: FXC · DXC 리플렉션은 형식 이름을 성분 형식에서 다시 지어 `uint` 만 남기고(DXC
         *          `CShaderReflectionType::Initialize`), SPIR-V 스칼라 형식에는 이름이 없다. 구조체로 감싸면 cbuffer 16 바이트 경계로 배치가 바뀐다.
         */
        struct BindlessIndexField
        {
            enum class Source : uint8
            {
                EngineTexture,          ///< `_ordinal` 이 EngineTextureRole 이다
                EngineStructuredBuffer, ///< `_ordinal` 이 EngineStructuredBuffer 이다
            };
            Source      _source{ Source::EngineTexture };
            uint32      _ordinal{ 0 };
            string_view _key; ///< 엔진 텍스처는 레지스트리 키(텍스처 이름)다. 구조 버퍼는 선언 이름 그대로이고 레지스트리는 `_ordinal` 로 찾는다
        };

        /// @brief 텍스처 번호 칸 이름은 `<앞말><키><뒷말>`, 구조 버퍼 번호 칸 이름은 `<선언 이름><뒷말>` 이다. 매크로 값을 짓는 쪽(`ShaderCompiler::appendEngineDefines`)과 대조하는 쪽(`tryParseBindlessIndexField`)이 함께 읽는다.
        inline constexpr string_view kBindlessIndexFieldPrefix = "g_";
        inline constexpr string_view kBindlessIndexFieldSuffix = "Index";
        /// @brief 구조 버퍼 번호 칸의 매크로 이름 앞말입니다. 뒤에 선언 이름이 그대로 붙는다(`SW_ENGINE_BUFFER_INDEX_g_SwInstances` 의 값은 `g_SwInstancesIndex`). 선언 이름을 다듬은 별칭을 두지 않는다.
        inline constexpr const utf8* kBufferIndexMacroPrefix = "SW_ENGINE_BUFFER_INDEX_";
        /// @brief 머티리얼 원소(`SW_MATERIAL_BEGIN`)의 채움 칸 이름은 `<앞말><번호>` 다. 셰이더는 binding.hlsli 의 `SW_MATERIAL_PADDING( n )` 으로만 적고, 앞말은 매크로 `kMaterialPaddingMacro` 의 값으로
        ///        받는다(`ShaderCompiler::appendEngineDefines`). 짓는 쪽과 가리는 쪽(`isMaterialPaddingField`)이 이 값 하나를 읽는다. 언리얼 셰이더 파라미터 구조체도 채움을 C++ 선언이 짓는다.
        inline constexpr string_view kMaterialPaddingFieldPrefix = "_swPad";
        inline constexpr const utf8* kMaterialPaddingMacro       = "SW_MATERIAL_PADDING_FIELD";

        /** @brief 필드 @p fieldName 이 `SW_MATERIAL_PADDING` 이 지은 채움 칸(앞말 뒤에 십진 번호만 있다)이면 true 입니다. 채움 칸은 머티리얼 속성이 아니다. */
        [[nodiscard]] inline bool isMaterialPaddingField( string_view fieldName )
        {
            const size_t prefixSize = kMaterialPaddingFieldPrefix.size();
            if ( fieldName.size() <= prefixSize || fieldName.substr( 0, prefixSize ) != kMaterialPaddingFieldPrefix )
                return false;
            for ( const utf8 letter : fieldName.substr( prefixSize ) )
            {
                const bool bDigit = '0' <= letter && letter <= '9';
                if ( bDigit == false )
                    return false;
            }
            return true;
        }

        /** @brief 리소스 선언 이름 @p declaredName 이 엔진 구조 버퍼면 그 열거자를 @p outBuffer 에 담고 true 입니다(바인딩 계획과 슬롯 찾기가 같은 대조를 쓴다). */
        [[nodiscard]] inline bool tryFindEngineStructuredBuffer( string_view declaredName, EngineStructuredBuffer& outBuffer )
        {
            for ( const EngineStructuredBuffer buffer : EnumRange<EngineStructuredBuffer>{} )
            {
                if ( declaredName == string_view( kEngineStructuredBufferNames[buffer] ) )
                {
                    outBuffer = buffer;
                    return true;
                }
            }
            return false;
        }

        /** @brief 필드 @p fieldName 이 표가 선언한 bindless 번호 칸이면 그 선언을 @p outField 에 담고 true 입니다. */
        [[nodiscard]] inline bool tryParseBindlessIndexField( string_view fieldName, BindlessIndexField& outField )
        {
            const auto isFieldOf = [fieldName]( string_view key )
            {
                const size_t keyBegin = kBindlessIndexFieldPrefix.size();
                return fieldName.size() == keyBegin + key.size() + kBindlessIndexFieldSuffix.size() && fieldName.substr( 0, keyBegin ) == kBindlessIndexFieldPrefix &&
                       fieldName.substr( keyBegin, key.size() ) == key && fieldName.substr( keyBegin + key.size() ) == kBindlessIndexFieldSuffix;
            };
            for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
            {
                const string_view key( emulated::kEngineTextureNames[role] );
                if ( isFieldOf( key ) )
                {
                    outField = BindlessIndexField{ BindlessIndexField::Source::EngineTexture, static_cast<uint32>( role ), key };
                    return true;
                }
            }
            for ( const EngineStructuredBuffer buffer : EnumRange<EngineStructuredBuffer>{} )
            {
                const string_view declaredName( kEngineStructuredBufferNames[buffer] );
                const bool        bFieldOfBuffer = fieldName.size() == declaredName.size() + kBindlessIndexFieldSuffix.size() && fieldName.substr( 0, declaredName.size() ) == declaredName &&
                                            fieldName.substr( declaredName.size() ) == kBindlessIndexFieldSuffix;
                if ( bFieldOfBuffer )
                {
                    outField = BindlessIndexField{ BindlessIndexField::Source::EngineStructuredBuffer, static_cast<uint32>( buffer ), declaredName };
                    return true;
                }
            }
            return false;
        }

        /** @brief DX12 정적 샘플러의 선언 이름입니다(binding_texture.hlsli 의 `SamplerState g_SwSampler<n> : register( s<n> )` 일곱 줄). 레지스터 s# 가 열거자 값입니다. */
        inline constexpr EnumArray<StaticSampler, const utf8*> kStaticSamplerNames = makeKeyedEnumTable<StaticSampler, const utf8*>( {
            {  StaticSampler::LinearWrap, "g_SwSampler0"},
            { StaticSampler::LinearClamp, "g_SwSampler1"},
            {   StaticSampler::PointWrap, "g_SwSampler2"},
            {  StaticSampler::PointClamp, "g_SwSampler3"},
            {StaticSampler::LinearMirror, "g_SwSampler4"},
            {   StaticSampler::AnisoWrap, "g_SwSampler5"},
            { StaticSampler::PointBorder, "g_SwSampler6"},
        } );
        static_assert( kEnumCount<StaticSampler> == kStaticSamplerArrayCount, "정적 샘플러 열거자 수와 배열 칸 수(SW_STATIC_SAMPLER_ARRAY_COUNT)가 다르다" );

        static_assert( kPassConstantBuffer != kMaterialConstantBuffer && kMaterialConstantBuffer < kConstantBufferSlotCount &&
                           kComputeConstantBuffer < kConstantBufferSlotCount && kViewConstantBuffer < kConstantBufferSlotCount && kFrameConstantBuffer < kConstantBufferSlotCount,
                       "예약 CB 슬롯은 백엔드가 마련한 b# 자리 안이어야 한다" );
        static_assert( kViewConstantBuffer != kPassConstantBuffer && kViewConstantBuffer != kMaterialConstantBuffer && kViewConstantBuffer != kRootConstantEmulationSlot &&
                           kFrameConstantBuffer != kPassConstantBuffer && kFrameConstantBuffer != kMaterialConstantBuffer && kFrameConstantBuffer != kRootConstantEmulationSlot &&
                           kFrameConstantBuffer != kViewConstantBuffer,
                       "뷰 · 프레임 CB 슬롯이 다른 예약 CB 와 겹친다" );
        static_assert( kSRVSlotCount <= vk::kRangeSize && kComputeUAVSlotCount <= vk::kRangeSize && kConstantBufferSlotCount <= vk::kRangeSize,
                       "슬롯 수가 Vulkan 세트 0 의 종류별 범위 크기을 넘는다" );
        static_assert( vk::kTShift == vk::kBShift + vk::kRangeSize && vk::kUShift == vk::kTShift + vk::kRangeSize &&
                           vk::kSlotBindingCount == vk::kUShift + vk::kRangeSize,
                       "Vulkan 세트 0 범위(b/t/u)는 연속이어야 한다" );
        static_assert( kRootConstantSpace != 0 && kRootConstantSpace != bindless::kTextureSpace, "루트 상수 space 가 슬롯/텍스처 배열과 겹친다" );
        static_assert( kRootConstantEmulationSlot < kConstantBufferSlotCount && kRootConstantEmulationSlot != kPassConstantBuffer && kRootConstantEmulationSlot != kMaterialConstantBuffer,
                       "루트 상수 에뮬 슬롯은 예약 CB 와 겹치지 않는 b# 자리여야 한다" );
        static_assert( kComputeTextureUAV0 == kComputeUAVSlotCount && kComputeTextureUAV0 + kComputeTextureUAVSlotCount <= vk::kRangeSize,
                       "컴퓨트 RW 텍스처 슬롯은 버퍼 UAV 슬롯 바로 다음이어야 한다" );
        static_assert( SW_SLOT_COMPUTE_TEXUAV1 == SW_SLOT_COMPUTE_TEXUAV0 + 1 && SW_SLOT_COMPUTE_TEXUAV2 == SW_SLOT_COMPUTE_TEXUAV0 + 2 &&
                           SW_COMPUTE_TEXUAV_SLOT_COUNT == 3 && SW_GL_IMAGE_UNIT1 == SW_GL_IMAGE_UNIT0 + 1 && SW_GL_IMAGE_UNIT2 == SW_GL_IMAGE_UNIT0 + 2,
                       "RW 텍스처 슬롯/이미지 유닛은 연속이어야 한다 (셰이더가 서수로 고른다)" );
        // 컴퓨트 쓰기 슬롯 지도: 셰이더 소유 u0..u3 | 메시지 링 u4 | RW 텍스처 u5..u7. 셋이 겹치지 않고 빈틈이 없어야 한다 — 메시지를 새 컴퓨트에 쓰려는 사람이 슬롯을 따로 잡을 필요가 없다는 근거다.
        static_assert( kGPUMessageUAV == kComputeShaderUAVSlotCount && kComputeUAVSlotCount == kComputeShaderUAVSlotCount + 1 && kGPUMessageUAV < kComputeUAVSlotCount,
                       "메시지 링 슬롯은 셰이더 소유 쓰기 슬롯 바로 뒤이고 쓰기 버퍼 슬롯 수의 마지막이어야 한다" );
        /// @brief 컴퓨트 셰이더가 제 쓰기 버퍼로 쓰는 슬롯의 수(u0 부터 연속)를 셰이더별로 등록합니다. 하나라도 `kComputeShaderUAVSlotCount` 를 넘으면 메시지 링(u4)과 겹치므로 컴파일이 막습니다.
        ///        값은 각 .hlsl 의 `SW_DECLARE_RW_STRUCTURED_BUFFER` / `SW_DECLARE_RW_BYTE_ADDRESS_BUFFER` 선언 수다(ShaderBindingValidatorIssue 가 쿠킹된 바이너리로도 u4 점유를 검사한다).
        struct ComputeUAVUsage
        {
            const utf8* _pShader;
            uint32      _bufferCount;
        };
        inline constexpr ComputeUAVUsage kArrComputeUAVUsage[] = {
            {          "gpu_cull", 4},
            {"instance_animation", 1},
            {     "instance_sort", 2},
            {        "light_grid", 1},
            {        "mesh_morph", 1},
            {         "mesh_skin", 1},
            {         "hzb_build", 2},
            {      "probe_update", 2},
            {    "scene_voxelize", 1},
            {     "canvas_marker", 1},
            { "vfx_mesh_instance", 1},
            {      "vfx_simulate", 4},
            {    "volumetric_fog", 1},
        };
        constexpr bool allComputeUAVUsageFits()
        {
            for ( const ComputeUAVUsage& usage : kArrComputeUAVUsage )
            {
                if ( usage._bufferCount > kComputeShaderUAVSlotCount )
                    return false;
            }
            return true;
        }
        static_assert( allComputeUAVUsageFits(), "컴퓨트 셰이더가 셰이더 소유 쓰기 슬롯(u0..u3)을 넘어 메시지 링 슬롯(u4)을 침범한다" );
        static_assert( kStaticSamplerArrayCount + 1 == kStaticSamplerCount && kSamplerShadowCmp == kStaticSamplerArrayCount,
                       "비교 샘플러는 샘플러 배열 바로 다음 번호(마지막)여야 한다" );
        static_assert( gl::kUAVBinding0 >= kSRVSlotCount && gl::kUAVBinding0 >= kComputeSRVSlotCount, "GL UAV SSBO 번호가 SRV 번호와 겹친다" );
    } // namespace shaderslot
} // namespace sw
