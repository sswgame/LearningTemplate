/**
 * @file LinuxFileWatcher.h
 * @brief inotify 와 eventfd 워커로 디렉터리 변경을 모읍니다.
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

#include "DevTools/DevToolsAPI.h"
#include "DevTools/FileWatch/FileWatcher.h"

namespace sw
{
    enum class MemoryTag : uint8;

    // ------------------------------------------------------------------------------
    // 1) LinuxFileWatcher — inotify 의 wd → 경로 맵, eventfd 로 워커를 깨운다
    // ------------------------------------------------------------------------------
    /**
     * @class LinuxFileWatcher
     * @brief Linux 전용 FileWatcher 입니다(inotify + eventfd).
     */
    class SW_DEVTOOLS_API LinuxFileWatcher final : public FileWatcher
    {
    public:
        /** @brief fd 와 큐가 빈 상태로 만듭니다. */
        explicit LinuxFileWatcher( const FileWatcherKey& key );
        /** @brief 감시를 멈추고 워커 스레드를 조인합니다. */
        ~LinuxFileWatcher() override;

        /** @brief inotify · eventfd 를 열고 워커를 띄웁니다. */
        [[nodiscard]] bool startWatching( const DiskPath& directoryPath, bool bRecursive = true ) override;
        /** @brief eventfd 로 워커를 깨운 뒤 모든 watch 를 뗍니다. */
        void stopWatching() override;
        /** @brief 워커가 돌고 있으면 true 입니다. */
        bool isWatching() const override { return _bIsWatching; }

    private:
        /** @brief inotify 이벤트를 읽어 큐에 넣습니다. */
        void workerThreadMain( MemoryTag memoryTag );
        /** @brief inotify fd 에 쌓인 이벤트를 다 읽어 처리합니다. 읽기가 실패하거나 루트를 잃으면 감시를 잃은 것으로 알리고 false 를 반환합니다. */
        [[nodiscard]] bool readInotifyEvents( uint8* pBuffer, uint32 bufferSize );
        /** @brief inotify 이벤트 하나(감시 wd, 마스크, wd 기준 이름)를 변경으로 바꿔 큐에 넣습니다. 루트를 잃으면 알리고 false 를 반환합니다. */
        [[nodiscard]] bool handleWatchEvent( int32 watchDescriptor, uint32 mask, string_view name );
        /** @brief watch 를 건 결과입니다. */
        enum class WatchAddResult : uint8
        {
            Added,
            Failed,       ///< 그 폴더만 못 걸었다(그 사이 지워짐 등)
            LimitReached, ///< ENOSPC — watch 수 한도(max_user_watches)라 이 뒤로는 모두 실패한다
        };

        /** @brief 디렉터리와 하위 디렉터리를 inotify 에 등록합니다. 건 wd 를 @p pOutListWatchDescriptor 에 더합니다(있으면). 하위 폴더 하나의 `Failed` 는 넘어가고, 한도에 닿으면 멈춘다. */
        WatchAddResult addWatchRecursive( const DiskPath& directoryPath, vector<int32>* pOutListWatchDescriptor );
        /** @brief 디렉터리 하나만 inotify 에 등록하고 wd 맵에 넣습니다. */
        WatchAddResult addWatchDirectory( const DiskPath& directoryPath, vector<int32>* pOutListWatchDescriptor );
        /** @brief wd 를 해제하고 맵에서 지웁니다. */
        void removeWatch( int32 watchDescriptor );
        /** @brief @p directoryPath 와 그 아래 폴더의 watch 를 모두 뗍니다(폴더가 옮겨 갔다). */
        void removeWatchTree( const DiskPath& directoryPath );
        /** @brief 사건을 잃은 뒤 watch 집합을 디스크에 맞춥니다 — 못 건 폴더를 걸고, 다시 보지 못한 watch 를 뗀다. 한도에 닿으면 감시를 잃은 것으로 알리고 false 입니다. */
        [[nodiscard]] bool resyncWatches();
        /** @brief 절대 경로를 감시 루트 기준 상대 경로로 바꿔 큐에 넣습니다. */
        void pushRelativeChange( FileWatcherAction action, const DiskPath& absoluteDirectory, string_view name );

    private:
        // 큐 · 뮤텍스 · 감시 경로 · 넘침 표시는 FileWatcher 가 가진다. 세 플랫폼이 똑같이 가져야 하는 것들이다.
        sw::thread                                     _workerThread;
        mutex                                          _watchMutex;
        map<int32, DiskPath> _mapWatchDescriptorToPath SW_GUARDED_BY( _watchMutex ); ///< 감시 워커(이벤트 경로 풀기)와 부른 스레드(감시 더하기 · 멈추기)가 함께 본다
        int32                                          _inotifyFd;
        int32                                          _wakeFd;
        atomic<bool>                                   _bIsWatching;
        uint8                                          _bRecursive : 1;
    };
} // namespace sw
