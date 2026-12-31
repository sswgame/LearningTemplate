#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Component/MechArenaGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMechArenaField{};
        template <>
        constexpr PrivateField<&MechArenaGameModeComponent::_simulation> kMechArenaField<struct Simulation>{};
        template <>
        constexpr PrivateField<&MechArenaGameModeComponent::_hangar> kMechArenaField<struct Hangar>{};
        template <>
        constexpr PrivateField<&MechArenaGameModeComponent::_listSortie> kMechArenaField<struct Sortie>{};
        template <>
        constexpr PrivateField<&MechArenaGameModeComponent::_session> kMechArenaField<struct NetSession>{};
    } // namespace

    /**
     * @struct MechArenaGameModeDevEntries
     * @brief `MechArenaGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct MechArenaGameModeDevEntries final : DevEntryExtension<MechArenaGameModeDevEntries, MechArenaGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "MechArena.EnemyGauge", Tooltip = "Cost gauge left for the enemy team" )
        optional<int32> findEnemyGauge() const
        {
            return getSimulation().transform( []( const MechArenaSimulation& world )
            { return world.getTeamGauge( kEnemyTeam ); } );
        }
        /** @brief 판이 끝났으면 1 입니다. 판이 열리기 전이면 없음입니다. */
        FUNCTION( Watch = "MechArena.Ended", Tooltip = "1 when the mech arena match is over" )
        optional<int32> findEnded() const
        {
            return getSimulation().transform( []( const MechArenaSimulation& world )
            { return world.isMatchEnded() ? 1 : 0; } );
        }
        FUNCTION( Watch = "MechArena.DevelopPoints", Tooltip = "Unspent development points of the hangar" )
        int32 getUnlockPoints() const { return kMechArenaField<Hangar>.read( getTarget() ).getPoints(); }
        FUNCTION( Watch = "MechArena.SortieCount", Tooltip = "Mechs of the player deck that sortie in this match (owned ones)" )
        int32 getSortieCount() const { return static_cast<int32>( kMechArenaField<Sortie>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "MechArena.Livery", Tooltip = "Livery id painted on the player's current mech ('(none)' when unpainted)" )
        string describePlayerLivery() const
        {
            const LiveryDef* const pLivery = getTarget().findPlayerLivery();
            return pLivery != nullptr ? string( pLivery->_id.c_str() ) : string( "(none)" );
        }
        FUNCTION( Watch = "MechArena.PlayerMech", Tooltip = "Mech id the player pilots now ('(none)' before the match opens)" )
        string describePlayerMech() const
        {
            const MechArenaSimulation::Pilot* const pPilot = getSimulation().has_value() ? getSimulation()->findPilot( MechArenaGameModeComponent::kPlayer ) : nullptr;
            return pPilot != nullptr && pPilot->getMech() != nullptr ? string( pPilot->getMech()->_id.c_str() ) : string( "(none)" );
        }
        /** @brief 플레이어가 록온한 조종사의 번호입니다. 록온이 없으면 -1, 판이 열리기 전이면 없음입니다. */
        FUNCTION( Watch = "MechArena.LockTarget", Tooltip = "Pilot number the player is locked on (-1 = none)" )
        optional<int32> findPlayerLockTarget() const
        {
            return getSimulation().transform( []( const MechArenaSimulation& world )
            { return world.findLockedPilot( MechArenaGameModeComponent::kPlayer ).value_or( constant::InvalidIndex::kInt32 ); } );
        }
        FUNCTION( Watch = "MechArena.BoostHeat", Tooltip = "Boost heat of the player's mech (0 = cool, 1 = overheated)" )
        optional<float32> findPlayerBoostHeat() const
        {
            const MechArenaSimulation::Pilot* const pPilot = getSimulation().has_value() ? getSimulation()->findPilot( MechArenaGameModeComponent::kPlayer ) : nullptr;
            return pPilot != nullptr ? optional<float32>( pPilot->_boost.getRatio() ) : nullopt;
        }
        FUNCTION( Watch = "MechArena.Overheated", Tooltip = "1 while the player's boost is locked by overheating" )
        optional<int32> findPlayerOverheated() const
        {
            const MechArenaSimulation::Pilot* const pPilot = getSimulation().has_value() ? getSimulation()->findPilot( MechArenaGameModeComponent::kPlayer ) : nullptr;
            return pPilot != nullptr ? optional<int32>( pPilot->_boost.isOverheated() ? 1 : 0 ) : nullopt;
        }
        /** @brief 서버가 보낸 마지막 스냅샷의 틱입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "MechArenaNet.SnapshotTick", Tooltip = "Tick of the last match snapshot received from the host (no value on the host or in a solo match)" )
        optional<int32> findNetSnapshotTick() const
        {
            const MechArenaSnapshot* const pSnapshot = kMechArenaField<NetSession>.read( getTarget() ).findRemote();
            return pSnapshot != nullptr ? optional<int32>{ static_cast<int32>( pSnapshot->_tick ) } : nullopt;
        }

        // ---- 개발 명령 ----
        /** @brief 조종사 @p pilot 의 체력을 그만큼 깎습니다. 때린 쪽 없는 피해라 다운치 · 경직은 없습니다. 판이 열리지 않았거나 없는 번호이거나 수치가 0 이하면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "mecharena.hurt", Tooltip = "Damages a pilot: pilot number, health (0 = player, then allies, then enemies)" )
        bool devHurt( int32 pilot, float32 damage )
        {
            const bool bPilotFound = getTarget().isAcceptingInput() && kMechArenaField<Simulation>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).findPilot( pilot ) != nullptr;
            if ( bPilotFound == false || damage <= 0.0f )
                return false;
            kMechArenaField<Simulation>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).applyDamage( constant::InvalidIndex::kInt32, pilot, damage, 0.0f, Duration::zero() );
            return true;
        }
        /** @brief 조종사 @p pilot 을 땅의 그 자리로 옮깁니다. 판이 열리지 않았거나 없는 번호면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "mecharena.place", Tooltip = "Moves a pilot to a spot on the ground: pilot number, x, z" )
        bool devPlace( int32 pilot, float32 x, float32 z )
        {
            if ( getTarget().isAcceptingInput() == false || kMechArenaField<Simulation>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).findPilot( pilot ) == nullptr )
                return false;
            kMechArenaField<Simulation>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).teleport( pilot, float3{ x, 0.0f, z } );
            return true;
        }

    private:
        const optional<MechArenaSimulation>& getSimulation() const { return kMechArenaField<Simulation>.read( getTarget() ); }
    };
} // namespace sw

#include "MechArenaGameModeDevEntries.cpp.gen.inl"
