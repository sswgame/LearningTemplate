#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/IntentPlayback.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace
    {
        struct IntentPlaybackInternal
        {
            /** @brief AI 가 모는 폰(자동 빙의가 AI 이거나 지금 AI 조종자가 쥔 폰)에 트랙을 걸지(`Drive`), AI 조종자에 맡길지(`Leave`)입니다. */
            ENUM()
            enum class AIPawn : uint8
            {
                Drive, ///< 개발 명령 `intent.play`: 기록한 의도로 AI 대신 몬다
                Leave, ///< 재생 세계: AI 조종자 상태(블랙보드 · 행동 트리)가 폰 상태로 해시에 들어, AI 가 판단을 이어야 기록과 같다
            };

            /** @brief 첫 틱이 @p isWanted 를 만족하는 트랙마다 같은 이름의 폰에 기록의 틱 @p firstTick 자리부터 겁니다(`IntentPlayback` 진입점 셋의 본문). */
            template <typename TWanted>
            static uint32 startTracks( GameObjectManager& manager, const ControlIntentHistory& history, bool bReturnWhenDone, uint32 firstTick, uint32* pOutSkippedCount, AIPawn aiPawn,
                                       TWanted isWanted )
            {
                uint32 started = 0;
                uint32 skipped = 0;
                for ( int32 trackIndex = 0; trackIndex < history.getTrackCount(); ++trackIndex )
                {
                    // 목록의 칸 0 은 그 트랙의 첫 틱이다. 틱 번호를 칸 번호로 쓰면 기록을 0 이 아닌 틱에서 시작한 트랙이 그만큼 앞선 의도를 냈다.
                    const ControlIntentHistory::Track& track          = history.getTrack( trackIndex );
                    const uint32                       trackFirstTick = track._firstTick;
                    const hashed_string                pawnName       = track._pawnName;
                    // 디렉터 입력 · 명령 트랙은 폰이 없다. 디렉터 입력은 뷰가 이름으로 읽고(`ControlSystem::findPlaybackIntent`), 명령은 재생 세계가 틱 앞에 다시 낸다.
                    if ( isWanted( trackFirstTick ) == false || track._type != ControlIntentTrackType::Pawn )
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
                    // 트랙이 먼저 빙의하면 자동 빙의가 AI 조종자를 세우지 않는다. 그러면 폰이 실은 조종자 상태가 키 값에서 멈춘 채 해시에 든다.
                    const bool bAIDriven = pPawn->getAutoPossess() == PawnAutoPossess::AI || ControlSystem::findControllerType( manager, *pPawn ) == PawnControllerType::AI;
                    if ( aiPawn == AIPawn::Leave && bAIDriven )
                        continue;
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
                    pTrack->play( *pPawn, std::move( listIntent ), bReturnWhenDone );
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
        // 조종자는 이름으로 다시 찾는다. 잘린 이름은 앞이 같은 다른 폰의 조종자를 집으므로 넘치면 만들지 않는다(부르는 쪽이 건너뛴 트랙으로 센다).
        fixed_string<constant::buffer::kMax128> controllerText;
        if ( formatstring( controllerText, "%#%#", kControllerPrefix, pawnName ).isTruncated() )
            return nullptr;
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
        return IntentPlaybackInternal::startTracks( manager, history, bReturnWhenDone, firstTick, pOutSkippedCount, IntentPlaybackInternal::AIPawn::Drive, []( uint32 )
        { return true; } );
    }

    uint32 IntentPlayback::resumeAt( GameObjectManager& manager, const ControlIntentHistory& history, uint32 tick, uint32* pOutSkippedCount )
    {
        return IntentPlaybackInternal::startTracks( manager, history, false, tick, pOutSkippedCount, IntentPlaybackInternal::AIPawn::Leave, [tick]( uint32 trackFirstTick )
        { return trackFirstTick <= tick; } );
    }

    uint32 IntentPlayback::startTracksBeginningAt( GameObjectManager& manager, const ControlIntentHistory& history, uint32 tick, uint32* pOutSkippedCount )
    {
        return IntentPlaybackInternal::startTracks( manager, history, false, tick, pOutSkippedCount, IntentPlaybackInternal::AIPawn::Leave, [tick]( uint32 trackFirstTick )
        { return trackFirstTick == tick; } );
    }
} // namespace sw

#include "IntentPlayback.cpp.gen.inl"
