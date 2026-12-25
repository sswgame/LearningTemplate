/**
 * @file ModuleCompiler.h
 * @brief 에디터 안에서 C++ 모듈을 백그라운드로 비동기 컴파일하는 구현입니다(App 계층).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Module/IModuleCompiler.h"

namespace sw
{
    enum class MemoryTag : uint8;

    class ModuleBuildWatch;
    class Process;
    class StopToken;

    /**
     * @class ModuleBuildProcessSlot
     * @brief 빌드 스레드가 띄운 빌드 프로세스 하나의 칸과 그 취소입니다. 빌드 스레드가 넣고 기다리며, 다른 스레드(에디터 UI · 종료)가 `terminate` 로 끊는다.
     * @details 기다리기는 잠금 밖에서 한다 — 잠근 채 기다리면 취소가 빌드가 끝날 때까지 잠금에 막힌다. 칸을 비우는 것은 기다린 빌드 스레드뿐이라 기다리는 동안 프로세스는 산다.
     */
    class ModuleBuildProcessSlot
    {
    public:
        ModuleBuildProcessSlot();
        ~ModuleBuildProcessSlot();
        ModuleBuildProcessSlot( const ModuleBuildProcessSlot& )            = delete;
        ModuleBuildProcessSlot& operator=( const ModuleBuildProcessSlot& ) = delete;

        /** @brief 띄운 @p process 를 칸에 둡니다. 그 전에 취소가 왔으면(@p stopToken) 곧바로 끊는다 — 띄우기와 넣기 사이의 취소는 칸이 비어 `terminate` 가 놓쳤다. */
        void publish( unique_ptr<Process> process, const StopToken& stopToken );
        /** @brief 칸의 프로세스를 끊습니다(없으면 아무 일도 없다). 어느 스레드에서나 부른다. */
        void terminate();
        /** @brief 칸의 프로세스입니다(없으면 nullptr). 칸을 채우고 비우는 빌드 스레드만 부른다. */
        [[nodiscard]] Process* findProcess() const;
        /** @brief 칸의 프로세스가 끝나기를 잠금 밖에서 기다린 뒤 칸을 비우고 종료 코드를 돌려줍니다. 빌드 스레드만 부른다. */
        [[nodiscard]] expected<int32> waitAndRelease();

    private:
        mutable mutex                 _mutex;
        unique_ptr<Process> _pProcess SW_GUARDED_BY( _mutex );
    };

    /**
     * @class ModuleCompiler
     * @brief Process 유틸리티로 CMake 빌드를 백그라운드에서 돌리고, 빌드 시작 · 끝을 핫 리로드의 빌드 감시(`ModuleBuildWatch`)에 알리는 IModuleCompiler 구현입니다.
     */
    class ModuleCompiler : public IModuleCompiler
    {
    public:
        /** @brief 빌드 시작 · 끝을 @p buildWatch 에 알리는 컴파일러를 만듭니다. */
        explicit ModuleCompiler( ModuleBuildWatch& buildWatch );
        /** @brief 컴파일러를 파괴하고 진행 중인 빌드 스레드를 정리합니다. */
        ~ModuleCompiler() override;

        ModuleCompiler( const ModuleCompiler& )            = delete;
        ModuleCompiler& operator=( const ModuleCompiler& ) = delete;

        /** @brief 진행 중인 빌드를 멈추고 자원을 해제합니다. */
        void shutdown();

        /**
         * @brief 지정한 타깃 모듈(예: "SWGame", "EditorModule")을 비동기로 컴파일합니다.
         * @param targetName 빌드할 CMake 타깃 이름
         * @return 이미 컴파일 중이면 false, 작업을 시작했으면 true
         */
        [[nodiscard]] bool compileModule( string_view moduleName ) override;

        /** @brief 게임 모듈 이름(`SWGame`)을 지금 고른 게임의 빌드 대상(`SWGame_<게임>`)으로 바꿉니다. 그 밖의 이름(`EditorAll` · `EditorModule` · 빈 글 = 전체)은 그대로입니다. */
        [[nodiscard]] static string  resolveBuildTarget( string_view moduleName );
        static constexpr const utf8* kGameModuleName = "SWGame"; ///< 게임 모듈의 모듈 이름(산출물 `Bin/Modules/SWGame`)
        /**
         * @brief 빌드 트리 @p buildDir 에서 @p targetName 을 짓는 `cmake` 인자입니다. 비면 전체 빌드입니다.
         * @details 대상 하나를 청해도 스탬프 대상(`config::kTargetModuleBuildMarker`)을 함께 지어 동적 모듈을 모두 맞춘다. 대상만 지으면 ninja 는 그것이 링크하는 쪽만 다시 짓고
         *          그것에 의존하는 쪽은 옛 헤더로 지은 채 두는데, 리로드는 의존하는 쪽까지 새 이미지에 묶어 올린다(키트 형식의 배치가 어긋난 것은 ABI 다이제스트도 못 잡는다).
         */
        [[nodiscard]] static vector<string> makeBuildArguments( const AbsolutePath& buildDir, string_view targetName );
        /** @brief `cmake --build` 를 부를 빌드 트리(바이너리 폴더의 부모)입니다. 그 자리에 build.ninja · CMakeCache.txt 가 없으면(패키지 · 복사한 바이너리) 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath findBuildFolder();

        /**
         * @brief 모든 모듈을 비동기로 컴파일합니다.
         * @return 이미 컴파일 중이면 false, 작업을 시작했으면 true
         */
        [[nodiscard]] bool compileAll() override;

        /** @brief 진행 중인 빌드 프로세스를 취소합니다. */
        void cancel() override;

        /** @brief 현재 빌드 상태를 반환합니다. */
        BuildState getBuildState() const override { return _buildState.load( std::memory_order_relaxed ); }
        /** @brief 지금 컴파일 중인지 반환합니다. */
        bool isCompiling() const override { return _bIsCompiling.load( std::memory_order_relaxed ); }
        /** @brief 현재 진행 중인 빌드의 경과 시간(초)을 반환합니다. */
        float32 getElapsedSeconds() const override;
        /** @brief 마지막 빌드에 걸린 시간(초)을 반환합니다. */
        float32 getLastElapsedSeconds() const override { return _lastDurationSec.load( std::memory_order_relaxed ); }
        /** @brief 마지막 빌드 프로세스의 종료 코드를 반환합니다(0 = 성공). */
        int32 getLastExitCode() const override { return _lastExitCode.load( std::memory_order_relaxed ); }

        /** @brief 현재 또는 마지막으로 컴파일한 타깃 이름을 반환합니다. */
        string getTargetName() const override;

    private:
        void runBuildThread( const string& moduleName, const string& targetName, MemoryTag memoryTag, const StopToken& stopToken );
        /** @brief 빌드를 시작하지 못한 끝 경로입니다(빌드 폴더 없음 · 프로세스 시작 실패). 실패로 두고 빌드 감시에 알리고 컴파일 중 표시를 내립니다. */
        void failBeforeBuild( const string& moduleName );
        /** @brief 빌드 프로세스의 출력 줄을 읽어 수준별로 로그에 남깁니다. 이미 로드된 바이너리를 못 덮어쓴 줄이면 그 표시를 올립니다. 프로세스가 끝나면 돌아옵니다. */
        void relayBuildOutput();
        /** @brief 프로세스를 기다려 종료 코드를 받고 결과(취소 · 성공 · 실패)를 기록해 로그로 알립니다. 성공했는지 반환합니다. */
        bool recordBuildResult( const string& targetDisplayName, const StopToken& stopToken );
        /** @brief 빌드가 끝났음을 빌드 감시에 넘깁니다(빌드 스레드에서, 모든 끝 경로가 한 번씩). */
        void notifyBuildFinished( bool bSucceeded, const string& moduleName );

    private:
        /// @brief 빌드 시작 · 끝을 받을 핫 리로드의 빌드 감시입니다(만든 매니저가 든다). 이 파일은 `HotReload/` 라 배포가 짓지 않는다.
        ModuleBuildWatch&      _buildWatch;
        ModuleBuildProcessSlot _currentProcess; ///< 지금 도는 빌드(취소가 끊는다)
        sw::thread             _workerThread;
        Stopwatch              _buildTimer;
        string _targetName     SW_GUARDED_BY( _mutex );
        mutable mutex          _mutex;
        atomic<BuildState>     _buildState;
        /// @brief 실행 중인 바이너리를 다시 링크하려다 막혔는지 여부입니다(핫 리로드로는 해결할 수 없습니다).
        atomic<uint8>   _bBlockedByLoadedBinary;
        atomic<int32>   _lastExitCode;
        atomic<float32> _lastDurationSec;
        atomic<bool>    _bIsCompiling;
    };
} // namespace sw
