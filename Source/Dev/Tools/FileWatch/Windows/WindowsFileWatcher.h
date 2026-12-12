/**
 * @file WindowsFileWatcher.h
 * @brief ReadDirectoryChangesW 와 IOCP 워커로 디렉터리 변경을 모읍니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/Windows/ScopedWindowsHandle.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/DevToolsAPI.h"
#include "Dev/Tools/FileWatch/FileWatcher.h"

namespace sw
{
    enum class MemoryTag : uint8;

    // ------------------------------------------------------------------------------
    // 1) WindowsFileWatcher — 워커가 IOCP 완료를 큐에 넣고, pollEvents 가 꺼낸다
    // ------------------------------------------------------------------------------
    /**
     * @class WindowsFileWatcher
     * @brief Windows 전용 FileWatcher 입니다(ReadDirectoryChangesW 사용).
     */
    class SW_DEV_TOOLS_API WindowsFileWatcher final : public FileWatcher
    {
    public:
        /** @brief 핸들과 큐가 빈 상태로 만듭니다. */
        explicit WindowsFileWatcher( const FileWatcherKey& key );
        /** @brief 감시를 멈추고 워커 스레드를 조인합니다. */
        ~WindowsFileWatcher() override;

        /** @brief 디렉터리 핸들과 IOCP 를 열고 워커를 띄웁니다. */
        [[nodiscard]] bool startWatching( const DiskPath& folderPath, ScanDepth depth ) override;
        /** @brief IOCP 로 워커를 깨워 멈춘 뒤 핸들을 닫습니다. */
        void stopWatching() override;
        /** @brief 워커가 돌고 있으면 true 입니다. 워커가 오류로 멈추면 false 가 됩니다(`reportWatchLost`). */
        bool isWatching() const override { return _bIsWatching; }

    private:
        /** @brief ReadDirectoryChangesW 의 완료 결과를 이벤트 큐에 넣습니다. */
        void workerThreadMain( MemoryTag memoryTag );
        /** @brief 완료된 `FILE_NOTIFY_INFORMATION` 목록(@p pBuffer 부터 `NextEntryOffset` 으로 이어진다)을 변경으로 바꿔 큐에 넣습니다. */
        void pushNotifyEntries( const uint8* pBuffer );

    private:
        // 큐 · 뮤텍스 · 감시 경로 · 넘침 표시는 FileWatcher 가 가진다. 세 플랫폼이 똑같이 가져야 하는 것들이다.
        // 두 핸들은 `stopWatching` 이 워커를 합류한 뒤 폴더 → 완료 포트 차례로 닫는다(워커가 둘 다 쓴다). 소멸자도 `stopWatching` 을 거친다.
        // 이 헤더는 짝 `.cpp` 만 include 하고 Windows 헤더는 pch 로 이미 모든 TU 에 든다.
        ScopedWindowsHandle _folder;
        ScopedWindowsHandle _completionPort;
        sw::thread          _workerThread;
        atomic<bool>        _bIsWatching;
        ScanDepth           _depth;
    };

} // namespace sw
