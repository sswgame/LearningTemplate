/**
 * @file ProcessRoots.h
 * @brief 프로세스의 루트 폴더 모음입니다(R5). 실행 파일 위치로 한 번 정하고 실행 중 작업 폴더는 보지 않는다.
 * @details 쓰는 뿌리는 셋이고 이름이 한 뜻씩이다: 실행 산출물 `Saved`(`_saved`), 지워도 다시 만들어지는 파생물 `DerivedData`(`_derivedData`), 지우면 잃는 프로젝트 상태 `LocalState`(`_localState`).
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
     *        `Saved` 가 그 아래 생기고, 팩 폴더(`<그 폴더>/Packs`)는 APK 의 `assets/Packs` 에 걸린다(`BundledContentFileSource`).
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
        AbsolutePath _saved;       ///< 실행 산출물(`<바이너리>/Saved` - 로그 · 스크린샷 · 크래시 보고 · 자동화 · 테스트). 배포본은 `<findInstalledDataFolder>/Saved`
        AbsolutePath _derivedData; ///< 파생물 — 지워도 다시 만들어진다(`<프로젝트>/build/DerivedData` - DDC · 쿠킹 기록 · 스캔 캐시 · 파이프라인 캐시 · 개발 인증서). 빌드 구성이 함께 쓴다. 배포본은 `<findInstalledDataFolder>/DerivedData`
        AbsolutePath _localState;  ///< 프로젝트 상태 — 지우면 잃는다(`<프로젝트>/build/LocalState` - 에디터 상태 · 파일 세션 복구 기록 · 받은 원본 저장소). 빌드 구성이 함께 쓴다. `build/` 를 통째로 지우면 잃는다. 배포본은 `<findInstalledDataFolder>/LocalState`
        /**
         * @brief 실행 뿌리 — 이 프로세스가 쓰고 버리는 상태(사용자 데이터 · 에디터 상태 · 시나리오 사본 `scratch` 도메인 · 죽이기 전 덤프)가 모두 이 아래다.
         * @details 부모가 `kRunRootVariable` 로 주면 그 폴더(`Saved/Automation/Runs/<실행 id>/<백엔드>`), 혼자 뜬 실행은 `<_saved>/Automation/Runs/<pid>-<시작 ns>` 를 스스로 정한다.
         *          폴더는 쓰는 쪽이 처음 쓸 때 만든다. 지우는 것은 주인(`SavedCleanup` 의 `Automation` 규칙)뿐이다 — 자식은 제 뿌리 밖을 지우지 않는다.
         *          예전에는 상태마다 pid 꼬리(`run_p<pid>` · `editor_p<pid>` · `scratch/<이름>_p<pid>`)로 이름을 짓고 자식마다 죽은 형제의 폴더를 거뒀다. Gauntlet 이 역할마다 주는 산출물 폴더와 같은 자리다.
         */
        AbsolutePath _run;
        /**
         * @brief 실행 뿌리를 부모가 줬다(`kRunRootVariable`) — 이 프로세스는 더 큰 실행(백엔드별 체인 · 두 번 기동 짝)의 일부다.
         * @details 사람에게 남기는 산출물(버그 리포트)도 이때는 실행 뿌리 아래에 둔다 — 동시에 도는 형제가 한 폴더의 "가장 최근" 을 다투지 않고, 사람의 `Saved` 를 테스트가 채우지 않는다.
         */
        uint8 _bRunFromParent : 1;
        /**
         * @brief 소스 트리를 가진 빌드에서 떴다(`findSourceTreeRoot` 가 읽었다). 패키지(`Packs` 만 있다) · Android 는 거짓이다.
         * @details 개발 정책 파일(`Config/Dev`)과 원본 콘텐츠는 소스 트리에만 있다. 그것을 읽는 기동 설정(`EngineStartupSettings`)이 이 값으로 읽을지 정한다(배포 쿠킹도 소스 트리에서 돈다).
         */
        uint8 _bSourceTree : 1;

        /** @brief 루트들입니다. 처음 부를 때 정하고 그 뒤로 바뀌지 않는다. 정하지 못하면 멈춥니다. */
        [[nodiscard]] static const ProcessRoots& get();

        /**
         * @brief 이 빌드의 소스 트리 루트입니다. configure 가 @p binary 에 쓴 파일(`config::kFileSourceTree`, 절대 경로 한 줄)을 읽고, 파일이 없으면 빈 경로입니다(패키지 · Android · 웹).
         * @details 파일이 있는데 읽지 못하거나, 적힌 경로가 절대 경로가 아니거나, 그 아래 `Content` 가 없으면 멈춘다(빌드 폴더만 옮겨진 경우). 위쪽 폴더를 훑어 빌드 파일 이름으로
         *          짐작하면 배포본을 남의 소스 트리 아래 두었을 때 그 트리로 잘못 읽는다. 언리얼 에디터도 프로젝트 루트를 명령줄의 `.uproject` 경로로 받는다.
         */
        [[nodiscard]] static AbsolutePath findSourceTreeRoot( const AbsolutePath& binary );

        /**
         * @brief 배포본(소스 트리 밖)의 쓰기 폴더입니다(그 아래에 `Saved` · `DerivedData` · `LocalState` 가 선다). 데스크톱은 @p gameName 의 사용자 데이터 폴더(`UserDataPath::findDataFolder`)이고,
         *        사용자 폴더를 모르면 멈춘다. Android · 웹은 바이너리 폴더가 앱 전용 쓰기 폴더라 그 폴더다(앱 하나가 게임 하나다).
         * @details 설치 폴더(Program Files · `/opt`)는 읽기 전용일 수 있다. 언리얼 설치판의 `%LOCALAPPDATA%/<프로젝트>` 와 같은 자리다. 이 표는 설정보다 먼저 서서
         *          게임 이름을 설치본이 지닌 값(정적 빌드는 `config::kShippingGameName`, 동적 빌드는 `Modules/ActiveGame.txt`)에서 읽는다.
         *          서버 유닛 · 컨테이너는 `kUserDataRootVariable` 로 쓰기 폴더를 정한다.
         */
        [[nodiscard]] static AbsolutePath findInstalledDataFolder( const AbsolutePath& binary, string_view gameName );

        /**
         * @brief 빌드가 지닌 게임 이름입니다. 정적 구성은 구운 이름(`config::kShippingGameName`), 동적 구성은 `<@p binary>/Modules/ActiveGame.txt` 의 앞뒤 공백을 뗀 글이고, 없으면 빈 글이다.
         * @details 이 표가 서기 전에도 부르므로 `ProcessRoots::get` 을 부르지 않고 바이너리 폴더를 받는다. 기동의 게임 고르기(`GameSelection`)와 배포본 `Saved` 자리가 함께 쓴다.
         */
        [[nodiscard]] static string readBuildGameName( const AbsolutePath& binary );
        /** @brief 게임 이름 꼴(비지 않은 영문 · 숫자 · `_` · `-`)인가. 이름이 경로 성분이 되므로 `/` · `..` 를 막는다. */
        [[nodiscard]] static bool isGameNameText( string_view name );
    };
} // namespace sw
