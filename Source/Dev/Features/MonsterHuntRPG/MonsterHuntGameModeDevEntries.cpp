#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Component/MonsterHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMonsterHuntField{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_progress> kMonsterHuntField<struct Progress>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_run> kMonsterHuntField<struct Run>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_questLog> kMonsterHuntField<struct QuestLogValue>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_contract> kMonsterHuntField<struct Contract>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_pCatalog> kMonsterHuntField<struct Catalog>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_monster> kMonsterHuntField<struct Monster>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_dodge> kMonsterHuntField<struct Dodge>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_monsterStatus> kMonsterHuntField<struct MonsterStatusValue>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_enrage> kMonsterHuntField<struct Enrage>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_listLearnedSkill> kMonsterHuntField<struct LearnedSkill>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_attackCooldown> kMonsterHuntField<struct AttackCooldown>{};
        template <>
        constexpr PrivateField<&MonsterHuntGameModeComponent::_attackReach> kMonsterHuntField<struct AttackReach>{};
    } // namespace

    /**
     * @struct MonsterHuntGameModeDevEntries
     * @brief `MonsterHuntGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct MonsterHuntGameModeDevEntries final : DevEntryExtension<MonsterHuntGameModeDevEntries, MonsterHuntGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 저장한 피로도 · 직업 기록을 지웁니다(시나리오 · 테스트가 처음 상태에서 시작하게). */
        FUNCTION( DevCommand = "monsterhunt.resetProgress", Tooltip = "Erase the saved fatigue use and hunter job levels" )
        void resetProgress()
        {
            if ( getTarget().isStarted() == false )
                return;
            kMonsterHuntField<Progress>.edit( getTarget() ) = MonsterHuntProgress{};
            ReflectedMethod<void()>::call( getTarget(), "advanceFatigueDay" );
            ReflectedMethod<void()>::call( getTarget(), "refreshSignIntensity" );
            PlayerStatsSubsystem::resetProgress( getTarget(), kMonsterHuntField<Progress>.edit( getTarget() ) );
        }
        FUNCTION( Watch = "MonsterHunt.Reward", Tooltip = "Current offer, or the settled reward once the haggling closed" )
        optional<int32> findReward() const { return getRun().transformWith( getTarget(), &MonsterHuntGameModeComponent::getReward ); }
        FUNCTION( Watch = "MonsterHunt.Knowledge", Tooltip = "Bestiary knowledge level of the hunted monster" )
        optional<int32> findKnowledge() const { return getRun().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getKnowledge" ) } : nullopt; }
        /** @brief 계약 퀘스트를 마쳤으면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.QuestDone", Tooltip = "1 when the quest of the contract is completed" )
        optional<int32> findQuestDone() const
        {
            if ( getRun().has_value() == false )
                return nullopt;
            const MonsterHuntContractDef* const pContract = kMonsterHuntField<Catalog>.read( getTarget() )->findContract( kMonsterHuntField<Contract>.read( getTarget() ).key() ); // 열린 판의 계약은 validateSetup 이 보았다
            return pContract->_questID.empty() == false && kMonsterHuntField<QuestLogValue>.read( getTarget() )->getStatus( pContract->_questID ) == QuestStatus::Completed ? 1 : 0;
        }
        /** @brief 사냥하는 괴물을 쓰러뜨린 횟수입니다(감시 값). 열린 판에서만 부른다. */
        FUNCTION( Watch = "MonsterHunt.KillCount", Tooltip = "Kills of the hunted monster recorded in the bestiary" )
        optional<int32> findKillCount() const
        {
            return getRun().transform( [this]( const MonsterHuntGameModeComponent::State& )
            { return ReflectedMethod<const MonsterHuntBestiary&()>::call( getTarget(), "getBestiary" ).getKillCount( kMonsterHuntField<Monster>.read( getTarget() ).key() ); } );
        }
        /** @brief 단서 @p clueID 를 이미 찾았으면 1 입니다(감시 값, 지난 단계의 단서 포함). 열린 판에서만 값이 있다. */
        FUNCTION( Watch = "MonsterHunt.ClueFound", Tooltip = "1 when the clue (key) is already found, including the clues of finished steps" )
        optional<int32> findClueFound( const hashed_string& clueID ) const
        {
            return getRun().transform( [this, &clueID]( const MonsterHuntGameModeComponent::State& )
            { return ReflectedMethod<const MonsterHuntInvestigation&()>::call( getTarget(), "getInvestigation" ).isClueFound( clueID ) ? 1 : 0; } );
        }
        /** @brief 지금 조사 단계 id 입니다(감시 값). 조사가 끝났으면 none 입니다. */
        FUNCTION( Watch = "MonsterHunt.Step", Tooltip = "Id of the investigation step in progress; none when solved" )
        string describeStep() const
        {
            const hashed_string stepID = getRun().has_value() ? ReflectedMethod<const MonsterHuntInvestigation&()>::call( getTarget(), "getInvestigation" ).getStepID() : hashed_string{};
            return stepID.empty() ? string( "none" ) : string( stepID.c_str() );
        }
        /** @brief 지금 끼운 스킬 수입니다(열린 그룹만, 감시 값). */
        FUNCTION( Watch = "MonsterHunt.EquippedSkills", Tooltip = "Skills slotted in the open slot groups; only these give stats" )
        optional<int32> findEquippedSkillCount() const
        {
            if ( getRun().has_value() == false )
                return nullopt;
            vector<hashed_string> listEquipped;
            ReflectedMethod<const MonsterHuntMutagens&()>::call( getTarget(), "getMutagens" ).collectEquippedSkills( listEquipped );
            return static_cast<int32>( listEquipped.size() );
        }
        /** @brief 쌓인 아드레날린 포인트입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.AdrenalinePoints", Tooltip = "Whole adrenaline points the hunter holds" )
        optional<int32> findAdrenalinePoints() const
        {
            return getRun().transform( [this]( const MonsterHuntGameModeComponent::State& )
            { return getTarget().getCombat().getAdrenalinePoints(); } );
        }
        /** @brief 회피 · 구르기로 맞지 않는 중이면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.Invulnerable", Tooltip = "1 while a dodge or roll keeps the hunter untouchable" )
        int32 getInvulnerable() const { return kMonsterHuntField<Dodge>.read( getTarget() ).isActive() ? 1 : 0; }
        /** @brief 괴물에게 상태이상이 걸려 있으면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.StatusActive", Tooltip = "1 while a status (slow, poison) from a sign is on the monster" )
        int32 getStatusActive() const { return kMonsterHuntField<MonsterStatusValue>.read( getTarget() ).empty() ? 0 : 1; }
        FUNCTION( Watch = "MonsterHunt.Enraged", Tooltip = "1 while the monster is in a rage (hits harder and walks faster)" )
        int32 getEnraged() const { return kMonsterHuntField<Enrage>.read( getTarget() ).isActive() ? 1 : 0; }
        /** @brief 배운 스킬 랭크 수입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.LearnedSkills", Tooltip = "Skill ranks learned in this hunt" )
        int32 getLearnedSkillCount() const { return static_cast<int32>( kMonsterHuntField<LearnedSkill>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "MonsterHunt.SignIntensity", Tooltip = "Sign intensity (percent) from skills and mutagens" )
        optional<int32> findSignIntensity() const { return getRun().transformWith( getTarget(), &MonsterHuntGameModeComponent::getSignIntensity ); }
        FUNCTION( Watch = "MonsterHunt.OilHits", Tooltip = "Hits left on the blade oil" )
        optional<int32> findOilHits() const { return getRun().transformWith( getTarget(), &MonsterHuntGameModeComponent::getOilHits ); }
        FUNCTION( Watch = "MonsterHunt.Toxicity", Tooltip = "Potion toxicity" )
        optional<float32> findToxicity() const { return getRun().transformWith( getTarget(), &MonsterHuntGameModeComponent::getToxicity ); }
        /** @brief 공격 쿨다운이 끝났으면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.AttackReady", Tooltip = "1 when the attack cooldown is over" )
        int32 isAttackReady() const { return kMonsterHuntField<AttackCooldown>.read( getTarget() ).isActive() ? 0 : 1; }
        /** @brief 괴물이 칼에 닿는 거리면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.MonsterInReach", Tooltip = "1 when the monster is within the attack reach" )
        int32 getMonsterInReach() const
        { return getTarget().getPhase() == MonsterHuntPhase::Hunt && ReflectedMethod<float32()>::call( getTarget(), "computeMonsterDistance" ) <= kMonsterHuntField<AttackReach>.read( getTarget() ) ? 1 : 0; }

    private:
        const optional<MonsterHuntGameModeComponent::State>& getRun() const { return kMonsterHuntField<Run>.read( getTarget() ); }
    };
} // namespace sw

#include "MonsterHuntGameModeDevEntries.cpp.gen.inl"
