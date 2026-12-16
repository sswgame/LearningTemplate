#include "pch.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/pair.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Engine/Automation/AutomationStepRegistry.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Content/AssetPaths.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @struct FileChangeWatcher::RootScan
     * @brief 루트 하나의 디스크 스냅숏(감시 루트 기준 상대 경로 → 크기 · 쓰기 시각)과 워커에 넘기는 일감입니다.
     * @details 스냅숏은 "받는 쪽에 알린 디스크 상태" 다. 사건을 넘길 때마다 그 파일의 지금 상태로 고치고, 알림을 잃으면 디스크를 훑어 차이(새 경로 · 사라진 경로 ·
     *          크기나 시각이 바뀐 경로)를 사건으로 낸다. 시각을 지키는 복사 · 이동(압축 풀기 · robocopy)도 새 경로라 잡힌다. 디스크 훑기와 파일 조회는 모두 워커에서 돈다.
     *          메인 스레드는 `_bDone` 이 오른 뒤에만 결과를 읽고, 잡이 없을 때만 입력을 싣는다.
     */
    struct FileChangeWatcher::RootScan
    {
        /** @brief 스냅숏의 파일 하나입니다. */
        struct Entry
        {
            string   _relative;  ///< 디스크 표기 그대로의 상대 경로(사건에 싣는다)
            FileStat _stat{};    ///< 마지막으로 알린 크기 · 쓰기 시각
            uint32   _mark{ 0 }; ///< 마지막으로 디스크에서 본 훑기 번호
        };

        // 만들 때 정하고 바꾸지 않는다.
        DiskPath  _rootFolder;
        string    _rootPath;
        ScanDepth _depth{ ScanDepth::Recursive };

        // 잡이 도는 동안 워커만 만진다.
        unordered_map<string, Entry> _mapEntry; ///< 키는 비교용 상대 경로(`makeComparableDiskPath` — Windows 는 대소문자를 접는다)
        uint32                       _mark{ 0 };
        vector<FileChangeEvent>      _listInput;
        vector<FileChangeEvent>      _listOutput;
        bool                         _bBuildOnly{ false };  ///< NOLINT(sw-bool-flag): 집합체다 — 첫 스냅숏만 짓고 사건은 내지 않는다
        bool                         _bFullRescan{ false }; ///< NOLINT(sw-bool-flag): 집합체다 — 알림을 잃었다

        atomic<bool> _bDone{ false };   ///< 워커가 결과를 다 썼다(release), 메인이 읽는다(acquire)
        atomic<bool> _bCancel{ false }; ///< 루트가 내려갔다 — 훑기를 일찍 끝낸다

        /** @brief 워커 본문입니다. */
        void run()
        {
            vector<FileChangeEvent> listOutput;
            if ( _bBuildOnly )
            {
                diffTree( nullptr );
            }
            else
            {
                vector<FileChangeEvent> listRaw;
                vector<string>          listAddedFolder;
                unordered_set<string>   uniqueSetRemovedFolderKey;
                for ( FileChangeEvent& changeEvent : _listInput )
                {
                    applyEvent( changeEvent, listAddedFolder, uniqueSetRemovedFolderKey );
                    listRaw.push_back( std::move( changeEvent ) );
                }
                if ( _bFullRescan )
                    diffTree( &listRaw ); // 디스크 전체와 견준다 — 폴더 사건의 몫도 여기에 들어 있다
                else
                    diffFolders( listAddedFolder, uniqueSetRemovedFolderKey, listRaw );
                collapseRepeats( listRaw, listOutput );
            }
            _listInput.clear();
            _listOutput = std::move( listOutput );
            _bDone.store( true, std::memory_order_release );
        }

        /** @brief 사건 하나로 스냅숏을 고칩니다. 폴더가 생기거나 사라진 사건은 안의 파일을 OS 가 따로 알리지 않으므로(이동) 뒤에서 한 번에 견주게 모은다. */
        void applyEvent( const FileChangeEvent& changeEvent, vector<string>& outListAddedFolder, unordered_set<string>& outUniqueSetRemovedFolderKey )
        {
            const string key = makeKey( changeEvent._filename );
            switch ( changeEvent._action )
            {
                case FileWatcherAction::Removed:
                case FileWatcherAction::RenamedOldName:
                {
                    if ( _mapEntry.erase( key ) == 0 && _depth == ScanDepth::Recursive )
                        outUniqueSetRemovedFolderKey.insert( key ); // 파일로 모르는 경로 — 폴더였을 수 있다
                    return;
                }
                case FileWatcherAction::Added:
                case FileWatcherAction::RenamedNewName:
                case FileWatcherAction::Modified:
                {
                    const DiskPath path = _rootFolder.join( changeEvent._filename );
                    if ( FileUtil::isFolder( path ) )
                    {
                        // 폴더 안의 내용 변경(Modified)은 안의 파일 사건이 따로 온다. 생기거나 옮겨 온 폴더는 안을 훑는다(inotify 는 watch 를 걸기 전에 생긴 파일을 알리지 못한다).
                        if ( _depth == ScanDepth::Recursive && changeEvent._action != FileWatcherAction::Modified )
                            outListAddedFolder.push_back( changeEvent._filename );
                        return;
                    }
                    FileStat stat{};
                    if ( FileUtil::getFileStat( path, stat ) == false )
                        return; // 그 사이 지워졌다 — 지운 사건이 뒤따른다(잃었으면 리스캔이 맞춘다)
                    Entry& entry    = _mapEntry[key];
                    entry._relative = changeEvent._filename;
                    entry._stat     = stat;
                    return;
                }
            }
        }

        /** @brief 생긴 폴더 안을 디스크와 견주고, 사라진 폴더 아래 스냅숏 파일을 지운 사건으로 냅니다. 스냅숏을 한 번만 돈다(폴더 사건 수와 무관). */
        void diffFolders( const vector<string>& listAddedFolder, const unordered_set<string>& uniqueSetRemovedFolderKey, vector<FileChangeEvent>& inoutListEvent )
        {
            if ( listAddedFolder.empty() && uniqueSetRemovedFolderKey.empty() )
                return;
            ++_mark;
            unordered_set<string> uniqueSetAddedFolderKey;
            for ( const string& folder : listAddedFolder )
            {
                if ( _bCancel.load( std::memory_order_relaxed ) )
                    return;
                if ( visitFolder( folder, &inoutListEvent ) )
                    uniqueSetAddedFolderKey.insert( makeKey( folder ) ); // 끝까지 훑은 폴더만 사라진 파일을 가린다
            }
            vector<string> listRemovedKey;
            for ( const auto& [key, entry] : _mapEntry )
            {
                const bool bUnderRemoved  = isUnderAnyFolder( key, uniqueSetRemovedFolderKey );
                const bool bUnseenInAdded = entry._mark != _mark && isUnderAnyFolder( key, uniqueSetAddedFolderKey );
                if ( bUnderRemoved || bUnseenInAdded )
                    listRemovedKey.push_back( key );
            }
            eraseAsRemoved( listRemovedKey, inoutListEvent );
        }

        /** @brief 디스크 전체(@p pOutListEvent 가 없으면 첫 스냅숏)와 견줍니다. */
        void diffTree( vector<FileChangeEvent>* pOutListEvent )
        {
            ++_mark;
            if ( visitFolder( {}, pOutListEvent ) == false )
                return; // 끝까지 못 훑었다 — 안 본 파일을 지웠다고 내지 않는다
            vector<string> listRemovedKey;
            for ( const auto& [key, entry] : _mapEntry )
            {
                if ( entry._mark != _mark )
                    listRemovedKey.push_back( key );
            }
            if ( pOutListEvent != nullptr )
                eraseAsRemoved( listRemovedKey, *pOutListEvent );
        }

        /**
         * @brief 루트 아래 @p folder(빈 글이면 루트) 안의 파일을 훑어 스냅숏에 없던 파일은 Added, 크기 · 시각이 다르면 Modified 로 내고 이번 번호를 찍습니다.
         * @return 끝까지 훑었으면 true 입니다(폴더가 없으면 빈 폴더로 본다).
         */
        bool visitFolder( string_view folder, vector<FileChangeEvent>* pOutListEvent )
        {
            const DiskPath folderPath = folder.empty() ? _rootFolder : _rootFolder.join( folder );
            if ( FileUtil::isFolder( folderPath ) == false )
                return true;
            const bool bComplete = FileUtil::forEachFolderEntry( folderPath, _depth, [this, pOutListEvent]( const FolderEntry& folderEntry )
            {
                if ( _bCancel.load( std::memory_order_relaxed ) )
                    return false;
                if ( folderEntry._bFolder )
                    return true;
                string relative;
                if ( PathText::tryMakePathUnderRoot( _rootPath, folderEntry._path, relative ) == false )
                    return true;
                const string key = makeKey( relative );
                const auto   it  = _mapEntry.find( key );
                if ( it == _mapEntry.end() )
                {
                    emit( FileWatcherAction::Added, relative, pOutListEvent );
                    _mapEntry.emplace( key, Entry{ std::move( relative ), folderEntry._fileStat, _mark } );
                    return true;
                }
                if ( it->second._stat != folderEntry._fileStat )
                    emit( FileWatcherAction::Modified, relative, pOutListEvent );
                it->second._relative = std::move( relative );
                it->second._stat     = folderEntry._fileStat;
                it->second._mark     = _mark;
                return true;
            } );
            if ( bComplete == false && _bCancel.load( std::memory_order_relaxed ) == false )
                SW_LOG_WARNING_ID( "FileChangeWatcher.WatchTreeCouldNot", "Watch tree '%#' could not be listed completely - files removed below it are not reported", folderPath.str() );
            return bComplete && _bCancel.load( std::memory_order_relaxed ) == false;
        }

        /** @brief @p listKey 의 파일을 스냅숏에서 빼고 지운 사건으로 냅니다. */
        void eraseAsRemoved( const vector<string>& listKey, vector<FileChangeEvent>& inoutListEvent )
        {
            for ( const string& key : listKey )
            {
                const auto it = _mapEntry.find( key );
                if ( it == _mapEntry.end() )
                    continue;
                emit( FileWatcherAction::Removed, it->second._relative, &inoutListEvent );
                _mapEntry.erase( it );
            }
        }

        void emit( FileWatcherAction action, string_view relative, vector<FileChangeEvent>* pOutListEvent ) const
        {
            if ( pOutListEvent == nullptr )
                return;
            FileChangeEvent changeEvent{};
            changeEvent._action   = action;
            changeEvent._folder   = _rootPath; // 감시자의 사건과 같은 기준
            changeEvent._filename = string{ relative };
            pOutListEvent->push_back( std::move( changeEvent ) );
        }

        /** @brief @p key 가 @p uniqueSetFolderKey 의 폴더 아래이면 true 입니다(조상 폴더를 하나씩 찾는다 — 경로 깊이만큼). */
        static bool isUnderAnyFolder( const string& key, const unordered_set<string>& uniqueSetFolderKey )
        {
            if ( uniqueSetFolderKey.empty() )
                return false;
            string probe;
            for ( size_t index = 0; index < key.size(); ++index )
            {
                if ( key[index] != '/' )
                    continue;
                probe.assign( key, 0, index );
                if ( uniqueSetFolderKey.find( probe ) != uniqueSetFolderKey.end() )
                    return true;
            }
            return false;
        }

        /** @brief 상대 경로의 스냅숏 키입니다(디스크 경로라 OS 규칙 — 리눅스는 대소문자를 가른다). */
        static string makeKey( string_view relative ) { return PathText::makeComparableDiskPath( relative ).str(); }

        /** @brief 파일마다 직전 동작과 같은 동작은 한 번이다(저장 한 번에 다른 파일의 사건이 끼어 둘로 온다). 동작이 바뀌면(지움 → 만듦) 차례 그대로 남긴다. */
        static void collapseRepeats( vector<FileChangeEvent>& inoutListEvent, vector<FileChangeEvent>& outListEvent )
        {
            unordered_map<string, FileWatcherAction> mapLastAction;
            outListEvent.reserve( inoutListEvent.size() );
            for ( FileChangeEvent& changeEvent : inoutListEvent )
            {
                const string key = makeKey( changeEvent._filename );
                const auto   it  = mapLastAction.find( key );
                if ( it != mapLastAction.end() && it->second == changeEvent._action )
                    continue;
                mapLastAction.insert_or_assign( key, changeEvent._action );
                outListEvent.push_back( std::move( changeEvent ) );
            }
        }
    };

    namespace
    {
        struct FileChangeWatcherInternal
        {
            /**
             * @brief 한 루트에 조용해지기를 기다리며 쌓아 둘 사건의 상한입니다. 넘으면 사건을 버리고 다음 묶음이 디스크 전체와 견준다(스냅숏 차이가 정본이라 잃는 것이 없다).
             * @details 워커가 큰 트리를 훑는 몇 초 동안 쓰기가 이어지면 목록이 끝없이 자란다.
             */
            static constexpr size_t kMaxPendingEventCount = 16384;

            /** @brief 끝 차단 `FileWatchPending` — 바깥 쓰기의 사건이 아직 받는 쪽에 가지 않았으면 진행 중입니다. 정지 대기 · `<Pass/>` 가 고정 프레임 대신 이것을 기다린다. */
            static AutomationReadiness readPendingChanges()
            {
                const FileChangeWatcher* pFileWatch = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<FileChangeWatcher>() : nullptr;
                if ( pFileWatch == nullptr )
                    return AutomationReadiness::notApplicable(); // 개발 계층이 없는 호스트(테스트 · 도구)
                const uint32 pendingRootCount = pFileWatch->getPendingRootCount();
                if ( pendingRootCount == 0 )
                    return AutomationReadiness::ready();
                return AutomationReadiness::waiting( pendingRootCount, "file watch changes have not reached their watchers yet (quiet period or scan)" );
            }
        };
    } // namespace

    SW_AUTOMATION_BLOCKER( fileWatchPending, "FileWatchPending", &FileChangeWatcherInternal::readPendingChanges, Finish );

    uint32 FileChangeWatcher::getPendingRootCount() const
    {
        uint32 pendingRootCount{ 0 };
        for ( const Root& root : _listRoot )
        {
            // 도는 잡의 `_bBuildOnly` 는 메인이 내기 전에 쓰고 워커는 읽기만 한다.
            const bool bDispatchScan = root._bScanRunning && root._pScan->_bBuildOnly == false;
            const bool bHasPending   = root._listPending.empty() == false || root._bRescanPending || bDispatchScan;
            if ( bHasPending )
                ++pendingRootCount;
        }
        return pendingRootCount;
    }

    void FileWatchPolicy::validate( ValidationContext& context ) const
    {
        if ( _maxHoldMilliseconds < _quietMilliseconds )
            context.addError( "FileWatchPolicy.MaxHoldShorterThanQuiet", "_maxHoldMilliseconds must not be shorter than _quietMilliseconds" );
    }

    FileChangeWatcher::FileChangeWatcher()
        : _createWatcher{ SW_DELEGATE_LAMBDA( CreateWatcherDelegate, []()
    { return FileWatcher::createNative( FileWatcherKey{} ); } ) }
        , _policy{}
        , _listRoot{}
        , _listWatch{}
        , _idAllocator{}
        , _scanStage{}
    {
    }

    FileChangeWatcher::FileChangeWatcher( const CreateWatcherDelegate& createWatcher, const FileWatchPolicy& policy )
        : _createWatcher{ createWatcher }
        , _policy{ policy }
        , _listRoot{}
        , _listWatch{}
        , _idAllocator{}
        , _scanStage{}
    {
    }

    FileChangeWatcher::~FileChangeWatcher()
    {
        // 감시자의 소멸자가 워커를 멈추고 합류한다. 훑기 잡은 일감을 함께 들고 있어 먼저 사라져도 되지만, 모듈이 내려가기 전에 끝내게 멈추라고 알리고 기다린다.
        for ( Root& root : _listRoot )
        {
            root._pScan->_bCancel.store( true, std::memory_order_relaxed );
        }
        TaskSubsystem* const pTaskManager = engine::findSubsystem<TaskSubsystem>(); // 선택: 호스트 종료 끝이라 작업 시스템이 먼저 내려갔으면 도는 잡도 없다
        if ( pTaskManager != nullptr && _scanStage.isValid() )
            pTaskManager->waitStage( _scanStage, "FileChangeWatcher::~FileChangeWatcher" );
    }

    Subscription FileChangeWatcher::watch( const DiskPath& folder, ScanDepth depth, const vector<string>& listExtension, const FileChangeDelegate& onMatch )
    {
        const DiskPath normalizedFolder = folder.join( {} );
        if ( normalizedFolder.empty() )
        {
            SW_LOG_WARNING_ID( "FileChangeWatcher.EmptyFolder", "File watch: the folder is empty (no content root folder) - hot reload is off" );
            return {};
        }
        const optional<uint64> rootID = acquireRoot( normalizedFolder, depth );
        if ( rootID.has_value() == false )
            return {};
        WatchEntry entry{};
        entry._id               = _idAllocator.allocate();
        entry._rootID           = *rootID;
        entry._folder           = normalizedFolder;
        entry._comparableFolder = PathText::makeComparableDiskPath( normalizedFolder.str() );
        entry._depth            = depth;
        entry._listExtension    = listExtension;
        entry._onMatch          = onMatch;
        const uint64 id         = entry._id;
        _listWatch.push_back( std::move( entry ) );
        SW_LOG_TRACE_ID( "FileChangeWatcher.RegisteredWatch", "Registered watch %# (ext count %#)", normalizedFolder.str(), static_cast<uint32>( listExtension.size() ) );
        return _subscriptions.issue( id );
    }

    bool FileChangeWatcher::ensurePolicy()
    {
        if ( _policy.has_value() )
            return true;
        expected<FileWatchPolicy> policy = ConfigSubsystem::readConfig( FileWatchPolicy::kConfigFile );
        if ( policy.has_value() == false )
        {
            SW_LOG_ERROR_ID( "FileChangeWatcher.NoPolicy", "File watch: %# - nothing is watched", policy.error() );
            return false;
        }
        _policy = std::move( *policy );
        return true;
    }

    optional<uint64> FileChangeWatcher::acquireRoot( const DiskPath& folder, ScanDepth depth )
    {
        const ComparableDiskPath comparableFolder = PathText::makeComparableDiskPath( folder.str() );
        for ( const Root& root : _listRoot )
        {
            // 감시를 잃은 루트(`collectEvents` 가 감시자를 내렸다)는 나눠 주지 않는다 — 붙으면 새 감시가 오류 없이 변경을 받지 못한다. 새 감시자를 띄워 본다.
            if ( root._pWatcher == nullptr )
                continue;
            const bool bSameFolder = root._comparablePath == comparableFolder && ( root._depth == ScanDepth::Recursive || depth == ScanDepth::TopOnly );
            const bool bInsideTree = root._depth == ScanDepth::Recursive && comparableFolder.isAtOrUnderComponent( root._comparablePath );
            if ( bSameFolder || bInsideTree )
                return root._id;
        }
        if ( ensurePolicy() == false )
            return nullopt;
        unique_ptr<FileWatcher> pWatcher = _createWatcher();
        if ( pWatcher == nullptr )
        {
            // 웹은 브라우저 파일 시스템에 바깥 편집이 없어 설계상 없는 것이므로 경고 대신 정보 한 줄을 남긴다.
            SW_LOG_INFO_ID( "FileChangeWatcher.NoNativeWatcher", "File watch: this platform has no OS file watcher - '%#' is not watched", folder.str() );
            return nullopt;
        }
        if ( pWatcher->startWatching( folder, depth ) == false )
        {
            SW_LOG_ERROR_ID( "FileChangeWatcher.FailedStartWatching", "File watch: failed to start watching %#", folder.str() );
            return nullopt;
        }
        Root root{};
        root._id                 = _idAllocator.allocate();
        root._path               = folder.str();
        root._comparablePath     = comparableFolder;
        root._depth              = depth;
        root._pWatcher           = std::move( pWatcher );
        root._pScan              = make_shared<RootScan>();
        root._pScan->_rootFolder = folder;
        root._pScan->_rootPath   = folder.str();
        root._pScan->_depth      = depth;
        // 첫 스냅숏은 다음 `update` 가 워커에 낸다. 감시는 서브시스템 초기화에서도 걸려, 여기서 작업 시스템을 찾으면 그 서브시스템마다 Task 의존이 숨은 규칙이 된다.
        root._bBuildPending = true;
        const uint64 id     = root._id;
        _listRoot.push_back( std::move( root ) );
        return id;
    }

    void FileChangeWatcher::update( MonotonicNanoseconds now )
    {
        // 콜백이 감시를 걸고 뺄 수 있어(루트가 생기고 사라진다) 모두 꺼낸 뒤 나눠 준다.
        vector<pair<uint64, vector<FileChangeEvent>>> listBatch;
        for ( Root& root : _listRoot )
        {
            if ( root._bBuildPending )
            {
                // 감시를 건 뒤에 짓는다 — 짓는 동안의 변경은 사건으로 와서 스냅숏을 지금 상태로 고친다. 사건을 모으기 전에 내야 첫 사건이 짓기 일감에 섞이지 않는다.
                root._bBuildPending = false;
                startScan( root, true );
            }
            collectEvents( root, now );
            if ( root._bScanRunning )
            {
                if ( root._pScan->_bDone.load( std::memory_order_acquire ) == false )
                    continue;
                root._bScanRunning = false;
                if ( root._pScan->_listOutput.empty() == false )
                    listBatch.emplace_back( root._id, std::move( root._pScan->_listOutput ) );
                root._pScan->_listOutput.clear();
            }
            if ( isReadyToScan( root, now ) )
                startScan( root, false );
        }
        if ( listBatch.empty() )
            return;
        // 감시 트리의 파일이 바뀌었다 — 바깥 도구(git, 바깥 편집기, 기다리지 않은 쿠커 자식)가 만들거나 지운 파일은 이 프로세스의 `FileUtil` 이 몰라 경로 캐시의
        // "없음" · "있음" 이 낡았을 수 있다. 받는 쪽이 새 경로를 묻기 전에 한 번 비운다.
        engine::getSubsystem<AssetPaths>().clearPathCache();
        for ( auto& [rootID, listEvent] : listBatch )
        {
            dispatch( rootID, listEvent );
        }
    }

    void FileChangeWatcher::waitForScan()
    {
        if ( _scanStage.isValid() )
            engine::getSubsystem<TaskSubsystem>().waitStage( _scanStage, "FileChangeWatcher::waitForScan" );
    }

    void FileChangeWatcher::collectEvents( Root& root, MonotonicNanoseconds now )
    {
        if ( root._pWatcher == nullptr )
            return;
        vector<FileChangeEvent>   listEvent;
        const FileWatchPollResult poll = root._pWatcher->pollEvents( listEvent );
        if ( poll._bWatchLost )
        {
            // 워커가 이유를 이미 오류로 남겼다. 다시 걸어도 같은 실패가 되풀이되므로 감시를 내리고, 마지막 리스캔은 모은 사건과 함께 처리한다.
            SW_LOG_ERROR_ID( "FileChangeWatcher.WatchingStopped", "File watch: watching of '%#' stopped - its changes are no longer reported", root._path );
            root._pWatcher->stopWatching();
            root._pWatcher.reset();
        }
        if ( listEvent.empty() )
            return;
        if ( root._listPending.empty() && root._bRescanPending == false )
            root._firstPending = now;
        root._lastEvent = now;
        for ( FileChangeEvent& changeEvent : listEvent )
        {
            // 파일 이름이 빈 Modified 는 감시자의 리스캔 신호다(큐 상한 · OS 버퍼 넘침으로 개별 알림을 잃었다). OS 는 잃은 알림을 돌려주지 않으므로 스냅숏과 디스크를 견준다.
            if ( changeEvent._filename.empty() )
                root._bRescanPending = true;
            else
                root._listPending.push_back( std::move( changeEvent ) );
        }
        if ( root._listPending.size() > FileChangeWatcherInternal::kMaxPendingEventCount )
        {
            root._listPending.clear();
            root._bRescanPending = true;
        }
    }

    bool FileChangeWatcher::isReadyToScan( const Root& root, MonotonicNanoseconds now ) const
    {
        const bool bNothingQueued = root._listPending.empty() && root._bRescanPending == false;
        if ( root._bScanRunning || bNothingQueued )
            return false;
        const Duration quiet   = Duration::fromMilliseconds( _policy->_quietMilliseconds );
        const Duration maxHold = Duration::fromMilliseconds( _policy->_maxHoldMilliseconds );
        return now - root._lastEvent >= quiet || now - root._firstPending >= maxHold;
    }

    void FileChangeWatcher::startScan( Root& root, bool bBuildOnly )
    {
        RootScan& scan    = *root._pScan;
        scan._listInput   = std::move( root._listPending );
        scan._bBuildOnly  = bBuildOnly;
        scan._bFullRescan = root._bRescanPending;
        scan._bDone.store( false, std::memory_order_relaxed );
        root._listPending.clear();
        root._bRescanPending = false;
        root._bScanRunning   = true;

        // 큰 트리(에셋 수십만)를 훑으면 몇 초 걸린다 — 프레임을 막지 않게 워커에서 돌리고 결과만 다음 `update` 가 가져간다.
        const shared_ptr<RootScan> pScan       = root._pScan;
        TaskSubsystem&             taskManager = engine::getSubsystem<TaskSubsystem>();
        TaskHandle                 handle      = taskManager.emplaceTask( "FileWatchScan", SW_DELEGATE_LAMBDA( TaskDelegate, [pScan]()
                             { pScan->run(); } ) );
        taskManager.addToStage( _scanStage, handle, "FileWatchScan" ); // 제출 전에 넣는다
        handle.submit();
    }

    void FileChangeWatcher::dispatch( uint64 rootID, vector<FileChangeEvent>& inoutListEvent )
    {
        // 감시는 폴더 접두로 찾는다 — 사건 경로의 조상 폴더마다 표를 한 번 찾으므로 비용이 감시 수가 아니라 경로 깊이에 따른다.
        unordered_map<string, vector<size_t>> mapFolderToWatchIndex;
        for ( size_t watchIndex = 0; watchIndex < _listWatch.size(); ++watchIndex )
        {
            if ( _listWatch[watchIndex]._rootID == rootID )
                mapFolderToWatchIndex[_listWatch[watchIndex]._comparableFolder.str()].push_back( watchIndex );
        }
        // 감시마다 맞는 사건의 번호를 먼저 모으고, 감시 하나에 묶음 하나로 부른다. 사건 글은 부를 때까지 복사하지 않는다.
        vector<vector<uint32>> listMatchedIndex( _listWatch.size() );
        vector<uint32>         listUseCount( inoutListEvent.size(), 0 ); ///< 사건마다 아직 받지 않은 감시 수 — 0 이 되는 감시에 사건을 옮겨 준다
        string                 probe;
        // 한 묶음의 사건은 대개 같은 폴더에서 온다 — 폴더 경로는 바뀔 때만 다시 만든다.
        const string* pLastFolder = nullptr;
        AbsolutePath  folderPath;
        for ( uint32 eventIndex = 0; eventIndex < static_cast<uint32>( inoutListEvent.size() ); ++eventIndex )
        {
            const FileChangeEvent& changeEvent = inoutListEvent[eventIndex];
            if ( pLastFolder == nullptr || *pLastFolder != changeEvent._folder )
            {
                folderPath  = AbsolutePath::tryMake( changeEvent._folder ).value_or( AbsolutePath{} ); // `FileChangeEvent::makePath` 와 같은 규칙
                pLastFolder = &changeEvent._folder;
            }
            const AbsolutePath       eventPath      = folderPath.join( changeEvent._filename );
            const ComparableDiskPath comparablePath = PathText::makeComparableDiskPath( eventPath.str() );
            const string_view        text           = comparablePath.view();
            const size_t             parentLength   = text.rfind( '/' );
            // 트리 감시는 자기 폴더를 포함한 조상 어디서나 맞고, 폴더 감시는 바로 위 폴더에서만 맞는다.
            for ( size_t length = 1; length <= text.size(); ++length )
            {
                if ( length != text.size() && text[length] != '/' )
                    continue;
                probe.assign( text, 0, length );
                const auto it = mapFolderToWatchIndex.find( probe );
                if ( it == mapFolderToWatchIndex.end() )
                    continue;
                const bool bParent = length == parentLength;
                for ( const size_t watchIndex : it->second )
                {
                    const WatchEntry& entry    = _listWatch[watchIndex];
                    const bool        bInDepth = entry._depth == ScanDepth::Recursive || bParent;
                    if ( bInDepth && isExtensionAllowed( entry, changeEvent._filename ) )
                    {
                        listMatchedIndex[watchIndex].push_back( eventIndex );
                        ++listUseCount[eventIndex];
                    }
                }
            }
        }
        vector<pair<uint64, size_t>> listTarget;
        for ( size_t watchIndex = 0; watchIndex < listMatchedIndex.size(); ++watchIndex )
        {
            if ( listMatchedIndex[watchIndex].empty() == false )
                listTarget.emplace_back( _listWatch[watchIndex]._id, watchIndex );
        }
        // 콜백이 감시를 등록 · 해제할 수 있다 — 부르기 전에 번호로 다시 찾아(앞 콜백이 뺀 감시는 건너뛴다) 델리게이트를 복사한다.
        // 모든 사건이 맞은 감시(루트에 감시 하나 — 흔한 경우)는 받은 목록을 그대로 넘긴다. 아니면 묶음을 채우되, 그 사건을 받을 마지막 감시에는 옮겨 준다.
        vector<FileChangeEvent> listBatch;
        for ( const auto& [watchID, matchedIndex] : listTarget )
        {
            const vector<uint32>& listIndex = listMatchedIndex[matchedIndex];
            const bool            bAll      = listIndex.size() == inoutListEvent.size();
            if ( bAll == false )
            {
                listBatch.clear();
                listBatch.reserve( listIndex.size() );
            }
            for ( const uint32 eventIndex : listIndex )
            {
                --listUseCount[eventIndex];
                if ( bAll )
                    continue;
                if ( listUseCount[eventIndex] == 0 )
                    listBatch.push_back( std::move( inoutListEvent[eventIndex] ) );
                else
                    listBatch.push_back( inoutListEvent[eventIndex] );
            }
            const auto itWatch = std::find_if( _listWatch.begin(), _listWatch.end(), [watchID = watchID]( const WatchEntry& entry )
            { return entry._id == watchID; } );
            if ( itWatch == _listWatch.end() )
                continue;
            const FileChangeDelegate onMatch = itWatch->_onMatch;
            if ( onMatch.isBound() )
                onMatch( bAll ? inoutListEvent : listBatch );
        }
    }

    void FileChangeWatcher::releaseWatch( uint64 id )
    {
        VectorUtil::removeIf( _listWatch, [id]( const WatchEntry& entry )
        { return entry._id == id; } );
        // 감시가 하나도 남지 않은 루트는 감시자(핸들 · 스레드)를 내린다. 도는 훑기에는 멈추라고 알린다(일감은 잡이 함께 들고 있다).
        VectorUtil::removeIf( _listRoot, [this]( const Root& root )
        {
            for ( const WatchEntry& entry : _listWatch )
            {
                if ( entry._rootID == root._id )
                    return false;
            }
            root._pScan->_bCancel.store( true, std::memory_order_relaxed );
            return true;
        } );
    }

    bool FileChangeWatcher::isExtensionAllowed( const WatchEntry& entry, string_view filename )
    {
        if ( entry._listExtension.empty() )
            return true;

        // 접미사로 본다. `hasExtension` 은 마지막 점 뒤만 보므로 `.prefab.xml` 같은 복합
        // 접미사가 걸리지 않는다(프리팹 핫 리로드가 등록은 되는데 이벤트를 받지 못한다).
        for ( const string& allowed : entry._listExtension )
        {
            if ( StringUtil::endsWith( filename, allowed, TextCase::IgnoreCase ) )
                return true;
        }
        return false;
    }
} // namespace sw
