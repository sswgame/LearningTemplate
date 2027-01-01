#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SaveGameSubsystemInternal
        {
            /** @brief 슬롯 @p slot 의 쓰기 결과를 "game" 채널에 냅니다(`SaveGameSavedEvent`). */
            static void sendSavedEvent( const string& slot, bool bSuccess )
            {
                SaveGameSavedEvent event{};
                event._slot     = slot;
                event._bSuccess = bSuccess;
                GameEventUtil::send( event );
            }

            /**
             * @brief 넷 세션이 열려 있어 세이브를 이 씬에 풀 수 없으면 알리고 true 입니다.
             * @details 씬의 상태는 서버의 것이고 피어가 함께 본다 — 한 피어가 로컬 세이브로 씬을 비우고 다시 세우면 복제 대상(폰 · 오브젝트 번호)이 그 피어에서만 갈린다.
             *          씬을 바꾸는 미니게임을 거절하는 것과 같은 규칙이다(`MinigameSubsystem::validateEntry`). 불러온 뒤 세션을 여는 것은 된다.
             */
            static bool isRestoreRefused( string_view slot )
            {
                const NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
                if ( pNetSession == nullptr || pNetSession->isActive() == false )
                    return false;
                SW_LOG_WARNING_ID( "SaveGameSubsystem.LoadInNetSession", "Save slot '%#' is not loaded - a net session is open and a local restore would split this peer from the session", slot );
                return true;
            }
        };
    } // namespace

    struct SaveGameSubsystem::SlotContent
    {
        vector<uint8>                 _bytes;         ///< 이 판으로 올린 봉투 바이트
        GameStateSnapshot::SaveHeader _header;        ///< `_bytes` 의 머리
        MinigameStack::SavedState     _minigameState; ///< `_header._minigameBytes` 를 푼 것 — 적용 · 이동이 칸 스택과 결과를 꺼내 간다
        WorldSubsystem::SavedState    _worldState;    ///< `_header._worldBytes` 를 푼 것 — 적용이 꺼내 간다
    };

    SaveGameSubsystem::SaveGameSubsystem( IGameStateHost& owner, SubsystemCollection& gameScope, const GameSettings& settings, SaveBlockList& saveBlockList )
        : _owner{ owner }
        , _gameScope{ gameScope }
        , _settings{ settings }
        , _saveBlockList{ saveBlockList }
        , _listSlotRequest{}
        , _pendingSlotRestore{}
        , _brokenRestoreBlock{}
        , _playTime{ 0.0 }
        , _awayTime{}
        , _writtenSlotCount{ 0 }
        , _loadedSlotCount{ 0 }
    {
    }

    SaveGameSubsystem::~SaveGameSubsystem() = default;

    span<const utf8* const> SaveGameSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { GameSceneSubsystem::kSubsystemName, LocalStoreSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void SaveGameSubsystem::shutdownSubsystem()
    {
        _pendingSlotRestore = nullopt; // 씬 흐름이 맡긴 로드를 잊는다 — 기다리던 세이브(와 그 완료 함수)도 잊는다
    }

    void SaveGameSubsystem::notifySceneBroken( SerializePurpose purpose )
    {
        SW_LOG_ERROR_ID( "SaveGameSubsystem.RestoreBrokeScene", "The restore failed after the scene was cleared - saving is blocked until a restore succeeds or the scene is reopened" );
        _brokenRestoreBlock = _saveBlockList.block( "restore.broken" );
        // 세이브 불러오기(슬롯 · 자동 저장)는 씬을 디스크에서 다시 연다 — 핫 리로드 스냅샷은 저장하지 않은 편집이 든 씬이라 다시 열지 않고 막기만 둔다.
        if ( purpose == SerializePurpose::SaveGame )
            reopenBrokenScene();
    }

    void SaveGameSubsystem::notifySceneRestored()
    {
        _brokenRestoreBlock.reset();
    }

    bool SaveGameSubsystem::isSaveBlocked() const
    {
        return _saveBlockList.isBlocked();
    }

    void SaveGameSubsystem::reopenBrokenScene()
    {
        const string scenePath = GameStateSnapshot::findActiveSceneID();
        if ( scenePath.empty() )
        {
            SW_LOG_ERROR_ID( "SaveGameSubsystem.BrokenSceneNotReopened", "The broken scene has no source to reopen - saving stays blocked until a restore succeeds" );
            return;
        }
        // 미니게임 안이면 칸 스택을 둔 채 다시 연다 — 같은 미니게임의 맵이다.
        // 이 불러오기를 잇는 이동이다 — 게임 이동으로 맡기면 열려 있는 그 이동이 막는다.
        if ( _gameScope.get<MinigameSubsystem>().requestScene( scenePath, SW_DELEGATE_METHOD( GameSceneSubsystem::SceneLoadedFunction, &SaveGameSubsystem::onBrokenSceneReopened, this ),
                                                               _gameScope.get<GameSceneSubsystem>().beginSessionTravel() ) == false )
            SW_LOG_ERROR_ID( "SaveGameSubsystem.BrokenSceneNotRequested", "The broken scene '%#' could not be requested again - saving stays blocked until a restore succeeds", scenePath.c_str() );
    }

    void SaveGameSubsystem::onBrokenSceneReopened( Scene* pScene )
    {
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "SaveGameSubsystem.BrokenSceneReopenFailed", "Reopening the broken scene failed - saving stays blocked until a restore succeeds" );
            return;
        }
        _brokenRestoreBlock.reset(); // 디스크에서 다시 선 씬이다 — 일부만 선 씬이 아니다
        SW_LOG_INFO_ID( "SaveGameSubsystem.BrokenSceneReopened", "The broken scene '%#' was reopened - saving is allowed again", pScene->getSourcePath().c_str() );
    }

    bool SaveGameSubsystem::tryResolveSlot( string_view slot, string& outSlot ) const
    {
        const string& defaultSaveSlot = _settings._defaultSaveSlot;
        if ( slot.empty() && defaultSaveSlot.empty() )
        {
            SW_LOG_ERROR_ID( "SaveGameSubsystem.NoSaveSlotGiven", "No save slot was given and GameSettings has no defaultSaveSlot - nothing is saved or loaded" );
            return false;
        }
        // 세이브는 로컬 저장 슬롯이다 - 자리(사용자 데이터 폴더)는 `LocalStoreSubsystem` 가 정하고 여기는 이름만 고른다(언리얼 `SaveGameToSlot` 의 슬롯 이름).
        const string_view chosenSlot = slot.empty() ? string_view( defaultSaveSlot ) : slot;
        if ( ILocalStore::isValidSlotName( chosenSlot ) == false )
        {
            SW_LOG_ERROR_ID( "SaveGameSubsystem.SaveSlotBreaksSlot", "Save slot '%#' breaks the slot name rule ([0-9a-z_.-], at most one '/' group, 64 characters)", chosenSlot );
            return false;
        }
        outSlot = string( chosenSlot );
        return true;
    }

    void SaveGameSubsystem::holdSlotRequest( Subscription request )
    {
        (void)VectorUtil::removeIf( _listSlotRequest, []( const Subscription& held )
        { return held.isActive() == false; } );
        _listSlotRequest.push_back( std::move( request ) );
    }

    bool SaveGameSubsystem::save( string_view slot )
    {
        string slotName;
        if ( tryResolveSlot( slot, slotName ) == false )
            return false;
        vector<uint8> snapshotBytes;
        if ( _owner.captureSnapshot( SerializePurpose::SaveGame, snapshotBytes ) == false )
        {
            SaveGameSubsystemInternal::sendSavedEvent( slotName, false );
            return false;
        }
        LocalStoreWriteParams params{}; // 판은 바이트(스냅샷 봉투)의 머리에 있다 — 그릇에 또 적지 않는다
        params._seal = LocalStoreSubsystem::kGameSaveSeal;
        holdSlotRequest( _gameScope.get<LocalStoreSubsystem>().submitWrite( slotName, std::move( snapshotBytes ), params,
                                                                            SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &SaveGameSubsystem::onSlotWritten, this ) ) );
        return true;
    }

    void SaveGameSubsystem::onSlotWritten( const LocalStoreCompletion& completion )
    {
        if ( completion._result != LocalStoreResult::Ok )
            SW_LOG_ERROR_ID( "SaveGameSubsystem.SaveSlotCouldNot", "Save slot '%#' could not be written (local store result %#)", completion._slot.c_str(), static_cast<int32>( completion._result ) );
        else
            ++_writtenSlotCount;
        SaveGameSubsystemInternal::sendSavedEvent( completion._slot, completion._result == LocalStoreResult::Ok );
    }

    void SaveGameSubsystem::updatePlayTime( GameSeconds deltaTime )
    {
        const GameSceneSubsystem& sceneFlow = _gameScope.get<GameSceneSubsystem>();
        if ( sceneFlow.isOnTitleScene() == false && sceneFlow.hasPendingSceneLoad() == false )
            _playTime += static_cast<float64>( deltaTime.count() );
    }

    bool SaveGameSubsystem::load( string_view slot, const AppliedFunction& onApplied )
    {
        string slotName;
        if ( tryResolveSlot( slot, slotName ) == false || SaveGameSubsystemInternal::isRestoreRefused( slotName ) )
            return false;
        const uint32 sessionTravel = _gameScope.get<GameSceneSubsystem>().beginSessionTravel();
        // 델리게이트를 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 한 묶음을 공유한다.
        struct SlotReadRequest
        {
            AppliedFunction _onApplied;
            uint32          _sessionTravel;
        };
        const shared_ptr<const SlotReadRequest> pRequest = make_shared<const SlotReadRequest>( SlotReadRequest{ onApplied, sessionTravel } );
        holdSlotRequest( _gameScope.get<LocalStoreSubsystem>().submitRead( slotName, LocalStoreSubsystem::kGameSaveSeal, SW_DELEGATE_LAMBDA( LocalStoreSubsystem::CompletionFunction, [this, pRequest]( const LocalStoreCompletion& completion )
        { onSlotRead( completion, pRequest->_onApplied, pRequest->_sessionTravel ); } ) ) );
        return true;
    }

    void SaveGameSubsystem::onSlotRead( const LocalStoreCompletion& completion, const AppliedFunction& onApplied, uint32 sessionTravel )
    {
        if ( completion._result != LocalStoreResult::Ok )
        {
            SW_LOG_ERROR_ID( "SaveGameSubsystem.SaveSlotCouldNot2", "Save slot '%#' could not be read (local store result %#)", completion._slot.c_str(), static_cast<int32>( completion._result ) );
            publishSlotLoaded( completion._slot, false, onApplied, sessionTravel );
            return;
        }
        applySlot( completion._slot, completion._bytes, onApplied, sessionTravel );
    }

    void SaveGameSubsystem::applySlot( const string& slot, vector<uint8> bytes, const AppliedFunction& onApplied, uint32 sessionTravel )
    {
        GameSceneSubsystem& sceneFlow = _gameScope.get<GameSceneSubsystem>();
        if ( sceneFlow.isSessionTravelCurrent( sessionTravel ) == false )
        {
            SW_LOG_INFO_ID( "SaveGameSubsystem.LoadSuperseded", "Save slot '%#' is not applied - the player chose to go somewhere else after it", slot.c_str() );
            publishSlotLoaded( slot, false, onApplied, sessionTravel );
            return;
        }
        if ( SaveGameSubsystemInternal::isRestoreRefused( slot ) || GameStateSnapshot::upgradeEnvelope( bytes ) == false )
        {
            publishSlotLoaded( slot, false, onApplied, sessionTravel ); // 까닭은 검사 · 판 올림이 남겼다
            return;
        }
        // 머리만 읽어 찍은 씬과 미니게임을 본다. 같은 씬 · 같은 미니게임(또는 씬 없이 찍은 세이브)이면 바로 적용하고, 아니면 그 미니게임을 켜고 그 씬을 연 뒤 적용한다 —
        // 언리얼 게임이 세이브의 맵 이름으로 `OpenLevel` 한 뒤 적용하는 것과 같다(유니티는 `LoadSceneAsync` 의 완료에서 적용). 미니게임은 URL 로 경험 · 게임 모드를 함께 싣는 자리다.
        // 여기서 한 번만 푼다. 씬이 활성이 된 자리의 함수(`restoreScene`)와 `restoreSlot` 이 푼 것을 그대로 받는다.
        const shared_ptr<SlotContent>           pContent    = make_shared<SlotContent>();
        optional<GameStateSnapshot::SaveHeader> info        = GameStateSnapshot::readSaveHeader( bytes.data(), static_cast<uint32>( bytes.size() ) );
        const bool                              bHeaderRead = info.has_value() && MinigameStack::readSaveState( info->_minigameBytes, pContent->_minigameState ) && WorldSubsystem::readSaveState( info->_worldBytes, pContent->_worldState );
        if ( bHeaderRead == false )
        {
            publishSlotLoaded( slot, false, onApplied, sessionTravel ); // 머리가 틀린 까닭은 읽기가 남겼다
            return;
        }
        pContent->_bytes                         = std::move( bytes );
        pContent->_header                        = std::move( *info );
        const string&               savedSceneID = pContent->_header._sceneID;
        vector<MinigameSavedFrame>& listFrame    = pContent->_minigameState._listFrame;
        MinigameSubsystem&          minigameFlow = _gameScope.get<MinigameSubsystem>();
        const bool                  bInMinigame  = minigameFlow.isInSavedMinigame( listFrame );
        // 맡긴 이동이 남았으면 활성 씬은 곧 내려간다 — 거기 풀면 성공을 알린 뒤 씬과 함께 사라진다. 세이브의 씬을 다시 요청해 그 이동을 대신한다.
        // 서버의 월드(잃은 서버의 사본)에도 풀지 않는다 — 복제된 오브젝트가 남고 저장이 막힌 채다. 같은 씬이어도 새로 연다.
        const bool bStaysInScene = bInMinigame && sceneFlow.hasPendingSceneLoad() == false && _owner.isInServerWorld() == false && savedSceneID == GameStateSnapshot::findActiveSceneID();
        if ( savedSceneID.empty() || bStaysInScene )
        {
            const bool bRestored = restoreSlot( slot, *pContent );
            if ( bRestored && bInMinigame )
                minigameFlow.applySavedMinigame( std::move( listFrame ) );
            publishSlotLoaded( slot, bRestored, onApplied, sessionTravel );
            return;
        }
        if ( _pendingSlotRestore.has_value() )
        {
            // 앞 불러오기는 이 불러오기에 물렸다 — 그 씬이 서도 적용하지 않는다.
            const PendingSlotRestore previous = std::move( *_pendingSlotRestore );
            _pendingSlotRestore               = nullopt;
            publishSlotLoaded( previous._slot, false, previous._onApplied, previous._sessionTravel );
        }
        _pendingSlotRestore = PendingSlotRestore{ slot, sessionTravel, false, onApplied };
        // 미니게임 밖의 세이브는 장치 밖 이동이다 — 켜진 미니게임이 있으면 흐름이 비운다.
        const GameSceneSubsystem::SceneLoadedFunction onLoaded = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneLoadedFunction, [this, sessionTravel]( Scene* pScene )
        { onSaveSceneLoaded( pScene, sessionTravel ); } );
        // 봉투는 그 씬이 활성이 된 자리에서 푼다 — 끝 알림에서 풀면 문서 내용이 먼저 시작해 두 번 시작한다(`GameSceneSubsystem::SceneActivatedFunction`).
        const GameSceneSubsystem::SceneActivatedFunction restoreScene = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneActivatedFunction, [this, sessionTravel, pContent]( Scene& /*scene*/, const FrameTimeBudget& budget )
        { return restoreLoadedScene( sessionTravel, *pContent, budget ); } );
        const bool                                       bRequested   = listFrame.empty() ? sceneFlow.requestSceneLoad( savedSceneID, onLoaded, sessionTravel, restoreScene )
                                                                                          : minigameFlow.travelToSavedMinigame( std::move( listFrame ), savedSceneID, onLoaded, sessionTravel, restoreScene );
        if ( bRequested == false )
        {
            SW_LOG_ERROR_ID( "SaveGameSubsystem.SaveSceneNotRequested", "Save slot '%#' was made in scene '%#', which could not be requested - nothing is loaded", slot.c_str(), savedSceneID.c_str() );
            _pendingSlotRestore = nullopt;
            publishSlotLoaded( slot, false, onApplied, sessionTravel );
        }
    }

    bool SaveGameSubsystem::isWaitingForScene( uint32 sessionTravel ) const
    {
        return _pendingSlotRestore.has_value() && _pendingSlotRestore->_sessionTravel == sessionTravel && _gameScope.get<GameSceneSubsystem>().isSessionTravelCurrent( sessionTravel );
    }

    bool SaveGameSubsystem::restoreLoadedScene( uint32 sessionTravel, SlotContent& content, const FrameTimeBudget& budget )
    {
        // 하던 복원을 먼저 잇는다 — 나누는 사이 뒤 불러오기 · 이동에 물렸어도 반쯤 선 씬으로 두지 않고 끝까지 세운다.
        StateRestoreProgress progress = _owner.advanceRestore( budget );
        if ( progress == StateRestoreProgress::None )
        {
            // 종료가 거뒀거나 뒤 불러오기 · 이동에 물렸으면 풀지 않는다(끝 알림이 실패로 알린다).
            if ( isWaitingForScene( sessionTravel ) == false )
                return true;
            _awayTime = Duration::zero();
            // 씬을 여는 사이 세션이 열렸을 수 있다.
            if ( SaveGameSubsystemInternal::isRestoreRefused( _pendingSlotRestore->_slot ) )
                return true;
            _owner.beginRestore( SerializePurpose::SaveGame, content._bytes );
            progress = _owner.advanceRestore( budget );
        }
        if ( progress == StateRestoreProgress::InProgress )
            return false;
        // 물렸으면 이 세이브의 플레이 시간 · 결과를 받지 않는다 — 뒤에 고른 진행(타이틀 · 시작)이 이미 자기 것으로 바꿨다.
        if ( progress == StateRestoreProgress::Restored && isWaitingForScene( sessionTravel ) )
        {
            acceptRestoredSlot( content );
            _pendingSlotRestore->_bRestored = true;
        }
        return true;
    }

    void SaveGameSubsystem::onSaveSceneLoaded( Scene* pScene, uint32 sessionTravel )
    {
        if ( _pendingSlotRestore.has_value() == false || _pendingSlotRestore->_sessionTravel != sessionTravel )
            return; // 종료가 거뒀거나 뒤 불러오기가 물렸다(물릴 때 알렸다)
        const PendingSlotRestore pending = std::move( *_pendingSlotRestore );
        _pendingSlotRestore              = nullopt;
        const bool bCurrent              = _gameScope.get<GameSceneSubsystem>().isSessionTravelCurrent( sessionTravel );
        if ( pScene == nullptr && bCurrent )
            SW_LOG_ERROR_ID( "SaveGameSubsystem.SaveSceneNotOpened", "The scene of save slot '%#' did not open (failed or replaced by a later request) - nothing is loaded", pending._slot.c_str() );
        // 봉투는 그 씬이 활성이 된 자리에서 이미 풀었다(`restoreLoadedScene`).
        const bool bLoaded = pScene != nullptr && bCurrent && pending._bRestored;
        publishSlotLoaded( pending._slot, bLoaded, pending._onApplied, sessionTravel );
    }

    bool SaveGameSubsystem::restoreSlot( const string& slot, SlotContent& content )
    {
        _awayTime = Duration::zero();
        if ( SaveGameSubsystemInternal::isRestoreRefused( slot ) || _owner.restoreSnapshot( SerializePurpose::SaveGame, content._bytes, nullptr ) == false )
            return false;
        acceptRestoredSlot( content );
        return true;
    }

    void SaveGameSubsystem::acceptRestoredSlot( SlotContent& content )
    {
        _playTime = content._header._playTime;
        _awayTime = content._header.computeAwayTime( DeterministicRunUtil::nowUnixMilliseconds() );
        // 넘기지 못한 결과도 이 세이브의 것이 된다 — 앞 진행이 번 것은 버린다.
        _gameScope.get<MinigameSubsystem>().setPendingResults( std::move( content._minigameState._listResult ) );
        if ( WorldSubsystem* const pWorlds = _gameScope.find<WorldSubsystem>() ) // 월드 흐름을 걸지 않은 범위(테스트)는 받을 곳이 없다
            pWorlds->applySavedState( std::move( content._worldState ) );
    }

    void SaveGameSubsystem::publishSlotLoaded( const string& slot, bool bLoaded, const AppliedFunction& onApplied, uint32 sessionTravel )
    {
        if ( bLoaded )
        {
            ++_loadedSlotCount;
            if ( AutosaveController* const pAutosave = GameInstanceSubsystem::findSubsystem<AutosaveController>() )
                pAutosave->resetProgress(); // 앞 진행의 체크포인트 · 요청으로 되돌린 진행을 저장하지 않는다(자동 저장 되돌리기는 아래 완료가 제 슬롯의 것으로 잇는다)
        }
        GameSceneSubsystem& sceneFlow = _gameScope.get<GameSceneSubsystem>();
        SaveGameLoadedEvent event{};
        event._slot        = slot;
        event._bSuccess    = bLoaded;
        event._bSuperseded = bLoaded == false && sceneFlow.isSessionTravelCurrent( sessionTravel ) == false;
        event._awayTime    = bLoaded ? _awayTime : Duration::zero();
        sceneFlow.endSessionTravel( sessionTravel );
        GameEventUtil::send( event );
        if ( onApplied.isBound() )
            onApplied( bLoaded );
    }
} // namespace sw
