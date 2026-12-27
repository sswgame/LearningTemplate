/**
 * @file RenderFrameSettings.h
 * @brief 렌더 스레드 · 기록 워커가 한 프레임 동안 읽는 렌더 설정 스위치(개발 · 측정 · 사용자 품질)의 사본입니다.
 * @details 값의 원천은 전역 변수(`-gv_…` · 콘솔 · 에디터 · 사용자 설정)이고, 콘솔 · 에디터는 게임 스레드에서 잠금 없이 쓴다. 그래서 렌더 쪽은 변수를 직접 읽지 않는다 —
 *          게임 스레드가 패킷을 짓기 시작할 때 한 번 뜬 사본(`capture`)이 패킷에 실려 가고, 렌더러는 그 프레임 동안 그 사본만 본다(`FrameRenderState::_settings`).
 *          콘솔이 값을 바꾼 프레임의 패킷부터 새 값이 들고, 한 프레임 안에서는 패스 · 기록 워커가 모두 같은 값을 본다.
 *          언리얼 콘솔 변수의 렌더 스레드 사본(`GetValueOnRenderThread` — 게임 스레드 값을 렌더 명령으로 넘긴다)과 같은 생각이다.
 *          변수는 `RenderFrameSettings.cpp` 의 익명 이름공간에 있다 — 다른 번역 단위는 이름을 볼 수 없어 렌더 쪽 코드가 변수를 직접 읽는 모양을 쓸 수 없다.
 *          스위치를 더할 때는 이 구조체에 칸을 더하고 변수는 그 파일에 둔다. 패킷 밖 소비자(RHI 의 bindless 검사 · 셰이더 컴파일)는 `RenderDiagnostics` 원자 사본을 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/View/DisplayOutputDesc.h"
#include "Engine/Rendering/Renderer/Frame/FrameMeshDeformState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RenderFrameSettings;

    /**
     * @brief 안티에일리어싱 방식입니다(사용자 설정 graphics.antiAliasing, 언리얼 `r.AntiAliasingMethod` 자리).
     * @details FXAA 는 Present 합친 체인(post_chain.hlsl)과 톤맵 패스(tonemap.hlsl) 안의 함수라 중간 타깃 왕복이 늘지 않는다. TAA 는 파이프라인의 지터 패스(`_bTemporalJitter`)다.
     */
    ENUM()
    enum class AntiAliasingMethod : uint8
    {
        None, ///< 끔
        FXAA, ///< 공간 후처리(FXAA 3.11 Quality, post_fxaa.hlsli)
        TAA,  ///< 시간 누적(taa.hlsl). TAA 패스가 없는 파이프라인(모바일 · 2D)은 FXAA 로 그린다(`resolveAntiAliasing`)
    };

    /** @brief 뜬 사본의 진단 · 비교 칸을 덮는 함수입니다(개발 도구의 `SW_RENDER_FRAME_SETTINGS_OVERRIDE`). 게임 스레드의 `RenderFrameSettings::capture` 만 부른다. */
    using RenderFrameSettingsOverride = void ( * )( RenderFrameSettings& inoutSettings );

    /**
     * @struct RenderFrameSettings
     * @brief 한 프레임의 렌더 설정 사본입니다. 기본값이 변수의 기본값(배포 동작)이다 — 패킷을 짓지 않는 경로(테스트)는 기본값으로 그린다.
     */
    struct RenderFrameSettings
    {
        RenderDiagnosticsPolicy _diagnostics{};                                   ///< 이 프레임의 진단 정책(`RenderDiagnostics::get` 의 그 프레임 값 — 라이트 그리드 생산자 · 안개 진단 · 메시지 예산)
        DisplayOutputDesc       _displayOutput{};                                 ///< 화면 출력 장치 값(`-gv_displayOutput` · 사용자 설정 display.hdr — 주 패킷은 엔진 렌더러가 능력에 맞춘 값으로 덮는다)
        float32                 _upscalerSharpness{ 0.2f };                       ///< FSR 1 RCAS 의 선명도를 줄이는 단계(0 = 가장 선명, 음수는 변수 정의가 거절한다 — `-gv_upscalerSharpness`)
        float32                 _shadowRadiusThreshold{ 0.01f };                  ///< 방향광 그림자에서 빼는 캐스터의 화면 반지름(NDC 세로) 문턱, 0 끔(`-gv_shadowRadiusThreshold`). 언리얼 `r.Shadow.RadiusThreshold` 의 C++ 기본값 0.01
        float32                 _viewRadiusThreshold{ 0.0f };                     ///< 시점(프리패스 · 불투명)에서 빼는 화면 반지름 문턱, 0 끔(`-gv_viewRadiusThreshold`). 유니티 Small-Mesh Screen-Percentage 기본 0
        uint32                  _shadowMapResolution{ 2048 };                     ///< 그림자 맵 한 변의 텍셀 수(텍스처를 만들 수 있는 범위만 변수가 받는다 — 사용자 설정 graphics.shadowQuality)
        int32                   _postQuality{ 2 };                                ///< 후처리 품질 0~3(패스의 `_minPostQuality` 보다 낮으면 건너뛴다 — 사용자 설정 graphics.postQuality)
        int32                   _upscaler{ 0 };                                   ///< 업스케일 필터(0 선형, 1 FSR 1 — 사용자 설정 graphics.upscaler)
        int32                   _shadowFilter{ 0 };                               ///< 그림자 필터(`ShadowFilterMode` 값 — 범위 밖은 변수 정의가 거절한다, 사용자 설정 graphics.shadowFilter)
        MeshMorphDiagMode       _meshMorphDebugMode{ MeshMorphDiagMode::Normal }; ///< 메시 모프 진단(`-gv_meshMorphDebugMode`)
        AntiAliasingMethod      _antiAliasing{ AntiAliasingMethod::TAA };         ///< 안티에일리어싱 요청(사용자 설정 graphics.antiAliasing). 그리는 방식은 `resolveAntiAliasing` 이 정한다
        uint8                   _bGPUCulling{ SW_TRUE };                          ///< GPU 컬링 컴퓨트 디스패치(`-gv_gpuCulling`)
        uint8                   _bDrawMerge{ SW_TRUE };                           ///< 연속 배치를 멀티 드로우 하나로 묶기(`-gv_drawMerge`)
        uint8                   _bAliasTransients{ SW_TRUE };                     ///< 뷰 그래프 트랜지언트 첨부의 텍스처 나눔(`-gv_transientAliasing` — 콜백을 묶을 때 계획한다)
        uint8                   _bAsyncCompute{ SW_TRUE };                        ///< 프레임 패스의 비동기 컴퓨트 큐(`-gv_asyncCompute` — 파이프라인을 묶을 때 계획한다)
        uint8                   _bOcclusionCulling{ SW_FALSE };                   ///< GPU 컬링의 가림 판정(`-gv_occlusionCulling`)
        uint8                   _bVertexPool{ SW_TRUE };                          ///< 씬 메시 정점 풀(`-gv_vertexPool`)
        uint8                   _bShadowCache{ SW_FALSE };                        ///< 서 있는 점광 · 스폿 그림자의 정적 캐시 층(`-gv_shadowCache`)
        uint8                   _bShadowCascadeCulling{ SW_FALSE };               ///< 방향광 그림자의 캐스케이드마다 컬링(`-gv_shadowCascadeCulling`)
        uint8                   _bVirtualShadowMap{ SW_FALSE };                   ///< 방향광의 정적 그림자를 가상 그림자 페이지에 캐시한다(`-gv_virtualShadowMap`, `FrameVirtualShadow::isSupported` · GPU 컬링)
        uint8                   _bMeshletCulling{ SW_TRUE };                      ///< `MATERIAL_TAG_MESHLET_CULLING` 배치의 주 시점 meshlet 컬링(`-gv_meshletCulling`)
        uint8                   _bStrandHair{ SW_TRUE };                          ///< 가닥 머리카락(`StrandHairComponent`)의 시뮬레이션과 그리기(`-gv_strandHair`, 컴퓨트 백엔드)
        uint8                   _bWaterRipple{ SW_TRUE };                         ///< 물 잔물결 층(`WaterWakeComponent` 의 항적 · 물거품, `-gv_waterRipple`)
        uint8                   _bPSOAsync{ SW_TRUE };                            ///< 머티리얼 변형 PSO 를 빌더 스레드가 만든다(`-gv_psoAsync`)
        uint8                   _bMotionBlur{ SW_TRUE };                          ///< 모션 블러(사용자 설정 graphics.motionBlur, 설정 층이 끄면 끔 — `RenderSettings::isFeatureScaledOff`)
        uint8                   _bDepthOfField{ SW_TRUE };                        ///< 피사계 심도(설정 층이 끄면 끔 — `RenderSettings::isFeatureScaledOff`). 켜져도 렌즈 조리개가 0 이면 돌지 않는다
        uint8                   _bCloudShadows{ SW_TRUE };                        ///< 볼륨 구름의 그림자 맵(`-gv_cloudShadows`) — 끄면 CloudShadow 패스가 빠지고 지면이 구름 그늘을 받지 않는다
        uint8                   _bCloudFarBake{ SW_FALSE };                       ///< 먼 구름 맵(`-gv_cloudFarBake`) — 켜면 낮은 시선의 구름을 한 번 구워 다시 읽는다(CloudFarBake 패스)
        uint8                   _bRHIImmediateSubmit{ SW_FALSE };                 ///< 커맨드 리스트를 잘릴 때마다 바로 제출(`-gv_rhiImmediateSubmit`, 디버깅용)
        uint8                   _bSerializePasses{ SW_FALSE };                    ///< 렌더 그래프가 패스마다 앞에 전역 장벽을 넣는다(`-gv_serializePasses`, 장벽 누락 찾기 — 배포는 끔)
        uint8                   _bScreenshotFromBackBuffer{ SW_FALSE };           ///< 패킷 사진을 화면 출력 뒤의 스왑체인 이미지(실제 방향)에서 뜬다(`-gv_screenshotBackBuffer`, 회전 시험 — 배포는 끔)
        uint8                   _bFreezeCulling{ SW_FALSE };                      ///< 주 시점 · 추가 뷰(에디터 씬 뷰)의 컬링 절두체를 붙잡고 가림 판정을 끈다(`-gv_freezeCulling`, 언리얼 `FreezeRendering` — 배포는 끔)

        /**
         * @brief 이 프레임에 그릴 안티에일리어싱입니다. TAA 를 골랐는데 파이프라인에 지터 패스가 없으면(@p bPipelineHasTemporalPass 거짓, 모바일 · 2D) FXAA 입니다.
         * @details 능력 밖 요청을 받는 쪽에 맞춘다(`DisplayOutputDesc::resolve` 와 같은 꼴). FXAA 퍼뮤테이션이 없는 Present(2D 픽셀 아트)는 플래그를 읽지 않아 그림이 그대로다.
         */
        [[nodiscard]] AntiAliasingMethod resolveAntiAliasing( bool bPipelineHasTemporalPass ) const
        {
            return _antiAliasing == AntiAliasingMethod::TAA && bPipelineHasTemporalPass == false ? AntiAliasingMethod::FXAA : _antiAliasing;
        }

        /**
         * @brief 지금의 변수 값으로 사본을 뜹니다. 게임 스레드 전용(Debug 단언)입니다 — 진단 정책도 여기서 내보낸다(`RenderDiagnostics::publish`).
         * @details 패킷을 짓기 시작할 때(`RenderPacketBuilder::beginPacket`)와 렌더러 기동(`FrameRendererSubsystem`) 때 부른다.
         */
        [[nodiscard]] SW_API static RenderFrameSettings capture();
        /** @brief 덮는 함수를 붙이고 그 붙임을 소유하는 구독을 돌려줍니다. 이미 붙어 있으면 오류를 남기고 빈 구독입니다. */
        [[nodiscard]] SW_API static Subscription subscribeOverride( RenderFrameSettingsOverride settingsOverride );
    };

    /** @brief `SW_RENDER_FRAME_SETTINGS_OVERRIDE` 가 두는 정적 등록자입니다(공통 틀 `StaticAutoRegister`). */
    SW_DEFINE_STATIC_AUTO_REGISTER( RenderFrameSettingsOverrideAutoRegister, RenderFrameSettingsOverride, &RenderFrameSettings::subscribeOverride );
} // namespace sw

/**
 * @brief 렌더 설정 사본을 덮는 함수를 붙입니다(개발 전용 .cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자입니다.
 * @details 진단 · 비교 스위치(컬링 끄기 · 배치 묶기 끄기 …)를 런타임 파일의 일반 변수로 두면 배포 바이너리가 그 스위치를 받는다 — 변수는 개발 도구에만 있고 런타임은 이 창구만 둔다.
 */
#define SW_RENDER_FRAME_SETTINGS_OVERRIDE( id, settingsOverride )                          \
    static const ::sw::RenderFrameSettingsOverrideAutoRegister sw_renderFrameSettings_##id \
    {                                                                                      \
        settingsOverride                                                                   \
    }
