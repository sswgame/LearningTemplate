#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/StarSkirmish/LockstepSkirmishGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kLockstepSkirmishField{};
        template <>
        constexpr PrivateField<&LockstepSkirmishGameModeComponent::_lockstep> kLockstepSkirmishField<struct Lockstep>{};
    } // namespace

    /**
     * @struct LockstepSkirmishGameModeDevEntries
     * @brief `LockstepSkirmishGameModeComponent` 의 감시 값입니다. 두 프로세스 시나리오(`net_pair/lockstep_*`)가 판정한다. 앞의 넷은 넷 대전이 아니면 값이 없다.
     */
    REFLECT()
    struct LockstepSkirmishGameModeDevEntries final : DevEntryExtension<LockstepSkirmishGameModeDevEntries, LockstepSkirmishGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Skirmish.LockstepPlayer", Tooltip = "Player this process runs in the network match (0 host, 1 client; no value outside one)" )
        optional<int32> findLockstepPlayer() const { return getLockstep().isActive() ? optional<int32>{ getLockstep().getLocalPlayer() } : nullopt; }
        FUNCTION( Watch = "Skirmish.LockstepTick", Tooltip = "Lockstep tick the network match reached" )
        optional<uint32> findLockstepTick() const { return getLockstep().isActive() ? optional<uint32>{ getLockstep().getSession().getCurrentTick() } : nullopt; }
        FUNCTION( Watch = "Skirmish.LockstepDesynced", Tooltip = "1 when the checksums of the two processes differed" )
        optional<bool> findLockstepDesynced() const { return getLockstep().isActive() ? optional<bool>{ getLockstep().getSession().isDesynced() } : nullopt; }
        FUNCTION( Watch = "Skirmish.LockstepClientCommands", Tooltip = "Commands of player 1 (the joining client) applied by this process" )
        optional<int32> findLockstepClientCommands() const { return getLockstep().isActive() ? optional<int32>{ getLockstep().getAppliedCommandCount( 1 ) } : nullopt; }
        FUNCTION( Watch = "Skirmish.LocalArmy", Tooltip = "Army units of this screen's player" )
        int32 getLocalArmyCount() const { return getTarget().getMatch().makeSummary( getTarget().getLocalPlayer() )._army; }

    private:
        const SkirmishLockstepSession& getLockstep() const { return kLockstepSkirmishField<Lockstep>.read( getTarget() ); }
    };
} // namespace sw

#include "LockstepSkirmishGameModeDevEntries.cpp.gen.inl"
