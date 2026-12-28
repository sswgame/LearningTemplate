#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/IPlayerNotificationSink.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct AutosaveControllerInternal
        {
            static constexpr StateFormatDesc kInfoFormat{ "ASAV" };
            static constexpr const utf8*     kInfoExtension = ".info";

            /** @brief 자동 저장 까닭 하나의 성질입니다. 까닭을 더하면 표의 한 줄만 더한다. */
            struct TriggerRow
            {
                int32 _priority; ///< 같은 때 겹치면 큰 쪽이 남는다
                bool ( *_pIsEnabled )( const AutosaveRules& rules );
            };

            static bool isAlwaysEnabled( const AutosaveRules& /*rules*/ ) { return true; }
            static bool isIntervalEnabled( const AutosaveRules& rules ) { return rules._interval > Duration::zero(); }
            static bool isAreaChangeEnabled( const AutosaveRules& rules ) { return rules._bOnAreaChange == SW_TRUE; }
            static bool isCheckpointEnabled( const AutosaveRules& rules ) { return rules._bOnCheckpoint == SW_TRUE; }
            static bool isBeforeBossEnabled( const AutosaveRules& rules ) { return rules._bOnBeforeBoss == SW_TRUE; }
            static bool isQuitEnabled( const AutosaveRules& rules ) { return rules._bOnQuit == SW_TRUE; }

            static const TriggerRow& getTriggerRow( AutosaveTrigger trigger )
            {
                static constexpr auto kRows = EnumArray<AutosaveTrigger, TriggerRow>::makeKeyed( {
                    {   AutosaveTrigger::Interval,   { 0, &isIntervalEnabled }},
                    {AutosaveTrigger::AreaChanged, { 1, &isAreaChangeEnabled }},
                    { AutosaveTrigger::Checkpoint, { 3, &isCheckpointEnabled }},
                    { AutosaveTrigger::BeforeBoss, { 2, &isBeforeBossEnabled }},
                    {       AutosaveTrigger::Quit,       { 5, &isQuitEnabled }},
                    {     AutosaveTrigger::Manual,     { 4, &isAlwaysEnabled }},
                } );
                return kRows[trigger];
            }
        };
    } // namespace

    AutosaveRules::AutosaveRules()
        : _bOnAreaChange{ SW_TRUE }
        , _bOnCheckpoint{ SW_TRUE }
        , _bOnBeforeBoss{ SW_TRUE }
        , _bOnQuit{ SW_TRUE }
    {
    }

    // ------------------------------------------------------------------------------
    // 정책 수치
    // ------------------------------------------------------------------------------
    bool AutosaveRules::loadFromAsset( const AssetID& assetID )
    {
        return GameDataXML::loadFromAsset( *this, &AutosaveRules::loadRoot, assetID, "Autosave" );
    }

    bool AutosaveRules::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return GameDataXML::loadFromDetachedText( *this, &AutosaveRules::loadRoot, xmlText, sourceName, "Autosave" );
    }

    bool AutosaveRules::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 적지 않은 칸은 생성자의 초기값이다. 깨진 값 · 범위 밖 값(슬롯 1..64 등)은 읽기 실패다 — PROPERTY 가 본다.
        const string previousGroup = _group;
        bool         bValid        = root.overlayProperties( *this, context );
        // 자리(폴더)는 로컬 저장소가 정한다 - 데이터는 슬롯 그룹 이름만 적는다(경로 · `..` 는 슬롯 이름 규칙에 걸린다).
        StringBuilder<constant::buffer::kMax128> groupPrefix;
        groupPrefix.appendFormat( "%#/", _group );
        if ( ILocalStore::isValidGroupPrefix( groupPrefix.view() ) == false )
        {
            context.addError( "Autosave.AutosaveGroupMustOne", "Autosave group '%#' must be one local store slot group ([0-9a-z_.-], not starting with '.')", _group );
            _group = previousGroup; // 틀린 그룹은 쓰지 않는다
            bValid = false;
        }
        return bValid;
    }

    string AutosaveRules::makeSlotName( int32 slot ) const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "%#/%#%#", _group, _prefix, slot );
        return resultBuilder.toString();
    }

    string AutosaveRules::makeInfoSlotName( int32 slot ) const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "%#/%#%#%#", _group, _prefix, slot, AutosaveControllerInternal::kInfoExtension );
        return resultBuilder.toString();
    }

    // ------------------------------------------------------------------------------
    // 관리자
    // ------------------------------------------------------------------------------
    AutosaveController::AutosaveController()
        : _settings{}
        , _onSave{}
        , _onLoad{}
        , _pStore{ nullptr }
        , _pSaveBlockList{ nullptr }
        , _slots{}
        , _savingSlot{}
        , _pendingLabel{}
        , _lastCheckpointID{}
        , _restoringCheckpointID{}
        , _restoringSlot{}
        , _clock{ 0.0 }
        , _lastSaveTime{ -1.0 }
        , _intervalTimer{}
        , _nextSequence{ 1 }
        , _saveCount{ 0 }
        , _scanPendingCount{ 0 }
        , _pendingTrigger{ AutosaveTrigger::Manual }
        , _bPending{ SW_FALSE }
        , _bSaving{ SW_FALSE }
        , _scanRequests{}
        , _saveRequest{}
        , _infoRequest{}
    {
    }

    bool AutosaveController::initialize( const AutosaveRules& settings, LocalStoreSubsystem& store, const SaveBlockList& saveBlockList, const SaveDelegate& onSave, const LoadDelegate& onLoad )
    {
        const bool bRangesValid = PropertyConstraints::isWithinDeclaredRanges( *AutosaveRules::StaticType(), ObjectAddress{ &settings } ); // AutosaveRules 의 PROPERTY( Min · Max )
        // 가장 긴 이름(마지막 슬롯의 기록)이 규칙을 지키면 모든 슬롯 이름이 지킨다.
        const bool bNamesValid = bRangesValid && ILocalStore::isValidSlotName( settings.makeInfoSlotName( settings._slotCount - 1 ) );
        if ( bNamesValid == false )
        {
            SW_LOG_ERROR_ID( "Autosave.AutosaveControllerRefusedSettingsSlots", "AutosaveController: refused settings - slots %#, interval %# and minimumGap %# (PROPERTY ranges of AutosaveRules), slot names '%#' (local store slot name rule)",
                             settings._slotCount, settings._interval.toSeconds(), settings._minimumGap.toSeconds(), settings.makeInfoSlotName( 0 ).c_str() );
            return false;
        }
        _settings              = settings;
        _pStore                = &store;
        _pSaveBlockList        = &saveBlockList;
        _onSave                = onSave;
        _onLoad                = onLoad;
        _pendingLabel          = hashed_string{};
        _lastCheckpointID      = hashed_string{};
        _restoringCheckpointID = hashed_string{};
        _restoringSlot.clear();
        _clock        = 0.0;
        _lastSaveTime = -1.0;
        _intervalTimer.start( _settings._interval );
        _saveCount = 0;
        _bPending  = SW_FALSE;
        _bSaving   = SW_FALSE;
        // 앞 초기화가 맡긴 요청은 잊는다(구독을 놓으면 콜백이 불리지 않는다).
        _saveRequest = Subscription{};
        _infoRequest = Subscription{};
        // 슬롯 기록은 첫 프레임이 읽는다(`update`) — 편집 중인 에디터는 게임 프레임이 돌지 않아 여기서 맡기면 완료가 영영 안 넘어오고 시나리오가 자리를 잡지 못했다.
        _slots.assign( static_cast<size_t>( _settings._slotCount ), AutosaveSlotRecord{} );
        _scanRequests.clear();
        _scanPendingCount = _settings._slotCount;
        return true;
    }

    void AutosaveController::update( GameSeconds deltaTime )
    {
        if ( isScanning() && _scanRequests.empty() )
            scanSlots();
        if ( deltaTime > GameSeconds{} )
        {
            _clock += static_cast<float64>( deltaTime.count() );
            if ( _settings._interval > Duration::zero() && _intervalTimer.updateRepeat( deltaTime, _settings._interval, true ) )
                requestSave( AutosaveTrigger::Interval );
        }
        // 슬롯 기록을 읽는 중이면 다음 슬롯을 모르고, 맡긴 저장이 끝나기 전이면 가장 새 슬롯이 아직 바뀌지 않았다 - 기다린다.
        // 되돌리는 중이면 지금 진행은 곧 버려진다 — 저장하면 되돌린 슬롯보다 새것으로 남는다.
        const bool bNothingToSaveNow = _bPending == SW_FALSE || isBlocked() || isBusy();
        if ( bNothingToSaveNow )
            return;
        // 최소 간격 — 지역을 빠르게 오가도 저장이 줄지어 서지 않는다. 체크포인트 · 보스 앞은 간격을 지키되 기다렸다 저장한다(버리지 않는다).
        const bool bTooSoon = _lastSaveTime >= 0.0 && _clock - _lastSaveTime < _settings._minimumGap.toSeconds();
        if ( bTooSoon )
            return;
        const AutosaveTrigger trigger = _pendingTrigger;
        const hashed_string   label   = _pendingLabel;
        _bPending                     = SW_FALSE;
        _pendingLabel                 = hashed_string{};
        if ( performSave( trigger, label ) == false )
            SW_LOG_WARNING_ID( "Autosave.AutosaveFailedPreviousSlots", "Autosave (%#) failed - the previous slots are kept", getEnumName( trigger ) );
    }

    void AutosaveController::requestSave( AutosaveTrigger trigger, const hashed_string& label )
    {
        if ( isTriggerEnabled( trigger ) == false )
            return;
        // 쌓인 요청은 하나다. 더 중요한 까닭이 칸 기록에 남는다(같으면 나중 이름).
        if ( _bPending == SW_TRUE && getTriggerPriority( trigger ) < getTriggerPriority( _pendingTrigger ) )
            return;
        _pendingTrigger = trigger;
        _pendingLabel   = label;
        _bPending       = SW_TRUE;
    }

    void AutosaveController::reachCheckpoint( const hashed_string& checkpointID )
    {
        if ( checkpointID.empty() || checkpointID == _lastCheckpointID )
            return;
        _lastCheckpointID = checkpointID;
        requestSave( AutosaveTrigger::Checkpoint, checkpointID );
    }

    bool AutosaveController::notifyQuit()
    {
        if ( _settings._bOnQuit == SW_FALSE || isBusy() )
            return false;
        // 종료는 기다릴 수 없다 — 막혀 있으면(씬 전환 · 연출 · 깨진 복원) 쓰지 않고 마지막 좋은 슬롯을 남긴다.
        if ( isBlocked() )
        {
            SW_LOG_INFO_ID( "Autosave.QuitSaveSkippedBlocked", "Quit autosave skipped - saving is blocked ('%#'), the latest slot is kept", _pSaveBlockList->findBlockReason()->c_str() );
            return false;
        }
        _bPending = SW_FALSE;
        return performSave( AutosaveTrigger::Quit, hashed_string{} );
    }

    bool AutosaveController::saveNow( AutosaveTrigger trigger, const hashed_string& label )
    {
        if ( isBlocked() || isBusy() )
            return false;
        _bPending = SW_FALSE;
        return performSave( trigger, label );
    }

    bool AutosaveController::isBlocked() const
    {
        return _pSaveBlockList != nullptr && _pSaveBlockList->isBlocked(); // 초기화 전에는 저장할 델리게이트도 없다
    }

    bool AutosaveController::restoreLatest()
    {
        return submitRestore( findLatestSlot(), false );
    }

    bool AutosaveController::restoreCheckpoint()
    {
        return submitRestore( findLatestSlot( AutosaveTrigger::Checkpoint ), true );
    }

    bool AutosaveController::submitRestore( const AutosaveSlotRecord* pSlot, bool bCheckpoint )
    {
        const bool bCanLoad = pSlot != nullptr && _onLoad.isBound();
        const bool bBusy    = bCanLoad && ( isScanning() || isRestoring() );
        if ( bCanLoad == false || bBusy )
            return false;
        // 적용은 게임이 씬을 옮긴 뒤일 수 있다(감사 G-7) — 체크포인트 표시는 완료에서 한다. 완료가 이 안에서 올 수도 있어 먼저 적는다.
        _restoringCheckpointID = bCheckpoint ? pSlot->_label : hashed_string{};
        _restoringSlot         = pSlot->_slotName;
        if ( _onLoad( pSlot->_slotName, SW_DELEGATE_METHOD( RestoreCompletedFunction, &AutosaveController::onRestoreCompleted, this ) ) )
            return true;
        _restoringCheckpointID = hashed_string{};
        _restoringSlot.clear();
        return false;
    }

    void AutosaveController::onRestoreCompleted( bool bRestored )
    {
        if ( _restoringSlot.empty() )
            return; // 다시 초기화해 잊은 되돌리기다
        const hashed_string checkpointID = _restoringCheckpointID;
        const string        slot         = std::move( _restoringSlot );
        _restoringCheckpointID           = hashed_string{};
        _restoringSlot.clear();
        if ( bRestored == false )
        {
            SW_LOG_WARNING_ID( "Autosave.AutosaveSlotReadBut", "Autosave slot %# could not be restored", slot.c_str() );
            return;
        }
        resetProgress();
        _lastCheckpointID = checkpointID; // 되돌린 체크포인트에 다시 서도 저장하지 않는다(체크포인트 되돌리기가 아니면 비었다)
    }

    void AutosaveController::resetProgress()
    {
        _lastCheckpointID = hashed_string{};
        _pendingLabel     = hashed_string{};
        _bPending         = SW_FALSE;
        _intervalTimer.start( _settings._interval );
        _lastSaveTime = -1.0; // 최소 간격은 이 진행의 저장끼리 잰다
    }

    void AutosaveController::beginNewGame()
    {
        resetProgress();
        _restoringCheckpointID = hashed_string{};
        _restoringSlot.clear();
    }

    void AutosaveController::collectSlots( vector<AutosaveSlotRecord>& outSlots ) const
    {
        outSlots.clear();
        for ( const AutosaveSlotRecord& slot : _slots )
        {
            if ( slot._sequence != 0 )
                outSlots.push_back( slot );
        }
        VectorUtil::sort( outSlots, Descending<&AutosaveSlotRecord::_sequence>{} );
    }

    const AutosaveSlotRecord* AutosaveController::findLatestSlot( optional<AutosaveTrigger> trigger ) const
    {
        const AutosaveSlotRecord* pLatest = nullptr;
        for ( const AutosaveSlotRecord& slot : _slots )
        {
            const bool bOfTrigger = slot._sequence != 0 && ( trigger.has_value() == false || slot._trigger == *trigger );
            const bool bNewer     = pLatest == nullptr || slot._sequence > pLatest->_sequence;
            if ( bOfTrigger && bNewer )
                pLatest = &slot;
        }
        return pLatest;
    }

    bool AutosaveController::isBusy() const
    {
        return _bSaving == SW_TRUE || isScanning() || isSaving() || isRestoring();
    }

    bool AutosaveController::isTriggerEnabled( AutosaveTrigger trigger ) const
    {
        return AutosaveControllerInternal::getTriggerRow( trigger )._pIsEnabled( _settings );
    }

    int32 AutosaveController::getTriggerPriority( AutosaveTrigger trigger )
    {
        return AutosaveControllerInternal::getTriggerRow( trigger )._priority;
    }

    bool AutosaveController::saveCaptured( AutosaveTrigger trigger, const hashed_string& label, SaveEnvelope&& envelope )
    {
        if ( isBlocked() || isBusy() )
            return false;
        _bPending = SW_FALSE;
        return submitSave( trigger, label, std::move( envelope._bytes ), envelope._playTime );
    }

    bool AutosaveController::isStoreReady() const
    {
        return _pStore != nullptr && _slots.empty() == false;
    }

    bool AutosaveController::performSave( AutosaveTrigger trigger, const hashed_string& label )
    {
        if ( isStoreReady() == false || _onSave.isBound() == false )
            return false;
        vector<uint8> stateBytes;
        float64       playTime = 0.0;
        _bSaving               = SW_TRUE;
        const bool bCaptured   = _onSave( stateBytes, playTime );
        _bSaving               = SW_FALSE;
        return bCaptured && submitSave( trigger, label, std::move( stateBytes ), playTime );
    }

    bool AutosaveController::submitSave( AutosaveTrigger trigger, const hashed_string& label, vector<uint8>&& stateBytes, float64 playTime )
    {
        if ( isStoreReady() == false )
            return false;
        // 가장 새 칸의 다음 칸 — 가장 새 칸은 건드리지 않는다(저장 도중 꺼져도 남는다).
        const AutosaveSlotRecord* pLatest = findLatestSlot();
        const int32               slot    = pLatest != nullptr ? ( pLatest->_slot + 1 ) % _settings._slotCount : 0;
        AutosaveSlotRecord        info{};
        info._slotName = _settings.makeSlotName( slot );
        info._label    = label;
        info._sequence = _nextSequence;
        info._slot     = slot;
        info._trigger  = trigger;
        info._playTime = playTime;

        vector<uint8> infoBytes;
        if ( writeSlotInfo( info, infoBytes ) == false )
            return false;

        LocalStoreWriteParams stateParams{};
        LocalStoreWriteParams infoParams{};
        stateParams._seal = LocalStoreSubsystem::kGameSaveSeal;
        infoParams._seal  = LocalStoreSubsystem::kGameSaveSeal;
        _savingSlot       = info;
        // 기록은 상태 바로 뒤에 맡긴다 - 저장소는 맡은 순서로 쓰므로, 끝낼 때 맡긴 종료 저장도 기록까지 남는다(완료를 기다렸다 맡기면 저장소가 닫힌 뒤가 된다).
        _saveRequest = _pStore->submitWrite( info._slotName, std::move( stateBytes ), stateParams, SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &AutosaveController::onSlotWritten, this ) );
        _infoRequest = _pStore->submitWrite( _settings.makeInfoSlotName( slot ), std::move( infoBytes ), infoParams,
                                             SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &AutosaveController::onInfoWritten, this ) );
        return true;
    }

    void AutosaveController::onSlotWritten( const LocalStoreCompletion& completion )
    {
        const AutosaveSlotRecord& info = _savingSlot;
        if ( completion._result != LocalStoreResult::Ok )
        {
            // 상태 슬롯은 원자 쓰기라 옛 상태가 남았는데 기록은 새 순번으로 쓰였을 수 있다 - 기록을 지워 그 칸을 빈 칸으로 둔다(옛 상태를 새것으로 되돌리지 않는다).
            SW_LOG_WARNING_ID( "Autosave.WriteFailed", "Autosave (%#) to %# failed (local store result %#) - the previous slots are kept", getEnumName( info._trigger ), completion._slot.c_str(),
                               static_cast<int32>( completion._result ) );
            _slots[static_cast<size_t>( info._slot )] = AutosaveSlotRecord{};
            _infoRequest                              = _pStore->submitErase( _settings.makeInfoSlotName( info._slot ), SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &AutosaveController::onInfoWritten, this ) );
            return;
        }
        _slots[static_cast<size_t>( info._slot )] = info;
        _nextSequence                             = MathUtil::max( _nextSequence, info._sequence + 1 );
        ++_saveCount;
        _lastSaveTime = _clock;
        _intervalTimer.start( _settings._interval ); // 간격은 마지막 저장부터 다시 잰다
        SW_LOG_INFO_ID( "Autosave.Autosaved", "Autosaved (%#%#%#) to %#", getEnumName( info._trigger ), info._label.empty() ? "" : " ", info._label.c_str(), info._slotName.c_str() );
        // 플레이어에게 알린다(UI 가 없는 서버 · 테스트는 건너뛴다) — 같은 알림이 떠 있으면 센다.
        if ( IPlayerNotificationSink* const pNotifications = game::findSubsystem<IPlayerNotificationSink>() )
            pNotifications->postNotification( SW_LOCALIZED_MESSAGE( "Notification", "GameSaved" ).str(), Duration::fromSeconds( 3 ), PlayerNotificationType::Info );
    }

    void AutosaveController::onInfoWritten( const LocalStoreCompletion& completion )
    {
        // 기록이 없는(또는 옛) 칸은 다음 실행의 목록에서 빈 칸이나 옛것으로 남을 뿐 새 저장을 가리지 않는다.
        const bool bErasedMissing = completion._operation == LocalStoreOperation::Erase && completion._result == LocalStoreResult::NotFound;
        if ( completion._result != LocalStoreResult::Ok && bErasedMissing == false )
            SW_LOG_WARNING_ID( "Autosave.AutosaveSlotInfoCould", "Autosave slot info %# could not be updated (local store result %#)", completion._slot.c_str(), static_cast<int32>( completion._result ) );
    }

    void AutosaveController::scanSlots()
    {
        _slots.assign( static_cast<size_t>( _settings._slotCount ), AutosaveSlotRecord{} );
        _nextSequence = 1;
        _scanRequests.clear();
        _scanPendingCount = _settings._slotCount;
        for ( int32 slot = 0; slot < _settings._slotCount; ++slot )
        {
            _scanRequests.push_back( _pStore->submitRead( _settings.makeInfoSlotName( slot ), LocalStoreSubsystem::kGameSaveSeal, SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &AutosaveController::onInfoRead, this ) ) );
        }
    }

    void AutosaveController::onInfoRead( const LocalStoreCompletion& completion )
    {
        --_scanPendingCount;
        if ( _scanPendingCount == 0 )
            _scanRequests.clear();
        if ( completion._result == LocalStoreResult::NotFound )
            return; // 아직 쓴 적 없는 칸
        int32 slot = 0;
        while ( slot < _settings._slotCount && _settings.makeInfoSlotName( slot ) != completion._slot )
        {
            ++slot;
        }
        AutosaveSlotRecord info{};
        const bool         bRead = completion._result == LocalStoreResult::Ok && slot < _settings._slotCount &&
                                   readSlotInfo( completion._bytes, info );
        if ( bRead == false )
        {
            SW_LOG_WARNING_ID( "Autosave.AutosaveSlotInfoCould2", "Autosave slot info %# could not be read (local store result %#) - that slot is treated as empty", completion._slot.c_str(),
                               static_cast<int32>( completion._result ) );
            return;
        }
        info._slotName                      = _settings.makeSlotName( slot );
        info._slot                          = slot;
        _slots[static_cast<size_t>( slot )] = info;
        _nextSequence                       = MathUtil::max( _nextSequence, info._sequence + 1 );
    }

    bool AutosaveController::writeSlotInfo( const AutosaveSlotRecord& info, vector<uint8>& outBytes )
    {
        Archive archive;
        archive.writeFormatHeader( AutosaveControllerInternal::kInfoFormat );
        archive << info._sequence;
        archive << info._playTime;
        archive << static_cast<uint8>( info._trigger );
        StateIO::writeName( archive, info._label );
        if ( archive.isError() )
            return false;
        outBytes.assign( archive.getData(), archive.getData() + archive.getSize() );
        return true;
    }

    bool AutosaveController::readSlotInfo( const vector<uint8>& bytes, AutosaveSlotRecord& outInfo )
    {
        Archive archive( bytes.data(), bytes.size() );
        if ( archive.validateFormatHeader( AutosaveControllerInternal::kInfoFormat ).has_value() == false ) // 부르는 쪽이 칸 이름과 함께 알린다
            return false;
        uint8 trigger = 0;
        archive >> outInfo._sequence;
        archive >> outInfo._playTime;
        archive >> trigger;
        const bool bInvalidSlotInfo = StateIO::readName( archive, outInfo._label ) == false || archive.isError() || trigger >= static_cast<uint8>( AutosaveTrigger::Count ) ||
                                      outInfo._sequence == 0;
        if ( bInvalidSlotInfo )
            return false;
        outInfo._trigger = static_cast<AutosaveTrigger>( trigger );
        return true;
    }
} // namespace sw
