/**
 * @file EditorExternalToolJob.h
 * @brief 에디터가 외부 도구(파이썬 검증 스크립트 · git LFS)를 띄우고 출력 줄을 모으는 잡입니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"

#include "Editor/Common/Job/EditorBackgroundJob.h"

namespace sw::editor
{
    /** @brief 띄울 명령(실행 파일과 인자)과 작업 폴더입니다. */
    struct EditorExternalToolInput
    {
        ProcessCommand _command;
        string         _workingFolder;
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 외부 도구 한 번의 결과입니다(표준 에러는 표준 출력에 합쳐져 들어옵니다). */
    struct EditorExternalToolResult
    {
        vector<string>  _listLine;
        optional<int32> _exitCode{}; ///< 띄우고 거뒀을 때만 종료 코드다. 띄우지 못했으면(`_bLaunched`) · 기다리지 못했으면(까닭은 `_listLine` 끝 줄) 없다
        bool            _bLaunched{ false };
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorExternalToolLiveOutput
     * @brief 도는 도구가 지금까지 낸 줄입니다 — 도구 스레드가 줄마다 더하고 게임 스레드가 `EditorExternalToolJob::takeLines` 로 가져간다(감사 E-15: 패키징 출력이 끝나야 보였다).
     */
    struct EditorExternalToolLiveOutput
    {
        mutable mutex            _mutex{};
        vector<string> _listLine SW_GUARDED_BY( _mutex ){};
    };

    /**
     * @class EditorExternalToolJob
     * @brief 외부 도구를 전용 스레드에서 띄워 끝날 때까지 기다리고, 게임 스레드가 `take()` 로 결과를 가져갑니다.
     * @details 작업 관리자의 워커를 쓰지 않는다 — 네트워크를 타는 git 명령은 몇 초를 기다릴 수 있고, 그동안 워커 하나가 프레임 잡을 못 받는다.
     *          한 번에 하나만 돈다(`request` 가 false 면 앞 실행이 아직 돈다). 잡이 사라질 때(에디터 종료 · 모듈 언로드) 도는 자식을 끝내고
     *          스레드를 조인한다 — 언로드된 DLL 의 코드를 도는 스레드를 남기지 않는다.
     *          에디터의 태스크 단계(`EditorBackgroundJobSubsystem::getStage`)에 넣지 않는다. 단계 대기(`waitStage`)는 잡이 끝나기를 기다리는데, 이 잡은 느린 git 자식을 기다리게 되어
     *          종료가 시간 제한까지 늘어진다. 소멸자가 자식을 끝내고 조인하므로 주인(서브시스템 · 패널)이 범위와 함께 사라질 때 합류가 끝난다.
     *          스레드 본문은 에디터 범위를 찾지 않고 값으로 받은 상태(`shared_ptr<State>`)만 쓴다.
     */
    class EditorExternalToolJob final : public EditorBackgroundJob<EditorExternalToolInput, EditorExternalToolResult>
    {
    public:
        EditorExternalToolJob();
        ~EditorExternalToolJob();

        EditorExternalToolJob( const EditorExternalToolJob& )            = delete;
        EditorExternalToolJob& operator=( const EditorExternalToolJob& ) = delete;

        /** @brief 명령을 띄웁니다. 앞 실행이 아직 돌면 아무것도 하지 않고 false 입니다. */
        [[nodiscard]] bool request( ProcessCommand command, string_view workingFolder );

        /** @brief 도는 자식이 있으면 끝내고 스레드를 기다립니다. */
        void cancelAndWait();
        /**
         * @brief 도는 도구가 지난 호출 뒤에 낸 줄을 @p inoutListLine 뒤에 붙입니다(언리얼 `FMonitoredProcess::OnOutput` 처럼 도는 동안 보인다). 끝난 결과(`take`)는 모든 줄을 다시 싣는다.
         * @details 도구가 줄을 내는 스레드와 이 프레임 사이의 짧은 잠금만 쓴다 — 도구를 기다리지 않는다.
         */
        void takeLines( vector<string>& inoutListLine );

        /**
         * @brief 저장소 스크립트 명령 @p commandName(`py -3 -m Scripts <명령>` 의 명령)을 띄우는 명령입니다. 명령 인자는 돌려받은 `_listArgument` 뒤에 덧붙인다.
         * @details 작업 폴더는 저장소 루트여야 한다(`request` 의 두 번째 인자). 파일 경로로 부르지 않는다 — 스크립트 폴더 안의 같은 이름 파일(`Scripts/packaging/build_package.py`)이 패키지 이름을 가려 가져오기가 깨진다.
         *          실행기는 저장소 스크립트가 쓰는 것과 같다(Windows 는 런처 `py -3`, 그 밖은 `python3`).
         */
        static ProcessCommand makeScriptsCommand( string commandName )
        {
#if defined( SW_PLATFORM_WINDOWS )
            return ProcessCommand::fromSearchPath( "py", { "-3", "-m", "Scripts", std::move( commandName ) } );
#else
            return ProcessCommand::fromSearchPath( "python3", { "-m", "Scripts", std::move( commandName ) } );
#endif
        }

    private:
        /** @brief 도구 스레드 본문입니다. @p cancelToken 은 이 스레드의 정지 요청(`cancelAndWait`)이다 — 띄우기 전에 온 취소도 띄운 뒤 본다. */
        static void runJob( const shared_ptr<State>& pState, const shared_ptr<Process>& pProcess, const shared_ptr<EditorExternalToolLiveOutput>& pLiveOutput, uint32 generation,
                            const StopToken& cancelToken );

        sw::thread                               _thread;
        shared_ptr<Process>                      _pProcess;
        shared_ptr<EditorExternalToolLiveOutput> _pLiveOutput; ///< 지금 도는 도구의 줄(요청마다 새로 — 앞 도구의 줄이 섞이지 않는다)
    };
} // namespace sw::editor
