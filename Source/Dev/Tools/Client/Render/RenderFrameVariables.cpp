/**
 * @file RenderFrameVariables.cpp
 * @brief 프레임 렌더 설정 사본(`RenderFrameSettings`)의 진단 · 비교 칸을 덮는 개발 변수들입니다 — 실행 인자 · 콘솔이 바꾸고 다음 프레임의 패킷부터 든다.
 * @details 런타임은 사본의 기본값(배포 동작)만 안다. 변수가 런타임 파일에 있으면 배포 실행 파일이 컬링 · 배치 묶기를 끄는 인자를 받았다.
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Renderer/Frame/Packet/RenderFrameSettings.h"

namespace sw
{
    namespace
    {
        constexpr RenderFrameSettings kDefaultFrameSettings{}; // 범위 정의(`SW_TEST_GLOBAL_VARIABLE_RANGE`)가 기본값을 컴파일 때 견준다
    } // namespace

    /**
     * @brief `-gv_gpuCulling=0` 이면 GPU 컬링 컴퓨트 디스패치를 건너뜁니다(인다이렉트 드로우는 그대로 실행합니다).
     * @details 간접 인자는 GPUScene 이 CPU 에서 이미 채워 두므로, 이 디스패치만 빼면 "컴퓨트가 인자를 망치는가" 를 백엔드별로 가를 수 있다. 기본은 켬이다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_gpuCulling, kDefaultFrameSettings._bGPUCulling != SW_FALSE, "GPU 컬링 컴퓨트 디스패치 (false=건너뜀, 진단용)" );
    /**
     * @brief `-gv_meshMorphDebugMode=<모드>`: 메시 모프 진단입니다. SkipDispatch 의 정답은 레스트 포즈와 같은 이미지다 — 컴퓨트가 아예 돌지 않으므로 "컴퓨트가 범인인가" 를 가른다.
     */
    SW_TEST_GLOBAL_VARIABLE( MeshMorphDiagMode, gv_meshMorphDebugMode, kDefaultFrameSettings._meshMorphDebugMode, "메시 모프 진단 (Normal 평소 / ForceOn 강제 켬 / SkipDispatch 디스패치 생략)" );
    /**
     * @brief `-gv_drawMerge=0` 이면 같은 PSO 와 머티리얼의 연속 배치를 멀티 드로우 하나로 묶지 않고 배치마다 한 번씩 부릅니다.
     * @details 묶은 이미지와 묶지 않은 이미지가 같아야 한다. 다르면 배치 테이블(g_SwBatches)이나 드로우 ID 가 틀린 것이다. 기본은 묶는 것이다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_drawMerge, kDefaultFrameSettings._bDrawMerge != SW_FALSE, "씬 배치 멀티 드로우 묶기 (false=배치마다 호출, 진단용)" );
    /**
     * @brief `-gv_asyncCompute=0` 이면 `_queue="AsyncCompute"` 프레임 패스도 그래픽스 큐에서 돕니다(시작 인자 — 파이프라인을 묶을 때 계획한다).
     * @details 비동기 큐가 이득인지는 측정으로 정한다(같은 장면에서 켜고 끈 GPU 프레임 시간). 능력이 없는 백엔드는 이 값과 상관없이 그래픽스 큐다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_asyncCompute, kDefaultFrameSettings._bAsyncCompute != SW_FALSE, "프레임 패스의 비동기 컴퓨트 큐 (false=모두 그래픽스 큐, 측정용)" );
    /**
     * @brief `-gv_transientAliasing=0` 이면 뷰 그래프의 트랜지언트 첨부가 텍스처를 나누지 않습니다(시작 인자 — 콜백을 묶을 때 계획한다).
     * @details 나눈 그림과 나누지 않은 그림이 같아야 한다 — 다르면 계획이 겹치는 수명을 놓쳤다. 메모리는 `RT.Frame.transientAliases` 가 센다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_transientAliasing, kDefaultFrameSettings._bAliasTransients != SW_FALSE, "뷰 그래프 트랜지언트 첨부의 텍스처 나눔 (false=첨부마다 텍스처, 진단용)" );
    /**
     * @brief `-gv_vertexPool=0` 이면 씬 메시 정점을 한 풀 버퍼에 모으지 않고 메시마다 자기 정점 버퍼로 그립니다.
     * @details 풀을 켠 이미지와 끈 이미지는 같아야 한다. 다르면 간접 인자의 startVertex 나 SV_VertexID 의 API 차이를 잘못 다룬 것이다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_vertexPool, kDefaultFrameSettings._bVertexPool != SW_FALSE, "씬 메시 정점 풀 (false=메시마다 정점 버퍼, 진단용)" );
    /**
     * @brief `-gv_psoAsync=0` 이면 머티리얼 변형 PSO 를 빌더 스레드가 아니라 렌더 스레드가 셋업 구간에서 모두 만듭니다(옛 동작 - A/B 측정 · 진단용).
     * @details 기본은 빌더 스레드입니다(`MaterialPSOBuilder`). 스레드를 쓸 수 없는 백엔드(GL)는 이 값과 상관없이 렌더 스레드가 프레임당 시간 예산 안에서 만듭니다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_psoAsync, kDefaultFrameSettings._bPSOAsync != SW_FALSE, "머티리얼 변형 PSO 를 빌더 스레드가 만든다 (false=렌더 스레드가 동기로 만듦, A/B 측정용)" );
    /**
     * @brief `-gv_psoVariantDelayFrames=<N>` 이면 기본 변형이 아닌 머티리얼 변형 PSO 를 N 프레임 늦게 만들기 시작합니다(대신 그리기 시나리오 · 진단용).
     * @details 결정적 실행은 PSO 를 그 프레임에 다 만들어 `Building` 이 보이지 않는다. 늦추면 그동안 기본 변형으로 대신 그리고(`Render.PSOBaseFallbackBatches`), 준비된 뒤 그림이 같아야 한다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_psoVariantDelayFrames, static_cast<int32>( kDefaultFrameSettings._psoVariantDelayFrames ), "기본 변형이 아닌 머티리얼 변형 PSO 생성을 늦추는 프레임 수 (0=늦추지 않음, 대신 그리기 시나리오용)",
                                   0, MathUtil::kMaxInt32 );
    /**
     * @brief `-gv_rhiImmediateSubmit=1`: 커맨드 리스트를 프레임 끝에 모아 제출하지 않고 잘릴 때마다 바로 제출합니다.
     * @details 두 모드 모두 기록 순서가 곧 실행 순서다 — 즉시 모드는 제출 '시점'만 다르다. 제출 횟수가 늘어 오버헤드가 크지만 GPU 오류(DEVICE_HUNG, 검증 레이어)가 어느 제출에서 났는지 좁히기 쉽다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_rhiImmediateSubmit, kDefaultFrameSettings._bRHIImmediateSubmit != SW_FALSE, "RHI 커맨드 리스트를 프레임 끝에 모아 제출하지 않고 즉시 제출 (디버깅용, 오버헤드 큼)" );
    /**
     * @brief `-gv_serializePasses=1`: 렌더 그래프가 패스마다 앞에 전역 장벽(`IRHICommandList::fullBarrier`)을 넣어 GPU 가 패스를 하나씩 끝낸다(언리얼 `r.RDG.ImmediateMode` 자리).
     * @details 켠 그림과 끈 그림이 같아야 한다. 다르면 그래프가 추론한 장벽이 빠진 패스가 있다. 비동기 컴퓨트 큐는 묶지 않는다(`-gv_asyncCompute=0` 과 함께 쓴다).
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_serializePasses, kDefaultFrameSettings._bSerializePasses != SW_FALSE, "렌더 그래프 패스마다 전역 장벽 (true=패스를 하나씩 GPU 에서 끝냄, 장벽 누락 찾기용)" );
    /**
     * @brief `-gv_forceScreenRotation=Rotate90`: 데스크톱에서 주 스왑체인 이미지를 미리 돌린 크기로 만들어 Android 회전 화면과 같은 길(화면 쓰기의 정점 회전)로 그린다.
     * @details 받는 백엔드는 DX11 · DX12 · OpenGL 이다(`IRHIDevice::supportsForcedSurfaceTransform`). 사진(캡처)은 논리 방향이라 돌리지 않은 그림과 같아야 한다.
     *          언리얼은 모바일 미리보기(PIE 의 기기 방향)로, 유니티는 Device Simulator 로 같은 시험을 한다(기억에 의존한 비교).
     */
    SW_TEST_GLOBAL_VARIABLE( RHISurfaceTransform, gv_forceScreenRotation, kDefaultFrameSettings._forcedSurfaceTransform,
                             "주 스왑체인을 미리 돌려 그린다 (Identity 끔 / Rotate90 / Rotate180 / Rotate270, 데스크톱 회전 시험용)" );
    /**
     * @brief `-gv_screenshotBackBuffer=1`: 패킷 사진(`<Screenshot>`)을 캡처 텍스처(논리 방향) 대신 화면 출력이 끝난 스왑체인 이미지(실제 방향)에서 뜬다.
     * @details 화면 쓰기가 실제로 돌린 그림을 보려고 둔다. 사진 크기는 이미지 크기라 90 · 270 이면 창과 너비 · 높이가 맞바뀐다(`ExpectImagesDiffer secondRotation` 으로 되돌려 견준다).
     *          받는 백엔드는 백버퍼를 복사 원본으로 쓰는 DX11 · DX12 다. 다른 백엔드는 알리고 그 사진을 쓰지 못함으로 끝낸다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_screenshotBackBuffer, kDefaultFrameSettings._bScreenshotFromBackBuffer != SW_FALSE, "패킷 사진을 스왑체인 이미지에서 뜬다 (true=화면 출력 뒤 실제 방향, 화면 회전 시험용)" );
    /**
     * @brief `-gv_forceHDROutput=1`: 모니터가 HDR10 을 받지 않아도 주 스왑체인을 HDR 로 만들어 HDR 인코딩(`FrameDisplayEncode`)을 그대로 그린다. `-gv_displayOutput=HDR10ST2084` 와 함께 쓴다.
     * @details 받는 백엔드는 DX11 · DX12 다(`IRHIDevice::supportsForcedHDROutput`). SDR 모니터에서는 화면이 틀리게 보이므로 판정은 `-gv_screenshotBackBuffer` 사진으로 한다.
     *          언리얼(`r.HDR.EnableHDROutput`) · 유니티(`HDROutputSettings`)는 모니터가 받지 않으면 켜지 않고, 강제 스위치가 없다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_forceHDROutput, kDefaultFrameSettings._bForcedHDROutput != SW_FALSE, "모니터 HDR 능력을 묻지 않고 HDR 출력을 켠다 (true=SDR 모니터에서도 HDR 인코딩, 무인 시험용)" );

    namespace
    {
        struct RenderFrameVariablesInternal
        {
            static void apply( RenderFrameSettings& inoutSettings )
            {
                inoutSettings._bGPUCulling               = gv_gpuCulling ? SW_TRUE : SW_FALSE;
                inoutSettings._meshMorphDebugMode        = gv_meshMorphDebugMode;
                inoutSettings._bDrawMerge                = gv_drawMerge ? SW_TRUE : SW_FALSE;
                inoutSettings._bAsyncCompute             = gv_asyncCompute ? SW_TRUE : SW_FALSE;
                inoutSettings._bAliasTransients          = gv_transientAliasing ? SW_TRUE : SW_FALSE;
                inoutSettings._bVertexPool               = gv_vertexPool ? SW_TRUE : SW_FALSE;
                inoutSettings._bPSOAsync                 = gv_psoAsync ? SW_TRUE : SW_FALSE;
                inoutSettings._psoVariantDelayFrames     = static_cast<uint32>( gv_psoVariantDelayFrames );
                inoutSettings._bRHIImmediateSubmit       = gv_rhiImmediateSubmit ? SW_TRUE : SW_FALSE;
                inoutSettings._bSerializePasses          = gv_serializePasses ? SW_TRUE : SW_FALSE;
                inoutSettings._forcedSurfaceTransform    = gv_forceScreenRotation;
                inoutSettings._bScreenshotFromBackBuffer = gv_screenshotBackBuffer ? SW_TRUE : SW_FALSE;
                inoutSettings._bForcedHDROutput          = gv_forceHDROutput ? SW_TRUE : SW_FALSE;
            }
        };
    } // namespace

    SW_RENDER_FRAME_SETTINGS_OVERRIDE( DevToolsVariables, &RenderFrameVariablesInternal::apply );
} // namespace sw
