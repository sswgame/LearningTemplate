/**
 * @file FileWatchService.h
 * @brief 프로세스의 파일 감시 창구 하나입니다. OS 감시자를 루트마다 하나씩 나눠 쓰고, 루트별로 변경이 잠잠해지면 한 묶음으로 접두사 · 확장자가 맞는 구독자에게 나눠 줍니다.
 * @details 감시자를 띄우는 열쇠(`FileWatcherKey`)는 이것만 만든다. 한 감시자는 OS 핸들 · 스레드 하나라, 이미 보는 트리 안의 폴더는 그 감시자를 같이 쓴다.
 *          네이티브 감시를 걸지 못하면 mtime 폴링으로 바꾸지 않는다(이유를 남기고 빈 구독).
 *          루트마다 디스크 스냅숏(상대 경로 → 크기 · 쓰기 시각)을 워커가 들고, OS 알림을 잃으면(버퍼 넘침 · 큐 상한) 그 스냅숏과 디스크의 차이로 추가 · 삭제 · 수정을 모두 되찾는다.
 *          유니티 AssetDatabase 가 파일 시각 기록과 디스크를 견줘 갱신하는 자리다. 언리얼 DirectoryWatcher 는 넘치면 "다시 훑어라" 만 알리고 받는 쪽(에셋 레지스트리)이 훑는다.
 *          여기서는 받는 쪽마다 훑지 않게 창구가 한 번 훑는다.
 */
#pragma once
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathKey.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Task/TaskHandle.h"

#include "DevTools/DevToolsAPI.h"
#include "DevTools/FileWatch/FileWatcher.h"

#include "Engine/Config/ConfigFileID.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 감시가 보는 깊이입니다. */
    enum class FileWatchDepth : uint8
    {
        Folder, ///< 그 폴더 바로 아래 파일만
        Tree,   ///< 하위 폴더까지
    };

    /**
     * @brief `Config/Dev/DevConfig.json:_fileWatch` 의 칸입니다. 칸이 하나라도 없으면 읽기가 오류이고 감시를 걸지 않는다(기본값이 없다).
     * @details 브랜치 전환 · 쿠킹 · 대량 임포트는 몇 초 동안 파일을 쓴다. 쓰는 도중에 받는 쪽이 다시 읽으면 반쯤 쓴 파일을 읽으므로, 루트마다 마지막 사건 뒤
     *          `_quietMilliseconds` 동안 조용해질 때까지 모았다가 한 묶음으로 넘긴다. 쓰기가 멈추지 않아도 첫 사건 뒤 `_maxHoldMilliseconds` 가 지나면 넘긴다.
     */
    REFLECT()
    struct SW_DEVTOOLS_API FileWatchPolicy
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<FileWatchPolicy> kConfigFile{ kDevConfigFile, "_fileWatch" };

        PROPERTY( Required )
        uint32 _quietMilliseconds{ 0 }; ///< 루트의 마지막 사건 뒤 이만큼 조용하면 모은 사건을 넘긴다(0 이면 다음 프레임)
        PROPERTY( Required, Min = 1 )
        uint32 _maxHoldMilliseconds{ 0 }; ///< 첫 사건 뒤 이만큼 지나면 쓰기가 이어져도 넘긴다(`_quietMilliseconds` 이상)

        /** @brief 최대 보류가 조용함 시간보다 짧지 않은지 봅니다(`ConfigSubsystem::readConfig` 가 부른다). */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @class FileWatchService
     * @brief 파일 머리말 참고. 호스트 개발 계층(`HostDevLayer`)이 값으로 들고, 개발 도구가 프레임 끝에 `update` 를 한 번 부른다. 게임 스레드에서만 씁니다.
     */
    class SW_DEVTOOLS_API FileWatchService
    {
    public:
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules; ///< 에디터의 에셋 리로드가 찾는다(`DevToolsHostBinding` 가 호스트 범위에 드러낸다)

        /** @brief 루트 하나를 볼 감시자를 만드는 함수입니다(없으면 nullptr). 테스트가 OS 없는 감시자를 준다. */
        using CreateWatcherDelegate = Delegate<unique_ptr<FileWatcher>()>;

        /** @brief 이 플랫폼의 OS 감시자를 씁니다. 정책은 첫 감시를 걸 때 `FileWatchPolicy::kConfigFile` 에서 읽는다(호스트가 서기 전이라 프로젝트 뿌리를 아직 모른다). */
        FileWatchService();
        explicit FileWatchService( const CreateWatcherDelegate& createWatcher, const FileWatchPolicy& policy );
        ~FileWatchService();
        FileWatchService( const FileWatchService& )            = delete;
        FileWatchService& operator=( const FileWatchService& ) = delete;

        /**
         * @brief @p folder 아래에서 확장자가 맞는 변경이 있을 때 묶음마다 @p onMatch 를 한 번 부르게 하고 그 구독을 돌려줍니다. 구독이 사라지면 감시가 빠지고, 루트의 마지막 감시가 빠지면 감시자를 내립니다.
         * @param folder 절대 경로입니다(사건의 경로와 그대로 맞춰 본다). 비었으면 경고하고 빈 구독이다(팩만 실린 실행 — 콘텐츠 폴더가 없다).
         * @param listExtension 점을 포함한 접미사(`.prefab.xml` 같은 복합 접미사도). 비면 모든 파일이다. 대소문자를 가리지 않는다.
         * @return OS 감시를 걸지 못했거나 정책을 읽지 못하면 빈 구독입니다(이유를 로그에 남긴다).
         * @details 작업 시스템을 쓰지 않는다(첫 스냅숏은 다음 `update` 가 낸다) — 서브시스템 초기화에서 불러도 Task 의존이 생기지 않는다.
         */
        [[nodiscard]] Subscription watch( const DiskPath& folder, FileWatchDepth depth, const vector<string>& listExtension, const FileChangeDelegate& onMatch );

        /**
         * @brief 프레임에 한 번. 감시자의 변경을 루트마다 모으고, 잠잠해진 루트의 묶음을 워커에 넘기고, 워커가 끝낸 묶음을 나눠 줍니다.
         * @details 디스크 훑기 · 파일 조회는 모두 워커에서 돈다. 이 함수는 큐를 비우고 끝난 결과를 나눠 줄 뿐이다. 같은 파일에 같은 동작이 이어지면(사이에 다른 파일이 끼어도) 한 번만 알린다.
         *          콜백 안에서 `watch` 와 구독 해제를 해도 된다.
         * @param nowNanoseconds 지금 시각(`MonotonicClock::nowNanoseconds`). 조용함 시간을 이 시각으로 잰다.
         */
        void update( int64 nowNanoseconds );

        /** @brief 워커에서 도는 훑기가 모두 끝날 때까지 기다립니다. 결과는 다음 `update` 가 나눠 준다. */
        void waitForScan();

        /** @brief 지금 열린 OS 감시자(루트) 수입니다. */
        [[nodiscard]] size_t getRootCount() const { return _listRoot.size(); }
        /**
         * @brief 아직 나눠 주지 않은 변경을 든 루트 수입니다(조용해지기를 기다리는 사건 · 리스캔 신호 · 사건을 펼치는 훑기). 첫 스냅숏 짓기는 세지 않는다.
         * @details 시나리오의 정지 대기(`<EditorWaitStable/>`)와 끝(`<Pass/>`)이 이 수가 0 이 되기를 기다린다 — 바깥 쓰기 뒤 고정 프레임 수를 세지 않는다.
         */
        [[nodiscard]] uint32 getPendingRootCount() const;

    private:
        /** @brief 루트 하나의 디스크 스냅숏과 워커 일감입니다(.cpp). 워커가 도는 동안 메인 스레드는 만지지 않는다. */
        struct RootScan;

        /** @brief OS 감시자 하나와 그것이 보는 루트입니다. */
        struct Root
        {
            uint64                  _id{ 0 };
            string                  _path;
            ComparableDiskPath      _comparablePath;
            FileWatchDepth          _depth{ FileWatchDepth::Tree };
            unique_ptr<FileWatcher> _pWatcher;                     ///< 감시를 잃었으면 비어 있다(다시 걸어도 같은 실패라 두지 않는다)
            shared_ptr<RootScan>    _pScan;                        ///< 스냅숏과 일감(잡이 함께 든다 — 루트가 먼저 사라져도 잡은 유효한 메모리에 쓰고 끝난다)
            vector<FileChangeEvent> _listPending;                  ///< 조용해지기를 기다리는 사건
            int64                   _firstPendingNanoseconds{ 0 }; ///< 모으기 시작한 시각
            int64                   _lastEventNanoseconds{ 0 };    ///< 마지막으로 사건을 받은 시각
            bool                    _bRescanPending{ false };      ///< NOLINT(sw-bool-flag): 집합체다 — 알림을 잃었다(다음 묶음이 디스크 전체와 견준다)
            bool                    _bScanRunning{ false };        ///< NOLINT(sw-bool-flag): 집합체다 — 워커가 `_pScan` 을 들고 있다
            bool                    _bBuildPending{ false };       ///< NOLINT(sw-bool-flag): 집합체다 — 첫 스냅숏을 다음 `update` 가 낸다(`watch` 는 작업 시스템을 쓰지 않는다)
        };
        /** @brief 감시 하나입니다. */
        struct WatchEntry
        {
            uint64             _id{ 0 };     ///< 이 감시를 소유하는 구독의 번호
            uint64             _rootID{ 0 }; ///< 사건을 받을 루트 — 루트 둘이 겹쳐도 한 번만 받는다
            DiskPath           _folder;
            ComparableDiskPath _comparableFolder; ///< 등록할 때 한 번 접는다 — 사건마다 다시 만들지 않는다
            FileWatchDepth     _depth{ FileWatchDepth::Tree };
            vector<string>     _listExtension;
            FileChangeDelegate _onMatch;
        };

        /** @brief @p folder 를 이미 보는 루트의 번호입니다. 없으면 감시자를 띄워 새 루트를 만들고, 첫 스냅숏은 다음 `update` 가 워커에서 짓는다. 못 만들면 빈 값입니다. */
        [[nodiscard]] optional<uint64> acquireRoot( const DiskPath& folder, FileWatchDepth depth );
        /** @brief 정책을 처음 한 번 읽습니다. 못 읽으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool ensurePolicy();
        /** @brief 루트 감시자의 큐를 비워 `_listPending` 에 더합니다. */
        void collectEvents( Root& root, int64 nowNanoseconds );
        /** @brief 모은 사건이 잠잠해졌거나 오래 묵었으면 true 입니다. */
        [[nodiscard]] bool isReadyToScan( const Root& root, int64 nowNanoseconds ) const;
        /** @brief 모은 사건을 워커에 넘깁니다(@p bBuildOnly 면 첫 스냅숏만 짓는다). */
        void        startScan( Root& root, bool bBuildOnly );
        void        dispatch( uint64 rootID, const vector<FileChangeEvent>& listEvent );
        void        releaseWatch( uint64 id );
        static bool isExtensionAllowed( const WatchEntry& entry, string_view filename );

    private:
        CreateWatcherDelegate     _createWatcher;
        optional<FileWatchPolicy> _policy;
        vector<Root>              _listRoot;
        vector<WatchEntry>        _listWatch;
        IDAllocator<uint64>       _idAllocator;
        TaskStageHandle           _scanStage; ///< 이 창구가 낸 훑기 잡
        /** @brief 이 객체가 내준 구독입니다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        SubscriptionList<> _subscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &FileWatchService::releaseWatch, this ) };
    };
} // namespace sw
