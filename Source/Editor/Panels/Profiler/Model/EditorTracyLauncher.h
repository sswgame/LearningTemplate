/**
 * @file EditorTracyLauncher.h
 * @brief 에디터의 "Tracy 열기" — Tracy 출력을 켜고 같은 판(0.14.1) 외부 뷰어를 띄워 localhost 에 붙입니다(ImGui 없음).
 * @details 언리얼 에디터 → Unreal Insights 와 같은 방식입니다. Tracy 뷰어를 에디터 도킹 창으로 넣지 않는다 — 뷰어는 자기 ImGui(버전 고정) · capstone · freetype · zstd · nfd · curl … 를 끌고 와 한 프로세스에
 *          ImGui 두 벌을 만들거나 에디터의 ImGui 버전을 묶습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ProcessCommand;
} // namespace sw

namespace sw::editor
{
    /**
     * @enum EditorTracyLaunchResult
     * @brief "Tracy 열기" 의 결과입니다. 패널이 `DisplayName` 을 그대로 사용자에게 보여 줍니다.
     */
    ENUM()
    enum class EditorTracyLaunchResult : uint8
    {
        Launched ENUMERATOR( DisplayName = "Tracy viewer launched and connecting to 127.0.0.1" ), ///< 출력을 켜고 뷰어를 띄웠다
        /// 이 빌드에 Tracy 가 없다(Shipping · SW_ENABLE_TRACY=OFF)
        TracyNotCompiled ENUMERATOR( DisplayName = "Tracy is not linked into this build (SW_ENABLE_TRACY=OFF or Shipping)" ),
        /// 빌드에 Tracy 가 있는데 출력을 켜지 못했다(TracyClient.dll 을 올리지 못함 · 다른 백엔드가 켜져 있음)
        TracyStartFailed ENUMERATOR( DisplayName = "Tracy could not start (see the log)" ),
        /// 뷰어 실행 파일을 찾지 못했다(`gv_tracyViewerPath` 가 가리키는 경로)
        ViewerNotFound     ENUMERATOR( DisplayName = "Tracy viewer not found at gv_tracyViewerPath: put tracy-profiler (0.14.1) there or point the variable at it" ),
        ViewerLaunchFailed ENUMERATOR( DisplayName = "Failed to launch the Tracy viewer (see the log)" ) ///< 뷰어 프로세스를 띄우지 못했다
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorTracyLauncher
     * @brief 뷰어 경로 찾기 · 명령 만들기 · 띄우기입니다. 찾기와 명령은 순수 함수라 `EditorTest` 가 테스트합니다.
     */
    struct EditorTracyLauncher
    {
        /** @brief 이 플랫폼의 뷰어 실행 파일 이름입니다(Windows 릴리스 zip 의 `tracy-profiler.exe`). */
        static const utf8* getViewerFileName();

        /**
         * @brief 설정한 경로 @p configuredPath(파일이거나 그 파일이 있는 폴더)에서 뷰어 실행 파일을 찾습니다. 상대 경로면 @p projectRoot 기준입니다.
         * @details 경로의 원본은 설정(`gv_tracyViewerPath`, 기본 `Tools/Tracy`) 하나다. 그 경로에 없으면 다른 경로를 더 뒤지지 않는다.
         * @return 있는 파일을 찾았으면 true 입니다. @p configuredPath 가 비거나 경로로 풀리지 않으면(`C:foo` 같은 드라이브 상대) false 입니다.
         */
        [[nodiscard]] static bool findViewerPath( string_view configuredPath, const AbsolutePath& projectRoot, string& outPath );

        /** @brief 뷰어를 localhost 의 @p port 에 붙여 띄우는 명령입니다(실행 파일은 이 OS 의 구분자로). */
        static ProcessCommand makeViewerCommand( string_view viewerPath, uint16 port );

        /** @brief Tracy 출력을 켜고(이미 켜져 있으면 그대로) 뷰어를 띄웁니다. `gv_tracyViewerPath` 와 프로젝트 루트로 찾습니다. */
        static EditorTracyLaunchResult openViewer();
    };
} // namespace sw::editor
