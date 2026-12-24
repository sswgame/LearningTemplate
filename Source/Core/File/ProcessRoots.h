/**
 * @file ProcessRoots.h
 * @brief 프로세스의 루트 폴더 모음입니다(R5). 실행 파일 위치로 한 번 정하고 실행 중 작업 폴더는 보지 않는다.
 * @details 쓰는 뿌리는 셋이고 이름이 한 뜻씩이다: 실행 산출물(`_output`, 종류별 폴더), 지워도 다시 만들어지는 파생물 `Cache`(`_cache`), 지우면 잃는 프로젝트 상태 `State`(`_state`).
 *          소스 트리와 배포본이 같은 셋이다(자리만 다르다). 작업 폴더를 기준으로 삼으면 띄운 자리마다 산출물이 흩어진다.
 *          못 정하면(실행 파일 경로를 모름 · 소스 트리도 아니고 옆에 `Packs` 도 없음) 처음 묻는 자리에서 멈춘다(폴백 없음). 언리얼 `FPaths::ProjectSavedDir` 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    /**
     * @brief Android 기동(AndroidMain)이 앱 전용 폴더(`ANativeActivity::internalDataPath`)를 넘기는 환경 변수입니다. APK 안에는 실행 파일 폴더가 없어 그 폴더가 바이너리 폴더를 대신한다 —
     *        실행 산출물 폴더가 그 아래 생기고, 팩 폴더(`<그 폴더>/Packs`)는 APK 의 `assets/Packs` 에 걸린다(`BundledContentFileSource`).
     */
    inline constexpr const utf8* kAndroidAppFolderVariable = "SW_ANDROID_APP_FOLDER";

    /**
     * @brief 부모(백엔드별 부모 `AutomationPerBackend` · 두 번 기동 짝)가 자식의 실행 뿌리(`ProcessRoots::_run`)를 넘기는 환경 변수입니다.
     * @details 명령줄 인자(`-run-root=`)가 아니라 환경이다 — 이 표는 명령줄 해석 전에 처음 불리고(로그 파일 자리), Core 에는 언리얼 `FCommandLine` 같은 전역 명령줄이 없다.
     *          사용자 데이터 뿌리(`SW_USER_DATA_ROOT`) · Android 앱 폴더와 같은 길이다. 자식이 띄운 손자도 물려받는다(같은 실행이다).
     */
    inline constexpr const utf8* kRunRootVariable = "SW_RUN_ROOT";

    /**
     * @struct ProcessRoots
     * @brief 프로세스의 루트 폴더들입니다. `get()` 이 처음 부를 때 실행 파일 위치로 정한다.
     */
    struct SW_API ProcessRoots
    {
        AbsolutePath _binary;      ///< 엔진 바이너리 폴더(`Bin` - 실행 파일의 폴더)
        AbsolutePath _project;     ///< 프로젝트 루트 - 소스 트리 루트(`findSourceTreeRoot`). 없으면(패키지 - `Packs` 만 있다) 바이너리 폴더
        AbsolutePath _content;     ///< 콘텐츠 도메인 루트(`<프로젝트>/Content`) - 패키지에는 없는 폴더다(읽는 쪽이 있는지 본다). 원본 뿌리는 엔진의 뿌리 표(`ContentRootKind`)가 `_project` 아래로 정한다
        AbsolutePath _packs;       ///< 구운 팩 폴더(`<바이너리>/Packs`)
        AbsolutePath _output;      ///< 실행 산출물의 부모(`<바이너리>`) — 그 아래 종류별 폴더(`constant::path::k*Folder` · `config::kDirAutomation`)를 둔다. 배포본은 `<findInstalledDataFolder>`
        AbsolutePath _derivedData; ///< 파생물 — 지워도 다시 만들어진다(`<프로젝트>/build/Cache` - DDC · 쿠킹 기록 · 스캔 캐시 · 파이프라인 캐시 · 개발 인증서). 빌드 구성이 함께 쓴다. 배포본은 `<findInstalledDataFolder>/Cache`
        AbsolutePath _state;       ///< 프로젝트 상태 — 지우면 잃는다(`<프로젝트>/build/State` - 에디터 상태 · 파일 세션 복구 기록 · 받은 원본 저장소). 빌드 구성이 함께 쓴다. `build/` 를 통째로 지우면 잃는다. 배포본은 `<findInstalledDataFolder>/State`
        /**
         * @brief 실행 뿌리 — 이 프로세스가 쓰고 버리는 상태(사용자 데이터 · 에디터 상태 · 시나리오 사본 `scratch` 도메인 · 죽이기 전 덤프)가 모두 이 아래다.
         * @details 부모가 `kRunRootVariable` 로 주면 그 폴더(`Automation/Runs/<실행 id>/<백엔드>`), 혼자 뜬 실행은 소스 트리는 `<_output>/Automation/Runs/…`, 배포본은 `<_cache>/Runs/<pid>-<시작 ns>` 를 스스로 정한다.
         *          폴더는 쓰는 쪽이 처음 쓸 때 만든다. 지우는 것은 주인(`OutputCleanup` 의 `Automation` 규칙)뿐이다 — 자식은 제 뿌리 밖을 지우지 않는다.
         *          예전에는 상태마다 pid 꼬리(`run_p<pid>` · `editor_p<pid>` · `scratch/<이름>_p<pid>`)로 이름을 짓고 자식마다 죽은 형제의 폴더를 거뒀다. Gauntlet 이 역할마다 주는 산출물 폴더와 같은 자리다.
         */
        AbsolutePath _run;
        /**
         * @brief 실행 뿌리를 부모가 줬다(`kRunRootVariable`) — 이 프로세스는 더 큰 실행(백엔드별 체인 · 두 번 기동 짝)의 일부다.
         * @details 사람에게 남기는 산출물(버그 리포트)도 이때는 실행 뿌리 아래에 둔다 — 동시에 도는 형제가 한 폴더의 "가장 최근" 을 다투지 않고, 사람의 산출물 폴더를 테스트가 채우지 않는다.
         */
        uint8 _bRunFromParent : 1;
        /**
         * @brief 소스 트리를 가진 빌드에서 떴다(`findSourceTreeRoot`). 패키지(`Packs` 만 있다) · Android 는 거짓이다.
         * @details 개발 정책 파일(`Config/Dev`)과 원본 콘텐츠는 소스 트리에만 있다. 그것을 읽는 기동 설정(`EngineStartupSettings`)이 이 값으로 읽을지 정한다(배포 쿠킹도 소스 트리에서 돈다).
         */
        uint8 _bSourceTree : 1;

        /** @brief 루트들입니다. 처음 부를 때 정하고 그 뒤로 바뀌지 않는다. 정하지 못하면 멈춥니다. */
        [[nodiscard]] static const ProcessRoots& get();

        /**
         * @brief @p binary 가 이 빌드의 `Bin`(@p buildBinaryFolder)이면 소스 트리 루트(@p buildSourceRoot)이고, 아니면 빈 경로입니다(패키지). 두 값은 개발 빌드가 실행 파일에 굽고 배포본 · 교차 빌드는 빈 글입니다.
         * @details 그 아래 `Content` 가 없으면 멈춘다(빌드 뒤 소스 트리를 옮긴 경우). 위쪽 폴더를 훑어 빌드 파일 이름으로 짐작하면 배포본을 남의 소스 트리 아래 두었을 때 그 트리로 잘못 읽는다.
         *          언리얼 에디터도 프로젝트 루트를 명령줄의 `.uproject` 경로로 받는다. 폴더를 같음으로 비교한다 — 빌드 폴더 아래에 스테이징한 패키지는 패키지다.
         */
        [[nodiscard]] static AbsolutePath findSourceTreeRoot( const AbsolutePath& binary, string_view buildBinaryFolder, string_view buildSourceRoot );
        /** @brief 빌드의 `Bin` 밖에서 뜨는 빌드 도구(ReflectionParser)가 제 소스 트리를 알립니다. `get()` 보다 먼저(`main` 첫 줄) 부릅니다. */
        static void declareToolSourceRoot( const utf8* pSourceRoot );

        /**
         * @brief 배포본(소스 트리 밖)의 쓰기 폴더입니다(그 아래에 산출물 폴더 · `Cache` · `State` 가 선다). 데스크톱은 @p gameName 의 사용자 데이터 폴더(`UserDataPath::findDataFolder`)이고,
         *        사용자 폴더를 모르면 멈춘다. Android · 웹은 바이너리 폴더가 앱 전용 쓰기 폴더라 그 폴더다(앱 하나가 게임 하나다).
         * @details 설치 폴더(Program Files · `/opt`)는 읽기 전용일 수 있다. 언리얼 설치판의 `%LOCALAPPDATA%/<프로젝트>` 와 같은 자리다. 이 표는 설정보다 먼저 서서
         *          게임 이름은 `config::kGameName` 이다.
         *          서버 유닛 · 컨테이너는 `kUserDataRootVariable` 로 쓰기 폴더를 정한다.
         */
        [[nodiscard]] static AbsolutePath findInstalledDataFolder( const AbsolutePath& binary, string_view gameName );
    };
} // namespace sw
