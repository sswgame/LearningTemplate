#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDataWatcher.h"

#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Content/IDirectoryWatcher.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"

namespace sw
{
    /** @struct AppearanceDataWatcher::FolderRead @brief 워커가 채우는 새 데이터와 그 읽기 결과입니다. 메인은 단계가 `Pending` 이 아닐 때만 읽는다. */
    struct AppearanceDataWatcher::FolderRead
    {
        string                              _folder; ///< 읽을 폴더(작업 람다가 글을 캡처하면 인라인 버퍼를 넘어 여기 둔다)
        AsyncLoadResult<AppearanceDatabase> _fresh;  ///< 프리셋을 모두 읽었으면 `Ready`, 아니면 `Failed`

        void run()
        {
            const bool bRead = _fresh.getValueToFill().readFolder( _folder );
            _fresh.publish( bRead ? AsyncLoadState::Ready : AsyncLoadState::Failed );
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
        (void)pTaskManager->launchBackground( _readTaskGroup, "AppearanceDataRead", SW_DELEGATE_LAMBDA( TaskDelegate, [pRead]()
        { pRead->run(); } ) );
    }

    void AppearanceDataWatcher::update( AppearanceDatabase& database, const ItemCatalog& itemCatalog )
    {
        if ( _pRead != nullptr )
        {
            const AsyncLoadState state = _pRead->_fresh.getState();
            if ( state == AsyncLoadState::Pending )
                return; // 읽는 동안 바뀐 것은 `_bChanged` 에 남아 끝난 뒤 한 번 더 읽는다
            const shared_ptr<FolderRead>            pRead    = std::move( _pRead );
            const expected<void, ValidationContext> reloaded = database.applyReloaded( pRead->_fresh.getValue(), state == AsyncLoadState::Ready, itemCatalog );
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
