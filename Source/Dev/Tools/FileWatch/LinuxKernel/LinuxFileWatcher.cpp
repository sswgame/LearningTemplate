#include "pch.h"

#include "Dev/Tools/FileWatch/LinuxKernel/LinuxFileWatcher.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Tools/DevToolsThreadAccess.h"

#include <poll.h>

namespace sw
{
    namespace
    {
        constexpr uint32 kInotifyEventBufferSize = 64 * 1024;
        constexpr int32  kPollWaitForever        = -1; ///< `poll` 시한 — 음수면 fd 가 준비될 때까지 기다린다(깨우기는 eventfd 가 한다)
        // IN_ATTRIB 는 mtime 만 바뀐 변경(`touch`, 시각을 지키는 복사)을 알린다. Windows 의 FILE_NOTIFY_CHANGE_ATTRIBUTES 에 해당한다.
        constexpr uint32 kInotifyMask = IN_CREATE | IN_DELETE | IN_MODIFY | IN_ATTRIB | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF;
    } // namespace
} // namespace sw

namespace sw
{
    unique_ptr<FileWatcher> FileWatcher::createNative( const FileWatcherKey& key )
    {
        return make_unique<LinuxFileWatcher>( key );
    }

    LinuxFileWatcher::LinuxFileWatcher( const FileWatcherKey& /*key*/ )
        : _workerThread{}
        , _watchMutex{}
        , _mapWatchDescriptorToPath{}
        , _inotifyFd{ -1 }
        , _wakeFd{ -1 }
        , _bIsWatching{ false }
        , _depth{ ScanDepth::Recursive }
    {
    }

    LinuxFileWatcher::~LinuxFileWatcher()
    {
        stopWatching();
    }

    bool LinuxFileWatcher::startWatching( const DiskPath& folderPath, ScanDepth depth )
    {
        if ( _bIsWatching.load( std::memory_order_relaxed ) == true )
        {
            SW_LOG_ERROR_ID( "LinuxFileWatcher.AlreadyWatchingStopBefore", "Already watching %# - stop it before watching %#", _folderPath.c_str(), folderPath.c_str() );
            return false;
        }
        stopWatching(); // 워커가 오류로 끝났으면 남은 fd · 스레드를 거둔다

        if ( FileUtil::isFolder( folderPath ) == false )
        {
            SW_LOG_ERROR_ID( "LinuxFileWatcher.DirectoryDoesNotExist", "Directory does not exist: %#", folderPath.c_str() );
            return false;
        }

        _inotifyFd = inotify_init1( IN_NONBLOCK | IN_CLOEXEC );
        if ( _inotifyFd < 0 )
        {
            SW_LOG_ERROR_ID( "LinuxFileWatcher.InotifyInit1Failed", "inotify_init1 failed: %#", strerror( errno ) );
            return false;
        }

        _wakeFd = eventfd( 0, EFD_NONBLOCK | EFD_CLOEXEC );
        if ( _wakeFd < 0 )
        {
            SW_LOG_ERROR_ID( "LinuxFileWatcher.EventfdFailed", "eventfd failed: %#", strerror( errno ) );
            close( _inotifyFd );
            _inotifyFd = -1;
            return false;
        }

        _folderPath = folderPath;
        _depth      = depth;

        const WatchAddResult addResult = _depth == ScanDepth::Recursive ? addWatchRecursive( _folderPath, nullptr ) : addWatchFolder( _folderPath, nullptr );
        if ( addResult == WatchAddResult::LimitReached )
        {
            // 일부만 보는 감시는 그 아래 변경을 조용히 놓친다. 감시를 걸지 않고 이유를 알린다(감시 창구는 mtime 폴링으로 바꾸지 않는다).
            SW_LOG_ERROR_ID( "LinuxFileWatcher.WatchLimitReached", "inotify watch limit reached while watching %# - raise /proc/sys/fs/inotify/max_user_watches", _folderPath.c_str() );
            stopWatching();
            return false;
        }
        if ( addResult == WatchAddResult::Failed )
        {
            // 하위 폴더의 실패(그 사이 지워짐)는 넘어간다. 여기에 오는 것은 루트조차 걸지 못한 경우뿐이라 감시 자체가 성립하지 않는다.
            SW_LOG_ERROR_ID( "LinuxFileWatcher.InotifyAddWatchFailed", "inotify_add_watch failed for root (%#): %#", _folderPath.c_str(), strerror( errno ) );
            stopWatching();
            return false;
        }

        _bIsWatching  = true;
        _workerThread = sw::thread( DevToolsThreadAccess::getKey(), &LinuxFileWatcher::workerThreadMain, this, Memory::getCurrentMemoryTag() );

        SW_LOG_INFO_ID( "LinuxFileWatcher.StartedWatchingDirectory", "Started watching directory: %#", _folderPath.c_str() );
        return true;
    }

    void LinuxFileWatcher::stopWatching()
    {
        const bool bAlreadyStopped = _bIsWatching == false && _inotifyFd < 0 && _wakeFd < 0;
        if ( bAlreadyStopped )
            return;

        _bIsWatching = false;

        if ( _wakeFd >= 0 )
        {
            const uint64 one = 1;
            (void)!write( _wakeFd, &one, sizeof( one ) );
        }

        if ( _workerThread.joinable() )
            _workerThread.join();

        {
            ScopedLock<mutex> lock{ _watchMutex };
            for ( const pair<int32, DiskPath>& pair : _mapWatchDescriptorToPath )
            {
                inotify_rm_watch( _inotifyFd, pair.first );
            }
            _mapWatchDescriptorToPath.clear();
        }

        if ( _inotifyFd >= 0 )
        {
            close( _inotifyFd );
            _inotifyFd = -1;
        }
        if ( _wakeFd >= 0 )
        {
            close( _wakeFd );
            _wakeFd = -1;
        }
    }

    void LinuxFileWatcher::workerThreadMain( MemoryTag memoryTag )
    {
        // 이 스레드의 할당은 감시를 시작한 쪽의 용도로 센다.
        const ScopedMemoryTag threadMemoryTag{ memoryTag };
        // 이 스레드에서 스택이 넘쳐도 크래시 리포트가 남게 한다(ThreadCrashStack::initializeCurrentThread 설명).
        ThreadCrashStack::initializeCurrentThread();
        alignas( inotify_event ) uint8 buffer[kInotifyEventBufferSize];

        // poll 은 fd 번호에 상한이 없다 — select 의 `fd_set` 은 FD_SETSIZE(1024) 넘는 번호를 쓰면 스택을 넘어 쓴다(fd 가 많은 에디터 · 서버 프로세스).
        pollfd arrPoll[2]{};
        arrPoll[0].fd     = _wakeFd;
        arrPoll[0].events = POLLIN;
        arrPoll[1].fd     = _inotifyFd;
        arrPoll[1].events = POLLIN;
        while ( _bIsWatching )
        {
            arrPoll[0].revents = 0;
            arrPoll[1].revents = 0;
            const int32 ready  = poll( arrPoll, 2, kPollWaitForever );
            if ( ready < 0 )
            {
                if ( errno == EINTR )
                    continue;
                fixed_string<constant::buffer::kMax256> reason;
                reason.assignFormatTruncated( "poll 이 실패했다: %#", strerror( errno ) );
                reportWatchLost( reason.view() );
                _bIsWatching = false;
                return;
            }

            if ( ( arrPoll[0].revents & POLLIN ) != 0 )
            {
                uint64 value{ 0 };
                (void)!read( _wakeFd, &value, sizeof( value ) );
                if ( _bIsWatching == false )
                    break;
            }

            if ( ( arrPoll[1].revents & ( POLLERR | POLLNVAL ) ) != 0 )
            {
                reportWatchLost( "inotify 기술자가 오류를 알렸다" );
                _bIsWatching = false;
                return;
            }
            if ( ( arrPoll[1].revents & POLLIN ) != 0 && readInotifyEvents( buffer, sizeof( buffer ) ) == false )
            {
                _bIsWatching = false;
                return;
            }
        }
    }

    bool LinuxFileWatcher::readInotifyEvents( uint8* pBuffer, uint32 bufferSize )
    {
        while ( true )
        {
            const ssize_t bytesRead = read( _inotifyFd, pBuffer, bufferSize );
            if ( bytesRead < 0 )
            {
                if ( errno == EAGAIN || errno == EWOULDBLOCK )
                    return true;
                if ( errno == EINTR )
                    continue;
                fixed_string<constant::buffer::kMax256> reason;
                reason.assignFormatTruncated( "inotify read failed: %#", strerror( errno ) );
                reportWatchLost( reason.view() );
                return false;
            }
            if ( bytesRead == 0 )
                return true;

            ssize_t offset{ 0 };
            while ( offset < bytesRead )
            {
                const inotify_event* pEvent = reinterpret_cast<const inotify_event*>( pBuffer + offset );
                offset += static_cast<ssize_t>( sizeof( inotify_event ) + pEvent->len );
                // 이름은 NUL 로 채워 정렬되므로 string_view 가 첫 NUL 에서 끊는다. 이름이 없는 이벤트(디렉터리 자신)는 빈 이름이다.
                const string_view name = pEvent->len > 0 ? string_view{ pEvent->name } : string_view{};
                if ( handleWatchEvent( pEvent->wd, pEvent->mask, name ) == false )
                    return false;
            }
        }
    }

    bool LinuxFileWatcher::handleWatchEvent( int32 watchDescriptor, uint32 mask, string_view name )
    {
        if ( mask & IN_Q_OVERFLOW )
        {
            // 잃은 사건에는 폴더를 만들고 옮긴 것도 있다 — watch 집합부터 디스크에 맞추고, 파일은 감시 창구가 스냅숏과 견줘 되찾는다(inotify(7): 캐시를 다시 지어라).
            SW_LOG_WARNING_ID( "LinuxFileWatcher.InotifyQueueOverflowEmitting", "inotify queue overflow — emitting synthetic rescan event." );
            if ( resyncWatches() == false )
                return false;
            pushRelativeChange( FileWatcherAction::Modified, _folderPath, {} );
            return true;
        }

        DiskPath watchedDir;
        {
            ScopedLock<mutex> lock{ _watchMutex };
            auto              it = _mapWatchDescriptorToPath.find( watchDescriptor );
            if ( it == _mapWatchDescriptorToPath.end() )
                return true;
            watchedDir = it->second;
        }

        if ( mask & ( IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED ) )
        {
            removeWatch( watchDescriptor );
            // 하위 폴더가 사라지는 것은 평범한 변경이지만, 루트가 사라지면 이 뒤로 아무 변경도 오지 않는다.
            if ( watchedDir == _folderPath )
            {
                reportWatchLost( "the watched root directory was deleted or moved" );
                return false;
            }
            return true;
        }

        if ( name.empty() )
            return true;

        // 옮겨 온 폴더도 새 폴더다(IN_MOVED_TO 는 안의 하위 폴더를 알리지 않는다). 옮겨 간 폴더의 watch 는 inode 를 따라가 옛 경로로 사건을 내므로 뗀다 —
        // 트리 안의 다른 자리로 옮겼으면 IN_MOVED_TO 가 새 경로로 다시 건다.
        const bool bFolder = ( mask & IN_ISDIR ) != 0 && _depth == ScanDepth::Recursive;
        if ( bFolder && ( mask & IN_MOVED_FROM ) )
            removeWatchTree( watchedDir.join( name ) );
        if ( bFolder && ( mask & ( IN_CREATE | IN_MOVED_TO ) ) )
        {
            const DiskPath childDir = watchedDir.join( name );
            if ( addWatchRecursive( childDir, nullptr ) == WatchAddResult::LimitReached )
            {
                reportWatchLost( "the inotify watch limit was reached (/proc/sys/fs/inotify/max_user_watches) - folders below it would not be watched" );
                return false;
            }
        }

        if ( mask & IN_CREATE )
            pushRelativeChange( FileWatcherAction::Added, watchedDir, name );
        else if ( mask & IN_DELETE )
            pushRelativeChange( FileWatcherAction::Removed, watchedDir, name );
        else if ( mask & IN_MOVED_FROM )
            pushRelativeChange( FileWatcherAction::RenamedOldName, watchedDir, name );
        else if ( mask & IN_MOVED_TO )
            pushRelativeChange( FileWatcherAction::RenamedNewName, watchedDir, name );
        else if ( mask & ( IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB ) )
            pushRelativeChange( FileWatcherAction::Modified, watchedDir, name );
        return true;
    }

    LinuxFileWatcher::WatchAddResult LinuxFileWatcher::addWatchRecursive( const DiskPath& folderPath, vector<int32>* pOutListWatchDescriptor )
    {
        const WatchAddResult rootResult = addWatchFolder( folderPath, pOutListWatchDescriptor );
        if ( rootResult != WatchAddResult::Added )
            return rootResult;

        bool bLimitReached = false;
        (void)FileUtil::forEachFolderEntry( folderPath, ScanDepth::Recursive, [this, &bLimitReached, pOutListWatchDescriptor]( const FolderEntry& entry )
        {
            if ( entry._bFolder && addWatchFolder( entry.makePath(), pOutListWatchDescriptor ) == WatchAddResult::LimitReached )
                bLimitReached = true;
            return bLimitReached == false; // 한도를 넘긴 순간부터 전부 실패한다 — 더 걸지 않는다
        } );
        // 한도를 넘기면 그 아래 폴더의 변경이 조용히 빠진다. Windows 의 감시 실패와 같게 감시를 잃은 것으로 다룬다(부른 쪽이 알린다).
        return bLimitReached ? WatchAddResult::LimitReached : WatchAddResult::Added;
    }

    LinuxFileWatcher::WatchAddResult LinuxFileWatcher::addWatchFolder( const DiskPath& folderPath, vector<int32>* pOutListWatchDescriptor )
    {
        // 이미 보는 inode 면 그 wd 가 돌아온다(inotify_add_watch(2)) — 옮겨진 폴더의 경로를 여기서 지금 것으로 고친다.
        const int32 wd = inotify_add_watch( _inotifyFd, folderPath.c_str(), kInotifyMask );
        if ( wd < 0 )
        {
            if ( errno == ENOSPC )
                return WatchAddResult::LimitReached;
            // 걸기 전에 지워진 폴더(ENOENT)는 평범하다 — 그 지움은 부모 watch 가 알린다.
            SW_LOG_TRACE_ID( "LinuxFileWatcher.InotifyAddWatchFailed2", "inotify_add_watch failed (%#): %#", folderPath.c_str(), strerror( errno ) );
            return WatchAddResult::Failed;
        }

        ScopedLock<mutex> lock{ _watchMutex };
        _mapWatchDescriptorToPath[wd] = folderPath;
        if ( pOutListWatchDescriptor != nullptr )
            pOutListWatchDescriptor->push_back( wd );
        return WatchAddResult::Added;
    }

    void LinuxFileWatcher::removeWatchTree( const DiskPath& folderPath )
    {
        ScopedLock<mutex> lock{ _watchMutex };
        for ( auto it = _mapWatchDescriptorToPath.begin(); it != _mapWatchDescriptorToPath.end(); )
        {
            if ( PathText::isPathUnderRoot( folderPath.str(), it->second.str(), RootInclusion::IncludeRoot ) == false )
            {
                ++it;
                continue;
            }
            inotify_rm_watch( _inotifyFd, it->first );
            it = _mapWatchDescriptorToPath.erase( it );
        }
    }

    bool LinuxFileWatcher::resyncWatches()
    {
        if ( _depth == ScanDepth::TopOnly )
            return true;
        vector<int32> listLiveWatchDescriptor;
        if ( addWatchRecursive( _folderPath, &listLiveWatchDescriptor ) == WatchAddResult::LimitReached )
        {
            reportWatchLost( "the inotify watch limit was reached (/proc/sys/fs/inotify/max_user_watches) - folders below it would not be watched" );
            return false;
        }
        // 디스크에서 다시 보지 못한 watch 는 트리 밖으로 옮겨졌거나 지워진 폴더다 — 옛 경로로 사건을 내지 않게 뗀다.
        std::sort( listLiveWatchDescriptor.begin(), listLiveWatchDescriptor.end() );
        ScopedLock<mutex> lock{ _watchMutex };
        for ( auto it = _mapWatchDescriptorToPath.begin(); it != _mapWatchDescriptorToPath.end(); )
        {
            if ( std::binary_search( listLiveWatchDescriptor.begin(), listLiveWatchDescriptor.end(), it->first ) )
            {
                ++it;
                continue;
            }
            inotify_rm_watch( _inotifyFd, it->first );
            it = _mapWatchDescriptorToPath.erase( it );
        }
        return true;
    }

    void LinuxFileWatcher::removeWatch( int32 watchDescriptor )
    {
        ScopedLock<mutex> lock{ _watchMutex };
        auto              it = _mapWatchDescriptorToPath.find( watchDescriptor );
        if ( it == _mapWatchDescriptorToPath.end() )
            return;
        inotify_rm_watch( _inotifyFd, watchDescriptor );
        _mapWatchDescriptorToPath.erase( it );
    }

    void LinuxFileWatcher::pushRelativeChange( FileWatcherAction action, const DiskPath& absoluteFolder, string_view name )
    {
        // inotify 는 watch 를 건 디렉터리를 기준으로 이름을 준다. 소비자는 `_folder` 와 `_filename` 을 이어 붙여 쓰므로
        // (감시 루트 기준 상대 경로) 여기서 루트 기준으로 되돌린다.
        const string absoluteFile = absoluteFolder.join( name ).str();
        string       relative;
        const bool   bUnderRoot = PathText::tryMakePathUnderRoot( _folderPath.str(), absoluteFile, relative );

        // 상한 · 넘침 표시 · 연속 중복 합치기는 FileWatcher::pushChange 가 한다.
        pushChange( action, _folderPath.str(), bUnderRoot ? string_view{ relative } : name );
    }
} // namespace sw
