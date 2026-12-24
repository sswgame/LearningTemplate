#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    IntentTrackControllerComponent::IntentTrackControllerComponent( GameObject& owner )
        : ControllerComponent{ owner }
        , _listIntent{}
        , _returnController{}
        , _cursor{ 0 }
        , _bReleaseWhenDone{ SW_FALSE }
        , _bReturnPending{ SW_FALSE }
    {
    }

    void IntentTrackControllerComponent::onBeginPlay()
    {
        ControllerComponent::onBeginPlay();
        if ( _trackFile.isSet() == false )
            return;
        const PawnComponent* pPawn     = findPawn();
        const hashed_string  trackName = _trackName.empty() == false ? _trackName : ( pPawn != nullptr ? pPawn->getOwnerName() : hashed_string{} );
        ControlIntentHistory history;
        const expected<void> loaded = history.loadFromAsset( AssetID{ _trackFile.get() } );
        if ( loaded.has_value() == false ) // 씬 데이터의 칸은 에셋이다(작업 폴더 기준 디스크 경로가 아니다)
        {
            SW_LOG_ERROR_ID( "IntentTrackControllerComponent.IntentTrackControllerCould", "Intent track controller could not load %#", loaded.error() );
            return;
        }
        if ( loadTrack( history, trackName ) == false )
            SW_LOG_ERROR_ID( "IntentTrackControllerComponent.IntentRecordingNoComplete", "Intent recording '%#' has no complete track for pawn '%#'", _trackFile.c_str(), trackName.c_str() );
    }

    void IntentTrackControllerComponent::produceIntent( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& outIntent )
    {
        if ( _cursor < _listIntent.size() )
        {
            outIntent = _listIntent[_cursor];
            outIntent.setViewTick( context._viewTick ); // 기록한 때의 시각은 이 월드의 것이 아니다
            setControlRotation( outIntent._controlYaw, outIntent._controlPitch );
            ++_cursor;
        }
        if ( _cursor < _listIntent.size() || _bReturnPending == false )
            return;
        // 조종자들이 의도를 내는 중이라 여기서 빙의를 옮기면 같은 틱에 두 조종자가 폰을 몬다 — 다음 틱 첫머리로 미룬다.
        _bReturnPending                   = false;
        const GameObjectManager* pManager = findManager();
        ControlSystem*           pSystem  = pManager != nullptr ? ControlSystem::find( *pManager ) : nullptr;
        if ( pSystem == nullptr )
            return;
        if ( _returnController.isValid() )
            pSystem->queuePossess( _returnController, TComponentHandle<PawnComponent>{ &pawn } );
        else
            pSystem->queuePossess( TComponentHandle<ControllerComponent>{ this }, TComponentHandle<PawnComponent>{} );
    }

    void IntentTrackControllerComponent::play( PawnComponent& pawn, const vector<ControlIntent>& listIntent, bool bReturnWhenDone )
    {
        play( pawn, vector<ControlIntent>( listIntent ), bReturnWhenDone );
    }

    void IntentTrackControllerComponent::play( PawnComponent& pawn, vector<ControlIntent>&& listIntent, bool bReturnWhenDone )
    {
        const bool bAlreadyHeld = pawn.getController() == getHandle();
        if ( bAlreadyHeld == false )
            _returnController = pawn.getController();
        _bReleaseWhenDone = bReturnWhenDone;
        setTrack( std::move( listIntent ) );
        // 앞 트랙의 마지막 틱이 미뤄 둔 되돌려주기가 남아 있으면 새 트랙이 한 칸도 내기 전에 폰을 뺏는다(연달은 `<Intent>`).
        const GameObjectManager* const pManager = findManager();
        ControlSystem* const           pSystem  = pManager != nullptr ? ControlSystem::find( *pManager ) : nullptr;
        if ( pSystem != nullptr )
            pSystem->cancelQueuedPossess( TComponentHandle<ControllerComponent>{ this }, TComponentHandle<PawnComponent>{ &pawn } );
        if ( bAlreadyHeld == false )
            possess( pawn );
    }

    void IntentTrackControllerComponent::setTrack( const vector<ControlIntent>& listIntent )
    {
        setTrack( vector<ControlIntent>( listIntent ) );
    }

    void IntentTrackControllerComponent::setTrack( vector<ControlIntent>&& listIntent )
    {
        _listIntent     = std::move( listIntent );
        _cursor         = 0;
        _bReturnPending = _bReleaseWhenDone;
    }

    bool IntentTrackControllerComponent::loadTrack( const ControlIntentHistory& history, const hashed_string& pawnName )
    {
        vector<ControlIntent> listIntent;
        const optional<int32> trackIndex = history.findTrack( ControlIntentTrackKind::Pawn, pawnName );
        const bool            bLoaded    = trackIndex.has_value() && history.copyTrack( *trackIndex, listIntent );
        setTrack( std::move( listIntent ) );
        return bLoaded;
    }
} // namespace sw
