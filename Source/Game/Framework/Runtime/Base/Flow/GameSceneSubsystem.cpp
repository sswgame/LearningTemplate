#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/GameTimeScaleSubsystem.h"
#include "Engine/Data/Content/GlobalAssetPath.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Flow/ILoadingScreen.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    /**
     * @brief `"-gv_firstScene=<guid:… 나 에셋 경로>"` 인자입니다. 팩 설정(gamesettings)의 시작 씬 대신 이 씬을 처음 엽니다.
     * @details 배포 전용 서버가 띄울 맵을 고르는 길이라 배포에도 있다(언리얼 `Server.exe <맵>` · 실행 인자 URL 의 맵 자리, `gv_netConnectAddress` 와 같은 일반 변수).
     *          에디터 새 창 플레이 · 멀티 프로세스 재생 · 시나리오(`<Launch>`)도 이것으로 시작 씬을 준다.
     * @note PowerShell 은 점이 든 인자를 쪼개므로 따옴표로 감싸야 한다.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_firstScene, "", "팩 설정의 시작 씬 대신 처음 열 씬 (guid: 참조나 에셋 경로, 비우면 사용 안 함)" );

    GameSceneSubsystem::GameSceneSubsystem( const GameSettings& settings, ScreenTransitionSubsystem& screenTransition, ILoadingScreen* pLoadingScreen, SaveBlockList& saveBlockList )
        : _settings{ settings }
        , _screenTransition{ screenTransition }
        , _pLoadingScreen{ pLoadingScreen }
        , _saveBlockList{ saveBlockList }
        , _listPendingSceneLoad{}
        , _titleSaveBlock{}
        , _sceneLoadRequestedSubscription{}
        , _listSessionCommandRegistration{}
        , _openSessionTravel{ kGameplayTravel }
        , _lastSessionTravel{ kGameplayTravel }
        , _bResumingWorld{ SW_FALSE }
    {
    }

    GameSceneSubsystem::~GameSceneSubsystem() = default;

    span<const utf8* const> GameSceneSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { ScreenTransitionSubsystem::kSubsystemName }; // 로딩 화면(클라이언트 전용)은 생성자에서 받고 갱신 때만 부른다
        return kArrDependency;
    }

    SubsystemInitResult GameSceneSubsystem::initializeSubsystem()
    {
        SceneSubsystem* const pSceneManager = game::findSubsystem<SceneSubsystem>();
        // 인스턴스가 살아 있는 월드 위에 다시 섰다(게임 모듈 핫 리로드 · 백엔드 교체) — 첫 씬을 요청하지 않는다(`requestFirstScene`).
        _bResumingWorld = ( pSceneManager != nullptr && pSceneManager->findActiveObjectManager() != nullptr ) ? SW_TRUE : SW_FALSE;
        if ( _bResumingWorld == SW_TRUE )
            updateTitleSaveBlock( pSceneManager->getActiveScene()->getSourcePath() );
        // 씬 로드를 누가 요청했든 받아들임 알림으로 로딩 화면을 띄운다(언리얼 로딩 화면 모듈이 PreLoadMap 을 구독하는 것과 같다). 첫 씬 요청(onInitialize) 앞에 건다.
        if ( pSceneManager != nullptr )
            _sceneLoadRequestedSubscription = pSceneManager->onSceneLoadRequested().add( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &GameSceneSubsystem::onSceneLoadRequested, this ) );
        // 리로드 앞의 인스턴스가 기다리던 이동은 씬 매니저가 다시 띄운다 — 이 인스턴스가 세이브 막기와 끝 알림을 이어받는다.
        if ( pSceneManager != nullptr && _bResumingWorld == SW_TRUE )
            pSceneManager->replayPendingLoadRequests( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &GameSceneSubsystem::onSceneLoadRequested, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void GameSceneSubsystem::shutdownSubsystem()
    {
        _sceneLoadRequestedSubscription.reset();
        _listPendingSceneLoad.clear();
        _titleSaveBlock.reset();
        _openSessionTravel = kGameplayTravel;
    }

    void GameSceneSubsystem::update()
    {
        // 맡긴 씬 로드가 남았거나 씬 매니저가 전환 중이면 로딩 중이다. 페이드를 먼저 진행하고, 로딩 화면이 닫히면 페이드 인을 건다.
        const SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
        const bool            bLoading      = _listPendingSceneLoad.empty() == false || ( pSceneManager != nullptr && pSceneManager->isTransitioning() );
        // 로드 진행은 씬 매니저의 프리로드가 안다(쿠킹이 구운 목록이 없으면 모른다 — 로딩 화면은 진행 막대를 접는다).
        optional<float32> loadProgress;
        float32           progressValue = 0.0f;
        if ( pSceneManager != nullptr && pSceneManager->tryGetLoadProgress( progressValue ) )
            loadProgress = progressValue;
        // 페이드와 로딩 화면은 실제 시간으로 돌린다. 게임 시간으로 돌리면 정지 메뉴(게임 시간 0)가 뜬 동안 페이드가 반쯤 검은 채로 멈춘다.
        const float32 realDeltaTime = game::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count();
        _screenTransition.update( realDeltaTime );
        if ( _pLoadingScreen != nullptr )
            _pLoadingScreen->update( realDeltaTime, bLoading, loadProgress, _screenTransition );
        if ( _listPendingSceneLoad.empty() == false )
            publishFinishedSceneLoads();
    }

    string GameSceneSubsystem::getFirstSceneOverride()
    {
        return gv_firstScene.getPath();
    }

    string GameSceneSubsystem::getFirstScene() const
    {
        string argumentScene = getFirstSceneOverride();
        if ( argumentScene.empty() == false )
            return argumentScene;
        // 시작 맵은 필수 칸이다 — 읽기(`GameSettings::loadRoot`)가 빠진 것을 오류로 멈춘다.
        return _settings._titleScene.isSet() ? _settings._titleScene.get() : _settings._startMap.get();
    }

    const string& GameSceneSubsystem::getEntranceScene() const
    {
        return _settings._entranceScene.isSet() ? _settings._entranceScene.get() : _settings._startMap.get();
    }

    bool GameSceneSubsystem::requestFirstScene()
    {
        if ( _bResumingWorld == SW_TRUE )
        {
            SW_LOG_INFO_ID( "GameSceneSubsystem.GameInstanceRecreatedOver", "The game instance was recreated over a live scene - keeping it instead of loading the first scene" );
            return false;
        }
        return requestLoadScene( getFirstScene(), "first", kGameplayTravel );
    }

    bool GameSceneSubsystem::requestEntranceScene()
    {
        resetRunningProgress();
        return requestLoadScene( getEntranceScene(), "entrance", beginSessionTravel() );
    }

    bool GameSceneSubsystem::requestTitleScene()
    {
        const DataPath& titleScene = _settings._titleScene;
        if ( titleScene.isSet() == false )
            return false;
        resetRunningProgress();
        engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Ended ); // 하던 게임이 끝났다 — 열린 화면 · 자막 · 소리 · 세션. 로딩 화면은 바로 아래 요청이 띄운다
        return requestLoadScene( titleScene.get(), "title", beginSessionTravel() );
    }

    void GameSceneSubsystem::resetRunningProgress()
    {
        if ( AutosaveController* const pAutosave = game::findSubsystem<AutosaveController>() )
            pAutosave->beginNewGame();
        if ( SaveGameSubsystem* const pSaveSlots = game::findSubsystem<SaveGameSubsystem>() )
            pSaveSlots->setPlayTime( 0.0 );
    }

    uint32 GameSceneSubsystem::beginSessionTravel()
    {
        ++_lastSessionTravel;
        if ( _lastSessionTravel == kGameplayTravel )
            ++_lastSessionTravel; // 한 바퀴 돌았다 — 0 은 게임 이동이다
        _openSessionTravel = _lastSessionTravel;
        return _openSessionTravel;
    }

    void GameSceneSubsystem::endSessionTravel( uint32 serial )
    {
        if ( isSessionTravelCurrent( serial ) )
            _openSessionTravel = kGameplayTravel;
    }

    void GameSceneSubsystem::updateTitleSaveBlock( const string& scenePath )
    {
        if ( isTitleScene( scenePath ) == false )
            _titleSaveBlock.reset();
        else if ( _titleSaveBlock.isActive() == false )
            _titleSaveBlock = _saveBlockList.block( "scene.title" );
    }

    bool GameSceneSubsystem::hasTitleScene() const
    {
        return _settings._titleScene.isSet();
    }

    bool GameSceneSubsystem::isTitleScene( const string& scenePath ) const
    {
        // 씬 경로는 에셋 id 다 — 요청한 쪽(시나리오 · 콘솔 · 게임 코드)마다 대소문자 · 구분자 철자가 다를 수 있다.
        return _settings._titleScene.isSet() && PathText::isSameAssetID( _settings._titleScene.get(), scenePath );
    }

    void GameSceneSubsystem::holdSessionCommand( Subscription registration )
    {
        _listSessionCommandRegistration.push_back( std::move( registration ) );
    }

    void GameSceneSubsystem::unregisterSessionCommands()
    {
        _listSessionCommandRegistration.clear(); // 핫 리로드의 새 인스턴스가 그 사이 교체했으면 그 등록은 지우지 않는다
    }

    void GameSceneSubsystem::onReturnToTitleCommand( [[maybe_unused]] const hashed_string& command, [[maybe_unused]] Widget& source )
    {
        if ( requestTitleScene() == false )
            SW_LOG_ERROR_ID( "GameSceneSubsystem.ReturnTitleTitleScene", "Return to title: the title scene '%#' was not requested", _settings._titleScene.c_str() );
    }

    void GameSceneSubsystem::onStartGameCommand( [[maybe_unused]] const hashed_string& command, [[maybe_unused]] Widget& source )
    {
        if ( requestEntranceScene() == false )
            SW_LOG_ERROR_ID( "GameSceneSubsystem.StartGameEntranceScene", "Start game: the entrance scene '%#' was not requested", getEntranceScene().c_str() );
    }

    bool GameSceneSubsystem::requestLoadScene( const string& scenePath, const utf8* pWhich, uint32 sessionTravel )
    {
        if ( scenePath.empty() )
        {
            endSessionTravel( sessionTravel );
            return false;
        }
        if ( sessionTravel == kGameplayTravel && _openSessionTravel != kGameplayTravel )
        {
            SW_LOG_WARNING_ID( "GameSceneSubsystem.TravelDuringSessionTravel", "The %# scene '%#' is not opened - the player is leaving this game (title, start or a save is being opened)", pWhich,
                               scenePath.c_str() );
            return false;
        }
        SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
        {
            SW_LOG_WARNING_ID( "GameSceneSubsystem.SceneNotOpenedNo", "The %# scene '%#' is not opened - no SceneSubsystem service", pWhich, scenePath.c_str() );
            endSessionTravel( sessionTravel );
            return false;
        }
        // 로딩 화면 · 로드 이벤트는 받아들임 알림(`onSceneLoadRequested`)이 붙인다 — 시나리오 · 게임 코드가 연 씬도 같은 길이다.
        if ( pSceneManager->loadSceneAsync( scenePath, SceneLoadKind::Travel ).isValid() == false )
        {
            SW_LOG_ERROR_ID( "GameSceneSubsystem.SceneCouldNotRequested", "The %# scene '%#' could not be requested", pWhich, scenePath.c_str() );
            endSessionTravel( sessionTravel );
            return false;
        }
        // 받아들임 알림은 요청 안에서 동기로 돈다 — 방금 넣은 맨 뒤가 이 요청이다(알림이 걸리지 않은 범위는 로드를 따르지 않으니 여기서 닫는다).
        if ( _listPendingSceneLoad.empty() == false && _listPendingSceneLoad.back()._scenePath == scenePath )
            _listPendingSceneLoad.back()._sessionTravel = sessionTravel;
        else
            endSessionTravel( sessionTravel );
        return true;
    }

    void GameSceneSubsystem::onSceneLoadRequested( const string& scenePath, SceneLoadKind kind, const TaskFuture<SceneHandle>& future )
    {
        if ( kind != SceneLoadKind::Travel )
            return; // 도구가 연 씬(편집기 · 진단)은 게임 흐름이 아니다
        // 로드가 끝날 때까지 세이브를 막는다 — 언리얼 게임도 로딩 화면 동안 세이브를 받지 않는다(맵이 반쯤 섰다).
        _listPendingSceneLoad.push_back( PendingSceneLoad{ scenePath, future, _saveBlockList.block( "scene.loading" ), kGameplayTravel, SceneLoadedFunction{} } );
        if ( _pLoadingScreen != nullptr && _pLoadingScreen->hasLoadingScreenDocument() )
            (void)_pLoadingScreen->beginLoading();
    }

    void GameSceneSubsystem::publishFinishedSceneLoads()
    {
        // 끝난 것만 순서를 지키며 먼저 뺀다 — 알림을 받는 쪽(세이브 적용 · 다시 열기)이 새 로드를 요청하면 목록이 자란다. 대기열에서 밀린 요청은 nullptr 로 끝나므로 실패로 알린다.
        vector<PendingSceneLoad> listFinished;
        size_t                   keptCount = 0;
        for ( size_t index = 0; index < _listPendingSceneLoad.size(); ++index )
        {
            PendingSceneLoad& pending = _listPendingSceneLoad[index];
            if ( pending._future.isReady() )
            {
                listFinished.push_back( std::move( pending ) );
                continue;
            }
            if ( keptCount != index )
                _listPendingSceneLoad[keptCount] = std::move( pending );
            ++keptCount;
        }
        _listPendingSceneLoad.resize( keptCount );

        for ( const PendingSceneLoad& finished : listFinished )
        {
            // 부르는 자리마다 푼다 — 앞 알림이 다른 씬을 열어 이 씬을 내렸으면 밀려난 것과 같다(nullptr).
            Scene* const pScene = game::getSubsystem<SceneSubsystem>().resolveScene( finished._future.get() );
            if ( pScene != nullptr )
                updateTitleSaveBlock( finished._scenePath );
            SceneLoadCompletedEvent event{};
            event._levelName = finished._scenePath;
            event._bSuccess  = ( pScene != nullptr );
            GameEventUtil::send( event );
            if ( finished._onLoaded.isBound() )
                finished._onLoaded( pScene );
            endSessionTravel( finished._sessionTravel ); // 세이브 적용까지 끝난 뒤다
        }
    }

    bool GameSceneSubsystem::requestSceneLoad( const string& scenePath, const SceneLoadedFunction& onLoaded, uint32 sessionTravel )
    {
        if ( requestLoadScene( scenePath, "requested", sessionTravel ) == false )
            return false;
        // 받아들임 알림은 요청 안에서 동기로 돈다 — 방금 넣은 맨 뒤가 이 요청이다. 아니면 알림이 걸리지 않은 범위라 끝을 받을 수 없다(멈춘다).
        if ( _listPendingSceneLoad.empty() || _listPendingSceneLoad.back()._scenePath != scenePath )
        {
            SW_LOG_ERROR_ID( "GameSceneSubsystem.SceneLoadNotTracked", "The scene '%#' was requested but the scene flow did not receive the load - its completion cannot be delivered", scenePath.c_str() );
            return false;
        }
        _listPendingSceneLoad.back()._onLoaded = onLoaded;
        return true;
    }
} // namespace sw
