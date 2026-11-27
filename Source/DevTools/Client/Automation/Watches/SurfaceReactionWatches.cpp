/**
 * @file SurfaceReactionWatches.cpp
 * @brief 표면 반응(`SurfaceReactionSubsystem`)의 자동화 감시 값입니다 — 반응 데칼(탄흔 · 충돌 자국)의 세운 수 · 살아 있는 수, 잡은 반복 소리(끌림 · 구름) 수.
 */
#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatch.h"
#include "Engine/Environment/Reaction/SurfaceReactionSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        struct SurfaceReactionWatchesInternal
        {
            /** @brief 감시 값 `Decal.HitSpawned` 입니다. 이 씬에서 세운 반응 데칼 누계입니다. */
            [[nodiscard]] static bool readDecalSpawned( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                if ( query._pManager == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( query._pManager->getSubsystem<SurfaceReactionSubsystem>().getDecalSpawnedCount() ) );
                return true;
            }

            /** @brief 감시 값 `Decal.HitActive` 입니다. 지금 살아 있는 반응 데칼 수입니다(수명 · 상한으로 준다). */
            [[nodiscard]] static bool readDecalActive( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                if ( query._pManager == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( query._pManager->getSubsystem<SurfaceReactionSubsystem>().countActiveDecals() ) );
                return true;
            }

            /** @brief 감시 값 `Surface.ReactionLoops` 입니다. 지금 잡은 끌림 · 구름 반복 소리 수입니다. */
            [[nodiscard]] static bool readLoopCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                if ( query._pManager == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( query._pManager->getSubsystem<SurfaceReactionSubsystem>().getLoopCount() ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( decalHitSpawned, "Decal.HitSpawned", "Reaction decals (bullet holes, impact scuffs) spawned in the scene so far", &SurfaceReactionWatchesInternal::readDecalSpawned, false, false );
    SW_AUTOMATION_QUERY_WATCH( decalHitActive, "Decal.HitActive", "Reaction decals alive now (lifetime and the cap remove them)", &SurfaceReactionWatchesInternal::readDecalActive, false, false );
    SW_AUTOMATION_QUERY_WATCH( surfaceReactionLoops, "Surface.ReactionLoops", "Slide and roll loop voices held now", &SurfaceReactionWatchesInternal::readLoopCount, false, false );
} // namespace sw
