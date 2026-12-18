#include "pch.h"

#include "Dev/Tools/FileWatch/Windows/WindowsFileWatcher.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Tools/DevToolsThreadAccess.h"

namespace sw
{
    namespace
    {
        /** @brief `FILE_ACTION_*` 를 변경 종류로 바꿉니다. `FILE_ACTION_MODIFIED` 와 문서에 없는 값은 Modified(그 파일을 다시 확인하라)입니다. */
        FileWatcherAction toWindowsFileWatcherAction( DWORD fileAction )
        {
            switch ( fileAction )
            {
                case FILE_ACTION_ADDED:
                    return FileWatcherAction::Added;
                case FILE_ACTION_REMOVED:
                    return FileWatcherAction::Removed;
                case FILE_ACTION_RENAMED_OLD_NAME:
                    return FileWatcherAction::RenamedOldName;
                case FILE_ACTION_RENAMED_NEW_NAME:
                    return FileWatcherAction::RenamedNewName;
                default:
                    return FileWatcherAction::Modified;
            }
        }
    } // namespace

    unique_ptr<FileWatcher> FileWatcher::createNative( const FileWatcherKey& key )
    {
        return make_unique<WindowsFileWatcher>( key );
    }

    WindowsFileWatcher::WindowsFileWatcher( const FileWatcherKey& /*key*/ )
        : _folder{}
        , _completionPort{}
        , _workerThread{}
        , _bIsWatching{ false }
        , _depth{ ScanDepth::Recursive }
    {
    }

    WindowsFileWatcher::~WindowsFileWatcher()
    {
        stopWatching();
    }

    bool WindowsFileWatcher::startWatching( const DiskPath& folderPath, ScanDepth depth )
    {
        if ( _bIsWatching )
        {
            SW_LOG_ERROR_ID( "WindowsFileWatcher.AlreadyWatchingStopBefore", "Already watching %# - stop it before watching %#", _folderPath.str(), folderPath.str() );
            return false;
        }
        stopWatching(); // 워커가 오류로 끝났으면 남은 핸들 · 스레드를 거둔다

        const string dirNt( folderPath.str() );
        wstring      wDir = StringUtil::utf8ToUTF16( dirNt.c_str() );
        _folder.reset( CreateFileW(
            wDir.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr ) );

        if ( _folder.isValid() == false )
        {
            SW_LOG_ERROR_ID( "WindowsFileWatcher.FailedOpenDirectoryWatching", "Failed to open directory for watching (error %#): %#", static_cast<uint32>( GetLastError() ), folderPath.str() );
            return false;
        }

        _completionPort.reset( CreateIoCompletionPort( _folder.get(), nullptr, 0, 1 ) );
        if ( _completionPort.isValid() == false )
        {
            _folder.reset();
            SW_LOG_ERROR_ID( "WindowsFileWatcher.FailedCreateIOCompletion", "Failed to create IO completion port for directory watching: %#", folderPath.str() );
            return false;
        }

        _folderPath  = folderPath;
        _depth       = depth;
        _bIsWatching = true;

        _workerThread = sw::thread( DevToolsThreadAccess::getKey(), &WindowsFileWatcher::workerThreadMain, this, Memory::getCurrentMemoryTag() );

        SW_LOG_INFO_ID( "WindowsFileWatcher.StartedWatchingDirectory", "Started watching directory: %#", folderPath.str() );
        return true;
    }

    void WindowsFileWatcher::stopWatching()
    {
        // 워커가 오류로 먼저 끝났으면(`reportWatchLost`) `_bIsWatching` 은 이미 false 지만 핸들과 스레드는 남아 있다 — 그것까지 본다.
        const bool bHandlesClosed  = _folder.isValid() == false && _completionPort.isValid() == false;
        const bool bAlreadyStopped = _bIsWatching == false && _workerThread.joinable() == false && bHandlesClosed;
        if ( bAlreadyStopped )
            return;

        _bIsWatching = false;

        if ( _folder.isValid() )
            CancelIoEx( _folder.get(), nullptr );

        if ( _completionPort.isValid() )
            PostQueuedCompletionStatus( _completionPort.get(), 0, 0, nullptr );

        if ( _workerThread.joinable() )
            _workerThread.join();

        // 워커를 합류한 뒤에 닫는다(워커가 두 핸들로 읽기를 걸고 완료를 기다린다). 폴더 → 완료 포트 차례다.
        _folder.reset();
        _completionPort.reset();
    }

    void WindowsFileWatcher::workerThreadMain( MemoryTag memoryTag )
    {
        // 이 스레드의 할당은 감시를 시작한 쪽의 용도로 센다.
        const ScopedMemoryTag threadMemoryTag{ memoryTag };
        // 이 스레드에서 스택이 넘쳐도 크래시 리포트가 남게 한다(ThreadCrashStack::initializeCurrentThread 설명).
        ThreadCrashStack::initializeCurrentThread();
        // 64 KB 를 넘기면 네트워크 폴더에서 ERROR_INVALID_PARAMETER 로 실패한다(ReadDirectoryChangesW 문서). 넘쳐도 감시 창구가 스냅숏과 디스크를 견줘 되찾으므로 키우지 않는다.
        constexpr DWORD bufferSize = 64 * 1024;
        vector<uint8>   buffer( bufferSize );
        OVERLAPPED      overlapped{};

        DWORD notifyFilter = FILE_NOTIFY_CHANGE_FILE_NAME |
                             FILE_NOTIFY_CHANGE_DIR_NAME |
                             FILE_NOTIFY_CHANGE_ATTRIBUTES |
                             FILE_NOTIFY_CHANGE_SIZE |
                             FILE_NOTIFY_CHANGE_LAST_WRITE |
                             FILE_NOTIFY_CHANGE_CREATION;

        bool bReadPending = false; // 건 읽기의 완료를 아직 꺼내지 않았다(끝에서 그 완료를 기다린다)
        while ( _bIsWatching )
        {
            ZeroMemory( &overlapped, sizeof( OVERLAPPED ) );
            DWORD bytesReturned{ 0 };

            BOOL bResult = ReadDirectoryChangesW(
                _folder.get(),
                buffer.data(),
                bufferSize,
                _depth == ScanDepth::Recursive ? TRUE : FALSE,
                notifyFilter,
                &bytesReturned,
                &overlapped,
                nullptr );

            if ( bResult == false )
            {
                // 시스템이 변경을 다 기록하지 못했다 — 문서는 폴더를 다시 훑으라고 한다. 감시는 그대로다.
                if ( _bIsWatching && GetLastError() == ERROR_NOTIFY_ENUM_DIR )
                {
                    pushChange( FileWatcherAction::Modified, _folderPath.str(), {} );
                    continue;
                }
                if ( _bIsWatching )
                {
                    fixed_string<constant::buffer::kMax128> reason;
                    reason.assignFormat( "ReadDirectoryChangesW failed, error %#", static_cast<uint32>( GetLastError() ) );
                    reportWatchLost( reason.view() );
                }
                _bIsWatching = false;
                break; // 읽기를 걸지 못했다 — 기다릴 완료가 없다
            }
            bReadPending = true;

            DWORD        bytesTransferred{ 0 };
            ULONG_PTR    completionKey{ 0 };
            LPOVERLAPPED pOverlapped{ nullptr };

            BOOL bWait = GetQueuedCompletionStatus(
                _completionPort.get(),
                &bytesTransferred,
                &completionKey,
                &pOverlapped,
                INFINITE );
            if ( pOverlapped == &overlapped )
                bReadPending = false;

            if ( _bIsWatching == false )
                break;

            // 멈추는 중이 아닌데 완료가 실패했다 — 감시 디렉터리가 지워졌거나 핸들이 무효다. 다시 걸어도 같은 실패가 되풀이된다.
            if ( bWait == false && GetLastError() == ERROR_NOTIFY_ENUM_DIR )
            {
                pushChange( FileWatcherAction::Modified, _folderPath.str(), {} ); // 위와 같은 넘침이 완료로 왔다
                continue;
            }
            if ( bWait == false )
            {
                fixed_string<constant::buffer::kMax128> reason;
                reason.assignFormat( "directory change completion failed, error %#", static_cast<uint32>( GetLastError() ) );
                reportWatchLost( reason.view() );
                _bIsWatching = false;
                break;
            }

            if ( pOverlapped == nullptr )
                continue;
            if ( bytesTransferred == 0 )
            {
                // 버퍼가 넘치면 놓친 변경이 생기므로, 감시 디렉터리에 대한 Modified 이벤트를 만들어 다시 훑게 한다.
                // 파일 이름이 비어 있으면 "전부 다시 확인하라" 는 약속이다.
                pushChange( FileWatcherAction::Modified, _folderPath.str(), {} );
                continue;
            }
            pushNotifyEntries( buffer.data() );
        }

        // `OVERLAPPED` 와 버퍼는 이 함수의 것이다. 읽기가 끝나기 전에 돌아가면 취소 완료가 놓인 메모리에 쓴다(ReadDirectoryChangesW · CancelIoEx 문서).
        // `stopWatching` 의 깨우기 패킷은 취소 완료보다 먼저 꺼내질 수 있어, 여기서 취소하고 완료를 기다린다.
        if ( bReadPending )
        {
            CancelIoEx( _folder.get(), &overlapped );
            DWORD ignoredBytes{ 0 };
            (void)GetOverlappedResult( _folder.get(), &overlapped, &ignoredBytes, TRUE ); // 취소로 끝난 FALSE(ERROR_OPERATION_ABORTED)가 정상이다
        }
    }

    void WindowsFileWatcher::pushNotifyEntries( const uint8* pBuffer )
    {
        const FILE_NOTIFY_INFORMATION* pNotify = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>( pBuffer );
        while ( pNotify != nullptr )
        {
            const wstring wFileName( pNotify->FileName, pNotify->FileNameLength / sizeof( WCHAR ) );
            const string  fileName = StringUtil::utf16ToUTF8( wFileName.c_str() );
            // 상한 · 넘침 표시 · 연속 중복 합치기는 FileWatcher::pushChange 가 한다.
            // 한 번 저장하면 LAST_WRITE 와 SIZE 가 잇달아 오는데 둘 다 Modified 로 합쳐지므로, 그 중복을 거르는 것도
            // 거기서 한다(세 플랫폼이 같은 규칙을 쓴다).
            pushChange( toWindowsFileWatcherAction( pNotify->Action ), _folderPath.str(), fileName );
            if ( pNotify->NextEntryOffset == 0 )
                break;
            pNotify = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>( reinterpret_cast<const uint8*>( pNotify ) + pNotify->NextEntryOffset );
        }
    }
} // namespace sw
