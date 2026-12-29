#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDataWatcher.h"

#include "Core/Base/atomic.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Content/IDirectoryWatcher.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"

namespace sw
{
    /** @struct AppearanceDataWatcher::FolderRead @brief 워커가 채우는 새 데이터와 그 읽기 결과입니다. 메인은 `_bDone` 이 오른 뒤에만 읽는다. */
    struct AppearanceDataWatcher::FolderRead
    {
        string             _folder; ///< 읽을 폴더(작업 람다가 글을 캡처하면 인라인 버퍼를 넘어 여기 둔다)
        AppearanceDatabase _fresh;
        bool               _bRead{ false }; ///< NOLINT(sw-bool-flag): 워커만 쓰고 `_bDone` 뒤에 메인이 읽는다 — 프리셋을 모두 읽었다
        atomic<bool>       _bDone{ false };

        void run()
        {
            _bRead = _fresh.readFolder( _folder );
            _bDone.store( true, std::memory_order_release );
        }
    };

    AppearanceDataWatcher::AppearanceDataWatcher()
        : _watch{}
        , _folder{}
        , _pRead{}
        , _readTaskGroup{}
        , _bChanged{ SW_FALSE }
    {
    }

    AppearanceDataWatcher::~AppearanceDataWatcher()
    {
        shutdown();
    }

    bool AppearanceDataWatcher::initialize( string_view folder )
    {
        shutdown();
        IDirectoryWatcher* const pFolderWatch = GameInstanceSubsystem::findSubsystem<IDirectoryWatcher>();
        if ( pFolderWatch == nullptr )
            return false; // 감시 창구가 없는 빌드(배포)다 — 데이터는 팩에 들어 있다
        _watch = pFolderWatch->watchAssetFolder( folder, { ".xml" }, SW_DELEGATE_METHOD( IDirectoryWatcher::ChangedDelegate, &AppearanceDataWatcher::onFolderChanged, this ) );
        if ( _watch.isActive() == false )
            return false; // 팩 데이터이거나 감시자가 이유를 남겼다
        _folder   = string( folder );
        _bChanged = SW_FALSE;
        return true;
    }

    void AppearanceDataWatcher::shutdown()
    {
        _watch.reset();
        // 도는 읽기는 기다리고 버린다 — 모듈이 내려가기 전에 워커가 이 코드를 떠나게 한다(결과는 다음 감시가 다시 읽는다).
        TaskSubsystem* const pTaskManager = _readTaskGroup.isValid() ? GameInstanceSubsystem::findSubsystem<TaskSubsystem>() : nullptr;
        if ( pTaskManager != nullptr )
            pTaskManager->waitTaskGroup( _readTaskGroup, "AppearanceDataWatcher::shutdown" );
        _pRead.reset();
    }

    void AppearanceDataWatcher::onFolderChanged()
    {
        _bChanged = SW_TRUE;
    }

    void AppearanceDataWatcher::startRead()
    {
        const shared_ptr<FolderRead> pRead = make_shared<FolderRead>();
        pRead->_folder                     = _folder;
        _pRead                             = pRead;
        TaskSubsystem* const pTaskManager  = GameInstanceSubsystem::findSubsystem<TaskSubsystem>(); // 선택: 작업 시스템 없는 호스트(테스트)는 이 스레드에서 읽는다
        if ( pTaskManager == nullptr )
        {
            pRead->run();
            return;
        }
        TaskHandle handle = pTaskManager->emplaceTask( "AppearanceDataRead", SW_DELEGATE_LAMBDA( TaskDelegate, [pRead]()
        { pRead->run(); } ) );
        pTaskManager->addToTaskGroup( _readTaskGroup, handle, "AppearanceDataRead" ); // 제출 전에 넣는다
        handle.submit();
    }

    void AppearanceDataWatcher::update( AppearanceDatabase& database, const ItemCatalog& itemCatalog )
    {
        if ( _pRead != nullptr )
        {
            if ( _pRead->_bDone.load( std::memory_order_acquire ) == false )
                return; // 읽는 동안 바뀐 것은 `_bChanged` 에 남아 끝난 뒤 한 번 더 읽는다
            const shared_ptr<FolderRead>            pRead    = std::move( _pRead );
            const expected<void, ValidationContext> reloaded = database.applyReloaded( pRead->_fresh, pRead->_bRead, itemCatalog );
            if ( reloaded.has_value() )
            {
                SW_LOG_INFO_ID( "AppearanceDataWatcher.AppearanceDataReloaded", "Appearance data reloaded from '%#'", _folder.c_str() );
            }
            else
            {
                (void)reloaded.error().report();
                SW_LOG_ERROR_ID( "AppearanceDataWatcher.AppearanceDataDidNot", "Appearance data in '%#' did not pass validation - kept the running data", _folder.c_str() );
            }
        }
        if ( _bChanged == false )
            return;
        _bChanged = SW_FALSE;
        startRead();
    }
} // namespace sw
