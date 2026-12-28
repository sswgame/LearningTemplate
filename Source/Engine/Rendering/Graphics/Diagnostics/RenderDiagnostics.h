/**
 * @file RenderDiagnostics.h
 * @brief 렌더러 진단 정책입니다 — 진단 패스(셰이더 assert · NaN 감시) · 셰이더 컴파일 옵션 · 검증 수준 · 비교용 생산자 · 진단 보기를 값 하나(`RenderDiagnosticsPolicy`)로 묻는 창구입니다.
 * @details 런타임(RHI · 셰이더 캐시 · 렌더러)은 `RenderDiagnostics::get` 만 묻고 누가 값을 채우는지 모른다. 개발 도구가 `SW_RENDER_DIAGNOSTICS_PROVIDER` 한 줄로
 *          채우는 함수를 붙이고(실행 인자 · 콘솔 · 에디터 창이 바꾸는 개발 변수를 읽는다), 아무것도 붙지 않으면 기본값(진단 없음, GPU 라이트 그리드)이다.
 *          Shipping 은 `get` 이 상수 기본값이라 진단 분기가 접혀 바이너리에서 빠진다. 진단마다 setter · 변수를 늘리지 않고 이 구조체에 칸을 더한다.
 *          스레드: 채우는 함수(개발 변수를 읽는다)는 게임 스레드만 부른다(`publish`). 렌더 스레드 · 기록 워커 · 셰이더 컴파일은 `publish` 가 내보낸
 *          원자 사본만 읽는다 — 개발 변수는 콘솔 · 에디터가 게임 스레드에서 잠금 없이 쓰기 때문이다(언리얼 콘솔 변수의 렌더 스레드 사본 `GetValueOnRenderThread` 와 같은 생각).
 *          언리얼은 같은 자리를 `r.ShaderDevelopmentMode` · `r.CheckNaN` · `r.Shaders.Optimize` 같은 개발 콘솔 변수로 두고 Shipping 에서 컴파일 아웃한다 —
 *          여기서는 변수는 개발 도구에 두고 런타임에는 정책 값 하나만 남긴다(Godot 의 RenderingServer 디버그 설정 묶음과 같은 모양).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/RegistrationList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class RHISurfaceTransform : uint8; // 정의는 RHISurfaceTransform.h(리플렉션 열거라 이 헤더가 끌지 않는다)

    /**
     * @enum LightGridProducer
     * @brief 라이트 그리드를 누가 만드는지입니다. 진단 정책이 고르고(개발 도구 `-gv_lightCulling`) 기본은 GPU 입니다.
     * @details 리플렉션 enum 이라 명령줄이 이름으로 고른다(`-gv_lightCulling=CPU`). 숫자는 받지 않는다.
     */
    ENUM()
    enum class LightGridProducer : uint8
    {
        None,  ///< 그리드 없이 목록 전체를 돈다(비교 기준)
        CPU,   ///< `LightGrid::populate` 가 만들어 동적 버퍼로 올린다
        GPU,   ///< 컴퓨트 light_grid.hlsl 이 기본 힙 버퍼에 만든다(`dispatchLightGrid`(LightGridPassExecutor.cpp))
        Count, ///< 끝 표식(생산자 수). 값으로 쓰지 않는다
    };

    /**
     * @brief 안개 패스의 진단 보기입니다. 저작 값은 바꾸지 않는다 — 같은 프레임 조건에서 그림만 다르게 낸다.
     * @details 언리얼의 Buffer Visualization · 분할 비교와 같은 자리다. 진단 보기는 볼륨이 켜진 주 시점에서만 뜻이 있고, 꺼졌으면 단면은 검정이다(이유는 `FogVolumeState`).
     */
    ENUM()
    enum class FogDebugView : uint8
    {
        None,          ///< 보통 그림
        Compare,       ///< 화면 왼쪽 반은 볼륨 안개, 오른쪽 반은 평범한 안개(같은 프레임 · 같은 설정)
        Scattering,    ///< froxel 단면(`RenderDiagnosticsPolicy::_fogDebugSlice` 번째 거리 조각까지 누적한 산란 rgb)을 화면 칸 그대로
        Transmittance, ///< 같은 단면의 투과율(흰색 1 = 안개 없음)
    };

    /**
     * @enum BindlessIndexCheck
     * @brief 셰이더에 넘기기 직전의 bindless 인덱스 검사 수준입니다(개발 기능의 `BindlessIndexValidationLayer` 가 읽는다). 뒤의 수준은 앞의 것을 포함한다.
     */
    ENUM()
    enum class BindlessIndexCheck : uint8
    {
        Off,         ///< 검사하지 않는다
        DeadIndex,   ///< 죽은 번호를 오류로 남긴다
        TraceAbsent, ///< 죽은 번호와 "없음"(kInvalidDescriptorIndex)이 셰이더로 가는 자리(정보)까지 남긴다
    };

    /**
     * @enum RenderDiagnosticSwitch
     * @brief 진단 패스를 켜는 정책 스위치의 이름입니다. 패스 종류 표의 줄이 이 이름으로 스위치를 가리키고(`_diagnosticRequest`) `RenderDiagnosticsPolicy::isSwitchOn` 이 칸으로 푼다.
     * @details 스위치를 더할 때는 열거자와 `isSwitchOn` 의 줄을 함께 더한다(빠뜨리면 `-Werror=switch` 가 멈춘다). 그 스위치로 켜는 패스 종류를 더하는 데는 코드가 필요 없다.
     */
    ENUM()
    enum class RenderDiagnosticSwitch : uint8
    {
        None,     ///< 진단 패스가 아니다
        NanCheck, ///< `RenderDiagnosticsPolicy::_bNanCheck`
    };

    /**
     * @struct RenderDiagnosticsPolicy
     * @brief 이 실행의 렌더러 진단 값입니다. 기본값이 배포 동작이다. 묻는 쪽마다 필요한 칸만 읽는다.
     * @details 셰이더 메시지는 패스를 가리지 않는 스위치다 — 켜면 모든 패스가 메시지 변형이다(`RenderPassTypeInfo::selectShader`).
     */
    struct RenderDiagnosticsPolicy
    {

        uint8               _bGPUMessages{ SW_FALSE };                      ///< 셰이더 메시지(`SW_GPU_PRINT_TEXT` · `SW_GPU_LOG` · `SW_GPU_ASSERT`) 변형으로 컴파일하고 링 버퍼를 건다(`GPUMessageChannel`) — 실행 중에 바꾸면 패스 자원을 다시 짓는다(`FrameRenderer::executePacket`)
        uint8               _gpuMessageLogBudget{ 4 };                      ///< `SW_GPU_LOG` 가 메시지 id 하나당 한 프레임에 적는 기록 수(`GPUMessageChannel::updateControl`)
        uint8               _bNanCheck{ SW_FALSE };                         ///< 패스 출력의 NaN · Inf 를 컴퓨트로 센다(`GPUNanCheck`, 진단 패스 `NanCheck`) — 실행 중에 바꾸면 다음 프레임부터 든다(`FrameRenderer::ensurePassResources`)
        uint8               _bShaderDebugCodegen{ SW_FALSE };               ///< 실행 중 셰이더 컴파일을 디버그 코드젠으로(RenderDoc 에서 한 줄씩, `ShaderCacheSubsystem::makeLiveCompileDesc`)
        BindlessIndexCheck  _bindlessIndexCheck{ BindlessIndexCheck::Off }; ///< bindless 인덱스 검사 수준(`BindlessIndexValidationLayer`)
        LightGridProducer   _lightGridProducer{ LightGridProducer::GPU };   ///< 라이트 그리드 생산자(`FrameRenderer::selectLightGridProducer`)
        FogDebugView        _fogDebugView{ FogDebugView::None };            ///< 안개 패스의 진단 보기(`FrameFog::makeDebugParams`)
        uint8               _fogDebugSlice{ 16 };                           ///< 진단 단면의 거리 조각(0 .. `SW_FOG_VOLUME_DIM_Z` - 1, 큰 번호가 먼 조각 — 범위 밖은 읽는 쪽이 자른다)
        RHISurfaceTransform _forcedSurfaceTransform{};                      ///< 데스크톱 화면 회전 시험(0 = Identity). 렌더 스레드가 패킷의 사본으로 프레임 앞에 장치에 넘긴다(`IRHIDevice::setForcedSurfaceTransform`)
        uint8               _bForcedHDROutput{ SW_FALSE };                  ///< 모니터 능력을 묻지 않고 HDR 출력을 받는 것으로 친다(`EngineRenderer::applyDisplayOutput` · `DXGISwapChain` 이 묻는다)
        uint32              _psoVariantDelayFrames{ 0 };                    ///< 기본 변형이 아닌 머티리얼 변형 PSO 의 생성을 이만큼 늦춘다(`IMaterialPSODelayHook` 를 건 개발 도구가 읽는다)

        /** @brief 진단 패스의 스위치 @p request 가 켜졌는지입니다. None 은 false 입니다(`RenderPassTypeInfo::isDiagnosticRequested`). */
        [[nodiscard]] bool isSwitchOn( RenderDiagnosticSwitch request ) const
        {
            bool bOn = false;
            switch ( request )
            {
                case RenderDiagnosticSwitch::None:
                    break;
                case RenderDiagnosticSwitch::NanCheck:
                    bOn = _bNanCheck != SW_FALSE;
                    break;
            }
            return bOn;
        }
    };

    /** @brief 정책을 채우는 함수입니다. 기본값으로 만든 @p inoutPolicy 에서 바꿀 칸만 씁니다. 게임 스레드에서만 불린다(`RenderDiagnostics::publish` · 등록) — 다른 스레드는 내보낸 사본을 읽는다. */
    using RenderDiagnosticsProvider = void ( * )( RenderDiagnosticsPolicy& inoutPolicy );

    /**
     * @class RenderDiagnostics
     * @brief 진단 정책의 창구입니다. 채우는 쪽은 이미지에 하나만 붙는다 — 둘째 등록은 오류로 거절한다(어느 쪽 값인지 모르게 섞지 않는다).
     */
    class SW_API RenderDiagnostics
    {
    public:
        /** @brief 마지막으로 내보낸(`publish`) 진단 정책입니다. 어느 스레드에서든 부른다. 채우는 쪽이 없으면 기본값이고, Shipping 은 늘 기본값(상수)입니다. 실행 중에 바뀐 개발 변수는 다음 `publish`(다음 프레임)부터 든다. */
        [[nodiscard]] static RenderDiagnosticsPolicy get()
        {
            if constexpr ( build::kShipping )
                return RenderDiagnosticsPolicy{};
            else
                return loadPublished();
        }

        /**
         * @brief 채우는 함수로 정책을 새로 떠 원자 사본으로 내보냅니다. 게임 스레드 전용(Debug 단언)입니다.
         * @details 엔진이 명령줄이 든 뒤(렌더러 · 셰이더 캐시 기동 전) 한 번, 그 뒤 프레임마다 패킷을 짓기 시작할 때(`RenderFrameSettings::capture`) 부른다. 붙일 때도 한 번 내보낸다.
         *          렌더러의 프레임 경로는 패킷에 실린 그 프레임 값(`RenderFrameSettings::_diagnostics`)을 읽고, 이 사본은 패킷 밖 소비자(bindless 검사 · 셰이더 컴파일)가 읽는다.
         */
        static void publish();

        /**
         * @brief 채우는 함수를 붙이고 그 붙임을 소유하는 구독을 돌려줍니다. 이미 붙어 있으면 오류를 남기고 빈 구독입니다. 붙이면 한 번 내보낸다.
         * @details 구독이 풀리면 칸만 비운다. 내보낸 사본은 다음 `publish`(다음 프레임의 `RenderFrameSettings::capture`)가 기본값으로 바꾼다. 사본은 값이라 뗀 이미지를 가리키지 않는다.
         */
        [[nodiscard]] static Subscription subscribeProvider( RenderDiagnosticsProvider provider );

    private:
        static RenderDiagnosticsPolicy loadPublished();
    };

    /** @brief `SW_RENDER_DIAGNOSTICS_PROVIDER` 가 두는 정적 등록자입니다(공통 틀 `StaticAutoRegister`). */
    SW_DEFINE_STATIC_AUTO_REGISTER( RenderDiagnosticsAutoRegister, RenderDiagnosticsProvider, &RenderDiagnostics::subscribeProvider );
} // namespace sw

/** @brief 진단 정책을 채우는 함수를 붙입니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자입니다. */
#define SW_RENDER_DIAGNOSTICS_PROVIDER( id, provider )                         \
    static const ::sw::RenderDiagnosticsAutoRegister sw_renderDiagnostics_##id \
    {                                                                          \
        provider                                                               \
    }
