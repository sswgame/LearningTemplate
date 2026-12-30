#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Component/MonsterCollectorGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMonsterCollectorField{};
        template <>
        constexpr PrivateField<&MonsterCollectorGameModeComponent::_fieldMonster> kMonsterCollectorField<struct FieldMonster>{};
        template <>
        constexpr PrivateField<&MonsterCollectorGameModeComponent::_run> kMonsterCollectorField<struct Run>{};
    } // namespace

    /**
     * @struct MonsterCollectorGameModeDevEntries
     * @brief `MonsterCollectorGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct MonsterCollectorGameModeDevEntries final : DevEntryExtension<MonsterCollectorGameModeDevEntries, MonsterCollectorGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 감시 값: 들판에 보이는 야생의 수(0 · 1)입니다. */
        FUNCTION( Watch = "MonsterCollector.FieldMonsters", Tooltip = "Wild monsters visible in the field" )
        int32 getFieldMonsterCount() const { return kMonsterCollectorField<FieldMonster>.read( getTarget() )._speciesID.empty() ? 0 : 1; }
        /** @brief 감시 값: 명령을 받는 플레이어 자리의 순서입니다(1:1 과 전투 밖은 0). */
        FUNCTION( Watch = "MonsterCollector.CommandSlot", Tooltip = "Battle slot the next player command goes to" )
        int32 getCommandSlot() const { return getTarget().getPhase() == MonsterCollectorPhase::Battle ? getTarget().getCommandPosition() / MonsterBattle::kTeamCount : 0; }
        /** @brief 감시 값: 플레이어 편에서 서 있는 개체 수입니다(전투 밖은 0). */
        FUNCTION( Watch = "MonsterCollector.PlayerStanding", Tooltip = "Player monsters standing in the battle" )
        int32 getPlayerStandingCount() const { return getTarget().getPhase() == MonsterCollectorPhase::Battle ? getTarget().getBattle().countStanding( kPlayerTeam ) : 0; }
        /** @brief 감시 값: 상대 편에서 서 있는 개체 수입니다(전투 밖은 0). */
        FUNCTION( Watch = "MonsterCollector.FoeStanding", Tooltip = "Opposing monsters standing in the battle" )
        int32 getFoeStandingCount() const { return getTarget().getPhase() == MonsterCollectorPhase::Battle ? getTarget().getBattle().countStanding( kEnemyTeam ) : 0; }
        /** @brief 야생 상대의 HP 입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "MonsterCollector.FoeHP", Tooltip = "HP of the wild monster (0 outside a battle)" )
        int32 getFoeHP() const
        {
            if ( getTarget().getPhase() != MonsterCollectorPhase::Battle )
                return 0;
            // 2:2 에서 첫 자리가 비었으면 남은 상대의 HP 다.
            const MonsterBattle& battle   = getTarget().getBattle();
            const int32          position = battle.isStanding( kEnemyTeam ) ? kEnemyTeam : MonsterBattle::computePosition( kEnemyTeam, battle.getSlotCount() - 1 );
            return battle.getActive( position )._hp;
        }
        /** @brief 감시 값: 첫 상대 자리의 스피드 단계(−6..+6)입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "MonsterCollector.FoeSpeedStage", Tooltip = "Speed stage of the first opposing monster (0 outside a battle)" )
        int32 getFoeSpeedStage() const { return getTarget().getPhase() == MonsterCollectorPhase::Battle ? getTarget().getBattle().getStage( kEnemyTeam, MonsterStat::Speed ) : 0; }
        /** @brief 감시 값: 첫 플레이어 자리에 나선 파티 순서입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "MonsterCollector.ActiveIndex", Tooltip = "Party index of the monster in the first player slot (0 outside a battle)" )
        int32 getActiveIndex() const { return getTarget().getPhase() == MonsterCollectorPhase::Battle ? getTarget().getBattle().getActiveIndex( kPlayerTeam ) : 0; }
        /** @brief 감시 값: 명령을 받는 개체의 첫 기술 칸에 남은 PP 입니다. 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "MonsterCollector.LeadPP", Tooltip = "PP left in the first move slot of the monster that takes the commands" )
        optional<int32> findLeadPP() const
        {
            const MonsterInstance* const pLead = getTarget().findLead();
            if ( pLead == nullptr )
                return nullopt;
            return pLead->_arrMove[0]._pp;
        }
        /** @brief 감시 값: 명령을 받는 개체의 종 id 입니다. 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "MonsterCollector.LeadSpecies", Tooltip = "Species id of the monster that takes the commands" )
        optional<string> findLeadSpecies() const
        {
            const MonsterInstance* const pLead = getTarget().findLead();
            if ( pLead == nullptr )
                return nullopt;
            return string( pLead->_speciesID.c_str() );
        }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(보관함이 아직 없다). */
        FUNCTION( Watch = "MonsterCollector.PartySize", Tooltip = "Monsters in the party" )
        optional<int32> findPartySize() const { return kMonsterCollectorField<Run>.read( getTarget() ).has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getPartySize" ) } : nullopt; }
        FUNCTION( Watch = "MonsterCollector.LeaderXP", Tooltip = "Total experience of the first party monster" )
        optional<int32> findLeaderXP() const { return kMonsterCollectorField<Run>.read( getTarget() ).has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getLeaderXP" ) } : nullopt; }
        FUNCTION( Watch = "MonsterCollector.PartyEggs", Tooltip = "Eggs still in the party" )
        optional<int32> findPartyEggCount() const
        {
            return kMonsterCollectorField<Run>.read( getTarget() ).transformWith( getTarget(), []( const MonsterCollectorGameModeComponent& mode )
            {
                return ContainerUtil::countIf( mode.getStorage().getParty(), []( const MonsterInstance& monster )
                { return monster.isEgg(); } );
            } );
        }
        FUNCTION( Watch = "MonsterCollector.BoxSize", Tooltip = "Monsters in the box" )
        optional<int32> findBoxSize() const
        {
            return kMonsterCollectorField<Run>.read( getTarget() ).transformWith( getTarget(), []( const MonsterCollectorGameModeComponent& mode )
            { return static_cast<int32>( mode.getStorage().getBox().size() ); } );
        }
        FUNCTION( Watch = "MonsterCollector.DexSeen", Tooltip = "Species met" )
        optional<int32> findDexSeen() const
        {
            return kMonsterCollectorField<Run>.read( getTarget() ).transformWith( getTarget(), []( const MonsterCollectorGameModeComponent& mode )
            { return mode.getStorage().getSeenCount(); } );
        }
        FUNCTION( Watch = "MonsterCollector.DexCaught", Tooltip = "Species owned at some point" )
        optional<int32> findDexCaught() const
        {
            return kMonsterCollectorField<Run>.read( getTarget() ).transformWith( getTarget(), []( const MonsterCollectorGameModeComponent& mode )
            { return mode.getStorage().getCaughtCount(); } );
        }
        FUNCTION( Watch = "MonsterCollector.LeaderFriendship", Tooltip = "Friendship of the first party monster" )
        optional<int32> findLeaderFriendship() const
        {
            return kMonsterCollectorField<Run>.read( getTarget() ).transformWith( getTarget(), []( const MonsterCollectorGameModeComponent& mode )
            { return mode.getStorage().getParty().front()._friendship._value; } );
        }
    };
} // namespace sw

#include "MonsterCollectorGameModeDevEntries.cpp.gen.inl"
