/**
 * @file MonsterHuntGameModeComponent.h
 * @brief 몬스터 사냥 RPG 키트(`Game_MonsterHuntRPG`)의 디렉터 — 의뢰 하나(보상 흥정 → 단서 조사 → 괴물 사냥)를 진행합니다.
 *        키트의 흥정(`MonsterHuntHaggle`) · 조사(`MonsterHuntInvestigation`) · 도감(`MonsterHuntBestiary`) · 전투 자원(`MonsterHuntCombat`) · 연금술(`MonsterHuntAlchemy`)을 씬 데이터로 열고 명령으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_MonsterHuntRPG` 의 `MonsterHuntViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          의뢰를 받은 뒤 스킬(`submitLearnSkill`)을 배워 슬롯에 끼우고 변이원(`submitMutagen`)을 끼운다 — 색이 맞는 스킬마다 변이원이 세지고, 배운 스킬이 대체 표식을 연다.
 *          단서를 모두 찾으면 도감 지식이 오르고 소굴의 괴물이 나온다. 괴물의 체력 · 공격은 씬 데이터, 오일 · 표식의 배율은 상성표다.
 *          괴물을 쓰러뜨리면 승리, 플레이어가 쓰러지면 패배다. 판이 끝나면 `_resultHold` 뒤 미니게임을 끝내고(디렉터 계약 ③) 흥정한 보상을 결과 값으로 낸다.
 *          장르 완결 루프 시나리오: `dev/game/automation/monster_hunt_rpg/monster_hunt_rpg_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntAlchemy.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntBestiary.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCombat.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntInvestigation.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntMutagens.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntProgress.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 몬스터 사냥 판의 진행 단계입니다(감시 값 `MonsterHunt.Phase` 의 수). 승패(괴물 처치 · 사냥꾼 쓰러짐)는 베이스의 결과(`getMatchResult`)다. */
    ENUM()
    enum class MonsterHuntPhase : uint8
    {
        Haggle = 0,  ///< 의뢰인과 보상을 흥정한다
        Investigate, ///< 단서를 찾는다
        Hunt,        ///< 괴물과 싸운다
    };

    /**
     * @brief 의뢰가 열린 동안의 규칙 상태 여섯(흥정 · 조사 · 도감 · 전투 자원 · 연금술 · 변이원 슬롯)입니다. 같은 카탈로그로 한꺼번에 만들어진다.
     * @details 카탈로그 없는 규칙 상태가 형식으로 없다: 여섯은 기본 생성자가 없고 디렉터는 의뢰를 열 때 이 묶음을 `optional` 로 쥔다(없으면 열리지 않은 판).
     *          열기 전 값은 디렉터의 `find…` 가 빈 값으로 답하고, 상태 참조(`getHaggle` 등)는 열린 판에서만 부른다.
     */
    struct SW_KIT_API MonsterHuntGameState
    {
        MonsterHuntHaggle        _haggle;
        MonsterHuntInvestigation _investigation;
        MonsterHuntBestiary      _bestiary;
        MonsterHuntCombat        _combat;
        MonsterHuntAlchemy       _alchemy;
        MonsterHuntMutagens      _mutagens;

        MonsterHuntGameState( MonsterHuntHaggle&& haggle, MonsterHuntInvestigation&& investigation, MonsterHuntBestiary&& bestiary, MonsterHuntCombat&& combat, MonsterHuntAlchemy&& alchemy,
                              MonsterHuntMutagens&& mutagens )
            : _haggle{ std::move( haggle ) }
            , _investigation{ std::move( investigation ) }
            , _bestiary{ std::move( bestiary ) }
            , _combat{ std::move( combat ) }
            , _alchemy{ std::move( alchemy ) }
            , _mutagens{ std::move( mutagens ) }
        {
        }
    };

    /**
     * @class MonsterHuntGameModeComponent
     * @brief 흥정(올리기 · 받기) → 조사(걷기 · 단서) → 사냥(공격 · 회피 · 표식 · 오일 · 물약) → 승리 · 패배를 명령으로 진행합니다.
     */
    REFLECT( Category = "MonsterHuntRPG", DisplayName = "Monster Hunt Game Mode", Tooltip = "Runs one MonsterHuntRPG contract: haggling, clue investigation and the hunt from commands" )
    class SW_KIT_API MonsterHuntGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit MonsterHuntGameModeComponent( GameObject& owner );
        ~MonsterHuntGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 지금 제안보다 `_askStep` 높은 보상을 요구합니다. 받아들이거나 결렬되면 조사로 넘어갑니다. 흥정 중이 아니면 false 입니다. */
        [[nodiscard]] bool submitRaise();
        /** @brief 지금 제안을 받고 조사로 넘어갑니다. 흥정 중이 아니면 false 입니다. */
        [[nodiscard]] bool submitAccept();
        /** @brief 걷는 축을 넘깁니다. 다음 걸음이 쓰고 마지막 값으로 덮습니다. 걸을 수 없는 단계면 받지 않고 false 입니다. */
        [[nodiscard]] bool submitMove( float2 move );
        /** @brief 감각 반경 안의 열린 단서 하나를 조사합니다. 마지막 단서를 찾으면 괴물이 나옵니다. 찾은 것이 없으면 false 입니다. */
        [[nodiscard]] bool submitInvestigate();
        /**
         * @brief 칼을 휘두릅니다(@p bStrong 이면 강한 공격). 쿨다운과 스태미나를 쓰고, 닿으면 오일 · 아드레날린을 반영한 피해를 줍니다.
         * @return 휘둘렀으면(빗나가도) true 입니다. 사냥 중이 아니거나 쿨다운 중이거나 스태미나가 모자라면 false 입니다.
         */
        [[nodiscard]] bool submitAttack( bool bStrong );
        /** @brief 회피합니다. `_dodgeDuration` 동안 맞지 않습니다. 스태미나가 모자라면 false 입니다. */
        [[nodiscard]] bool submitDodge();
        /** @brief 표식을 겁니다(@p bAlternate 면 대체 시전). 닿으면 위력(변이원 · 스킬 능력치와 상성 반영)만큼 피해를 줍니다. 스태미나 · 스킬이 모자라거나 닿지 않으면 false 입니다. */
        [[nodiscard]] bool submitSign( bool bAlternate );
        /** @brief 스킬 트리에서 지금 배울 수 있는 첫 스킬을 배우고 첫 빈 슬롯에 끼웁니다. 배울 것이 없거나 의뢰 중이 아니면 false 입니다. */
        [[nodiscard]] bool submitLearnSkill();
        /** @brief 가진 변이원 하나를 변이원이 없는 첫 열린 슬롯 그룹에 끼웁니다. 남은 것이 없거나 열린 그룹이 없으면 false 입니다. */
        [[nodiscard]] bool submitMutagen();
        /** @brief 칼에 오일을 바릅니다. 남은 사용 횟수가 없으면 false 입니다. */
        [[nodiscard]] bool submitOil();
        /** @brief 재료로 연금술 물건을 만듭니다(`_brewRecipe`). 만든 오일 · 물약은 사용 횟수가 가득 찬다. 레시피를 적지 않은 판이거나 재료가 모자라면 false 입니다. */
        [[nodiscard]] bool submitBrew();
        /** @brief 물약을 마십니다. 효과 동안 `_potionHealPerSecond` 로 회복합니다. 횟수가 없거나 독성이 넘치면 false 입니다. */
        [[nodiscard]] bool submitPotion();
        /** @brief 폭탄(`_bomb`)을 던집니다. 괴물이 표식 거리 안이고 가방에 폭탄과 사용 횟수가 있어야 하며, 폭탄의 속성으로 `_bombDamage` 피해를 줍니다. 아니면 false 입니다. */
        [[nodiscard]] bool submitBomb();
        /** @brief 도감의 책을 읽어 사냥하는 괴물의 지식을 읽기 단계까지 올립니다. 오른 것이 없으면 false 입니다. */
        [[nodiscard]] bool submitReadBook();
        /** @brief 쌓인 아드레날린 포인트를 모두 써서 포인트마다 `_adrenalineHeal` 만큼 체력을 채웁니다(사냥 중). 포인트가 없으면 false 입니다. */
        [[nodiscard]] bool submitAdrenaline();
        /** @brief 구릅니다. 스태미나 `roll` 값을 쓰고 `_rollDuration` 동안 맞지 않습니다. 스태미나가 모자라면 false 입니다. */
        [[nodiscard]] bool submitRoll();
        /** @brief 훈련으로 사냥꾼 레벨을 `_levelUpGain` 만큼 올려 변이원 슬롯 그룹을 엽니다(한 판에 한 번). 훈련이 없는 판이거나 이미 했으면 false 입니다. */
        [[nodiscard]] bool submitLevelUp();
        /** @brief 첫 장착 스킬을 슬롯에서 뺍니다(배운 채로 능력치만 빠진다). 배운 스킬을 다시 끼우는 것은 `submitLearnSkill` 입니다. 끼운 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool submitUnequip();

        // ---- 피로도 · 직업(판을 넘어 남는다) ----
        /** @brief 지금 직업을 바꿉니다. 사냥 중이거나 모르는 직업 · 선행 레벨 미달이면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "monsterhunt.job", Tooltip = "Take the given hunter job" ) bool submitJob( const hashed_string& jobID );
        /** @brief 고를 수 있는 다음 직업으로 바꿉니다(입력용). 바꿀 직업이 없으면 false 입니다. */
        [[nodiscard]] bool submitNextJob();
        /** @brief 저장한 피로도 · 직업 기록을 지웁니다(시나리오 · 테스트가 처음 상태에서 시작하게). */
        FUNCTION( DevCommand = "monsterhunt.resetProgress", Tooltip = "Erase the saved fatigue use and hunter job levels" )
        void resetProgress();
        /** @brief 남은 일일 피로도입니다(휴식 보너스 포함). */
        FUNCTION( Watch = "MonsterHunt.Fatigue", Tooltip = "Daily contract fatigue left, rest bonus included" )
        int32 getFatigueLeft() const;
        /** @brief 지금 직업의 레벨입니다. 직업이 없으면 0 입니다. */
        FUNCTION( Watch = "MonsterHunt.JobLevel", Tooltip = "Level of the current hunter job (0 = no job)" )
        int32          getJobLevel() const { return _progress._job.getLevel( _progress._job.getMainJob() ); }
        const JobTree& getJobTree() const { return _progress._job; }

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 규칙 상태 참조는 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireRun`). */
        const MonsterHuntInvestigation& getInvestigation() const { return requireRun()._investigation; }
        const MonsterHuntHaggle&        getHaggle() const { return requireRun()._haggle; }
        const MonsterHuntBestiary&      getBestiary() const { return requireRun()._bestiary; }
        const MonsterHuntCombat&        getCombat() const { return requireRun()._combat; }
        const MonsterHuntAlchemy&       getAlchemy() const { return requireRun()._alchemy; }
        FUNCTION( Watch = "MonsterHunt.Phase", Tooltip = "MonsterHuntPhase name of the monster hunt" )
        MonsterHuntPhase getPhase() const { return _phase; }
        /** @brief 지금 제안(흥정이 끝났으면 받을 보상)입니다. 열린 판에서만 부른다. */
        int32 getReward() const { return getHaggle().isClosed() ? getHaggle().getFinalReward() : getHaggle().getOffer(); }
        FUNCTION( Watch = "MonsterHunt.Reward", Tooltip = "Current offer, or the settled reward once the haggling closed" )
        optional<int32> findReward() const { return _run.transformWith( *this, &MonsterHuntGameModeComponent::getReward ); }
        /** @brief 사냥하는 괴물의 도감 지식 단계입니다. 열린 판에서만 부른다. */
        int32 getKnowledge() const { return getBestiary().getKnowledge( _monster.key() ); }
        FUNCTION( Watch = "MonsterHunt.Knowledge", Tooltip = "Bestiary knowledge level of the hunted monster" )
        optional<int32> findKnowledge() const { return _run.transformWith( *this, &MonsterHuntGameModeComponent::getKnowledge ); }
        /** @brief 조사한 단서 수입니다. */
        int32                      getFoundClueCount() const { return _foundClueCount; }
        const MonsterHuntMutagens& getMutagens() const { return requireRun()._mutagens; }
        const SkillTreeState&      getSkills() const { return _skills; }
        /** @brief 계약 퀘스트를 마쳤으면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.QuestDone", Tooltip = "1 when the quest of the contract is completed" )
        optional<int32> findQuestDone() const;
        /** @brief 사냥하는 괴물을 쓰러뜨린 횟수입니다(감시 값). 열린 판에서만 부른다. */
        FUNCTION( Watch = "MonsterHunt.KillCount", Tooltip = "Kills of the hunted monster recorded in the bestiary" )
        optional<int32> findKillCount() const
        {
            return _run.transform( [this]( const MonsterHuntGameState& )
            { return getBestiary().getKillCount( _monster.key() ); } );
        }
        /** @brief 단서 @p clueID 를 이미 찾았으면 1 입니다(감시 값, 지난 단계의 단서 포함). 열린 판에서만 값이 있다. */
        FUNCTION( Watch = "MonsterHunt.ClueFound", Tooltip = "1 when the clue (key) is already found, including the clues of finished steps" )
        optional<int32> findClueFound( const hashed_string& clueID ) const
        {
            return _run.transform( [this, &clueID]( const MonsterHuntGameState& )
            { return getInvestigation().isClueFound( clueID ) ? 1 : 0; } );
        }
        /** @brief 지금 조사 단계 id 입니다(감시 값). 조사가 끝났으면 none 입니다. */
        FUNCTION( Watch = "MonsterHunt.Step", Tooltip = "Id of the investigation step in progress; none when solved" )
        string describeStep() const;
        /** @brief 사냥꾼 레벨입니다(설정 레벨 + 훈련으로 오른 레벨, 감시 값). */
        FUNCTION( Watch = "MonsterHunt.HunterLevel", Tooltip = "Hunter level: the scene level plus the training levels" )
        int32 getHunterLevel() const { return _hunterLevel + _bonusLevel; }
        /** @brief 지금 끼운 스킬 수입니다(열린 그룹만, 감시 값). */
        FUNCTION( Watch = "MonsterHunt.EquippedSkills", Tooltip = "Skills slotted in the open slot groups; only these give stats" )
        optional<int32> findEquippedSkillCount() const;
        /** @brief 쌓인 아드레날린 포인트입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.AdrenalinePoints", Tooltip = "Whole adrenaline points the hunter holds" )
        optional<int32> findAdrenalinePoints() const
        {
            return _run.transform( [this]( const MonsterHuntGameState& )
            { return getCombat().getAdrenalinePoints(); } );
        }
        /** @brief 회피 · 구르기로 맞지 않는 중이면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.Invulnerable", Tooltip = "1 while a dodge or roll keeps the hunter untouchable" )
        int32 getInvulnerable() const { return _dodge.isActive() ? 1 : 0; }
        /** @brief 괴물에게 상태이상이 걸려 있으면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.StatusActive", Tooltip = "1 while a status (slow, poison) from a sign is on the monster" )
        int32 getStatusActive() const { return _monsterStatus.empty() ? 0 : 1; }
        FUNCTION( Watch = "MonsterHunt.Enraged", Tooltip = "1 while the monster is in a rage (hits harder and walks faster)" )
        int32 getEnraged() const { return _enrage.isActive() ? 1 : 0; }
        /** @brief 배운 스킬 랭크 수입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.LearnedSkills", Tooltip = "Skill ranks learned in this hunt" )
        int32 getLearnedSkillCount() const { return static_cast<int32>( _listLearnedSkill.size() ); }
        /** @brief 변이원과 스킬이 더한 표식 위력(%)입니다. 끼운 스킬 · 변이원 · 레벨이 바뀔 때 `refreshSignIntensity` 가 다시 구한 값이라 HUD 가 프레임마다 불러도 능력치를 다시 모으지 않는다. */
        int32 getSignIntensity() const { return _signIntensity; }
        FUNCTION( Watch = "MonsterHunt.SignIntensity", Tooltip = "Sign intensity (percent) from skills and mutagens" )
        optional<int32> findSignIntensity() const { return _run.transformWith( *this, &MonsterHuntGameModeComponent::getSignIntensity ); }
        int32           getPlayerHP() const { return _playerHP; }
        int32           getMonsterHP() const { return _monsterHP; }
        int32           getOilHits() const { return getAlchemy().getOilHits(); }
        FUNCTION( Watch = "MonsterHunt.OilHits", Tooltip = "Hits left on the blade oil" )
        optional<int32> findOilHits() const { return _run.transformWith( *this, &MonsterHuntGameModeComponent::getOilHits ); }
        float32         getToxicity() const { return getAlchemy().getToxicity(); }
        FUNCTION( Watch = "MonsterHunt.Toxicity", Tooltip = "Potion toxicity" )
        optional<float32> findToxicity() const { return _run.transformWith( *this, &MonsterHuntGameModeComponent::getToxicity ); }
        /** @brief 공격 쿨다운이 끝났으면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.AttackReady", Tooltip = "1 when the attack cooldown is over" )
        int32 isAttackReady() const { return _attackCooldown.isActive() ? 0 : 1; }
        /** @brief 괴물이 칼에 닿는 거리면 1 입니다(감시 값). */
        FUNCTION( Watch = "MonsterHunt.MonsterInReach", Tooltip = "1 when the monster is within the attack reach" )
        int32            getMonsterInReach() const { return _phase == MonsterHuntPhase::Hunt && computeMonsterDistance() <= _attackReach ? 1 : 0; }
        AbsolutePosition getPlayerPosition() const { return AbsolutePosition::fromGround( _playerPosition ); }
        AbsolutePosition getMonsterPosition() const { return AbsolutePosition::fromGround( _monsterPosition ); }
        FUNCTION( Watch = "MonsterHunt.PlayerX", Tooltip = "Absolute ground-plane X (m) of the hunter" )
        float32 getPlayerX() const { return _playerPosition._x; }
        /** @brief 감각 반경 안에서 지금 찾을 수 있는 단서입니다. */
        void collectNearbyClues( vector<const MonsterHuntClueDef*>& outListClue ) const;
        /** @brief 지금 지식으로 약점이 하나라도 보이면 true 입니다. 도감이 바뀔 때만 다시 구한 값이라 HUD 가 프레임마다 불러도 목록을 만들지 않는다. */
        bool isWeaknessKnown() const { return _bWeaknessKnown == SW_TRUE; }

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;
        /** @brief 승리면 흥정한 보상을 돈으로 냅니다. */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 씬 데이터의 id 가 모두 카탈로그에 있는지 봅니다. 모르는 id 가 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateSetup() const;
        /** @brief 받은 피해를 쌓고, 문턱을 넘으면 괴물이 분노합니다. */
        void addRage( int32 damage );
        /** @brief 열린 판의 규칙 상태입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const MonsterHuntGameState& requireRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        MonsterHuntGameState&       requireRun() { return _run.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 카탈로그와 씬 데이터로 규칙 상태 여섯을 만듭니다. 계약이 없거나 전투 수치가 범위 밖이면 빈 값입니다(까닭은 각 `make` 가 남긴다). */
        [[nodiscard]] optional<MonsterHuntGameState> makeRun();
        /** @brief 사냥꾼의 짐(오일 · 물약 · 명상할 술)으로 가방을 엽니다. */
        [[nodiscard]] bool initializeBag();
        /** @brief 계약이 적은 퀘스트를 일지에서 시작합니다. 적지 않은 계약이면 빈 일지다. 적었는데 퀘스트 카탈로그 · 퀘스트가 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool startQuest();
        /** @brief 씬의 스킬 트리를 열고 점수를 줍니다. 트리를 적지 않은 판은 스킬이 없다. */
        [[nodiscard]] bool initializeSkills();
        /** @brief 배운 스킬과 열린 그룹의 변이원이 더한 능력치입니다. */
        void computeStats( StatBlock& outStats ) const;
        /** @brief `getSignIntensity` 의 값을 지금 스킬 · 변이원 · 레벨로 다시 구합니다. 그 셋을 바꾸는 명령 · 판 열기 · 읽기가 끝에서 부른다. */
        void refreshSignIntensity();
        /** @brief `isWeaknessKnown` 의 값을 지금 도감으로 다시 구합니다. 도감이 바뀌는 판 열기 · 읽기 · 도감 알림 처리가 부른다. */
        void refreshWeaknessKnown();
        /** @brief 판이 돌고 흥정이 끝나 사냥꾼이 움직이는 단계면 true 입니다. */
        bool    isAlive() const { return isMatchEnded() == false && ( _phase == MonsterHuntPhase::Investigate || _phase == MonsterHuntPhase::Hunt ); }
        float32 computeMonsterDistance() const;
        /** @brief 저장한 진행을 읽고 피로도를 오늘로 맞춥니다. 플랫폼 저장이 없으면 컴포넌트가 든 값을 이어 씁니다. */
        void openProgress();
        void saveProgress() const;
        void advanceFatigueDay();
        /** @brief 오늘 남은 피로도로 지금 계약을 받을 수 있으면 true 입니다. 모자라면 로그를 남깁니다. */
        [[nodiscard]] bool pollCanPayFatigue();
        /** @brief 흥정이 끝났으면 피로도를 쓰고 명상으로 횟수를 채워 조사로 넘어갑니다. */
        void beginInvestigation();
        void beginHunt();
        void updateHunt( GameSeconds frameTime );
        /** @brief 괴물에게 속성 @p element 의 피해 @p baseDamage 를 줍니다(상성 반영). 쓰러지면 승리입니다. */
        void damageMonster( float32 baseDamage, const hashed_string& element );
        /** @brief 괴물의 체력을 @p damage 만큼 깎습니다(상성 없는 고정 피해). 쓰러지면 처치를 도감에 적고 승리로 끝냅니다. */
        void hurtMonster( int32 damage );
        /** @brief 상태이상 @p statusID 를 괴물에 겁니다(이미 걸려 있으면 시간만 새로 시작). 카탈로그에 없는 id 는 `validateSetup` 이 막았다. */
        void applyStatus( const hashed_string& statusID );
        /** @brief 걸린 상태이상의 시간 · 주기 피해를 진행합니다. 끝났으면 풉니다. 괴물이 걷는 배율(상태이상이 없으면 1)을 반환합니다. */
        float32 updateStatus( GameSeconds frameTime );
        /** @brief 배운 스킬 @p skillID 를 첫 빈 열린 슬롯에 끼웁니다. 끼웠으면 true 입니다. */
        bool equipInFreeSlot( const hashed_string& skillID );
        /** @brief 쌓인 도감 · 조사 알림을 로그로 냅니다. */
        void reportEvents();
        /** @brief 판을 @p result(`Win` · `Lose`)로 끝내고 결과를 보여 주는 시간을 셉니다. */
        void finishGame( MatchResult result );

    private:
        PROPERTY( Category = "Contract", DisplayName = "Contract", Tooltip = "Contract id (catalog)" )
        CatalogKey<MonsterHuntContractDef> _contract{};
        PROPERTY( Category = "Contract", DisplayName = "Monster", Tooltip = "Monster id (catalog) waiting at the lair" )
        CatalogKey<MonsterHuntMonsterDef> _monster{};
        PROPERTY( Category = "Contract", DisplayName = "Quests", Tooltip = "Quest catalog with the contract's quest; needed when the contract names one" )
        AssetRef<QuestCatalog> _quests;
        PROPERTY( Category = "Contract", DisplayName = "Ask Step", Tooltip = "Money asked above the current offer", Min = 1 )
        int32 _askStep{ 30 };
        PROPERTY( Category = "Gear", DisplayName = "Element Chart", Tooltip = "Oil and sign multipliers against the monster (required)" )
        AssetRef<ElementChart> _elementChart;
        PROPERTY( Category = "Gear", DisplayName = "Oil", Tooltip = "Oil item id (item catalog, <MonsterHuntAlchemy> fragment) in the bag" )
        CatalogKey<ItemDef> _oil{};
        PROPERTY( Category = "Gear", DisplayName = "Potion", Tooltip = "Potion item id (item catalog, <MonsterHuntAlchemy> fragment) in the bag" )
        CatalogKey<ItemDef> _potion{};
        PROPERTY( Category = "Gear", DisplayName = "Bomb", Tooltip = "Bomb item id (item catalog, <MonsterHuntAlchemy kind=Bomb>) in the bag; empty = no bombs" )
        CatalogKey<ItemDef> _bomb{};
        PROPERTY( Category = "Gear", DisplayName = "Bomb Damage", Tooltip = "Base damage of a thrown bomb (the bomb's element scales it)", Min = 0.0 )
        float32 _bombDamage{ 15.0f };
        PROPERTY( Category = "Gear", DisplayName = "Brew Recipe", Tooltip = "Recipe (recipe catalog) the hunter can brew; empty = no brewing" )
        CatalogKey<RecipeDef> _brewRecipe{};
        PROPERTY( Category = "Gear", DisplayName = "Brew Items", Tooltip = "Item ids in the bag at the start for brewing (list an id twice for two)" )
        vector<CatalogKey<ItemDef>> _listBrewItem{};
        PROPERTY( Category = "Gear", DisplayName = "Sign", Tooltip = "Sign id (catalog) the hunter casts" )
        CatalogKey<MonsterHuntSignDef> _sign{};
        PROPERTY( Category = "Skills", DisplayName = "Skill Trees", Tooltip = "Skill tree catalog; empty = a hunter without skills" )
        AssetRef<SkillTreeCatalog> _skillTreeCatalog;
        PROPERTY( Category = "Skills", DisplayName = "Skill Tree", Tooltip = "Tree id in the skill tree catalog" )
        CatalogKey<SkillTreeDef> _skillTree{};
        PROPERTY( Category = "Skills", DisplayName = "Skill Points", Min = 0 )
        int32 _skillPoints{ 0 };
        PROPERTY( Category = "Skills", DisplayName = "Hunter Level", Tooltip = "Level that opens skills and slot groups", Min = 1 )
        int32 _hunterLevel{ 1 };
        PROPERTY( Category = "Skills", DisplayName = "Mutagens", Tooltip = "Mutagen ids (catalog) the hunter carries" )
        vector<CatalogKey<MonsterHuntMutagenDef>> _listMutagen{};
        PROPERTY( Category = "Skills", DisplayName = "Attack Stat", Tooltip = "Stat (percent) from skills and mutagens that scales weapon damage" )
        hashed_string _attackStat{};
        PROPERTY( Category = "Gear", DisplayName = "Bag Slots", Min = 3 )
        int32 _bagSlotCount{ 8 };
        PROPERTY( Category = "Field", DisplayName = "Start", Tooltip = "Absolute ground-plane position (X, Z) the hunter starts at" )
        float2 _startPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Field", DisplayName = "Monster Spawn", Tooltip = "Absolute ground-plane position (X, Z) the monster comes from" )
        float2 _spawnPosition{ 16.0f, 0.0f };
        PROPERTY( Category = "Field", DisplayName = "Walk", Tooltip = "Speed, body radius (the monster's too) and the ground-plane box the hunter can walk in" )
        GroundWalkSettings _walkSettings{
            {-2.0f, -4.0f},
            {20.0f,  4.0f}
        };
        PROPERTY( Category = "Field", DisplayName = "Sense Radius", Tooltip = "Distance at which clues are sensed", Min = 0.1, Units = m )
        float32 _senseRadius{ 3.0f };
        PROPERTY( Category = "Hunter", DisplayName = "Max HP", Min = 1 )
        int32 _playerMaxHP{ 100 };
        PROPERTY( Category = "Hunter", DisplayName = "Fast Damage", Min = 0.0 )
        float32 _fastDamage{ 20.0f };
        PROPERTY( Category = "Hunter", DisplayName = "Strong Damage", Min = 0.0 )
        float32 _strongDamage{ 35.0f };
        PROPERTY( Category = "Hunter", DisplayName = "Fast Sound", Tooltip = "Sound event of the fast swing; empty = silent" )
        hashed_string _fastSound{};
        PROPERTY( Category = "Hunter", DisplayName = "Strong Sound", Tooltip = "Sound event of the strong swing; empty = silent" )
        hashed_string _strongSound{};
        PROPERTY( Category = "Hunter", DisplayName = "Attack Reach", Min = 0.1, Units = m )
        float32 _attackReach{ 2.0f };
        PROPERTY( Category = "Hunter", DisplayName = "Sign Reach", Min = 0.1, Units = m )
        float32 _signReach{ 5.0f };
        PROPERTY( Category = "Hunter", DisplayName = "Attack Cooldown", Min = 0.0, Units = s )
        Duration _attackCooldownDuration{ Duration::fromMilliseconds( 400 ) };
        PROPERTY( Category = "Hunter", DisplayName = "Dodge Time", Tooltip = "Seconds a dodge keeps the hunter untouchable", Min = 0.0, Units = s )
        Duration _dodgeDuration{ Duration::fromMilliseconds( 600 ) };
        PROPERTY( Category = "Hunter", DisplayName = "Roll Time", Tooltip = "Seconds a roll keeps the hunter untouchable", Min = 0.0, Units = s )
        Duration _rollDuration{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Hunter", DisplayName = "Adrenaline Heal", Tooltip = "HP one adrenaline point heals when spent", Min = 0 )
        int32 _adrenalineHeal{ 10 };
        PROPERTY( Category = "Skills", DisplayName = "Training Levels", Tooltip = "Levels one training adds (once per hunt); 0 = no training", Min = 0 )
        int32 _levelUpGain{ 0 };
        PROPERTY( Category = "Hunter", DisplayName = "Potion Heal", Tooltip = "HP per second while the potion lasts", Min = 0.0 )
        float32 _potionHealPerSecond{ 2.0f };
        PROPERTY( Category = "Monster", DisplayName = "Max HP", Min = 1 )
        int32 _monsterMaxHP{ 120 };
        PROPERTY( Category = "Monster", DisplayName = "Damage", Min = 0 )
        int32 _monsterDamage{ 15 };
        PROPERTY( Category = "Monster", DisplayName = "Reach", Min = 0.1, Units = m )
        float32 _monsterReach{ 1.5f };
        PROPERTY( Category = "Monster", DisplayName = "Speed", Min = 0.0, Units = "m/s" )
        float32 _monsterSpeed{ 3.0f };
        PROPERTY( Category = "Monster", DisplayName = "Attack Interval", Min = 0.1, Units = s )
        Duration _monsterAttackInterval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Monster", DisplayName = "Enrage", Tooltip = "Rage gauge: damage taken fills it (capacity 0 = never); a full gauge enrages for the duration and hits harder" )
        AwakeningRules _enrageRules{};
        PROPERTY( Category = "Monster", DisplayName = "Enrage Speed Scale", Min = 1.0 )
        float32 _enrageSpeedScale{ 1.3f };
        PROPERTY( Category = "Contract", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Contract", DisplayName = "Fatigue Rules", Tooltip = "Daily allowance 'hunt_fatigue' the contracts spend; needed when the contract costs fatigue" )
        PeriodicProgressRules _fatigueRules{};
        PROPERTY( Transient )
        MonsterHuntProgress _progress{};
        PROPERTY( Required, Category = "Sound", DisplayName = "MonsterHuntInvestigationEventKind Sounds", Tooltip = "Sound event per MonsterHuntInvestigationEventKind; an empty value is silent (every key must be written)" )
        EnumArray<MonsterHuntInvestigationEventKind, hashed_string> _arrInvestigationSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Contract Sound" )
        hashed_string _contractSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Knowledge Sound" )
        hashed_string _knowledgeSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Learn Sound" )
        hashed_string _learnSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Quest Sound" )
        hashed_string _questSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Mutagen Sound" )
        hashed_string _mutagenSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Monster Sound" )
        hashed_string _monsterSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Dodge Sound" )
        hashed_string _dodgeSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Potion Sound" )
        hashed_string _potionSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Brew Sound" )
        hashed_string _brewSound;

        BoundAssetRef<MonsterHuntCatalog> _pCatalog;
        BoundAssetRef<ElementChart>       _pChart;
        BoundAssetRef<RecipeCatalog>      _pRecipes;
        BoundAssetRef<ItemCatalog>        _pItemCatalog;
        BoundAssetRef<QuestCatalog>       _pQuests; ///< 퀘스트를 적지 않은 계약이면 비었다
        PROPERTY( CustomState )
        optional<QuestLog> _questLog; ///< 계약 퀘스트(`MonsterHuntContractDef::_questID`)만 진행한다 — 조사가 빌린다. 의뢰가 열린 동안만 있다(`startQuest`)
        PROPERTY( Transient )
        vector<QuestEvent>              _listQuestEvent;
        BoundAssetRef<SkillTreeCatalog> _pSkillTreeCatalog; ///< 트리를 적지 않은 판이면 비었다
        PROPERTY( Transient )
        SkillTreeState _skills; ///< 배운 차례(`_listLearnedSkill`)가 상태다. 읽기 본문이 차례대로 다시 배워 세운다
        PROPERTY( Transient )
        int32 _signIntensity{ 0 }; ///< `getSignIntensity` 의 값(상태에서 다시 구하므로 싣지 않는다)
        PROPERTY( Transient )
        uint8                  _bWeaknessKnown : 1; ///< `isWeaknessKnown` 의 값(도감이 바뀔 때 `refreshWeaknessKnown` 이 다시 구한다)
        [[maybe_unused]] uint8 _reserved       : 7;
        PROPERTY( CustomState )
        optional<Inventory> _bag; ///< 의뢰를 열 때 만든다(`initializeBag`) — 의뢰가 있으면 가방도 있다
        PROPERTY( CustomState )
        optional<MonsterHuntGameState> _run; ///< 의뢰가 열린 동안만 있다(`startGame`). 조사가 `_questLog` 를 빌리므로 그 뒤에 선언한다
        PROPERTY( Transient )
        vector<MonsterHuntInvestigationEvent> _listInvestigationEvent;
        PROPERTY( Transient )
        vector<MonsterHuntBestiaryEvent> _listBestiaryEvent;
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _monsterPosition{ 0.0f, 0.0f };
        PROPERTY( Transient )
        float2 _commandMove; ///< 마지막 입력 명령의 이동 축 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다
        PROPERTY( RuntimeState )
        vector<hashed_string> _listLearnedSkill{}; ///< 랭크를 올린 스킬(차례대로)
        PROPERTY( RuntimeState )
        RateAccumulator _healProgress{}; ///< 물약이 채운 1 HP 에 못 미친 몫(0 이상 1 미만 밖은 상태 코덱이 거절한다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _bonusLevel{ 0 }; ///< 훈련으로 오른 레벨(0 이면 훈련 전)
        PROPERTY( RuntimeState )
        hashed_string _monsterStatus{}; ///< 괴물에게 걸린 상태이상 id(없으면 빈 이름)
        PROPERTY( RuntimeState )
        Countdown _statusRemaining{};
        PROPERTY( RuntimeState )
        Countdown _statusTick{};
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterHunt.FoundClues", Tooltip = "Clues investigated" )
        int32 _foundClueCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterHunt.PlayerHP", Tooltip = "HP of the hunter" )
        int32 _playerHP{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterHunt.MonsterHP", Tooltip = "HP of the monster" )
        int32 _monsterHP{ 0 };
        PROPERTY( RuntimeState )
        MonsterHuntPhase _phase{ MonsterHuntPhase::Haggle };
        PROPERTY( RuntimeState )
        Countdown _attackCooldown{};
        PROPERTY( RuntimeState )
        Countdown _dodge{};
        PROPERTY( RuntimeState )
        Countdown _monsterAttack{};
        PROPERTY( RuntimeState )
        AwakeningGauge _enrage{}; ///< 분노 게이지(받은 피해로 차고, 분노 중에는 차지 않는다)

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<MonsterHuntGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
