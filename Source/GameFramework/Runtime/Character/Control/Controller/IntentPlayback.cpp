#include "pch.h"

#include "GameFramework/Runtime/Character/Control/Controller/IntentPlayback.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "GameFramework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct IntentPlaybackInternal
        {
            /** @brief 첫 틱이 @p isWanted 를 만족하는 트랙마다 같은 이름의 폰에 기록의 틱 @p firstTick 자리부터 겁니다(`IntentPlayback` 진입점 셋의 본문). */
            template <typename TWanted>
            static uint32 startTracks( GameObjectManager& manager, const ControlIntentHistory& history, bool bReturnWhenDone, uint32 firstTick, uint32* pOutSkippedCount, TWanted isWanted )
            {
                uint32 started = 0;
                uint32 skipped = 0;
                for ( int32 trackIndex = 0; trackIndex < history.getTrackCount(); ++trackIndex )
                {
                    // 목록의 칸 0 은 그 트랙의 첫 틱이다. 틱 번호를 칸 번호로 쓰면 기록을 0 이 아닌 틱에서 시작한 트랙이 그만큼 앞선 의도를 냈다.
                    const uint32        trackFirstTick = history.getTrack( trackIndex )._firstTick;
                    const hashed_string pawnName       = history.getTrack( trackIndex )._pawnName;
                    // 디렉터 입력 트랙은 폰이 없다. 뷰가 재생 중 틱마다 이름으로 읽는다(`ControlSystem::findPlaybackIntent`).
                    if ( isWanted( trackFirstTick ) == false || ControlIntentHistory::isGameModeInputTrack( pawnName ) )
                        continue;
                    GameObject*           pPawnObject = manager.findGameObjectByName( pawnName );
                    PawnComponent*        pPawn       = pPawnObject != nullptr ? pPawnObject->getComponent<PawnComponent>() : nullptr;
                    vector<ControlIntent> listIntent;
                    if ( pPawn == nullptr || history.copyTrack( trackIndex, listIntent ) == false )
                    {
                        SW_LOG_WARNING_ID( "IntentPlayback.IntentPlaybackSkippedTrack", "Intent playback skipped the track of '%#' (no pawn in the scene or the track has empty ticks)", pawnName.c_str() );
                        ++skipped;
                        continue;
                    }
                    const uint32 skipCount = firstTick > trackFirstTick ? firstTick - trackFirstTick : 0u;
                    if ( skipCount > 0 )
                    {
                        if ( skipCount >= listIntent.size() )
                            continue; // 이 트랙은 firstTick 전에 이미 끝났다 — 폰은 지금 상태 그대로다
                        listIntent.erase( listIntent.begin(), listIntent.begin() + static_cast<std::ptrdiff_t>( skipCount ) );
                    }
                    IntentTrackControllerComponent* pTrack = IntentPlayback::getOrCreateTrackController( manager, pawnName.view() );
                    if ( pTrack == nullptr )
                    {
                        ++skipped;
                        continue;
                    }
                    pTrack->play( *pPawn, listIntent, bReturnWhenDone );
                    ++started;
                }
                if ( pOutSkippedCount != nullptr )
                    *pOutSkippedCount = skipped;
                return started;
            }
        };
    } // namespace

    IntentTrackControllerComponent* IntentPlayback::getOrCreateTrackController( GameObjectManager& manager, string_view pawnName )
    {
        fixed_string<constant::buffer::kMax128> controllerText;
        formatstring( controllerText.data(), controllerText.capacity(), "%#%#", kControllerPrefix, pawnName );
        const hashed_string controllerName( controllerText.c_str() );
        GameObject*         pTrackObject = manager.findGameObjectByName( controllerName );
        if ( pTrackObject == nullptr )
        {
            pTrackObject = manager.createGameObject( controllerName );
            // 재생 장치다(재생이 다시 세운다). 세계 상태가 아니라 상태 해시 · 스냅숏에 들면 기록 tick 0 과 재생 tick 0 의 해시가 이 오브젝트만큼 갈렸다.
            if ( pTrackObject != nullptr )
                pTrackObject->setTransient( true );
        }
        if ( pTrackObject == nullptr )
            return nullptr;
        IntentTrackControllerComponent* pTrack = pTrackObject->getComponent<IntentTrackControllerComponent>();
        return pTrack != nullptr ? pTrack : pTrackObject->addComponent<IntentTrackControllerComponent>();
    }

    uint32 IntentPlayback::start( GameObjectManager& manager, const ControlIntentHistory& history, bool bReturnWhenDone, uint32 firstTick, uint32* pOutSkippedCount )
    {
        return IntentPlaybackInternal::startTracks( manager, history, bReturnWhenDone, firstTick, pOutSkippedCount, []( uint32 )
        { return true; } );
    }

    uint32 IntentPlayback::resumeAt( GameObjectManager& manager, const ControlIntentHistory& history, uint32 tick, uint32* pOutSkippedCount )
    {
        return IntentPlaybackInternal::startTracks( manager, history, false, tick, pOutSkippedCount, [tick]( uint32 trackFirstTick )
        { return trackFirstTick <= tick; } );
    }

    uint32 IntentPlayback::startTracksBeginningAt( GameObjectManager& manager, const ControlIntentHistory& history, uint32 tick, uint32* pOutSkippedCount )
    {
        return IntentPlaybackInternal::startTracks( manager, history, false, tick, pOutSkippedCount, [tick]( uint32 trackFirstTick )
        { return trackFirstTick == tick; } );
    }
} // namespace sw
