/**
 * @file ShooterPlayerComponentTestAccess.h
 * @brief 테스트가 `ShooterPlayerComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#if defined( SW_SHIPPING )
    #error "ShooterPlayerComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShooterPlayerComponentTestAccess @brief `ShooterPlayerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShooterPlayerComponentTestAccess
    {
        static int32   chooseWeaponSlot( const PawnComponent& pawn, const ControlIntent& intent, int32 currentSlot ) { return ShooterPlayerComponent::chooseWeaponSlot( pawn, intent, currentSlot ); }
        static float32 chooseEyeHeight( float32 settingHeight, float32 bodyEyeHeight, float32 bodyLegLift, bool bNetDriven ) { return ShooterPlayerComponent::chooseEyeHeight( settingHeight, bodyEyeHeight, bodyLegLift, bNetDriven ); }
        static bool    isKillcamWorthy( bool bLocalSolo, float32 adsBlend, float32 distance, float32 minDistance ) { return ShooterPlayerComponent::isKillcamWorthy( bLocalSolo, adsBlend, distance, minDistance ); }
        static float32 computeKickAmount( float32 recoil, float32 fullRecoil, float32 timeSinceShot, float32 recoverTime ) { return ShooterPlayerComponent::computeKickAmount( recoil, fullRecoil, timeSinceShot, recoverTime ); }
    };
} // namespace sw
