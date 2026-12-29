/**
 * @file Constants.h
 * @brief Core 의 컴파일 상수 한 곳입니다. 모든 상수는 `sw::constant::<분류>` 아래 둔다(버퍼 · 파일 · 시간 · 메모리 · 텍스처 한도 · 비율 · 로그 · 네트워크 · 경로 · 무효 인덱스).
 * @details 여러 파일이 같은 뜻으로 쓰는 값만 여기 둔다. 한 형식 · 한 시스템만 쓰는 값(파일 형식의 표 · 판 `FormatDesc`, 한 알고리즘의 허용 오차)은 그 자리에 둔다 —
 *          모으면 따로 바뀌어야 할 값이 한 값에 묶인다(형식 A 의 버전을 올리면 형식 B 도 올라간다).
 *          위층의 분류는 그 층의 한 파일에 같은 `sw::constant::<분류>` 로 둔다:
 *          - 엔진 기본값(`window` · `physics` · `locale`)과 팩 · 폴더 이름(`path`): `Engine/Base/EngineConstants.h`
 *          - 렌더 백엔드 계약(`render` — RHI 형식 값이 필요하다): `Engine/Rendering/Graphics/RHI/RHIConstants.h`
 *          - 리플렉션 이름 조각(`reflection`): `Core/ReflectionSchema/ReflectionConstants.h`
 *          언리얼의 `MAX_*` · `FPlatformTime` 단위, Godot `core/math/math_defs.h` · `core/typedefs.h` 의 상수와 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw::constant::buffer
{
    /** @brief 초소형 식별자/숫자용 스택 버퍼입니다. */
    inline constexpr uint32 kMax16 = 16;
    /** @brief 소형 식별자/숫자용 스택 버퍼입니다. */
    inline constexpr uint32 kMax32 = 32;
    /** @brief 단문자/속성 이름용 스택 버퍼입니다. */
    inline constexpr uint32 kMax64 = 64;
    /** @brief 짧은 포맷/이름용 스택 버퍼입니다. */
    inline constexpr uint32 kMax128 = 128;
    /** @brief 표준 이름/경로용 스택 버퍼입니다. */
    inline constexpr uint32 kMax256 = 256;
    /** @brief 중간 메시지/라인용 스택 버퍼입니다. */
    inline constexpr uint32 kMax512 = 512;
    /** @brief 중간 메시지용 스택 버퍼입니다. */
    inline constexpr uint32 kMax1024 = 1024;
    /** @brief 긴 경로·로그 줄용 스택 버퍼입니다. */
    inline constexpr uint32 kMax2048 = 2048;
    /** @brief 큰 텍스트 블록용 스택 버퍼입니다. */
    inline constexpr uint32 kMax4096 = 4096;
    /** @brief 로그/어서션 포맷용 최대 스택 버퍼입니다. */
    inline constexpr uint32 kMax8192 = 8192;
} // namespace sw::constant::buffer

namespace sw::constant::file
{
    /** @brief 파일 시스템 최대 경로 길이 (Windows MAX_PATH 호환) */
    inline constexpr uint32 kMaxPathSize = 260;
    /** @brief Windows 확장 경로(긴 경로 접두)의 절대 상한(문자 수)입니다. OS 가 알린 크기로 버퍼를 키우는 호출의 멈춤 상한입니다. */
    inline constexpr uint32 kMaxExtendedPathSize = 32768;
    /** @brief 파일 읽기 호출 하나가 읽는 최대 바이트(1 GiB)입니다. 길이 칸이 32 비트인 OS 호출(ReadFile · io_uring SQE)에 맞춥니다. 큰 구간은 이어서 읽습니다. */
    inline constexpr uint64 kMaxFileReadChunkBytes = uint64{ 1 } << 30;
} // namespace sw::constant::file

namespace sw::constant::time
{
    /** @brief 1초당 나노초 수입니다. */
    inline constexpr int64 kNanosecondsPerSecond = 1'000'000'000LL;
    /** @brief 1초당 밀리초 수입니다. */
    inline constexpr int64 kMillisecondsPerSecond = 1'000LL;
    /** @brief 1초당 마이크로초 수입니다. */
    inline constexpr int64 kMicrosecondsPerSecond = 1'000'000LL;
    /** @brief 1마이크로초당 나노초 수입니다. */
    inline constexpr int64 kNanosecondsPerMicrosecond = 1'000LL;
    /** @brief 1밀리초당 마이크로초 수입니다. */
    inline constexpr int64 kMicrosecondsPerMillisecond = 1'000LL;
    /** @brief 1밀리초당 나노초 수입니다. */
    inline constexpr int64 kNanosecondsPerMillisecond = 1'000'000LL;
    /** @brief 1분당 초 수입니다. */
    inline constexpr int64 kSecondsPerMinute = 60LL;
    /** @brief 1시간당 초 수입니다. */
    inline constexpr int64 kSecondsPerHour = 3600LL;
    /** @brief 1일당 초 수입니다. */
    inline constexpr int64 kSecondsPerDay = 86400LL;
    /** @brief 1시간당 분 수입니다. 분 값(시각의 분 · 하루 안의 분)은 int32 로 다루므로 int32 다. */
    inline constexpr int32 kMinutesPerHour = 60;
    /** @brief 1일당 분 수입니다. */
    inline constexpr int32 kMinutesPerDay = 24 * kMinutesPerHour;
    /**
     * @brief 고정 스텝 시뮬레이션의 기본 한 걸음(60 Hz)입니다. 고정 스텝 타이머 · 시나리오 · VFX 시계 · 키트의 결정적 세계가 따로 정하지 않을 때 쓴다.
     * @details 예전에는 같은 `1.0f / 60.0f` 가 스무 곳에 따로 적혀 있었다. 기본을 바꾸면 결정적 재생 · 골든이 함께 바뀌므로 한 값으로 둔다.
     */
    inline constexpr float32 kDefaultFixedStepSeconds = 1.0f / 60.0f;
    /**
     * @brief 고정 스텝 시뮬레이션이 한 프레임에 따라잡는 시간의 기본 상한(s)입니다(`FixedStepTimer::_maxFrameTime`).
     * @details 디버거 정지 · 로딩 같은 큰 프레임이 수천 번의 걸음이 되지 않게 자른다(유니티 `Time.maximumDeltaTime` 자리). 키트 열 곳이
     *          같은 `0.25f` 를 따로 적고 있었다 — 빨리 감기처럼 더 받아야 하는 세계만 자기 값을 쓴다.
     */
    inline constexpr float32 kDefaultMaxFrameSeconds = 0.25f;
} // namespace sw::constant::time

namespace sw::constant::memory
{
    /** @brief 1 KiB 의 바이트 수입니다. */
    inline constexpr size_t kBytesPerKilobyte = size_t{ 1024 };
    /** @brief 1 MiB 의 바이트 수입니다. */
    inline constexpr size_t kBytesPerMegabyte = size_t{ 1024 } * 1024;
    /** @brief 1 GiB 의 바이트 수입니다. */
    inline constexpr size_t kBytesPerGigabyte = kBytesPerMegabyte * 1024;
    /**
     * @brief 캐시 라인의 바이트 수입니다. 다른 스레드가 쓰는 칸끼리 한 줄을 나눠 쓰지 않게(false sharing) `alignas` 로 이 경계에 둔다.
     * @details 지원 플랫폼(x64 · ARM64 의 Windows · Linux · Android)이 모두 64 다(언리얼 `PLATFORM_CACHE_LINE_SIZE` 자리).
     */
    inline constexpr size_t kCacheLineBytes = 64;
} // namespace sw::constant::memory

namespace sw::constant::texture
{
    /**
     * @brief 2D · 큐브 텍스처 한 변의 상한(텍셀)입니다. D3D11 · D3D12 한도(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)이고 D3D11RHIDevice.cpp · D3D12RHIDevice.cpp 가 SDK 상수와 static_assert 로 견준다.
     * @details DDS 머리 · 명령줄 창 크기 · 해상도 설정 · 캔버스 렌더 타깃이 이보다 큰 값을 거절한다. 장치가 실제로 받는 값은 이보다 작을 수 있다(`RHIDeviceLimits::_maxTextureDimension2D`).
     *          명령줄 표(Core)와 에셋 층이 RHI 헤더를 볼 수 없어 이 층에 둔다.
     */
    inline constexpr uint32 kMaxDimension2D = 16384;
    /** @brief 2D 텍스처 배열 층 수의 상한입니다(D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION, 같은 static_assert 가 견준다). */
    inline constexpr uint32 kMaxArrayLayers2D = 2048;
    /** @brief 3D 텍스처 한 변의 상한(텍셀)입니다(D3D11_REQ_TEXTURE3D_U_V_OR_W_DIMENSION, 같은 static_assert 가 견준다). DDS 머리가 이보다 큰 변을 거절한다. */
    inline constexpr uint32 kMaxDimension3D = 2048;
} // namespace sw::constant::texture

namespace sw::constant::ratio
{
    /** @brief 비율 1 의 백분율 값(100)입니다. 비율 ↔ 백분율 환산과 정수 백분율 곱셈(`x * percent / kPercent<int32>`)에 쓴다. 형식은 쓰는 자리의 산술 형식이다. */
    template <typename T>
    inline constexpr T kPercent = static_cast<T>( 100 );
    /** @brief 비율 1 의 천분율 값(1000)입니다(`kPercent` 와 같이 쓴다). */
    template <typename T>
    inline constexpr T kPermille = static_cast<T>( 1000 );
} // namespace sw::constant::ratio

namespace sw::constant::log
{
    /**
     * @brief 표시 · 로그 · 보고 글이 잘렸을 때 끝에 붙는 표지입니다(`formatstring` · `StringUtil::truncateWithEllipsis` 와 낮은 층 보고가 함께 쓴다).
     * @details ASCII 세 점이다. U+2026(…)은 콘솔 코드 페이지 · ImGui 글꼴에 없으면 다른 글자로 보인다(ImGui `RenderTextEllipsis` 도 글꼴에 없으면 점 셋을 쓴다).
     */
    inline constexpr const utf8* kTruncatedMarker = "...";
} // namespace sw::constant::log

namespace sw::constant::network
{
    /** @brief 포트 번호의 상한(16 비트)입니다. 0 은 "아무 포트" 라 쓰는 쪽이 따로 거른다. */
    inline constexpr int32 kMaxPort = 65535;
} // namespace sw::constant::network

namespace sw::constant::path
{
    // 실행 산출물 폴더(`ProcessRoots::_output` 아래). 언리얼 `Saved/` 아래 이름을 따른다. 스크립트도 쓰는 `Automation` 은 생성 상수 `config::kDirAutomation` 이다.
    // 폴더를 더하면 여기 한 줄이다 — 상수 `k<이름>Folder` 와 목록 `kListOutputFolder` 가 함께 나온다. 몇 개를 남길지는 데이터(`Config/Dev/DevConfig.json:_outputCleanup`)가 정하고,
    // 제 규칙이 없는 폴더는 그 데이터의 기본 수(`_defaultKeepCount`)로 청소된다.
#define SW_OUTPUT_FOLDER_LIST( X )            \
    X( Logs )                                 \
    X( Crashes ) /* 크래시 보고 묶음 */       \
    X( Screenshots )                          \
    X( BugReports )                           \
    X( Traces )                               \
    X( MemorySnapshots )                      \
    X( DebugStats ) /* 디버그 HUD 통계 CSV */ \
    X( Test )       /* 테스트 실행의 쓰기 폴더 */

#define SW_OUTPUT_FOLDER_CONSTANT( name ) inline constexpr const utf8* k##name##Folder = #name;
    SW_OUTPUT_FOLDER_LIST( SW_OUTPUT_FOLDER_CONSTANT )
#undef SW_OUTPUT_FOLDER_CONSTANT
    /** @brief 위 산출물 폴더 전부입니다(`Automation` 은 빼고). 산출물 청소는 이 폴더들만 비운다(`Config/Dev/DevConfig.json:_outputCleanup`). */
    inline constexpr const utf8* kListOutputFolder[] = {
#define SW_OUTPUT_FOLDER_ENTRY( name ) k##name##Folder,
        SW_OUTPUT_FOLDER_LIST( SW_OUTPUT_FOLDER_ENTRY )
#undef SW_OUTPUT_FOLDER_ENTRY
    };
    /** @brief 사용자 데이터 폴더(`UserDataPath::getDataFolder`) 아래 세이브 폴더입니다. */
    inline constexpr const utf8* kSaveGamesFolder = "SaveGames";
    /** @brief 콘텐츠 루트 폴더 이름입니다(프로젝트 루트 아래). `ProcessRoots` 가 프로젝트 루트를 이 폴더로 알아본다. */
    inline constexpr const utf8* kContentFolder = "Content";
    /** @brief 구운 팩 폴더 이름입니다(바이너리 폴더 아래 - `ProcessRoots::_packs`). 패키지에는 `Content` 없이 이것만 있다. */
    inline constexpr const utf8* kPacksFolder = "Packs";
    /** @brief 모듈 DLL · 활성 게임 파일 폴더 이름입니다(바이너리 폴더 아래 - `DynamicLibrary::getModuleFolder`). `ProcessRoots` 가 서기 전에도 읽어 낮은 층에 둔다. */
    inline constexpr const utf8* kModulesFolder = "Modules";
} // namespace sw::constant::path

namespace sw::constant
{
    /**
     * @brief 무효 인덱스 표지 하나의 형식입니다(이름 붙은 값은 `InvalidIndex::k*`). 정수 `T` 로 암시 변환되어 비교 · 대입 · 산술은 리터럴처럼 쓰지만, `optional` · `expected` 의
     *        값으로는 들어가지 못한다(`expected.h` 가 그 생성 · 대입 · 비교를 지운다) — "없음" 을 값 -1 로 싣던 결함이 컴파일 오류가 된다.
     * @note 따로 된 형식이라 `auto` 로 받거나 템플릿 인자로 추론하면 이 형식이 된다. 정수가 필요하면 형식을 적는다(`const int32 x = kInt32;`).
     */
    template <typename T>
    struct InvalidIndexValue
    {
        static constexpr T kValue = static_cast<T>( -1 );

        constexpr operator T() const noexcept { return kValue; } // NOLINT(misc-explicit-constructor): 정수 자리에서 리터럴처럼 쓰는 것이 이 형식의 뜻이다(위 주석)
    };

    /** @brief 무효 인덱스 표지 모음입니다. 부호 없는 형은 모든 비트가 1, 부호 있는 형은 -1 입니다. */
    struct InvalidIndex
    {
        /** @brief uint8 무효값 (0xFF) 입니다. */
        static constexpr InvalidIndexValue<uint8> kUint8{};
        /** @brief uint16 무효값 (0xFFFF) 입니다. */
        static constexpr InvalidIndexValue<uint16> kUint16{};
        /** @brief uint32 무효값 (0xFFFFFFFF) 입니다. */
        static constexpr InvalidIndexValue<uint32> kUint32{};
        /** @brief uint64 무효값(모든 비트가 1)입니다. */
        static constexpr InvalidIndexValue<uint64> kUint64{};

        /** @brief int8 무효값 (-1) 입니다. */
        static constexpr InvalidIndexValue<int8> kInt8{};
        /** @brief int16 무효값 (-1) 입니다. */
        static constexpr InvalidIndexValue<int16> kInt16{};
        /** @brief int32 무효값 (-1) 입니다. */
        static constexpr InvalidIndexValue<int32> kInt32{};
        /** @brief int64 무효값 (-1) 입니다. */
        static constexpr InvalidIndexValue<int64> kInt64{};
    };
} // namespace sw::constant
