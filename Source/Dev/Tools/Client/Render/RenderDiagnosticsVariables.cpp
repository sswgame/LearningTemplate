/**
 * @file RenderDiagnosticsVariables.cpp
 * @brief 렌더러 진단 정책(`RenderDiagnosticsPolicy`)을 채우는 개발 변수들입니다 — 실행 인자 · 콘솔 · 에디터 창(볼륨 안개)이 바꾸고, 렌더러는 `RenderDiagnostics::get` 으로만 묻는다.
 * @details 예전에는 이 변수들이 런타임 파일(GPUAssert · GPUNanCheck · FrameRenderer · FrameFog · BindlessIndexValidator · ShaderCacheSubsystem)에 흩어져 배포 바이너리에 이름이 남았다.
 *          이름은 그대로라 시나리오 · 스크립트의 `-gv_…` 는 바뀌지 않는다. `fill` 은 게임 스레드의 `RenderDiagnostics::publish`(프레임마다)만 부르고, 렌더 쪽은 그 사본을 읽는다(실행 중에 바꾼 값이 다음 프레임부터 든다) —
 *          셰이더 assert · NaN 감시는 렌더러 초기화 때 PSO · 버퍼를 정하므로 명령줄로 준다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Debug/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"

#include <limits>

namespace sw
{
    namespace
    {
        /**
         * @brief Debug 는 늘 죽은 번호를 검사하고, Release 는 성능 측정에 쓰는 빌드라 끈다(필요할 때 켠다). 선언을 하나로 두어 도구(launch-args)가 한 변수로 읽는다.
         * @details 자동화 체인(ctest `Scenario.*`)은 구성과 무관하게 `-gv_validateBindlessIndex=DeadIndex` 로 켠다(Test/Integration/Scenario/CMakeLists.txt — 부하 측정은 빼고).
         */
        constexpr BindlessIndexCheck kDefaultBindlessIndexCheck = build::kDebug ? BindlessIndexCheck::DeadIndex : BindlessIndexCheck::Off;
        /// 정책의 uint8 칸(안개 단면 · 메시지 예산)에 담을 수 있는 범위입니다. froxel 조각 수로 자르는 일은 렌더러가 한다.
        constexpr int32 kUint8FieldMin = 0;
        constexpr int32 kUint8FieldMax = static_cast<int32>( std::numeric_limits<uint8>::max() );
    } // namespace

    /**
     * @brief `-gv_gpuMessages=1`: 메시지를 가진 셰이더(`RenderPassTraitFlag::kGPUMessageTarget`)를 `SW_GPU_MESSAGES_ENABLED` 변형으로 컴파일하고 링 버퍼를 건다 — assert · 출력 · 로그를 CPU 가 몇 프레임 뒤 로그로 낸다.
     * @details 예전 이름은 `-gv_gpuAssert` 였다(assert 만 실었다). 출력(`SW_GPU_PRINT`)은 `gpu.inspect x y` · `gpu.thread n` 이 고른 픽셀 · 스레드만 적는다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_gpuMessages, false, "셰이더 메시지(SW_GPU_PRINT · SW_GPU_LOG · SW_GPU_ASSERT) 를 켠다 - 셰이더가 UAV 링에 기록하고 CPU 가 몇 프레임 뒤 로그로 낸다" );
    /** @brief `-gv_gpuMessageLogBudget=N`: `SW_GPU_LOG` 가 메시지 id 하나당 한 프레임에 적는 기록 수(언리얼 ShaderPrint 의 최대 글자 수와 같은 상한). */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_gpuMessageLogBudget, RenderDiagnosticsPolicy{}._gpuMessageLogBudget, "SW_GPU_LOG 가 메시지 id 하나당 한 프레임에 적는 기록 수 (0 .. 255)", kUint8FieldMin,
                                   kUint8FieldMax );
    /** @brief `-gv_nanCheck=1`: 그래프가 끝난 뒤 주 시점의 부동소수 패스 출력을 컴퓨트로 훑어 NaN · Inf 를 패스 이름과 함께 로그로 낸다(언리얼 r.CheckNaN, DX12 · Vulkan 만). */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_nanCheck, false, "패스 출력 텍스처의 NaN/Inf 를 컴퓨트로 세고 패스 이름과 함께 로그로 낸다 (DX12 · Vulkan 만)" );
    /** @brief `-gv_shaderDebugCodegen=1`: 실행 중 셰이더 컴파일을 디버그 코드젠으로(RenderDoc 에서 한 줄씩, 언리얼 `r.Shaders.Optimize=0`). 기동 때 컴파일한 셰이더도 따르므로 명령줄로 준다. */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_shaderDebugCodegen, false, "실행 중 셰이더 컴파일을 디버그 코드젠으로(RenderDoc 에서 한 줄씩) — 기본은 쿠킹과 같은 최적화 코드젠" );
    /**
     * @brief `-gv_validateBindlessIndex=<수준>`: 셰이더에 넘기기 직전의 bindless 인덱스 검사(Graphics README "함정과 주의").
     * @details Debug 는 늘 죽은 번호를 검사한다. Release 는 성능 측정에 쓰는 빌드라(검사는 드로우마다 읽기 잠금 하나) 끄고 필요할 때 켠다 — 자동화 체인은 인자로 켠다.
     *          TraceAbsent 는 "없음" 번호가 셰이더로 가는 자리도 남긴다 — 드라이버가 디스크립터 읽기를 분기 앞으로 끌어올려 디바이스를 잃었을 때 후보를 고른다.
     */
    SW_TEST_GLOBAL_VARIABLE( BindlessIndexCheck, gv_validateBindlessIndex, kDefaultBindlessIndexCheck,
                             "셰이더에 넘기는 bindless 인덱스 검사 (Off / DeadIndex=죽은 번호, Debug 기본 / TraceAbsent='없음' 번호가 가는 자리까지)" );
    /** @brief `-gv_lightCulling=<생산자>`: 라이트 그리드 생산자 — None 은 그리드 없이 목록 전체(비교 기준), CPU 는 CPU 클러스터 그리드, GPU(기본 · 배포)는 컴퓨트 그리드. 학습용으로 셋을 나란히 본다. */
    SW_TEST_GLOBAL_VARIABLE( LightGridProducer, gv_lightCulling, LightGridProducer::GPU, "라이트 컬링 (None=그리드 없이 목록 전체, CPU=CPU 클러스터 그리드, GPU=GPU 클러스터 그리드)" );
    /** @brief `-gv_fogDebugView=<보기>`: 안개 패스의 진단 보기. 에디터의 볼륨 안개 창이 이 이름으로 고른다. */
    SW_TEST_GLOBAL_VARIABLE( FogDebugView, gv_fogDebugView, FogDebugView::None, "안개 진단 보기 (None / Compare=왼쪽 볼륨 · 오른쪽 평범 / Scattering / Transmittance=froxel 단면)" );
    /** @brief `-gv_fogDebugSlice=N`: 진단 단면의 거리 조각(큰 번호가 먼 조각, 그 조각까지 누적한 값). 범위 밖은 렌더러가 froxel 조각 수로 자른다. */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_fogDebugSlice, RenderDiagnosticsPolicy{}._fogDebugSlice, "안개 진단 단면의 거리 조각 (0 .. 31, 큰 번호가 먼 조각)", kUint8FieldMin, kUint8FieldMax );
    /**
     * @brief `-gv_forceScreenRotation=Rotate90`: 데스크톱에서 주 스왑체인 이미지를 미리 돌린 크기로 만들어 Android 회전 화면과 같은 길(화면 쓰기의 정점 회전)로 그린다.
     * @details 받는 백엔드는 DX11 · DX12 · OpenGL 이다(`IRHIDevice::supportsForcedSurfaceTransform`). 사진(캡처)은 논리 방향이라 돌리지 않은 그림과 같아야 한다.
     *          언리얼은 모바일 미리보기(PIE 의 기기 방향)로, 유니티는 Device Simulator 로 같은 시험을 한다(기억에 의존한 비교).
     */
    SW_TEST_GLOBAL_VARIABLE( RHISurfaceTransform, gv_forceScreenRotation, RenderDiagnosticsPolicy{}._forcedSurfaceTransform,
                             "주 스왑체인을 미리 돌려 그린다 (Identity 끔 / Rotate90 / Rotate180 / Rotate270, 데스크톱 회전 시험용)" );
    /**
     * @brief `-gv_forceHDROutput=1`: 모니터가 HDR10 을 받지 않아도 주 스왑체인을 HDR 로 만들어 HDR 인코딩(`FrameDisplayEncode`)을 그대로 그린다. `-gv_displayOutput=HDR10ST2084` 와 함께 쓴다.
     * @details 받는 백엔드는 DX11 · DX12 다(`IRHIDevice::supportsForcedHDROutput`). SDR 모니터에서는 화면이 틀리게 보이므로 판정은 `-gv_screenshotBackBuffer` 사진으로 한다.
     *          언리얼(`r.HDR.EnableHDROutput`) · 유니티(`HDROutputSettings`)는 모니터가 받지 않으면 켜지 않고, 강제 스위치가 없다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_forceHDROutput, RenderDiagnosticsPolicy{}._bForcedHDROutput != SW_FALSE, "모니터 HDR 능력을 묻지 않고 HDR 출력을 켠다 (true=SDR 모니터에서도 HDR 인코딩, 무인 시험용)" );
    /**
     * @brief `-gv_psoVariantDelayFrames=<N>` 이면 기본 변형이 아닌 머티리얼 변형 PSO 를 N 프레임 늦게 만들기 시작합니다(대신 그리기 시나리오 · 진단용).
     * @details 결정적 실행은 PSO 를 그 프레임에 다 만들어 `Building` 이 보이지 않는다. 늦추면 그동안 기본 변형으로 대신 그리고(`Render.PSOBaseFallbackBatches`), 준비된 뒤 그림이 같아야 한다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_psoVariantDelayFrames, static_cast<int32>( RenderDiagnosticsPolicy{}._psoVariantDelayFrames ), "기본 변형이 아닌 머티리얼 변형 PSO 생성을 늦추는 프레임 수 (0=늦추지 않음, 대신 그리기 시나리오용)",
                                   0, MathUtil::kMaxInt32 );

    namespace
    {
        struct RenderDiagnosticsVariablesInternal
        {
            // uint8 칸에 담기는 범위는 두 변수의 정의가 지킨다(`SW_TEST_GLOBAL_VARIABLE_RANGE`).
            static void fill( RenderDiagnosticsPolicy& inoutPolicy )
            {
                inoutPolicy._bGPUMessages           = gv_gpuMessages ? SW_TRUE : SW_FALSE;
                inoutPolicy._gpuMessageLogBudget    = static_cast<uint8>( static_cast<int32>( gv_gpuMessageLogBudget ) );
                inoutPolicy._bNanCheck              = gv_nanCheck ? SW_TRUE : SW_FALSE;
                inoutPolicy._bShaderDebugCodegen    = gv_shaderDebugCodegen ? SW_TRUE : SW_FALSE;
                inoutPolicy._bindlessIndexCheck     = gv_validateBindlessIndex;
                inoutPolicy._lightGridProducer      = gv_lightCulling;
                inoutPolicy._fogDebugView           = gv_fogDebugView;
                inoutPolicy._fogDebugSlice          = static_cast<uint8>( static_cast<int32>( gv_fogDebugSlice ) );
                inoutPolicy._forcedSurfaceTransform = gv_forceScreenRotation;
                inoutPolicy._bForcedHDROutput       = gv_forceHDROutput ? SW_TRUE : SW_FALSE;
                inoutPolicy._psoVariantDelayFrames  = static_cast<uint32>( static_cast<int32>( gv_psoVariantDelayFrames ) );
            }
        };
    } // namespace

    SW_RENDER_DIAGNOSTICS_PROVIDER( DevToolsVariables, &RenderDiagnosticsVariablesInternal::fill );
} // namespace sw
