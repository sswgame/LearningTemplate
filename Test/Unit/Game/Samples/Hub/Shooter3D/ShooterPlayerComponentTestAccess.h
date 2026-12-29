/**
 * @file ShooterPlayerComponentTestAccess.h
 * @brief 테스트가 `ShooterPlayerComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ShooterPlayerComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShooterPlayerComponentTestAccess @brief `ShooterPlayerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShooterPlayerComponentTestAccess
    {
        static constexpr const utf8* kChooseWeaponSlot = "chooseWeaponSlot";
        static constexpr const utf8* kChooseEyeHeight = "chooseEyeHeight";
        static constexpr const utf8* kIsKillcamWorthy = "isKillcamWorthy";
        static constexpr const utf8* kComputeKickAmount = "computeKickAmount";

        static int32   chooseWeaponSlot( const PawnComponent& pawn, const ControlIntent& intent, int32 currentSlot ) { return test::ReflectedMethod<int32( const PawnComponent&, const ControlIntent&, int32 )>::callStatic<ShooterPlayerComponent>( kChooseWeaponSlot, pawn, intent, currentSlot ); }
        static float32 chooseEyeHeight( float32 settingHeight, float32 bodyEyeHeight, float32 bodyLegLift, bool bNetDriven ) { return test::ReflectedMethod<float32( float32, float32, float32, bool )>::callStatic<ShooterPlayerComponent>( kChooseEyeHeight, settingHeight, bodyEyeHeight, bodyLegLift, bNetDriven ); }
        static bool    isKillcamWorthy( bool bLocalSolo, float32 adsBlend, float32 distance, float32 minDistance ) { return test::ReflectedMethod<bool( bool, float32, float32, float32 )>::callStatic<ShooterPlayerComponent>( kIsKillcamWorthy, bLocalSolo, adsBlend, distance, minDistance ); }
        static float32 computeKickAmount( float32 recoil, float32 fullRecoil, float32 timeSinceShot, float32 recoverTime ) { return test::ReflectedMethod<float32( float32, float32, float32, float32 )>::callStatic<ShooterPlayerComponent>( kComputeKickAmount, recoil, fullRecoil, timeSinceShot, recoverTime ); }
    };
} // namespace sw
