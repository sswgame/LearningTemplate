/**
 * @file ModuleBuildWatch.h
 * @brief 모듈 빌드가 끝났다는 두 신호를 모읍니다: 이 프로세스가 돌린 빌드(`ModuleCompiler`)의 시작 · 끝, 바깥 빌드(터미널 · IDE)의 성공 스탬프.
 * @details 연쇄 빌드는 모듈 DLL 을 하나씩 다시 쓴다. 쓰기마다 리로드하면 의존하는 모듈의 링크가 아직 끝나지 않은 반쯤 완성된 집합이 로드된다(헤더가 어긋나면
 *          ABI 다이제스트가 막지만 같은 헤더의 반쯤 완성된 집합은 막지 못한다). 언리얼 Live Coding 도 빌드가 끝난 뒤에 패치한다. 그래서 바깥 빌드는 빌드가 동적
 *          모듈을 모두 링크한 뒤에만 쓰는 스탬프(`config::kFileModuleBuildMarker`, `sw_add_module_build_stamp`)가 바뀔 때만 올린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    class FileChangeWatcher;
    struct FileChangeEvent;

    /**
     * @brief `ModuleBuildWatch::poll` 이 게임 스레드에 넘기는 이번 틱의 빌드 소식입니다.
     * @details 성공한 빌드의 끝은 이 프로세스의 것이든 바깥 빌드의 스탬프든 한 신호(`_bRebuiltModulesReady`)다. 이 프로세스의 빌드는 대상 하나를 청해도
     *          동적 모듈을 모두 짓는다(`ModuleCompiler::makeBuildArguments`). 그래서 청한 이름 하나가 아니라 다시 쓴 모듈을 모두 올리고, 의존하는 쪽도 같은 헤더로 지은 것이다.
     */
    struct ModuleBuildPoll
    {
        string _finishedModuleName;            ///< 끝난 빌드를 청한 이름(`SWGame` — 빌드 대상 `SWGame_<게임>` 이 아니다. 모듈이 아닌 대상 `EditorAll` 일 수 있고, 비면 전체 빌드)
        bool   _bFinished{ false };            ///< 이 프로세스의 빌드가 끝났다
        bool   _bSucceeded{ false };           ///< 끝난 빌드가 성공했다
        bool   _bInProgress{ false };          ///< 이 프로세스의 빌드가 도는 중이다(그동안 변경을 올리지 않는다)
        bool   _bRebuiltModulesReady{ false }; ///< 성공한 빌드가 끝났고 이 프로세스의 빌드는 돌지 않는다 — 받는 쪽이 로드한 도장과 다른 모듈을 모두 올린다
    };

    /** @brief 모듈 폴더의 빌드 스탬프 감시와 이 프로세스가 돌린 빌드의 시작 · 끝 알림입니다. `ModuleHotReloadManager` 가 값 멤버로 든다. */
    class ModuleBuildWatch final
    {
    public:
        /** @param fileWatch 모듈 폴더를 볼 파일 감시 창구(호스트 개발 계층의 것이며 이것보다 오래 산다) */
        explicit ModuleBuildWatch( FileChangeWatcher& fileWatch );

        ModuleBuildWatch( const ModuleBuildWatch& )            = delete;
        ModuleBuildWatch& operator=( const ModuleBuildWatch& ) = delete;

        /** @brief 모듈 폴더를 보는 중이면 true 입니다. */
        bool isWatching() const { return _moduleFolderWatch.isActive(); }
        /** @brief @p moduleDir 의 빌드 스탬프를 읽어 두고 폴더(하위 폴더 없이)를 봅니다. 스탬프가 없으면(구성 전 빌드 트리) 경고만 남긴다. */
        void watchModuleFolder( const AbsolutePath& moduleDir );
        /** @brief 폴더 감시를 놓습니다. */
        void stopWatching() { _moduleFolderWatch.reset(); }

        /** @brief 이 프로세스가 시작한 빌드가 시작됐습니다. 끝날 때까지 `poll` 이 변경을 올리지 않게 한다. 어느 스레드에서나 부를 수 있습니다. */
        void notifyBuildStarted();
        /** @brief `notifyBuildStarted` 로 알린 빌드가 끝났습니다. 어느 스레드에서나 부를 수 있으며, 다음 `poll` 이 게임 스레드에 넘깁니다. */
        void notifyBuildFinished( bool bSucceeded, string_view moduleName );

        /**
         * @brief 스탬프 변화와 끝난 빌드를 게임 스레드에서 꺼냅니다.
         * @details 폴더 사건은 깨우는 데만 쓰고 스탬프의 내용을 비교한다(넘쳐서 합성 리스캔이 와도, 이름을 바꾸며 써도 같다). 스탬프는 빌드마다 새 시각 글을 쓰므로
         *          (`WriteModuleBuildStamp.cmake`) 내용이 다르면 새 빌드다. 쓰기 시각 비교는 같은 틱 · 같은 크기의 두 쓰기를 같다고 봤다.
         *          이 프로세스의 빌드가 끝나면 폴더 사건을 기다리지 않고 그 자리에서 스탬프를 읽는다 — 늦게 온 사건이 같은 빌드를 한 번 더 알리지 않는다. 성공이면 다시 쓴 것이 없어
         *          스탬프가 그대로여도 신호(`_bRebuiltModulesReady`)를 낸다(앞서 진 빌드가 버린 모듈을 올린다). 실패면 미뤄 둔 신호까지 버린다 — 진 빌드가 모듈을 반쯤 다시 썼을 수 있다.
         */
        [[nodiscard]] ModuleBuildPoll poll();
        /** @brief 빌드 끝(성공한 이 프로세스의 빌드 · 바뀐 스탬프)을 처음 본 시각을 꺼내고 비웁니다. 없으면 `MonotonicNanoseconds::min()` 입니다. */
        [[nodiscard]] MonotonicNanoseconds takeBuildFinishedTime();

    private:
        /** @brief 빌드 스레드가 쓰고 `poll` 이 읽는 상태입니다. `_buildMutex` 가 지킵니다. */
        struct BuildEvent
        {
            string _moduleName;
            bool   _bInProgress{ false };
            bool   _bFinishedPending{ false }; ///< 끝났는데 `poll` 이 아직 꺼내지 않았다
            bool   _bSucceeded{ false };
        };

        /** @brief 스탬프 @p markerPath 의 내용을 @p outToken 에 읽습니다. 없거나 읽지 못하면 false 입니다(아직 구성되지 않은 빌드 트리). */
        [[nodiscard]] static bool readBuildToken( const AbsolutePath& markerPath, string& outToken );
        /** @brief 모듈 폴더 감시의 사건을 받습니다(프레임 끝, 게임 스레드). 깨우기만 한다. */
        void onModuleFolderChanged( const vector<FileChangeEvent>& listEvent );
        /** @brief 빌드 끝을 처음 본 시각을 남깁니다(이미 있으면 그대로). */
        void recordBuildFinished();

    private:
        FileChangeWatcher&     _fileWatch;         ///< 파일 감시 창구(빌림)
        Subscription           _moduleFolderWatch; ///< 모듈 폴더의 구독
        AbsolutePath           _buildMarkerPath;   ///< 바깥 빌드의 성공 스탬프(`Bin/Modules/` + `config::kFileModuleBuildMarker`)
        string                 _seenBuildToken;    ///< 마지막으로 본 스탬프 내용. 이것과 달라지면 바깥 빌드가 끝난 것이다
        mutable mutex          _buildMutex;
        BuildEvent _buildEvent SW_GUARDED_BY( _buildMutex );
        MonotonicNanoseconds   _buildFinished;              ///< 빌드 끝을 처음 본 시각(`min()` 이면 없음). 연쇄 시작까지의 대기 구간을 잰다
        uint8                  _bRebuiltModulesPending : 1; ///< 성공한 빌드가 끝났는데(스탬프 · 이 프로세스의 빌드) 이 프로세스의 빌드가 도는 중이라 아직 넘기지 않았다
        uint8                  _bModuleFolderChanged   : 1; ///< 모듈 폴더가 바뀌었다(다음 `poll` 이 스탬프를 본다)
        [[maybe_unused]] uint8 _reserved               : 6;
    };
} // namespace sw
