/**
 * @file RenderFrameSettings.cpp
 * @brief 렌더 설정 스위치의 전역 변수와, 그 값을 한 프레임 사본으로 뜨는 곳(게임 스레드)입니다.
 * @details 변수는 모두 익명 이름공간에 둔다 — 렌더 스레드 · 기록 워커가 도는 번역 단위는 이 이름을 볼 수 없다(헤더 머리말).
 *          콘솔 · 명령줄 · 사용자 설정은 이름(글)으로 변수를 찾으므로 바뀌지 않는다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Delegate/Subscription.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Registry/RegistrationUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"
#include "Engine/System/Config/EngineConfig.h"

#include <limits>

namespace sw
{
    namespace
    {
        constexpr RenderFrameSettings kDefaultSettings{}; // 범위 정의(`SW_GLOBAL_VARIABLE_RANGE`)가 기본값을 컴파일 때 견준다

        /// 그림자 맵 한 변의 상한 — 밉 상한을 넘는 한 변은 첨부를 만들지 못한다.
        constexpr int32 kMaxShadowMapResolution = static_cast<int32>( 1u << ( constant::render::kMaxTextureMipCount - 1 ) );

        // --- 렌더 품질 · 성능 설정(그림은 같거나 품질만 다르다 — 배포에도 있다). 진단 · 비교 스위치는 개발 도구가 사본을 덮는다(`RenderFrameSettings::AutoRegister`) ---

        /**
         * @brief `-gv_occlusionCulling=1`: GPU 컬링이 지난 프레임 장면 깊이로 가려진 인스턴스를 거릅니다(가림 타일). 컬링이 없는 백엔드(DX11)는 보지 않습니다.
         * @details 기본 끔 — 켜기 전에 무거운 장면에서 Release 로 재어 이득을 확인한다. 켜면 드러나는 물체가 한 프레임 늦게 나온다(지난 프레임 깊이로 본다).
         */
        SW_GLOBAL_VARIABLE( bool, gv_occlusionCulling, kDefaultSettings._bOcclusionCulling != SW_FALSE, "GPU 컬링의 가림 판정 — 지난 프레임 장면 깊이의 타일 최대 깊이 뒤의 인스턴스를 거른다 (컬링이 있는 백엔드)" );
        /** @brief `-gv_shadowCache=1`: 서 있는 점광 · 스폿 그림자의 정적 메시를 캐시 층에 한 번 그려 다시 씁니다(그림은 같다). */
        SW_GLOBAL_VARIABLE( bool, gv_shadowCache, kDefaultSettings._bShadowCache != SW_FALSE, "서 있는 점광 · 스폿 그림자의 정적 메시를 캐시 층에 한 번 그려 다시 쓴다 (정적 메시 MeshComponent::_bStatic 만, 그림은 같다)" );
        /** @brief `-gv_virtualShadowMap=1`: 방향광의 정적 그림자를 클립맵 페이지에 캐시합니다(`VirtualShadowClipmap`). 단계 텍스처 한도가 모자란 백엔드(웹)와 GPU 컬링이 꺼진 프레임은 켜지지 않습니다. */
        SW_GLOBAL_VARIABLE( bool, gv_virtualShadowMap, kDefaultSettings._bVirtualShadowMap != SW_FALSE, "방향광의 정적 그림자를 가상 그림자 페이지에 캐시한다 (정적 메시 MeshComponent::_bStatic 만, 웹은 켜지지 않는다)" );
        /**
         * @brief `-gv_shadowCascadeCulling=1`: 주 시점의 방향광 그림자를 캐스케이드마다 따로 컬링합니다(캐스케이드마다 컬링 슬롯 하나) — 같은 바이너리로 전/후를 비교합니다.
         * @details 0(기본)이면 모든 타일을 덮는 합친 상자 하나로 거른다. 이득은 `perf-compare --cases shadowCascadeCulling` 이 정한다.
         *          점광 · 스폿 타일이 컬링 슬롯 상한을 넘는 프레임은 0 이어도 나눈다(`FrameRenderer::assignCullSlots`).
         *          그림은 같고 비용만 다른 성능 설정이라 배포본에도 둔다(언리얼 `r.Shadow.*` cvar 와 같은 자리).
         */
        SW_GLOBAL_VARIABLE( bool, gv_shadowCascadeCulling, kDefaultSettings._bShadowCascadeCulling != SW_FALSE, "방향광 그림자를 캐스케이드마다 따로 컬링한다(0 이면 모든 타일을 덮는 상자 하나 — 전/후 비교용)" );
        /** @brief `-gv_meshletCulling=0`: `MATERIAL_TAG_MESHLET_CULLING` 배치도 배치 단위 간접 인자로 그립니다(그림은 같다). 개수 버퍼 간접 드로우가 없는 백엔드는 늘 배치 단위입니다. */
        SW_GLOBAL_VARIABLE( bool, gv_meshletCulling, kDefaultSettings._bMeshletCulling != SW_FALSE, "큰 정적 메시의 meshlet 컬링 (MATERIAL_TAG_MESHLET_CULLING 머티리얼, 개수 버퍼 간접 드로우가 있는 백엔드 — 그림은 같다)" );
        /** @brief `-gv_strandHair=0`: 가닥 머리카락을 시뮬레이션도 그리기도 하지 않습니다(품질 설정이라 배포에도 있다, 언리얼 `r.HairStrands.Enable`). */
        SW_GLOBAL_VARIABLE( bool, gv_strandHair, kDefaultSettings._bStrandHair != SW_FALSE, "가닥 머리카락(StrandHairComponent)의 시뮬레이션과 그리기 (컴퓨트가 있는 백엔드)" );
        /** @brief `-gv_waterRipple=0`: 물 잔물결 층(항적 · 물거품)을 시뮬레이션하지 않습니다(품질 설정이라 배포에도 있다, 언리얼 `r.Water.FluidSimulation` 자리). */
        SW_GLOBAL_VARIABLE( bool, gv_waterRipple, kDefaultSettings._bWaterRipple != SW_FALSE, "물 잔물결 층(WaterWakeComponent 의 항적 · 물거품)의 컴퓨트 시뮬레이션" );
        /**
         * @brief `-gv_shadowRadiusThreshold=<값>` · `-gv_viewRadiusThreshold=<값>`: GPU 컬링이 화면 반지름(경계 구, NDC 세로)이 문턱보다 작은 인스턴스를 뺍니다(0 = 끔, 컬링이 있는 백엔드만).
         * @details 그림자와 시점의 문턱은 따로다(언리얼 `r.Shadow.RadiusThreshold`, 기본 0.01 — https://indxzero.github.io/ue544cvarwiki/articles/r.shadow.radiusthreshold 가 옮긴 ShadowSetup.cpp).
         *          시점 기본 0 은 유니티 URP `m_SmallMeshScreenPercentage` 의 기본값이다(https://github.com/Unity-Technologies/Graphics 의 UniversalRenderPipelineAsset.cs).
         */
        SW_GLOBAL_VARIABLE_RANGE( float32, gv_shadowRadiusThreshold, kDefaultSettings._shadowRadiusThreshold, "방향광 그림자에서 빼는 캐스터의 화면 반지름 문턱 (0 끔)", 0.0f, 1.0f );
        SW_GLOBAL_VARIABLE_RANGE( float32, gv_viewRadiusThreshold, kDefaultSettings._viewRadiusThreshold, "시점에서 빼는 작은 인스턴스의 화면 반지름 문턱 (0 끔)", 0.0f, 1.0f );
        /** @brief `-gv_upscalerSharpness=<단계>`: FSR 1 RCAS 의 선명도를 줄이는 단계입니다(0 = 가장 선명, 1 단계마다 절반 — AMD FSRRcasCon 의 sharpness). AMD 예제 기본값은 0.2 다. */
        SW_GLOBAL_VARIABLE_RANGE( float32, gv_upscalerSharpness, kDefaultSettings._upscalerSharpness, "FSR 1 선명화(RCAS) 를 줄이는 단계 — 0 가장 선명, 1 마다 절반 (graphics.upscaler 가 spatial 일 때)", 0.0f,
                                  std::numeric_limits<float32>::max() );
        /** @brief `-gv_cloudShadows=0`: 볼륨 구름의 그림자 맵(CloudShadow 패스)을 끕니다 — 지면이 구름 그늘을 받지 않는다(언리얼 `r.VolumetricCloud.ShadowMap` 자리, 품질 설정이라 배포에도 있다). */
        SW_GLOBAL_VARIABLE( bool, gv_cloudShadows, kDefaultSettings._bCloudShadows != SW_FALSE, "볼륨 구름의 그림자 맵 — 끄면 지면 · 볼륨 안개가 구름 그늘을 받지 않는다 (CloudShadow 패스)" );
        /** @brief `-gv_cloudFarBake=1`: 볼륨 구름의 먼 부분을 맵에 구워 다시 읽습니다(CloudFarBake 패스, 품질 설정이라 배포에도 있다). 켜면 낮은 시선의 걸음 잡음이 고정됩니다. */
        SW_GLOBAL_VARIABLE( bool, gv_cloudFarBake, kDefaultSettings._bCloudFarBake != SW_FALSE, "먼 볼륨 구름을 맵에 구워 다시 읽는다 — 구름 · 빛 값이 그대로인 프레임은 먼 시선을 걷지 않는다 (CloudFarBake 패스)" );

        /**
         * @brief `-gv_asyncComputeMinThreads=<스레드 수>`: 비동기 컴퓨트 묶음이 지난 프레임에 디스패치한 스레드 수가 이보다 적으면 그래픽스 큐에서 돕니다(그림은 같다, 0 = 늘 컴퓨트 큐).
         * @details 기본값은 잰 값 둘에서 냈다 — 포크 · 조인의 렌더 스레드 시간은 프레임에 147 ~ 335 us, 라이트 그리드 그룹 하나(256 스레드)의 GPU 시간은 Vulkan 에서 약 17 us 다. 335 / 17 × 256 ≈ 5,045 스레드보다 적으면 모두 겹쳐도 든 시간을 못 번다(그룹 20 개로 올림).
         *          shortcut: 셰이더마다 다른 스레드 하나의 값은 보지 않는다, `-gv_asyncCompute=0/1` 측정이 장면마다 갈리면 패스마다의 무게를 둔다.
         */
        SW_GLOBAL_VARIABLE_RANGE( int32, gv_asyncComputeMinThreads, static_cast<int32>( kDefaultSettings._asyncComputeMinThreads ), "비동기 컴퓨트 큐로 보낼 최소 디스패치 스레드 수 — 적은 프레임은 그래픽스 큐에서 돈다 (0 늘 컴퓨트 큐)", 0,
                                  std::numeric_limits<int32>::max() );

        // --- 사용자 설정(Config 의 사용자 설정 스키마가 이름으로 쓴다 — `UserSettingsVariables.h` 의 다른 사용자 설정과 같은 값 경로) ---

        SW_GLOBAL_VARIABLE( int32, gv_upscaler, kDefaultSettings._upscaler, "업스케일 필터 0 선형 1 FSR 1 — 렌더 배율 뷰를 Present 가 키울 때 (사용자 설정 graphics.upscaler)" );
        SW_GLOBAL_VARIABLE_RANGE( int32, gv_shadowMapResolution, static_cast<int32>( kDefaultSettings._shadowMapResolution ), "그림자 맵 한 변 텍셀 수 (사용자 설정 graphics.shadowQuality 의 targetValue)", 1,
                                  kMaxShadowMapResolution );
        SW_GLOBAL_VARIABLE_RANGE( int32, gv_shadowFilter, kDefaultSettings._shadowFilter, "그림자 필터 0 PCF 3x3 1 PCSS(원천 크기로 반그림자 폭을 바꾼다) 2 지수 3 분산 — 2 · 3 은 방향광만이고 ShadowMoment 패스가 있는 파이프라인에서 켜진다 (사용자 설정 graphics.shadowFilter 는 0 · 1)", 0,
                                  static_cast<int32>( ShadowFilterMode::Count ) - 1 );
        SW_GLOBAL_VARIABLE( int32, gv_postQuality, kDefaultSettings._postQuality, "후처리 품질 0~3 — 패스의 _minPostQuality 보다 낮으면 건너뛴다 (사용자 설정 graphics.postQuality)" );
        SW_GLOBAL_VARIABLE( bool, gv_motionBlur, kDefaultSettings._bMotionBlur != SW_FALSE, "모션 블러 (사용자 설정 graphics.motionBlur, MotionBlur 패스가 읽는다)" );
        SW_GLOBAL_VARIABLE( AntiAliasingMethod, gv_antiAliasing, kDefaultSettings._antiAliasing, "안티에일리어싱 None · FXAA · TAA — TAA 패스가 없는 파이프라인은 TAA 를 FXAA 로 그린다 (사용자 설정 graphics.antiAliasing)" );
        /**
         * @brief `-gv_displayOutput=<SRGBNonLinear|HDR10ST2084|ExtendedSRGBLinear>`: 화면 출력 색 공간입니다(사용자 설정 display.hdr). 백엔드 · 모니터가 받지 않으면 정보 로그 한 줄과 SDR 이다(`DisplayOutputDesc::resolve`).
         * @details 실행 중에 바꾸면 엔진 렌더러가 다음 프레임 앞에서 스왑체인을 다시 만든다(창 크기 바뀜과 같은 길 — `EngineRenderer::DisplayOutput::apply`). 언리얼 `r.HDR.EnableHDROutput` · `r.HDR.Display.OutputDevice` 자리다.
         */
        SW_GLOBAL_VARIABLE( RHIColorSpace, gv_displayOutput, kDefaultSettings._displayOutput._colorSpace, "화면 출력 색 공간 SRGBNonLinear(SDR) · HDR10ST2084(HDR10) · ExtendedSRGBLinear(scRGB) — 받지 않는 모니터는 SDR (사용자 설정 display.hdr)" );
        SW_GLOBAL_VARIABLE_RANGE( float32, gv_displayPaperWhite, kDefaultSettings._displayOutput._paperWhiteNits, "HDR 출력의 종이 흰색(nits) — 장면 흰색 · UI 의 휘도 (사용자 설정 display.hdrPaperWhite)",
                                  DisplayOutputDesc::kMinPaperWhiteNits, DisplayOutputDesc::kMaxPaperWhiteNits );
        SW_GLOBAL_VARIABLE_RANGE( float32, gv_displayMaxLuminance, kDefaultSettings._displayOutput._maxLuminanceNits, "HDR 출력의 최대 휘도(nits) — 톤 곡선이 닿는 휘도 (사용자 설정 display.hdrMaxLuminance)",
                                  DisplayOutputDesc::kMinMaxLuminanceNits, DisplayOutputDesc::kMaxMaxLuminanceNits );

        /** @brief 붙은 덮는 함수입니다(이미지에 하나 — 둘째는 거절). 걸기 · 떼기는 정적 초기화 · 종료 때, 부르기는 게임 스레드(`capture`)만. */
        SW_DEFINE_SUBSCRIPTION_TARGET( getOverrideTarget, build::PresentInDev<void( RenderFrameSettings& )>, "RenderFrameSettingsOverride" )
    } // namespace

    RenderFrameSettings RenderFrameSettings::capture()
    {
        // 엔진 서비스가 묶이기 전(렌더러 기동)은 게임 스레드 하나뿐이라 확인할 주인이 아직 없다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().ensureMainThread();
        RenderDiagnostics::publish(); // 패킷 밖 소비자(bindless 검사 · 셰이더 컴파일)의 원자 사본도 같은 자리에서 내보낸다
        RenderFrameSettings settings;
        settings._diagnostics               = RenderDiagnostics::get();
        settings._displayOutput._colorSpace = gv_displayOutput;
        // 수 변수의 범위는 정의가 지킨다(`SW_GLOBAL_VARIABLE_RANGE` — 범위 밖 값은 입구가 거절한다).
        settings._displayOutput._paperWhiteNits   = gv_displayPaperWhite;
        settings._displayOutput._maxLuminanceNits = gv_displayMaxLuminance;
        settings._upscalerSharpness               = gv_upscalerSharpness;
        settings._shadowRadiusThreshold           = gv_shadowRadiusThreshold;
        settings._viewRadiusThreshold             = gv_viewRadiusThreshold;
        // 짝수로 올린다 — PCF 의 쌍선형 묶음 탭(`filterAtlas`)은 캐스케이드 타일(한 변의 절반) 텍셀 격자가 아틀라스 격자와 맞아야 한다.
        settings._shadowMapResolution    = ( static_cast<uint32>( static_cast<int32>( gv_shadowMapResolution ) ) + 1u ) & ~1u;
        settings._asyncComputeMinThreads = static_cast<uint32>( static_cast<int32>( gv_asyncComputeMinThreads ) );
        settings._postQuality            = gv_postQuality;
        settings._upscaler               = gv_upscaler;
        settings._shadowFilter           = gv_shadowFilter;
        settings._bOcclusionCulling      = gv_occlusionCulling ? SW_TRUE : SW_FALSE;
        settings._bShadowCache           = gv_shadowCache ? SW_TRUE : SW_FALSE;
        settings._bShadowCascadeCulling  = gv_shadowCascadeCulling ? SW_TRUE : SW_FALSE;
        settings._bVirtualShadowMap      = gv_virtualShadowMap ? SW_TRUE : SW_FALSE;
        settings._bMeshletCulling        = gv_meshletCulling ? SW_TRUE : SW_FALSE;
        settings._bStrandHair            = gv_strandHair ? SW_TRUE : SW_FALSE;
        settings._bWaterRipple           = gv_waterRipple ? SW_TRUE : SW_FALSE;
        settings._bMotionBlur            = gv_motionBlur ? SW_TRUE : SW_FALSE;
        settings._antiAliasing           = gv_antiAliasing;
        settings._bCloudShadows          = gv_cloudShadows ? SW_TRUE : SW_FALSE;
        settings._bCloudFarBake          = gv_cloudFarBake ? SW_TRUE : SW_FALSE;
        // 설정 층(플랫폼 · 품질 단계)이 끈 기능은 파이프라인에 패스가 있어도 돌리지 않는다. 씬 쿠킹의 대조와 같은 판정이다(언리얼 r.DepthOfFieldQuality · r.MotionBlurQuality).
        // 렌더러 기동 때(엔진 서비스가 묶이기 전) 뜬 사본은 기본값(켬)이다. 패킷은 패킷마다 다시 뜬 사본을 쓴다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            const RenderSettings& renderConfig = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
            settings._bDepthOfField            = renderConfig.isFeatureScaledOff( RenderPipelineFeature::DepthOfField ) == false ? SW_TRUE : SW_FALSE;
            settings._bMotionBlur              = gv_motionBlur && renderConfig.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) == false ? SW_TRUE : SW_FALSE;
        }
        // 배포에는 덮는 쪽이 없다(칸이 컴파일 때 nullptr) — 진단 값은 늘 기본값(배포 동작)이다.
        const RenderFrameSettingsOverride settingsOverride = getOverrideTarget().get();
        if ( settingsOverride != nullptr )
            settingsOverride( settings );
        return settings;
    }

    Subscription RenderFrameSettings::subscribe( RenderFrameSettingsOverride settingsOverride )
    {
        return RegistrationUtil::bindOrLogError( getOverrideTarget(), settingsOverride, "Render frame settings override" );
    }
} // namespace sw
