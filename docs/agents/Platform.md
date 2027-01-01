# 플랫폼 대상: Android · 웹(WebGPU)

웹은 WebGPU 하나이고 bindless 가 없어 DX11 과 같은 고정 슬롯 모델이다. 대상이 못 주는 것은 능력 깃발(`RHICapabilities`) · 형식 대체 · 쿠킹 변형으로 가르고, 필수인데 없으면 오류로 멈춘다.

범위: Android 지원, iOS 제외, 웹은 최신 브라우저 WebGPU 만(WebGL2 없음), wasm32(memory64 는 Safari 미지원), 콘솔은 갈래를 만들지도 막지도 않는다.

Vulkan 하한은 1.2 다. 1.3 코어 · 확장(sync2 · dynamic rendering)은 기기 질의로 있을 때만 쓰는 덧붙임이고, 1.2 경로(legacy `vkCmdPipelineBarrier`)가 정본이다.

## 규칙

- **웹 제약은 웹 깃발로만.** 웹이 못 하는 것은 능력 깃발 · 플랫폼 사슬 설정 값 · 쿠킹 변형(`CookContract.json` 백엔드 줄) 가운데 하나로 웹만 가른다. `SW_PLATFORM_WEB` 컴파일 갈래는 최후 수단이다. 공용 상수 · 셰이더 · 예산을 웹 한도에 맞춰 낮추지 않는다.
- 새 GPU 기능(64 비트 · 실수 · 텍스처 아토믹, 웨이브 연산 등)을 웹 때문에 막지 않는다. 능력 깃발로 웹(과 못 주는 장치)만 다른 길로 보내고 아래 표에 줄을 더한다.
- 브라우저는 DOM 콜백 안에서 GPU 를 기다릴 수 없다(JSPI 는 `main` 의 스택만 멈춘다). 창 콜백은 값만 적고 프레임이 처리하며, 새 `waitIdle` 을 두지 않는다. 씬 활성화 · 핫 리로드 · 캡처는 `flushRenderThread` + 펜스 지연 해제, 도구 · 수명 길은 `RHIWaitIdleReason` 을 붙인다(시나리오 `testbed/no_idle_wait` · `editor/asset_cascade` 가 `RHI.GPUIdleWaits` 를 본다). 되읽기는 늘 `mapAsync` 콜백. 메인 스레드에서 브라우저 콜백(GPU 완료 · fetch)을 묻고 기다리는 되풀이는 `MonotonicClock::sleep` 으로 쉰다 — 웹에서는 이것만 이벤트 루프에 양보한다(`ThreadUtil::yield` · 조건 변수는 양보하지 않는다).
- 웹 장치는 만든 스레드에서만 쓴다: `_bParallelCommandRecording` · `_bThreadSafeResourceCreation` · `_bDedicatedRenderThread` 거짓. 렌더 스레드 기본값은 엔진 설정 `_render._bRenderThread`(웹 층이 끈다)이고, 명령줄 `-gv_useRenderThread=1` 로 켜도 `RenderThread::start` 가 능력 깃발을 보고 거절한다.
- 네트워크는 IPv6 를 지원한다. 서버 `_listenAddress="::"` 는 이중 스택, 클라이언트는 서버 주소의 군으로 열고, 이름은 A 먼저 없으면 AAAA(`PlatformSocketUtil::tryResolveAddress`).
- Android 팩은 APK `assets/Packs/<하위 폴더>` 에 **압축하지 않고** 담는다(fd + 구간으로 읽는다, 압축된 파일은 오류). `AAssetDir` 은 하위 폴더를 알려 주지 않아 폴더 이름은 `PackFolderLayout` 의 고정 목록이다. GameActivity 로 바꾸지 않는다(액티비티 수명 · 글루 전체가 바뀐다).
- 크기 · 회전 · 수명 이벤트는 `CallbackInputWindow::applyPlatformResize` 한 곳으로 모은다. 안전 여백은 `GenericWindow::getSafeAreaInsets`, 화면 태그(`screen.compact` · `orientation.portrait`) 규칙은 `UIScaleSettings::makeScreenTags` 한 곳이다(UI 문서도 리소스 글 한 길로 읽어야 `_when` 이 풀린다).
- pre-rotation 은 스왑체인에 쓰는 그리기(Present · Canvas · 개발 겹치기)만 돌린다. 대상 회전은 `IRHIDevice::getTargetTransform` 하나가 정한다. 렌더 영역은 `RHISurfaceRotation::getPhysicalExtent`, 뷰포트는 `mapLogicalViewport`, 가위는 `mapLogicalRect`(명령 목록은 실제 방향 `RHIViewport` · `RHIScissorRect` 만 받는다), 클립 위치는 `CommonMath::rotateClipToSurface` 를 거친다. 다른 패스는 논리 크기로 그린다. 스왑체인은 회전 · 크기가 정말 바뀌었을 때만 다시 만든다. 터치 대상은 `_minTouchTargetSize`(48)까지 넓혀 고른다(`UIWidgetPath::hitTestTouch`).
- 교차 빌드 쿠킹은 호스트 개발 빌드(`SW_HOST_BUILD_DIR`, 기본 `build/Ninja-Release`)의 App 이 `<교차 빌드>/Bin/Packs` 에 굽는다.
- 셰이더 쿠커는 Tint 를 라이브러리로 링크하지 않고 `dawn[tint-tools]` 실행 파일만 쓴다(`sw_copy_tint_tool`). SDK 판은 `SearchPaths.defaults.json` · `vcpkg.json` 이 정본이다(`tool_install.py web` · `android`).
- APK: `py -3 -m Scripts build-package --platform Android`(값은 `Config/Environment/AndroidPackage.json`). 시나리오 · 콘솔이 필요한 기기 확인은 `--development` 를 붙인다(`Android-Release`, 자동화 팩 포함 — 배포 APK 는 둘 다 없어 `-scenario` 를 받지 않는다). 서명은 둘 다 디버그 키다. 묶는 SDK 플랫폼(`android_platform`)은 최신 안정 판으로 올리고, 대상 API(`android_target_sdk`)는 Google Play 요구 판에 두며 올리기 전에 그 판의 동작 변경(behavior-changes)을 코드에 맞춘다. Android 명령줄: `adb shell am start -n <패키지>/android.app.NativeActivity --es args "-scenario=dev/game/automation/rendering/no_idle_wait.scenario.xml"`.

## Linux ARM64 전용 서버

- ARM64 Linux 는 전용 서버만 짓는다(GPU · 화면 없음). 그 밖의 타깃은 configure 가 멈춘다. Windows ARM 은 대상이 아니다.
- 서버가 쓰지 않는 그래픽 · 셰이더 · 텍스처 포트는 `vcpkg.json` 의 `platform` 식(`linux & x64`)으로 arm64-linux 에서 뺀다. 새 포트가 x64 만 지어지면 같은 식을 쓴다.
- 받는 도구(LLVM · Ninja)는 `SearchPaths.defaults.json` 의 `linux-arm64` 줄이다. 판을 올리면 `linux` 와 함께 바꾼다.
- Linux 장비(x64 · ARM64)의 서버 프리셋은 `Linux-Release-Server`(개발) · `Linux-Shipping-Server`(배포)이고, x64 Linux 의 Client 배포 프리셋은 `Linux-Shipping` 이다(Windows `Ninja-Shipping` 의 짝). Windows 의 `Ninja-Shipping` · `Ninja-*-Server` 는 clang-cl · 유니티 빌드를 물려받아 프리셋의 호스트 조건이 Linux 를 막는다(Linux 는 유니티 없이 짓는 구성만 검증했다). 이 호스트의 프리셋은 `project_constants.py` 의 `HOST_SHIPPING_CLIENT_PRESET` · `HOST_*_SERVER_PRESET`(CMake 는 `SW_HOST_*`)을 읽는다.
- `char` 는 어디서나 부호 있음이다(arm64 는 `-fsigned-char`, `Architecture.cmake`). 부호 없음으로 짓는 컴파일러는 `TargetMacroCheck.h` 가 멈춘다.
- 팩은 x64 Linux 에서 구워 결과만 가져간다. 팩 형식에는 아키텍처가 없지만 플랫폼 조건(`_when`)이 풀려 있어 Windows 에서 구운 팩은 쓰지 않는다. `build-package --packs` 는 `Packs/cook.record` 의 커밋 · 플랫폼이나 파일 목록 · 크기 · SHA-256 이 다르거나, 장비의 체크아웃에 고친 파일이 있으면 멈춘다.
- 장비 확인 차례(두 기계가 같은 커밋 · 깨끗한 트리):
  1. x64 Linux: `python3 Scripts linux-verify server` → `python3 Scripts build-package --target Server`. 나온 `build/Cache/Packages/Hub-Server/Packs` 를 장비의 다른 폴더(예: `~/x64/Packs`)로 복사한다. 장비의 `build/Cache/Packages/Hub-Server` 는 5번이 비우는 산출 폴더다.
  2. x64 Linux 의 `build/Linux-Release-Server` 에서 `./Bin/Server -replayRecord=$PWD/x64.swreplay -replayRecordTicks=600`. 기록 파일을 장비로 복사한다.
  3. 장비: `python3 Scripts linux-verify server`(끝 줄 `SERVER_OK=<sha>`. 메모리가 모자라면 `CMAKE_BUILD_PARALLEL_LEVEL` 을 낮춘다).
  4. 장비의 `build/Linux-Release-Server` 에서 `./Bin/Server -replay=<x64.swreplay 절대 경로> -replayExit`. 종료 코드 0 은 끝까지 같음, 10 은 갈라짐(로그 `Replay.Diverged`), 11 은 읽기 실패다. 빌드가 다르다는 경고 `ReplaySubsystem.OtherBuild` 는 정상이다.
  5. 장비: `python3 Scripts build-package --target Server --packs <복사한 Packs>`(호스트 빌드가 필요 없다) → `build/Cache/Packages/Hub-Server/Server` 를 띄운다.

## 요구 판

| 대상 | 요구 |
|---|---|
| Linux ARM64 서버 | armv8.0 이상, Ubuntu 24.04 · Debian 13 이상, CMake 3.28 이상(`CMakePresets.json` 판 8. Debian 12 의 3.25 로는 안 된다), Python 3.14 이상(두 배포판의 기본 `python3` 는 낮아 따로 설치한다), git · git-lfs · curl · zip · unzip · tar · build-essential(g++ · make · 커널 헤더) · perl · bison · flex(openssl · libpq 포트) · pkg-config |
| Android | Vulkan 1.2(`constant::render::kVulkanRequiredMinor`), API 29 이상, NDK `libvulkan.so` 링크 |
| 웹 | WebGPU(`navigator.gpu`)와 JSPI(`-sJSPI`): Chrome · Edge 137+, Firefox 153+, Safari 27+(emsdk 7.0.5 의 `-sJSPI` 기본 하한, emscripten ChangeLog #28334). 데스크톱에서 Dawn(vcpkg `dawn`)으로 같은 API 를 돌려 본다 |

## 차이를 가르는 법

| 항목 | Android Vulkan 1.2 | WebGPU |
|---|---|---|
| 바인딩 모델 | Android 1 등급 필수: bindless 기능 · 한도가 모자란 장치는 건너뛴다(`VulkanRHIDevice::isBindlessCapable`). 2 등급(Vulkan 1.1 + 고정 슬롯 변형)은 Play Console 설치 비중을 보고 연다 | 고정 슬롯(`SW_BINDLESS` 없음), 셰이더 갈래 `WEBGPU` |
| 바인딩 수 | 장치 한도 | 단계 텍스처 16 · 저장 버퍼 8(`CookContract.json` 의 `stage_texture_unit_limit` · `stage_storage_buffer_limit`). 셰이더는 그 값으로 칸을 빼고, 넘으면 쿠킹 · 장치 생성이 멈춘다 |
| 표면의 선택 읽기 | 모두 읽는다 | 머티리얼 텍스처 수에 따라 뺀다(`common.hlsli` 의 단계 텍스처 예산). 불투명: 넷까지 모두 · 일곱(`pbr_lit`) DBuffer 데칼 · SSAO · 비 가림 · 아홉(`toon`) 데칼만 · 열(`appearance_lit`) 구름 그림자 · 모멘트. 반투명: 아홉(`toon`) 비 가림 · 구름 그림자, 열(`appearance_lit`) 구름 그림자만, 열에 굴절이면 없음. 가상 그림자는 모든 변형이 읽지 않는다. 지금 콘텐츠의 손실은 웹 쿠킹 로그 `ShaderCooker.WebTextureLoss` 가 셰이더마다 적는다 |
| 루트 상수 | 푸시 상수 128 B(`maxPushConstantsSize` 최소 보장값) | 상수 버퍼 `b2`(`SW_SLOT_ROOT_CB_EMULATION`) 에뮬 |
| 웨이브 연산 | 장치 능력(`RHICapabilities::_bWaveOperations`, 컴퓨트 subgroup BASIC + BALLOT)이 없으면 `SW_NO_WAVE_OPS` 변형을 고른다. 쿠킹은 두 변형을 다 굽는다 | 컴파일러가 늘 `SW_NO_WAVE_OPS` 를 넣는다 |
| `R16G16_SNORM` 첨부 | 없으면 장치를 고르지 않는다 | 기능 없으면 `rg16float`(`WebGPURHIUtil::toTextureFormat`) |
| `R32G32B32_FLOAT` 텍스처 | 없으면 RGBA32F 로 펴서 올린다(`Texture2D::expandToFourChannels`) | 같음 |
| 블록 압축 | 쿠킹이 모든 대상 묶음(ASTC · ETC2)을 굽고 실행이 장치가 되는 첫 묶음을 고른다(`selectFamily`). Android 팩은 그 대상 것만 담는다(첫 묶음 ASTC 가 원본 이름, BC 원본은 싣지 않는다). ASTC 블록은 쓰임마다 `EngineConfig.json` 이 정하고(색 · 마스크 6x6, 노멀 4x4) WebGPU 는 4 를 넘는 블록을 받지 않아 ETC2 를 고른다 | BC · ASTC · ETC2, 셋 다 없으면 오류 |
| `R32_FLOAT` 선형 샘플 | 선택 | `float32-filterable` 필수 |
| 깊이 형식 · 되읽기 · 샘플 | `selectDepthFormat` | `depth32float-stencil8` 없으면 깊이 되읽기 `Rejected`, 깊이 샘플은 `transitionTextureToShaderRead` 가 채운 R32 사본만 |
| 멀티 드로우 · 와이어프레임 · 지오메트리 · 테셀레이션 | 장치 값 | 능력 깃발 거짓, 그런 PSO 는 오류 |
| 간접 첫 인스턴스 · 타임스탬프 | 코어 | `indirect-first-instance` 필수, `timestamp-query` 는 패스 경계에서만 |

## 모바일 최적화는 선택 설정이다(사용자 결정 2027-01-02)

- 모바일을 위한 최적화가 데스크톱의 품질 · 기능 상한을 낮추지 않는다. 화질 · 성능을 맞바꾸는 것(해상도 배율, 첨부 형식, 효과, 밉 상한, 프레임 상한)은 품질 설정(`engine.settings.xml` 의 프리셋과 `AutoDetect platform`)의 값으로 두어 사용자가 어느 플랫폼에서든 고를 수 있게 하고, 플랫폼별 차이는 기본값에만 둔다. 상용 엔진도 같다(언리얼 Device Profile · Scalability, 유니티 플랫폼별 Quality Level).
- 결과 화질이 같은 것(첨부 load/store · transient 메모리, 파이프라인 캐시)은 설정을 만들지 않고 능력 깃발로 켠다.
- 쿠킹 형식(ASTC 등)은 플랫폼 변형이라 데스크톱 팩에 영향이 없게 둔다.

## Android 필수 기능

모바일 하한은 2020 년 이후 출시된 Android 폰이고, bindless · GPU 주도 · 기능 하한은 이 기기군의 실제 지원으로 정한다. 아래에 못 미치는 장치는 `pickPhysicalDevice` 가 건너뛰고(로그 `Vulkan.Skipping*`), 남는 장치가 없으면 `RHIInitResult::DeviceUnsupported`(종료 코드 77)로 "지원하지 않는 기기" 를 알린다.

| 항목 | 하한 | 확인하는 곳 |
|---|---|---|
| API | Vulkan 1.2 | `VulkanRHIRequiredVersion` |
| 디스크립터 인덱싱 | 1.2 기능 다섯과 update-after-bind 한도(텍스처 · RW 텍스처 배열 크기) | 기능은 `isBindlessCapable`, 한도는 `VulkanPhysicalDeviceCapabilities` |
| 컴퓨트 그룹 | `maxComputeWorkGroupInvocations` · `maxComputeWorkGroupSize[0]` 256 이상 | `VulkanPhysicalDeviceCapabilities` |
| 단계당 저장 버퍼 | `kSRVSlotCount + kComputeBufferUAVSlotCount`(21) 이상 | `VulkanPhysicalDeviceCapabilities` |
| 동적 UBO(상수 칸) | `maxDescriptorSetUniformBuffersDynamic` · `maxDescriptorSetUpdateAfterBindUniformBuffersDynamic` 이 `kConstantBufferSlotCount`(5, 명세 최솟값 8 안) 이상, `minUniformBufferOffsetAlignment` 가 256 을 나눈다 | `VulkanPhysicalDeviceCapabilities` |
| 푸시 상수 · 색 첨부 수 | `kRootConstantDwords × 4` 바이트, `maxColorAttachments` 8 | `VulkanPhysicalDeviceCapabilities` |
| 버퍼 · 텍스처 · groupshared 크기 | `RHIDeviceLimits::kMin*`(명세 최솟값 = Android Baseline 2022) | `RHIDeviceLimits::findBelowFloor`. 장치 실제 값을 넘는 생성은 `IRHIDevice` 가 거절한다 |
| 간접 첫 인스턴스 · 압축 형식 · 색 첨부 형식 | `drawIndirectFirstInstance`, ASTC 또는 ETC2, `R16G16_SNORM` · `R16G16_SFLOAT` 첨부 | 기능 표 · `selectFamily` · `hasRequiredColorAttachments` |

- 필수 기능을 더하려면 근거 두 가지를 커밋 메시지에 적는다: gpuinfo.org 의 Android 보고에서 그 기능 · 한도를 가진 장치가 95 % 이상이라는 수치, 그리고 Android Baseline 프로필(AVP)이 요구한다는 근거(요구하지 않으면 그 이유). 못 미치면 필수로 두지 말고 능력 깃발로 가른다.
- 필수가 아닌 모바일 차이는 능력 깃발로 가른다: `_bDrawIndirectCount`(압축 구간) · `_bFastIndirectDraw`(Mali Job Manager 세대는 거짓) · `_bTileBasedRenderer`(2 단계 가림을 끈다) · `_bLazilyAllocatedMemory` · `_bFragmentShadingRate` · `_bRasterOrderAttachmentAccess`.
