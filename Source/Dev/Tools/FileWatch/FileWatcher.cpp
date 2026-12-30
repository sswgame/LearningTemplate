/**
 * @file FileWatcher.cpp
 * @brief 플랫폼 워처(Windows · Linux)가 공유하는 큐입니다. 넣기(pushChange)와 꺼내기(pollEvents)를 맡습니다.
 * @details 플랫폼 파일에는 그 OS 만 아는 것(디렉터리 핸들 · inotify)만 남기고, "무엇을 큐에 넣고 넘침을 어떻게 알리는가" 는
 *          여기 한 곳에 모읍니다. 플랫폼 코드가 적을수록 썩을 곳이 줄어듭니다.
 */
#include "pch.h"

#include "Dev/Tools/FileWatch/FileWatcher.h"

#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        /** @brief 개별 알림을 잃어 @p folder 전체를 다시 훑으라는 신호입니다(파일 이름이 빈 `Modified`). 만드는 곳은 이것 하나다. */
        FileChangeEvent makeRescan( string_view folder )
        { return FileChangeEvent{ FileWatcherAction::Modified, string( folder ), string{} }; }
    } // namespace

    void FileWatcher::pushChange( FileWatcherAction action, string_view folder, string_view filename )
    {
        scoped_lock<mutex> lock{ _eventMutex };

        if ( _listEventQueue.size() >= kMaxQueuedEvent )
        {
            // 버린다. 다음 폴링이 합성 리스캔 하나로 바꿔 알린다. 개별 변경은 이미 의미가 없다.
            _bEventQueueOverflowed = SW_TRUE;
            return;
        }

        // 한 번 저장해도 OS 는 같은 파일에 같은 동작을 잇달아 알린다(리눅스의 IN_MODIFY 와 IN_CLOSE_WRITE, 윈도우의 연속된
        // FILE_NOTIFY). 둘 다 같은 이벤트로 합쳐지므로 직전 것과 같으면 버린다. 그만큼 중복 리로드와 큐 부담이 준다.
        if ( _listEventQueue.empty() == false )
        {
            const FileChangeEvent& last = _listEventQueue.back();
            // 디렉터리까지 같아야 같은 변경이다. Windows · Linux 는 감시 루트 하나를 `folder` 로 주고 하위 경로를
            // `filename` 에 담지만, 이벤트마다 그 파일이 있는 디렉터리를 주는 워처라면 서로 다른 폴더의 같은 이름(`config.json`
            // 두 개)이 잇달아 온다. 디렉터리까지 보면 워처가 무엇을 넘기든 뒤의 것이 조용히 사라지지 않는다.
            const bool bDuplicateEvent = last._action == action && last._filename == filename && last._folder == folder;
            if ( bDuplicateEvent )
                return;
        }

        FileChangeEvent changeEvent{};
        changeEvent._action   = action;
        changeEvent._folder   = string{ folder };
        changeEvent._filename = string{ filename };
        _listEventQueue.push_back( std::move( changeEvent ) );
    }

    bool FileWatcher::rejectIfWatching( const DiskPath& nextFolder ) const
    {
        if ( _bIsWatching == false )
            return false;
        SW_LOG_ERROR_ID( "FileWatch.AlreadyWatching", "Already watching %# - stop it before watching %#", _folderPath.str(), nextFolder.str() );
        return true;
    }

    void FileWatcher::reportWatchLost( string_view reason )
    {
        SW_LOG_ERROR_ID( "FileWatch.WatchLost", "File watching of %# stopped: %#", _folderPath.str(), reason );
        scoped_lock<mutex> lock{ _eventMutex };
        _bWatchLost = SW_TRUE;
    }

    FileWatcher::WatchPollResult FileWatcher::pollEvents( vector<FileChangeEvent>& outListEvent )
    {
        scoped_lock<mutex> lock{ _eventMutex };

        WatchPollResult result{};
        result._eventCount = static_cast<uint32>( _listEventQueue.size() );
        if ( result._eventCount > 0 )
        {
            // 큐는 비우므로 사건의 글(폴더 · 이름)을 복사하지 않고 옮긴다.
            outListEvent.reserve( outListEvent.size() + _listEventQueue.size() );
            for ( FileChangeEvent& queued : _listEventQueue )
            {
                outListEvent.push_back( std::move( queued ) );
            }
            _listEventQueue.clear();
        }

        if ( _bEventQueueOverflowed == SW_TRUE || _bWatchLost == SW_TRUE )
        {
            // 버린 것이 있었거나 워커가 멈추기 전 변경을 잃었을 수 있다. 개별 변경은 이미 잃었으므로 "전부 다시 훑어라" 하나로 알린다.
            outListEvent.push_back( makeRescan( _folderPath.str() ) );
            ++result._eventCount;
        }
        result._bWatchLost     = _bWatchLost == SW_TRUE;
        _bEventQueueOverflowed = SW_FALSE;
        _bWatchLost            = SW_FALSE;
        return result;
    }
} // namespace sw
