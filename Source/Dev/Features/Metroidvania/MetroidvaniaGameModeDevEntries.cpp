#include "pch.h"

#include "Core/Algorithm/NearestList.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMetroidvaniaField{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_run> kMetroidvaniaField<struct Run>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_motor> kMetroidvaniaField<struct Motor>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_soul> kMetroidvaniaField<struct Soul>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_focusCount> kMetroidvaniaField<struct FocusCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_pogoCount> kMetroidvaniaField<struct PogoCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_parryCount> kMetroidvaniaField<struct ParryCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_blockCount> kMetroidvaniaField<struct BlockCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_guardBreakCount> kMetroidvaniaField<struct GuardBreakCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_counterCount> kMetroidvaniaField<struct CounterCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_hitStop> kMetroidvaniaField<struct HitStop>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_chargedSwingCount> kMetroidvaniaField<struct ChargedSwingCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_carveCount> kMetroidvaniaField<struct CarveCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_attackCooldown> kMetroidvaniaField<struct AttackCooldown>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_charmCursor> kMetroidvaniaField<struct CharmCursor>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_crest> kMetroidvaniaField<struct Crest>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_toolHitCount> kMetroidvaniaField<struct ToolHitCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_listQuestDone> kMetroidvaniaField<struct QuestDone>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_rushRound> kMetroidvaniaField<struct RushRound>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_rushClearCount> kMetroidvaniaField<struct RushClearCount>{};
        template <>
        constexpr PrivateField<&MetroidvaniaGameModeComponent::_thoughtCount> kMetroidvaniaField<struct ThoughtCount>{};
    } // namespace

    /**
     * @struct MetroidvaniaGameModeDevEntries
     * @brief 메트로배니아 디렉터의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임 · 뷰도 부르는 것은 디렉터에 있다.
     * @details `find…` 는 판이 열리기 전이면 빈 값이다(규칙 상태가 아직 없다).
     */
    REFLECT()
    struct MetroidvaniaGameModeDevEntries final : DevEntryExtension<MetroidvaniaGameModeDevEntries, MetroidvaniaGameModeComponent>
    {
        using State = MetroidvaniaGameModeComponent::State;
        using Enemy = MetroidvaniaGameModeComponent::Enemy;

        REFLECT_BODY();

        // ---- 개발 명령 ----
        /** @brief 플레이어를 그 자리에 멈춰 세웁니다. 탐험 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "metroidvania.place", Tooltip = "Moves the player to a spot: x, y (m)" )
        bool devPlace( float32 x, float32 y )
        {
            if ( isInExplore() == false )
                return false;
            PlatformerMotor2D& motor = kMetroidvaniaField<Motor>.edit( getTarget() );
            motor.setPosition( float2{ x, y } );
            motor.setVelocity( float2{ 0.0f, 0.0f } );
            return true;
        }
        /** @brief 플레이어의 체력을 그만큼 깎습니다(막기 · 배율 없이). 탐험 중이 아니거나 수치가 0 이하면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "metroidvania.hurt", Tooltip = "Takes health from the player" )
        bool devHurt( float32 damage )
        {
            if ( isInExplore() == false || damage <= 0.0f )
                return false;
            State& run = kMetroidvaniaField<Run>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE );
            (void)run._player.getHealthStateMachine().applyDamage( damage );
            return true;
        }

        // ---- 플레이어 ----
        FUNCTION( Watch = "Metroidvania.PlayerX", Tooltip = "Player body X (m)" )
        float32 getPlayerX() const { return getTarget().getMotor().getPosition()._x; }
        FUNCTION( Watch = "Metroidvania.PlayerY", Tooltip = "Player body Y (m)" )
        float32 getPlayerY() const { return getTarget().getMotor().getPosition()._y; }
        FUNCTION( Watch = "Metroidvania.PlayerHealth", Tooltip = "Health of the player" )
        optional<float32> findPlayerHealth() const
        {
            return getRun().transform( []( const State& run )
            { return run._player.getHealthStateMachine().getHealth(); } );
        }
        FUNCTION( Watch = "Metroidvania.GuardGauge", Tooltip = "Guard gauge (stamina) of the player" )
        optional<float32> findGuardGauge() const
        {
            return getRun().transform( []( const State& run )
            { return run._player.getStamina().getValue(); } );
        }
        FUNCTION( Watch = "Metroidvania.Soul", Tooltip = "Soul gathered by hits (spent by focusing)" )
        int32 getSoul() const { return kMetroidvaniaField<Soul>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Focuses", Tooltip = "Focus heals completed" )
        int32 getFocusCount() const { return kMetroidvaniaField<FocusCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Pogos", Tooltip = "Down slashes that bounced the player off an enemy" )
        int32 getPogoCount() const { return kMetroidvaniaField<PogoCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Parries", Tooltip = "Attacks the player parried" )
        int32 getParryCount() const { return kMetroidvaniaField<ParryCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Blocks", Tooltip = "Attacks the player blocked (guard or just guard)" )
        int32 getBlockCount() const { return kMetroidvaniaField<BlockCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.GuardBreaks", Tooltip = "Times the player's guard broke" )
        int32 getGuardBreakCount() const { return kMetroidvaniaField<GuardBreakCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Counters", Tooltip = "Attacks that countered an enemy wind-up" )
        int32 getCounterCount() const { return kMetroidvaniaField<CounterCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.HitStopFrames", Tooltip = "Simulation steps the hit stop still skips (0 while the game runs)" )
        int32 getHitStopFrames() const { return kMetroidvaniaField<HitStop>.read( getTarget() ).getRemaining(); }
        FUNCTION( Watch = "Metroidvania.ChargedSwings", Tooltip = "Heavy attacks released at full charge" )
        int32 getChargedSwingCount() const { return kMetroidvaniaField<ChargedSwingCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.AttackReady", Tooltip = "1 when the player's attack cooldown is over" )
        int32 isAttackReady() const { return kMetroidvaniaField<AttackCooldown>.read( getTarget() ).isActive() ? 0 : 1; }

        // ---- 적 · 도구 ----
        /** @brief 플레이어에게 가장 가까운 산 적의 체력입니다. 싸울 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.EnemyHealth", Tooltip = "Health of the living enemy nearest to the player" )
        optional<float32> findNearestEnemyHealth() const
        {
            const vector<Enemy>&    listEnemy = getTarget().getEnemies();
            NearestList<float32, 1> nearest;
            for ( size_t index = 0; getRun().has_value() && index < listEnemy.size(); ++index )
            {
                if ( getTarget().isEnemyAlive( index ) )
                    nearest.offer( computePlayerDistanceSquared( listEnemy[index] ), listEnemy[index]._duelist.getHealthStateMachine().getHealth() );
            }
            return nearest.getBest();
        }
        /** @brief 플레이어에게 가장 가까운 산 패턴 적이 들어선 단계 수입니다. 그런 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.EnemyPhase", Tooltip = "Pattern phases entered by the nearest living enemy with a pattern" )
        optional<int32> findNearestEnemyPhase() const
        {
            const vector<Enemy>&  listEnemy = getTarget().getEnemies();
            NearestList<int32, 1> nearest;
            for ( size_t index = 0; getRun().has_value() && index < listEnemy.size(); ++index )
            {
                if ( listEnemy[index]._brain.has_value() && getTarget().isEnemyAlive( index ) )
                    nearest.offer( computePlayerDistanceSquared( listEnemy[index] ), listEnemy[index]._brain->getPhaseCount() );
            }
            return nearest.getBest();
        }
        /** @brief 가장 먼저 닿는 적 공격까지 남은 시간(s)입니다. 준비 동작 중인 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.EnemyStartup", Tooltip = "Seconds until the next enemy attack lands" )
        optional<float32> findEnemyStartup() const
        {
            const vector<Enemy>& listEnemy = getTarget().getEnemies();
            optional<float32>    shortest;
            for ( size_t index = 0; getRun().has_value() && index < listEnemy.size(); ++index )
            {
                const Countdown& startup    = listEnemy[index]._startup;
                const bool       bWindingUp = getTarget().isEnemyAlive( index ) && startup.isActive();
                const bool       bShorter   = shortest.has_value() == false || startup.getRemaining() < *shortest;
                if ( bWindingUp && bShorter )
                    shortest = startup.getRemaining();
            }
            return shortest;
        }
        FUNCTION( Watch = "Metroidvania.Executions", Tooltip = "Finishing blows on posture-broken enemies" )
        int32 getExecutionCount() const { return getTarget().getExecution()._count; }
        FUNCTION( Watch = "Metroidvania.Carves", Tooltip = "Materials carved from enemy parts" )
        int32 getCarveCount() const { return kMetroidvaniaField<CarveCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.InkSplashes", Tooltip = "Ink bursts left by hits on enemies" )
        int32 getInkCount() const { return getTarget().getInk()._count; }
        FUNCTION( Watch = "Metroidvania.ToolsFlying", Tooltip = "Thrown tools in flight" )
        int32 getFlyingToolCount() const { return static_cast<int32>( getTarget().getTools().size() ); }
        FUNCTION( Watch = "Metroidvania.ToolHits", Tooltip = "Thrown tools that hit an enemy" )
        int32 getToolHitCount() const { return kMetroidvaniaField<ToolHitCount>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Thoughts", Tooltip = "Thoughts heard" )
        int32 getThoughtCount() const { return kMetroidvaniaField<ThoughtCount>.read( getTarget() ); }

        // ---- 죽음 · 물약 · 부적 ----
        FUNCTION( Watch = "Metroidvania.CorpseCurrency", Tooltip = "Currency lying in the player's corpse (0 = no corpse)" )
        optional<int32> findCorpseCurrency() const
        {
            return getRun().transform( []( const State& run )
            { return run._deathRest.getCorpse()._amount; } );
        }
        FUNCTION( Watch = "Metroidvania.FlaskCount", Tooltip = "Flask charges left" )
        optional<int32> findFlaskCharges() const
        {
            return getRun().transform( []( const State& run )
            { return run._deathRest.getFlaskCharges(); } );
        }
        FUNCTION( Watch = "Metroidvania.FlaskMax", Tooltip = "Flask charge cap after upgrades" )
        optional<int32> findFlaskMaxCharges() const
        {
            return getRun().transform( []( const State& run )
            { return run._deathRest.getFlaskMaxCharges(); } );
        }
        FUNCTION( Watch = "Metroidvania.FlaskHeal", Tooltip = "Health one flask drink restores after potency upgrades" )
        optional<float32> findFlaskHeal() const
        {
            return getRun().transform( []( const State& run )
            { return run._deathRest.computeFlaskHeal(); } );
        }
        FUNCTION( Watch = "Metroidvania.Notches", Tooltip = "Charm notches after upgrades" )
        optional<int32> findNotchCount() const
        {
            return getRun().transform( []( const State& run )
            { return run._loadout.getNotchCount(); } );
        }
        FUNCTION( Watch = "Metroidvania.CharmsEquipped", Tooltip = "Charms worn" )
        optional<int32> findEquippedCharmCount() const
        {
            return getRun().transform( []( const State& run )
            { return static_cast<int32>( run._loadout.getEquipped().size() ); } );
        }
        FUNCTION( Watch = "Metroidvania.CharmCursor", Tooltip = "Index of the selected charm" )
        int32 getCharmCursor() const { return kMetroidvaniaField<CharmCursor>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.Crest", Tooltip = "Index of the crest worn" )
        int32 getCrestIndex() const { return kMetroidvaniaField<Crest>.read( getTarget() ); }

        // ---- 탐험 ----
        FUNCTION( Watch = "Metroidvania.Abilities", Tooltip = "Abilities gained" )
        optional<int32> findAbilityCount() const
        {
            return getRun().transform( []( const State& run )
            { return static_cast<int32>( run._abilities.getAbilities().size() ); } );
        }
        FUNCTION( Watch = "Metroidvania.VisitedAreas", Tooltip = "Rooms visited" )
        int32 getVisitedAreaCount() const { return getTarget().getAreaGraph().getVisitedCount(); }
        FUNCTION( Watch = "Metroidvania.MapAreas", Tooltip = "Rooms drawn on the map screen" )
        optional<int32> findMapAreaCount() const
        {
            return getRun().transform( []( const State& run )
            { return run._mapState.computeShownAreaCount(); } );
        }
        FUNCTION( Watch = "Metroidvania.Exploration", Tooltip = "Visited rooms over all rooms (0..1); empty before the game opens" )
        optional<float32> findExplorationRatio() const
        {
            return getRun().transform( []( const State& run )
            { return run._mapState.computeExplorationRatio(); } );
        }
        FUNCTION( Watch = "Metroidvania.Collection", Tooltip = "Collected pickups over all pickups (0..1); empty before the game opens" )
        optional<float32> findCollectionRatio() const
        {
            return getRun().transform( []( const State& run )
            { return run._mapState.computeCollectionRatio(); } );
        }
        FUNCTION( Watch = "Metroidvania.CompassShows", Tooltip = "1 when the compass shows the current room on the HUD" )
        int32 isCompassShown() const { return getTarget().findCompassRoom().empty() ? 0 : 1; }
        FUNCTION( Watch = "Metroidvania.QuestsDone", Tooltip = "Board quests rewarded" )
        int32 getQuestDoneCount() const { return static_cast<int32>( kMetroidvaniaField<QuestDone>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Metroidvania.RushRound", Tooltip = "Enemies beaten in the running boss-rush; 0 when none runs" )
        int32 getRushRound() const { return kMetroidvaniaField<RushRound>.read( getTarget() ); }
        FUNCTION( Watch = "Metroidvania.RushesCleared", Tooltip = "Rush challenges won" )
        int32 getRushClearCount() const { return kMetroidvaniaField<RushClearCount>.read( getTarget() ); }

    private:
        /** @brief 열린 판의 규칙 상태입니다. 열리지 않은 판이면 비어 있다. */
        const optional<State>& getRun() const { return kMetroidvaniaField<Run>.read( getTarget() ); }
        bool                   isInExplore() const { return getTarget().isAcceptingInput() && getTarget().getPhase() == MetroidvaniaPhase::Explore; }
        float32                computePlayerDistanceSquared( const Enemy& enemy ) const { return float2::getDistanceSquared( enemy._position, getTarget().getMotor().getPosition() ); }
    };
} // namespace sw

#include "MetroidvaniaGameModeDevEntries.cpp.gen.inl"
