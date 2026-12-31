#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/Component/BossRaidGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBossRaidField{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_build> kBossRaidField<struct Build>{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_gateIndex> kBossRaidField<struct GateIndex>{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_pCatalog> kBossRaidField<struct Catalog>{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_progress> kBossRaidField<struct Progress>{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_refusalCount> kBossRaidField<struct RefusalCount>{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_encounter> kBossRaidField<struct Encounter>{};
        template <>
        constexpr PrivateField<&BossRaidGameModeComponent::_seenTick> kBossRaidField<struct SeenTick>{};
        template <>
        constexpr PrivateField<&BossRaidEncounter::_elapsed> kBossRaidField<struct Elapsed>{};
        template <>
        constexpr PrivateField<&BossRaidEncounter::_summonGauge> kBossRaidField<struct SummonGauge>{};
    } // namespace

    /**
     * @struct BossRaidGameModeDevEntries
     * @brief `BossRaidGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct BossRaidGameModeDevEntries final : DevEntryExtension<BossRaidGameModeDevEntries, BossRaidGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "BossRaid.Stage", Tooltip = "BossRaidPhase name of the raid" )
        optional<BossRaidPhase> findStage() const { return getTarget().isEncounterOpen() ? optional<BossRaidPhase>{ getTarget().getEncounter().getPhase() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Row", Tooltip = "Selected row of the preparation screen" )
        optional<int32> findRow() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getRow() } : nullopt; }
        FUNCTION( Watch = "BossRaid.BossHealth", Tooltip = "Boss health ratio, 0 to 1" )
        optional<float32> findBossHealth() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getBossHealth().getHealthRatio() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Counters", Tooltip = "Successful counters" )
        optional<int32> findCounterCount() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getEncounter().getCounterCount() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Staggers", Tooltip = "Times the stagger gauge broke" )
        optional<int32> findStaggerCount() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getEncounter().getStaggerCount() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Gimmicks", Tooltip = "Gimmicks passed" )
        optional<int32> findGimmickCount() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getEncounter().getPassedGimmickCount() } : nullopt; }
        FUNCTION( Watch = "BossRaid.PartsBroken", Tooltip = "Broken or severed boss parts" )
        optional<int32> findBrokenPartCount() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getEncounter().getBrokenPartCount() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Enraged", Tooltip = "1 after the enrage time" )
        optional<int32> findEnraged() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().isEnraged() ? 1 : 0 } : nullopt; }
        FUNCTION( Watch = "BossRaid.Rank", Tooltip = "Damage rank of the player, 1 is the highest" )
        optional<int32> findPlayerRank() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().computeDamageRank( getTarget().getLocalMember() ) } : nullopt; }
        FUNCTION( Watch = "BossRaid.RemoteMembers", Tooltip = "Party members driven by remote people instead of the ally AI" )
        optional<int32> findRemoteMemberCount() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getEncounter().countRemoteMembers() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Tripods", Tooltip = "Skill branch nodes picked" )
        optional<int32> findTripodCount() const { return getTarget().isStarted() ? optional<int32>{ static_cast<int32>( kBossRaidField<Build>.read( getTarget() ).getSkillModifiers().size() ) } : nullopt; }
        FUNCTION( Watch = "BossRaid.Entry", Tooltip = "Whether the selected gate can be entered this week" )
        optional<BossRaidEntryResult> findEntry() const { return getTarget().isStarted() ? optional<BossRaidEntryResult>{ kBossRaidField<Progress>.read( getTarget() ).getEntry( *getCatalog(), kBossRaidField<GateIndex>.read( getTarget() ) ) } : nullopt; }
        FUNCTION( Watch = "BossRaid.Refusals", Tooltip = "Times a gate refused entry" )
        optional<int32> findRefusalCount() const { return getTarget().isStarted() ? optional<int32>{ kBossRaidField<RefusalCount>.read( getTarget() ) } : nullopt; }
        FUNCTION( DevCommand = "bossraid.reset", Tooltip = "Forget weekly clears, gold and item level" )
        void resetProgress()
        {
            if ( getTarget().isStarted() == false )
                return;
            kBossRaidField<Progress>.edit( getTarget() ).reset( *getCatalog() );
            kBossRaidField<Progress>.edit( getTarget() ).advanceTo( *getCatalog(), DeterministicRunUtil::nowUnixMilliseconds().toSeconds() );
            PlayerStatsSubsystem::resetProgress( getTarget(), kBossRaidField<Progress>.edit( getTarget() ) );
        }
        /** @brief 고른 관문을 깬 것으로 적습니다(보상 포함). 시나리오 · 확인이 뒤 관문을 바로 열 때 씁니다. */
        FUNCTION( DevCommand = "bossraid.clear_gate", Tooltip = "Settle the selected gate as cleared this week" )
        void clearSelectedGate()
        {
            if ( getTarget().isStarted() && kBossRaidField<Progress>.edit( getTarget() ).settleClear( *getCatalog(), kBossRaidField<GateIndex>.read( getTarget() ) ) )
                ReflectedMethod<void()>::call( getTarget(), "saveProgress" );
        }
        FUNCTION( Watch = "BossRaid.Resurrects", Tooltip = "Party revives left in this raid" )
        optional<int32> findRevivesLeft() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getRevivesLeft() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Alive", Tooltip = "Living party members" )
        optional<int32> findAliveCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().countAliveMembers() } : nullopt; }
        FUNCTION( Watch = "BossRaid.PlayerHealth", Tooltip = "Player health ratio, 0 to 1" )
        optional<float32> findPlayerHealth() const
        {
            return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getMembers()[static_cast<size_t>( getTarget().getLocalMember() )]._health.getHealthRatio() } : nullopt;
        }
        FUNCTION( Watch = "BossRaid.Shield", Tooltip = "Share of damage the active identities keep off the party" )
        optional<float32> findShield() const { return getTarget().isEncounterOpen() ? optional<float32>{ 1.0f - getTarget().getEncounter().computePartyGuard() } : nullopt; }
        FUNCTION( Watch = "BossRaid.Identity", Tooltip = "Player identity gauge, 0 to 1" )
        optional<float32> findIdentityFill() const
        {
            if ( getTarget().isEncounterOpen() == false )
                return nullopt;
            const BossRaidMember& player = getTarget().getEncounter().getMembers()[static_cast<size_t>( getTarget().getLocalMember() )];
            return player._identity.getFill( getCatalog()->getClasses()[static_cast<size_t>( player._classIndex )]._identity );
        }
        FUNCTION( Watch = "BossRaid.SummonGauge", Tooltip = "Summon gauge, 0 to 1" )
        optional<float32> findSummonGauge() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getSummonRatio() } : nullopt; }
        FUNCTION( Watch = "BossRaid.StaggerGauge", Tooltip = "Boss stagger gauge left, 0 to 1" )
        optional<float32> findStaggerGauge() const
        {
            const HealthStateMachine& boss = getTarget().getEncounter().getBossHealth();
            const bool                bHas = getTarget().isEncounterOpen() && boss.getSettings()._poiseMax > 0.0f;
            return bHas ? optional<float32>{ boss.getPoise() / boss.getSettings()._poiseMax } : nullopt;
        }
        FUNCTION( Watch = "BossRaid.PartDamage", Tooltip = "Damage piled up on the boss parts" )
        optional<float32> findPartDamage() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().computePartDamage() } : nullopt; }
        FUNCTION( Watch = "BossRaid.AttackScale", Tooltip = "First skill damage of the player over its data value (engravings, branches, gems)" )
        optional<float32> findAttackScale() const
        {
            if ( getTarget().isEncounterOpen() == false )
                return nullopt;
            const BossRaidMember&           player    = getTarget().getEncounter().getMembers()[static_cast<size_t>( getTarget().getLocalMember() )];
            const vector<BossRaidSkillDef>& listSkill = getCatalog()->getClasses()[static_cast<size_t>( player._classIndex )]._listSkill;
            const bool                      bHas      = listSkill.empty() == false && listSkill.front()._damage > 0.0f;
            return bHas ? optional<float32>{ player._listSkill.front()._damage / listSkill.front()._damage } : nullopt;
        }
        /** @brief 서버가 보낸 판 가운데 마지막으로 받아 본 것의 차례입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "BossRaidNet.SnapshotTick", Tooltip = "Tick of the last raid state received from the host (no value on the host or in a solo raid)" )
        optional<int32> findNetSnapshotTick() const
        {
            const uint32 seenTick = kBossRaidField<SeenTick>.read( getTarget() );
            return seenTick != 0 ? optional<int32>{ static_cast<int32>( seenTick ) } : nullopt;
        }
        /** @brief 호스트가 준 내 공격대원 번호입니다. 호스트의 판을 받은 적이 없으면 값이 없습니다. */
        FUNCTION( Watch = "BossRaidNet.LocalMember", Tooltip = "Party member the host gave this client (no value on the host or in a solo raid)" )
        optional<int32> findNetLocalMember() const
        {
            return kBossRaidField<SeenTick>.read( getTarget() ) != 0 ? optional<int32>{ getTarget().getLocalMember() } : nullopt;
        }
        FUNCTION( DevCommand = "bossraid.time", Tooltip = "Set the seconds since the raid began" )
        [[nodiscard]] bool setRaidTime( float32 seconds )
        {
            if ( getTarget().isEncounterOpen() == false )
                return false;
            kBossRaidField<Elapsed>.edit( kBossRaidField<Encounter>.edit( getTarget() ) ) = seconds;
            return true;
        }
        FUNCTION( DevCommand = "bossraid.gimmick", Tooltip = "Cut the boss down to the line of this gimmick id" )
        [[nodiscard]] bool openGimmick( const hashed_string& gimmickID ) { return getTarget().isEncounterOpen() && kBossRaidField<Encounter>.edit( getTarget() ).openGimmick( gimmickID ); }
        FUNCTION( DevCommand = "bossraid.hurt", Tooltip = "Hit a party member: index damage" )
        [[nodiscard]] bool hurtMember( int32 index, float32 damage ) { return getTarget().isEncounterOpen() && kBossRaidField<Encounter>.edit( getTarget() ).hurtMember( index, damage ); }
        FUNCTION( DevCommand = "bossraid.fill_summon", Tooltip = "Fill the summon gauge" )
        [[nodiscard]] bool fillSummonGauge()
        {
            if ( getTarget().isEncounterOpen() == false )
                return false;
            kBossRaidField<SummonGauge>.edit( kBossRaidField<Encounter>.edit( getTarget() ) ) = getCatalog()->getRules()._summonCapacity;
            return true;
        }

    private:
        const BoundAssetRef<BossRaidCatalog>& getCatalog() const { return kBossRaidField<Catalog>.read( getTarget() ); }
    };
} // namespace sw

#include "BossRaidGameModeDevEntries.cpp.gen.inl"
