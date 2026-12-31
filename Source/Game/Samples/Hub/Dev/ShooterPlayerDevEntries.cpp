#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterPlayerField{};
        template <>
        constexpr PrivateField<&ShooterPlayerComponent::_handling> kShooterPlayerField<struct Handling>{};
        template <>
        constexpr PrivateField<&ShooterPlayerComponent::_bullets> kShooterPlayerField<struct Bullets>{};
        template <>
        constexpr PrivateField<&ShooterPlayerComponent::_throw> kShooterPlayerField<struct Throw>{};
        template <>
        constexpr PrivateField<&ShooterPlayerComponent::_hitMarker> kShooterPlayerField<struct HitMarker>{};
        template <>
        constexpr PrivateField<&ShooterPlayerComponent::_serverHealth> kShooterPlayerField<struct ServerHealth>{};
    } // namespace

    /**
     * @struct ShooterPlayerDevEntries
     * @brief `ShooterPlayerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterPlayerDevEntries final : DevEntryExtension<ShooterPlayerDevEntries, ShooterPlayerComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Shooter.Breath", Tooltip = "Breath left for holding the sights steady (0..1)" )
        float32 getBreath() const { return getHandling().getBreath(); }
        FUNCTION( Watch = "Shooter.Reloading", Tooltip = "1 while the held weapon is reloading" )
        int32 getReloadingFlag() const { return getTarget().getCurrentWeapon().isReloading() ? 1 : 0; }
        FUNCTION( Watch = "Shooter.ZeroDistance", Tooltip = "Zeroed distance of the current weapon in meters (0 = no zeroing)" )
        float32 getZeroDistance() const { return getTarget().getCurrentWeapon().getZeroDistance(); }
        FUNCTION( Watch = "Shooter.BulletsInFlight", Tooltip = "Ballistic bullets and throwables in flight" )
        uint32 getFlyingCount() const { return static_cast<uint32>( kShooterPlayerField<Bullets>.read( getTarget() ).getProjectiles().size() ); }
        FUNCTION( Watch = "Shooter.ThrowCount", Tooltip = "Throwables left of the selected type" )
        int32 getThrowCount() const
        {
            const auto& state = kShooterPlayerField<Throw>.read( getTarget() );
            return state._arrThrowCount[state._throwType];
        }
        FUNCTION( Watch = "Shooter.HitMarkerType", Tooltip = "0 none, 1 hit, 2 headshot, 3 kill" )
        int32 getHitMarkerType() const { return kShooterPlayerField<HitMarker>.read( getTarget() )._markerType; }
        FUNCTION( Watch = "Shooter.InCover", Tooltip = "1 while the player is snapped to cover" )
        bool isInCover() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bInCover" ); }
        FUNCTION( Watch = "Shooter.ThrownObjects", Tooltip = "Flash and smoke prefabs spawned this round" )
        int32 getThrownObjectCount() const { return static_cast<int32>( kShooterPlayerField<Throw>.read( getTarget() )._listThrownObject.size() ); }
        FUNCTION( Watch = "Shooter.Lean", Tooltip = "Lean of the first shooter player (-1 left, 1 right)" )
        float32 getLeanBlend() const { return getHandling().getLeanBlend(); }
        FUNCTION( Watch = "Shooter.HeartRate", Tooltip = "Heart rate of the first shooter player (beats per minute)" )
        float32 getHeartRate() const { return getHandling().getHeartRate(); }
        FUNCTION( Watch = "Shooter.ReserveAmmo", Tooltip = "Reserve ammo of the first shooter player's weapon" )
        int32 getReserveAmmo() const { return getTarget().getCurrentWeapon().getReserveAmmo(); }
        /** @brief 지금 무기에 장전한 탄의 한 알 피해입니다(무기 · 탄 · 수정자 조합의 결과). */
        FUNCTION( Watch = "Shooter.ShotDamage", Tooltip = "Damage of one pellet of the projectile loaded in the first shooter player's weapon" )
        float32 getShotDamage() const { return getTarget().getCurrentWeapon().getShot()._damage; }
        /** @brief 지금 무기가 다음 발을 쏠 수 있으면 true 입니다 — 연사 쿨다운 · 재장전이 끝났고 탄창에 탄이 있다. */
        FUNCTION( Watch = "Shooter.FireReady", Tooltip = "1 while the first shooter player's weapon can fire its next shot (cooldown and reload over, ammo in the magazine)" )
        bool isFireReady() const
        { return getTarget().getCurrentWeapon().isCoolingDown() == false && getTarget().getCurrentWeapon().isReloading() == false && getTarget().getCurrentWeapon().getMagazineAmmo() > 0; }
        /** @brief 매치 서버가 알려 준 체력입니다(아직 받지 않았으면 -1). */
        FUNCTION( Watch = "Shooter.ServerHealth", Tooltip = "Health the match server last reported to the first shooter player (-1 before the first report)" )
        float32 getServerHealth() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bServerHealth" ) ? kShooterPlayerField<ServerHealth>.read( getTarget() ) : -1.0f; }

    private:
        const WeaponHandling& getHandling() const { return kShooterPlayerField<Handling>.read( getTarget() ); }
    };
} // namespace sw

#include "ShooterPlayerDevEntries.cpp.gen.inl"
