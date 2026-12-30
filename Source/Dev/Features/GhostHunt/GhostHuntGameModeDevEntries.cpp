#include "pch.h"

#include "Dev/Engine/Data/Reflection/DevEntryExtension.h"
#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/Component/GhostHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGhostHuntField{};
        template <>
        constexpr PrivateField<&GhostHuntGameModeComponent::_mansion> kGhostHuntField<struct Mansion>{};
        template <>
        constexpr PrivateField<&GhostHuntGameModeComponent::_playerPosition> kGhostHuntField<struct PlayerPosition>{};
        template <>
        constexpr PrivateField<&GhostHuntGameModeComponent::_health> kGhostHuntField<struct Health>{};
    } // namespace

    /**
     * @struct GhostHuntGameModeDevEntries
     * @brief `GhostHuntGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct GhostHuntGameModeDevEntries final : DevEntryExtension<GhostHuntGameModeDevEntries, GhostHuntGameModeComponent>
    {
        REFLECT_BODY();

        // 아래 읽기는 판을 연 뒤에만 부른다(열기 전이면 멈춘다). 감시 값(`find…`)은 열기 전에 값이 없다.
        FUNCTION( Watch = "GhostHunt.Remaining", Tooltip = "Ghosts left in the current room" )
        optional<int32> findRemainingGhosts() const { return getMansion().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getRemainingGhosts" ) } : nullopt; }
        FUNCTION( Watch = "GhostHunt.LitRooms", Tooltip = "Rooms whose light is on" )
        optional<int32> findLitRooms() const { return getMansion().transformWith( getTarget(), &GhostHuntGameModeComponent::countLitRooms ); }
        FUNCTION( Watch = "GhostHunt.Coins", Tooltip = "Coins collected" )
        optional<int32> findCoins() const { return getMansion().transformWith( getTarget(), &GhostHuntGameModeComponent::getCoins ); }
        FUNCTION( Watch = "GhostHunt.PlayerX", Tooltip = "Absolute X of the player (m)" )
        float32 getPlayerX() const { return kGhostHuntField<PlayerPosition>.read( getTarget() )._x; }
        FUNCTION( Watch = "GhostHunt.PlayerZ", Tooltip = "Absolute Z of the player (m)" )
        float32 getPlayerZ() const { return kGhostHuntField<PlayerPosition>.read( getTarget() )._y; }
        FUNCTION( Watch = "GhostHunt.Sucking", Tooltip = "1 while a ghost is in the vacuum" )
        optional<bool> findSucking() const { return getMansion().has_value() ? optional<bool>{ ReflectedMethod<bool()>::call( getTarget(), "isSucking" ) } : nullopt; }
        FUNCTION( Watch = "GhostHunt.GhostState", Tooltip = "GhostState name of the first ghost left in the room; absent when none is left" )
        optional<GhostState> findGhostState() const
        {
            const GhostInstance* const pGhost = findFirstGhost();
            return pGhost != nullptr ? optional<GhostState>{ pGhost->_state } : nullopt;
        }
        FUNCTION( Watch = "GhostHunt.GhostHealth", Tooltip = "Health of the first ghost left in the room; absent when none is left" )
        optional<float32> findGhostHealth() const
        {
            const GhostInstance* const pGhost = findFirstGhost();
            return pGhost != nullptr ? optional<float32>{ pGhost->_hp } : nullopt;
        }
        FUNCTION( Watch = "GhostHunt.StrobeCharge", Tooltip = "Seconds the strobe has charged" )
        optional<float32> findStrobeCharge() const { return getMansion().transformWith( *this, &GhostHuntGameModeDevEntries::getStrobeCharge ); }
        FUNCTION( Watch = "GhostHunt.SurgeGauge", Tooltip = "Surge gauge of the vacuum (0 to 1)" )
        optional<float32> findSurgeGauge() const { return getMansion().transformWith( *this, &GhostHuntGameModeDevEntries::getSurgeGauge ); }
        FUNCTION( Watch = "GhostHunt.VacuumStage", Tooltip = "Upgrade stage of the vacuum (0 at the start)" )
        optional<int32> findVacuumStage() const { return getMansion().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getVacuumStage" ) } : nullopt; }
        FUNCTION( Watch = "GhostHunt.BooCaught", Tooltip = "Hiding ghosts caught" )
        optional<int32> findCaughtHidingGhosts() const { return getMansion().transformWith( *this, &GhostHuntGameModeDevEntries::countCaughtHidingGhosts ); }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "ghosthunt.hurt", Tooltip = "Take health from the player" )
        bool hurtPlayer( float32 damage )
        {
            if ( getTarget().isAcceptingInput() == false || damage <= 0.0f )
                return false;
            (void)DepletionUtil::take( kGhostHuntField<Health>.edit( getTarget() ), damage ); // 다했는지는 다음 걸음의 `settle` 이 본다
            return true;
        }

    private:
        const optional<GhostMansion>& getMansion() const { return kGhostHuntField<Mansion>.read( getTarget() ); }
        /** @brief 지금 방에서 잡히지 않은 첫 유령입니다. 판을 열기 전이거나 없으면 null 입니다. */
        const GhostInstance* findFirstGhost() const
        {
            if ( getMansion().has_value() == false )
                return nullptr;
            for ( const GhostInstance& ghost : getMansion()->getEncounter().getGhosts() )
            {
                if ( ghost._state != GhostState::Caught )
                    return &ghost;
            }
            return nullptr;
        }
        float32 getStrobeCharge() const { return ReflectedMethod<const GhostMansion&()>::call( getTarget(), "requireMansion" ).getEncounter().getStrobeCharge(); }
        float32 getSurgeGauge() const { return ReflectedMethod<const GhostMansion&()>::call( getTarget(), "requireMansion" ).getEncounter().getSurgeGauge(); }
        int32   countCaughtHidingGhosts() const { return ReflectedMethod<const GhostMansion&()>::call( getTarget(), "requireMansion" ).countCaughtHidingGhosts(); }
    };
} // namespace sw

#include "GhostHuntGameModeDevEntries.cpp.gen.inl"
