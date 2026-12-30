#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Component/JRPGGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kJRPGField{};
        template <>
        constexpr PrivateField<&JRPGGameModeComponent::_progress> kJRPGField<struct Progress>{};
        template <>
        constexpr PrivateField<&JRPGGameModeComponent::_run> kJRPGField<struct Run>{};
    } // namespace

    /**
     * @struct JRPGGameModeDevEntries
     * @brief `JRPGGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct JRPGGameModeDevEntries final : DevEntryExtension<JRPGGameModeDevEntries, JRPGGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 영구히 배운 패시브의 수(멤버 모두 합)입니다. */
        FUNCTION( Watch = "JRPG.LearnedPassives", Tooltip = "Passives the party learned for good" )
        int32 getLearnedPassiveCount() const
        {
            if ( kJRPGField<Run>.read( getTarget() ).has_value() == false )
                return 0;
            const PassiveRules rules = ReflectedMethod<PassiveRules()>::call( getTarget(), "makePassiveRules" );
            int32              count = 0;
            for ( const JRPGPassiveMastery& mastery : kJRPGField<Progress>.read( getTarget() )._listMastery )
            {
                for ( const PassiveDef& rule : rules._listPassive )
                {
                    count += mastery._loadout.isLearned( rules, rule._id ) ? 1 : 0;
                }
            }
            return count;
        }
        /** @brief 부직업이 있는 멤버의 수입니다. */
        FUNCTION( Watch = "JRPG.SubJobs", Tooltip = "Party members with a sub job" )
        int32 getSubJobCount() const
        {
            int32 count = 0;
            for ( int32 memberIndex = 0; kJRPGField<Run>.read( getTarget() ).has_value() && memberIndex < getTarget().getParty().getMemberCount(); ++memberIndex )
            {
                count += getTarget().getParty().getMember( memberIndex )._subClassID.empty() ? 0 : 1;
            }
            return count;
        }
        FUNCTION( Watch = "JRPG.LeaderResource", Tooltip = "Class resource of the first party member in the current or last battle" )
        optional<int32> findLeaderResource() const { return kJRPGField<Run>.read( getTarget() ).transformWith( *this, &JRPGGameModeDevEntries::getLeaderResource ); }
        /** @brief 저장한 챕터 · 입장 기록을 지웁니다(시나리오 · 테스트가 처음 상태에서 시작하게). */
        FUNCTION( DevCommand = "jrpg.resetStory", Tooltip = "Erase the saved hero chapters and dungeon entries" )
        void resetStory()
        {
            kJRPGField<Progress>.edit( getTarget() ) = JRPGStoryProgress{};
            ReflectedMethod<void()>::call( getTarget(), "prepareProgress" );
            PlayerStatsSubsystem::resetProgress( getTarget(), kJRPGField<Progress>.edit( getTarget() ) );
            if ( kJRPGField<Run>.read( getTarget() ).has_value() )
                ReflectedMethod<void()>::call( getTarget(), "applyPassive" );
        }
        /** @brief 커맨드를 끝낸 NPC 수입니다. */
        FUNCTION( Watch = "JRPG.FieldDone", Tooltip = "NPCs whose field command is finished" )
        int32 getFieldDoneCount() const { return static_cast<int32>( kJRPGField<Progress>.read( getTarget() )._listNPCDone.size() ); }
        /** @brief 지금 전투에서 살아 있는 적 수입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "JRPG.EnemiesAlive", Tooltip = "Living enemies of the current battle (0 outside a battle)" )
        int32 getEnemiesAlive() const
        {
            if ( getTarget().isInBattle() == false )
                return 0;
            return ContainerUtil::countIf( getTarget().getBattle().getEnemies(), []( const JRPGEnemyState& enemy )
            { return enemy.isAlive(); } );
        }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(전투가 아직 없다). */
        FUNCTION( Watch = "JRPG.BattleRound", Tooltip = "Rounds resolved in the current or last battle" )
        optional<int32> findBattleRound() const { return kJRPGField<Run>.read( getTarget() ).has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getBattleRound" ) } : nullopt; }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "JRPG.LeaderAttack", Tooltip = "Attack of the first party member (strength and gear)" )
        optional<int32> findLeaderAttack() const { return kJRPGField<Run>.read( getTarget() ).transformWith( getTarget(), &JRPGGameModeComponent::getLeaderAttack ); }
        FUNCTION( Watch = "JRPG.LeaderBoostPoint", Tooltip = "Boost points of the first party member in the current or last battle" )
        optional<int32> findLeaderBoostPoint() const { return kJRPGField<Run>.read( getTarget() ).transformWith( *this, &JRPGGameModeDevEntries::getLeaderBoostPoint ); }
        FUNCTION( Watch = "JRPG.ComboPoints", Tooltip = "Combo points gathered in the current or last battle" )
        optional<int32> findComboPoints() const
        {
            return kJRPGField<Run>.read( getTarget() ).transformWith( getTarget(), []( const JRPGGameModeComponent& mode )
            { return mode.getBattle().getComboPoints(); } );
        }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "JRPG.LeaderHP", Tooltip = "HP of the first party member" )
        optional<int32> findLeaderHP() const { return kJRPGField<Run>.read( getTarget() ).has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getLeaderHP" ) } : nullopt; }
        FUNCTION( Watch = "JRPG.LeaderXP", Tooltip = "Experience of the first party member" )
        optional<int32> findLeaderXP() const { return kJRPGField<Run>.read( getTarget() ).has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getLeaderXP" ) } : nullopt; }

    private:
        /** @brief 맨 앞 멤버의 직업 자원입니다. 열린 판에서만 부른다. */
        int32 getLeaderResource() const { return getTarget().getBattle().getResource( 0 ); }
        /** @brief 맨 앞 멤버의 부스트 점수입니다. 열린 판에서만 부른다. */
        int32 getLeaderBoostPoint() const { return getTarget().getBattle().getBoostPoint( 0 ); }
    };
} // namespace sw

#include "JRPGGameModeDevEntries.cpp.gen.inl"
