#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief `growth.addExperience` 의 칸입니다. */
    REFLECT()
    struct GrowthExperienceParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1, Tooltip = "Experience to add" )
        int32 _amount{ 1 };
    };

    /** @brief `growth.allocateStat` 의 칸입니다. */
    REFLECT()
    struct GrowthStatParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Stat id of the growth component" )
        hashed_string _statID{};
        PROPERTY( Min = 1, Tooltip = "Points to spend" )
        int32 _points{ 1 };
    };

    /** @brief `growth.rankUpSkill` · `growth.rankDownSkill` 의 칸입니다. */
    REFLECT()
    struct GrowthSkillParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Skill id in the skill tree" )
        hashed_string _skill{};
    };

    /** @brief `growth.addAbilityExperience` 의 칸입니다(숙련 아이템). */
    REFLECT()
    struct GrowthProficiencyParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Ability id" )
        hashed_string _ability{};
        PROPERTY( Required, Min = 1, Tooltip = "Proficiency experience to add" )
        int32 _amount{ 1 };
    };

    namespace
    {
        const StatefulComponentAutoRegister<CharacterGrowthComponent> s_characterGrowthStateRegistration{ "CharacterGrowthComponent" };

        struct CharacterGrowthComponentInternal
        {
            static CharacterGrowthComponent* findTarget( const ActionContext& context )
            {
                GameObject* const pTarget = context._world.find<ActionTargetContextKey>();
                return pTarget != nullptr ? pTarget->getComponent<CharacterGrowthComponent>() : nullptr;
            }

            static ActionResult runAddExperience( ActionContext& context, const GrowthExperienceParams& params )
            {
                CharacterGrowthComponent* const pGrowth = findTarget( context );
                if ( pGrowth == nullptr )
                    return ActionResult::Failed;
                (void)pGrowth->addExperience( params._amount ); // 오른 레벨 수는 쓰지 않는다(경험치만 쌓여도 성공이다)
                return ActionResult::Succeeded;
            }

            static ActionResult runAllocateStat( ActionContext& context, const GrowthStatParams& params )
            {
                CharacterGrowthComponent* const pGrowth = findTarget( context );
                return pGrowth != nullptr && pGrowth->allocateStat( params._statID, params._points ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runRankUpSkill( ActionContext& context, const GrowthSkillParams& params )
            {
                CharacterGrowthComponent* const pGrowth = findTarget( context );
                return pGrowth != nullptr && pGrowth->rankUpSkill( params._skill ) == SkillResult::Ok ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runRankDownSkill( ActionContext& context, const GrowthSkillParams& params )
            {
                CharacterGrowthComponent* const pGrowth = findTarget( context );
                return pGrowth != nullptr && pGrowth->rankDownSkill( params._skill ) == SkillResult::Ok ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runAddAbilityExperience( ActionContext& context, const GrowthProficiencyParams& params )
            {
                CharacterGrowthComponent* const pGrowth = findTarget( context );
                return pGrowth != nullptr && pGrowth->addAbilityExperience( params._ability, params._amount ) ? ActionResult::Succeeded : ActionResult::Failed;
            }
        };
    } // namespace

    SW_GAME_ACTION( GrowthAddExperience, "growth.addExperience", GrowthExperienceParams, &CharacterGrowthComponentInternal::runAddExperience );
    SW_GAME_ACTION( GrowthAllocateStat, "growth.allocateStat", GrowthStatParams, &CharacterGrowthComponentInternal::runAllocateStat );
    SW_GAME_ACTION( GrowthRankUpSkill, "growth.rankUpSkill", GrowthSkillParams, &CharacterGrowthComponentInternal::runRankUpSkill );
    SW_GAME_ACTION( GrowthRankDownSkill, "growth.rankDownSkill", GrowthSkillParams, &CharacterGrowthComponentInternal::runRankDownSkill );
    SW_GAME_ACTION( GrowthAddAbilityExperience, "growth.addAbilityExperience", GrowthProficiencyParams, &CharacterGrowthComponentInternal::runAddAbilityExperience );

    void CharacterGrowthState::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this );
    }

    CharacterGrowthComponent::CharacterGrowthComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    CharacterGrowthComponent::~CharacterGrowthComponent() = default;

    void CharacterGrowthComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pAbility == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterGrowthComponent.NoAbilitySystem", "Character growth of '%#': no AbilitySystemComponent on this object, so nothing is applied", getOwnerName().c_str() );
            return;
        }
        _abilityEndedSubscription = pAbility->events().registerAbilityEnded( SW_DELEGATE_METHOD( AbilitySystemComponent::AbilityEndedDelegate, &CharacterGrowthComponent::handleAbilityEnded, this ) );
        submitLinkRecord();
        refreshLinks();
    }

    void CharacterGrowthComponent::onEndPlay()
    {
        _abilityEndedSubscription = Subscription{};
        Component::onEndPlay();
    }

    SpawnStateReset CharacterGrowthComponent::resetToSpawnState()
    {
        _state = CharacterGrowthState{}; // 걸린 이펙트 · 어빌리티는 어빌리티 컴포넌트의 되돌리기가 걷는다
        return SpawnStateReset::Reset;
    }

    void CharacterGrowthComponent::serializeState( StateIO& io )
    {
        CharacterGrowthState state = _state;
        io.value( state );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 랭크는 트리의 규칙으로 닿을 수 있어야 한다. 어긋나면 상태를 통째로 거절한다.
        const bool bFits = validateSkillRankList( state ) && validateSkillFormList( state._listSkillForm );
        if ( bFits == false )
        {
            SW_LOG_ERROR_ID( "CharacterGrowthComponent.SavedSkillRanksRefused", "Character growth of '%#': the saved skill ranks do not fit the skill tree - refused", getOwnerName().c_str() );
            io.fail();
            return;
        }
        _state = std::move( state ); // 이펙트 · 어빌리티 레벨은 어빌리티 컴포넌트의 상태가 싣는다
    }

    void CharacterGrowthComponent::setRules( const ExperienceCurveParams& levelCurve, int32 statPointsPerLevel, int32 skillPointsPerLevel, const hashed_string& levelEffect,
                                             const vector<GrowthStatDef>& listStat )
    {
        _levelCurve          = levelCurve;
        _statPointsPerLevel  = statPointsPerLevel;
        _skillPointsPerLevel = skillPointsPerLevel;
        _levelEffect         = CatalogKey<AbilityEffectDef>( levelEffect );
        _listStat            = listStat;
    }

    void CharacterGrowthComponent::setProficiencyRules( const vector<hashed_string>& listAbility, const ExperienceCurveParams& proficiencyCurve, int32 experiencePerUse )
    {
        _listProficiencyAbility      = listAbility;
        _proficiencyCurve            = proficiencyCurve;
        _proficiencyExperiencePerUse = experiencePerUse;
    }

    int32 CharacterGrowthComponent::addExperience( int64 amount )
    {
        ExperienceCurve curve;
        if ( curve.setFormula( _levelCurve ) == false )
            return 0; // 까닭은 곡선이 알린다
        const int32 gained = _state._level.addXP( curve, amount );
        if ( gained > 0 )
        {
            _state._statPoints += gained * _statPointsPerLevel;
            _state._skillPoints += gained * _skillPointsPerLevel;
            syncAttributes();
            submitLinkRecord();
        }
        return gained;
    }

    PlayerStats* CharacterGrowthComponent::findStats() const
    {
        if ( _pStatsOverride != nullptr )
            return _pStatsOverride;
        PlayerStatsSubsystem* const pSubsystem = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        return pSubsystem != nullptr && pSubsystem->isActive() ? &pSubsystem->requireStats() : nullptr;
    }

    void CharacterGrowthComponent::submitLinkRecord()
    {
        PlayerStats* const pStats = findStats();
        if ( pStats != nullptr && _linkRecord.empty() == false )
            (void)pStats->submit( _linkRecord, static_cast<float64>( getLevel() ) );
    }

    void CharacterGrowthComponent::refreshLinks()
    {
        const PlayerStats* const      pStats   = findStats();
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pStats == nullptr || pAbility == nullptr )
            return;
        for ( const GrowthLinkDef& link : _listLink )
        {
            if ( link._statID == _linkRecord )
                continue; // 자기 기록은 연계가 아니다
            const int64 linkLevel = MathUtil::min( pStats->getCount( link._statID ) / link._levelStep, static_cast<int64>( link._maxLevel ) );
            syncEffect( *pAbility, link._effect.key(), static_cast<int32>( linkLevel ) + 1 );
        }
    }

    bool CharacterGrowthComponent::allocateStat( const hashed_string& stat, int32 points )
    {
        const bool bAffordable = 0 < points && points <= _state._statPoints;
        const bool bKnownStat  = VectorUtil::containsBy<&GrowthStatDef::_statID>( _listStat, stat );
        if ( bAffordable == false || bKnownStat == false )
            return false;
        _state._statPoints -= points;
        GrowthStatPoints* const pAllocation = VectorUtil::findBy<&GrowthStatPoints::_statID>( _state._listAllocation, stat );
        if ( pAllocation != nullptr )
            pAllocation->_points += points;
        else
            _state._listAllocation.push_back( GrowthStatPoints{ stat, points } );
        syncAttributes();
        return true;
    }

    SkillResult CharacterGrowthComponent::rankUpSkill( const hashed_string& skillID )
    {
        return changeSkillRank( skillID, true );
    }

    SkillResult CharacterGrowthComponent::rankDownSkill( const hashed_string& skillID )
    {
        return changeSkillRank( skillID, false );
    }

    SkillResult CharacterGrowthComponent::changeSkillRank( const hashed_string& skillID, bool bUp )
    {
        const optional<int32>    treeIndex = resolveSkillTreeIndex( skillID );
        optional<SkillTreeState> skills    = treeIndex.has_value() ? makeSkillState( _state, *treeIndex ) : nullopt;
        if ( skills.has_value() == false )
            return SkillResult::UnknownSkill;
        const SkillResult result = bUp ? skills->rankUp( skillID, getLevel() ) : skills->rankDown( skillID );
        if ( result != SkillResult::Ok )
            return result;
        storeSkillRankList( *skills );
        const hashed_string abilityID = SkillForm::findAbility( _state._listSkillForm, *skills->getTree()->findSkill( skillID ) );
        if ( abilityID.empty() == false )
            syncOrRemoveAbility( abilityID );
        return result;
    }

    bool CharacterGrowthComponent::resetSkills( int32 treeIndex )
    {
        optional<SkillTreeState> skills = makeSkillState( _state, treeIndex );
        if ( skills.has_value() == false || skills->getSpentPoints() == 0 )
            return false;
        if ( trySpendResetCost( skills->getTree()->_resetCost ) == false )
            return false;
        vector<SkillRank> listAbility;
        skills->collectAbilities( listAbility, _state._listSkillForm ); // 랭크가 있던 스킬의 어빌리티만 맞춘다. 다른 경로로 배운 것은 남는다
        (void)skills->refundAll();                                      // 돌려받은 점수는 `storeSkillRankList` 가 적는다
        storeSkillRankList( *skills );
        for ( const SkillRank& ability : listAbility )
        {
            syncOrRemoveAbility( ability._id );
        }
        return true;
    }

    bool CharacterGrowthComponent::saveSkillPreset( int32 slot )
    {
        if ( slot < 0 || _state._listSkillRank.empty() )
            return false;
        GrowthSkillPreset* pPreset = VectorUtil::findBy<&GrowthSkillPreset::_slot>( _state._listSkillPreset, slot );
        if ( pPreset == nullptr )
        {
            _state._listSkillPreset.push_back( GrowthSkillPreset{ slot, {} } );
            pPreset = &_state._listSkillPreset.back();
        }
        pPreset->_listRank = _state._listSkillRank;
        return true;
    }

    bool CharacterGrowthComponent::applySkillPreset( int32 slot )
    {
        const GrowthSkillPreset* const pPreset = VectorUtil::findBy<&GrowthSkillPreset::_slot>( _state._listSkillPreset, slot );
        if ( pPreset == nullptr )
            return false;
        // 점수는 트리가 함께 쓰므로 모든 트리를 되돌린 점수에서 프리셋이 쓰는 만큼 뺀다.
        CharacterGrowthState applied = _state;
        applied._listSkillRank       = pPreset->_listRank;
        int32 points                 = _state._skillPoints;
        int64 cost                   = 0;
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const optional<SkillTreeState> current = makeSkillState( _state, treeIndex );
            if ( current.has_value() == false )
                return false;
            points += current->getSpentPoints();
            const SkillTreeDef* const pTree    = current->getTree();
            bool                      bLowered = false;
            for ( const SkillDef& skill : pTree->_listSkill )
            {
                const SkillRank* const pTarget = VectorUtil::findBy<&SkillRank::_id>( pPreset->_listRank, skill._id );
                const int32            rank    = pTarget != nullptr ? pTarget->_rank : 0;
                points -= rank * skill._cost;
                bLowered = bLowered || rank < current->getRank( skill._id );
            }
            if ( bLowered )
                cost += pTree->_resetCost;
        }
        points -= reclaimGrantedPoints( applied._listSkillRank, applied._listGrantedSkill );
        applied._skillPoints   = points;
        const bool bApplicable = points >= 0 && validateSkillRankList( applied );
        if ( bApplicable == false || trySpendResetCost( cost ) == false )
            return false;
        vector<SkillRank> listTouched;
        collectTreeAbilities( listTouched );
        _state._listSkillRank    = std::move( applied._listSkillRank );
        _state._listGrantedSkill = std::move( applied._listGrantedSkill );
        _state._skillPoints      = points;
        vector<SkillRank> listAfter;
        collectTreeAbilities( listAfter );
        for ( const SkillRank& ability : listAfter )
        {
            listTouched.push_back( ability );
        }
        for ( const SkillRank& ability : listTouched )
        {
            syncOrRemoveAbility( ability._id );
        }
        return true;
    }

    bool CharacterGrowthComponent::addAbilityExperience( const hashed_string& abilityID, int64 amount )
    {
        if ( VectorUtil::contains( _listProficiencyAbility, abilityID ) == false )
            return false;
        ExperienceCurve curve;
        if ( curve.setFormula( _proficiencyCurve ) == false )
            return false;
        GrowthProficiencyProgress* pProficiency = VectorUtil::findBy<&GrowthProficiencyProgress::_ability>( _state._listProficiency, abilityID );
        if ( pProficiency == nullptr )
        {
            _state._listProficiency.push_back( GrowthProficiencyProgress{ abilityID, LevelProgress{} } );
            pProficiency = &_state._listProficiency.back();
        }
        const int32                   gained   = pProficiency->_progress.addXP( curve, amount );
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( gained > 0 && pAbility != nullptr )
        {
            syncAbility( *pAbility, abilityID );
            for ( const SkillForm& form : _state._listSkillForm )
            {
                if ( resolveBaseAbilityID( form._ability ) == abilityID )
                    syncAbility( *pAbility, form._ability );
            }
        }
        return true;
    }

    const SkillDef* CharacterGrowthComponent::loadSkillDef( const hashed_string& skillID )
    {
        const optional<int32> treeIndex = resolveSkillTreeIndex( skillID );
        return treeIndex.has_value() ? loadSkillTreeDef( *treeIndex )->findSkill( skillID ) : nullptr;
    }

    void CharacterGrowthComponent::collectSkillEvolveTargets( const hashed_string& skillID, vector<hashed_string>& outListTarget )
    {
        outListTarget.clear();
        const SkillDef* const pSkill    = loadSkillDef( skillID );
        const bool            bBaseForm = VectorUtil::containsBy<&SkillForm::_skillID>( _state._listSkillForm, skillID ) == false;
        const bool            bReady    = pSkill != nullptr && bBaseForm;
        if ( bReady == false || findSkillRank( skillID ) == 0 )
            return;
        EvolutionContext context;
        context._level = findProficiencyLevel( pSkill->_ability );
        EvolutionDef::collectMet( pSkill->_listEvolution, context, findBag(), outListTarget );
    }

    bool CharacterGrowthComponent::evolveSkill( const hashed_string& skillID, const hashed_string& targetID )
    {
        vector<hashed_string> listTarget;
        collectSkillEvolveTargets( skillID, listTarget );
        if ( VectorUtil::contains( listTarget, targetID ) == false )
            return false;
        const SkillDef* const pSkill = loadSkillDef( skillID );
        // 대상 어빌리티가 없으면 재료만 사라지고 앞 어빌리티를 잊는다 — 치르기 전에 본다.
        const AbilitySystemComponent* const pAbility = findAbilitySystem();
        const AbilityCatalog* const         pCatalog = pAbility != nullptr ? pAbility->findCatalog() : nullptr;
        if ( pCatalog != nullptr && pCatalog->findAbility( targetID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterGrowthComponent.UnknownEvolutionTarget", "Character growth of '%#': skill '%#' evolves into unknown ability '%#'", getOwnerName().c_str(), skillID.c_str(), targetID.c_str() );
            return false;
        }
        Inventory* const pBag = findBag();
        EvolutionContext context;
        context._level                    = findProficiencyLevel( pSkill->_ability );
        const EvolutionDef* const pChoice = EvolutionDef::findChoice( pSkill->_listEvolution, context, targetID, pBag );
        SkillForm                 form{ skillID, targetID, EvolutionRecord{} };
        if ( pChoice == nullptr || form._evolution.commit( *pChoice, pSkill->_ability, pBag, true ) == false )
            return false;
        _state._listSkillForm.push_back( std::move( form ) );
        syncOrRemoveAbility( pSkill->_ability );
        syncOrRemoveAbility( targetID );
        replaceSlotAbility( pSkill->_ability, targetID );
        return true;
    }

    bool CharacterGrowthComponent::canDevolveSkill( const hashed_string& skillID ) const
    {
        const SkillForm* const pForm = VectorUtil::findBy<&SkillForm::_skillID>( _state._listSkillForm, skillID );
        return pForm != nullptr && pForm->_evolution.canRevert();
    }

    bool CharacterGrowthComponent::devolveSkill( const hashed_string& skillID )
    {
        if ( canDevolveSkill( skillID ) == false )
            return false;
        const hashed_string evolved = VectorUtil::findBy<&SkillForm::_skillID>( _state._listSkillForm, skillID )->_ability;
        const SkillDef*     pSkill  = loadSkillDef( skillID );
        if ( pSkill == nullptr )
            return false;
        // 분기가 한 단계라 되돌린 형태는 정의의 어빌리티다 — 진화 기록을 통째로 지운다.
        VectorUtil::removeIf( _state._listSkillForm, [&skillID]( const SkillForm& form )
        { return form._skillID == skillID; } );
        syncOrRemoveAbility( evolved );
        syncOrRemoveAbility( pSkill->_ability );
        replaceSlotAbility( evolved, pSkill->_ability );
        return true;
    }

    void CharacterGrowthComponent::replaceSlotAbility( const hashed_string& fromID, const hashed_string& toID )
    {
        vector<SkillRank> listAbility;
        collectTreeAbilities( listAbility );
        if ( VectorUtil::containsBy<&SkillRank::_id>( listAbility, fromID ) )
            return;
        if ( QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>() )
            pQuickSlot->replaceAbility( fromID, toID );
        if ( GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>() )
            pMacros->replaceAbility( fromID, toID );
    }

    hashed_string CharacterGrowthComponent::resolveBaseAbilityID( const hashed_string& abilityID )
    {
        const SkillForm* const pForm  = VectorUtil::findBy<&SkillForm::_ability>( _state._listSkillForm, abilityID );
        const SkillDef* const  pSkill = pForm != nullptr ? loadSkillDef( pForm->_skillID ) : nullptr;
        return pSkill != nullptr ? pSkill->_ability : abilityID;
    }

    Inventory* CharacterGrowthComponent::findBag()
    {
        InventoryComponent* const pBag = InventoryComponent::findForUser( getOwner() );
        return pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
    }

    bool CharacterGrowthComponent::validateSkillFormList( const vector<SkillForm>& listForm )
    {
        for ( const SkillForm& form : listForm )
        {
            const SkillDef* const pSkill = loadSkillDef( form._skillID );
            if ( pSkill == nullptr || VectorUtil::containsBy<&EvolutionDef::_targetID>( pSkill->_listEvolution, form._ability ) == false )
                return false;
            const vector<hashed_string>& listPast  = form._evolution._listPastForm;
            const bool                   bBaseOnly = listPast.size() == 1 && listPast.front() == pSkill->_ability;
            const bool                   bPastOk   = listPast.empty() || bBaseOnly;
            const SkillForm* const       pFirst    = VectorUtil::findBy<&SkillForm::_skillID>( listForm, form._skillID );
            if ( bPastOk == false || pFirst != &form )
                return false;
        }
        return true;
    }

    int32 CharacterGrowthComponent::findSkillRank( const hashed_string& skillID ) const
    {
        const SkillRank* const pRank = VectorUtil::findBy<&SkillRank::_id>( _state._listSkillRank, skillID );
        return pRank != nullptr ? pRank->_rank : 0;
    }

    int32 CharacterGrowthComponent::findProficiencyLevel( const hashed_string& abilityID ) const
    {
        const GrowthProficiencyProgress* const pProficiency = VectorUtil::findBy<&GrowthProficiencyProgress::_ability>( _state._listProficiency, abilityID );
        return pProficiency != nullptr ? pProficiency->_progress.getLevel() : 1;
    }

    AbilitySystemComponent* CharacterGrowthComponent::findAbilitySystem() const
    {
        return getOwner().getComponent<AbilitySystemComponent>();
    }

    const SkillTreeDef* CharacterGrowthComponent::loadSkillTreeDef( int32 treeIndex )
    {
        if ( treeIndex < 0 || treeIndex >= getSkillTreeCount() )
            return nullptr;
        const SkillTreeCatalog* pCatalog = _pCatalogOverride;
        if ( pCatalog == nullptr )
        {
            if ( _pSkillTreeShared.get() == nullptr && _skillTreeCatalog.path().empty() == false )
                _pSkillTreeShared = SharedAssetCache<SkillTreeCatalog>::load( _skillTreeCatalog.path() );
            pCatalog = _pSkillTreeShared.get();
        }
        const CatalogKey<SkillTreeDef>& key = treeIndex == 0 ? _skillTree : _listExtraSkillTree[static_cast<size_t>( treeIndex - 1 )];
        return pCatalog != nullptr ? pCatalog->find( key.key() ) : nullptr;
    }

    optional<SkillTreeState> CharacterGrowthComponent::makeSkillState( const CharacterGrowthState& state, int32 treeIndex )
    {
        const SkillTreeDef* const pTree = loadSkillTreeDef( treeIndex );
        if ( pTree == nullptr )
            return nullopt;
        vector<SkillRank> listRank;
        for ( const SkillRank& rank : state._listSkillRank )
        {
            if ( pTree->findSkill( rank._id ) != nullptr )
                listRank.push_back( rank );
        }
        SkillTreeState skills;
        skills.initialize( pTree );
        if ( skills.restoreRankList( listRank, state._skillPoints, state._level.getLevel() ) == false )
            return nullopt;
        return skills;
    }

    void CharacterGrowthComponent::computeSkillStats( StatBlock& outStats )
    {
        outStats.clear();
        StatBlock treeStats;
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const optional<SkillTreeState> skills = makeSkillState( _state, treeIndex );
            if ( skills.has_value() == false )
                continue;
            skills->computeStats( treeStats );
            outStats.merge( treeStats );
        }
    }

    bool CharacterGrowthComponent::validateSkillStatNames( vector_reference<const utf8* const> listName )
    {
        ValidationContext context( _skillTreeCatalog.path() );
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const SkillTreeDef* const pTree = loadSkillTreeDef( treeIndex );
            if ( pTree != nullptr )
                (void)pTree->validateStatNames( listName, context ); // 틀린 이름을 모두 적고 끝에서 판정한다
        }
        return context.report();
    }

    optional<int32> CharacterGrowthComponent::resolveSkillTreeIndex( const hashed_string& skillID )
    {
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const SkillTreeDef* const pTree = loadSkillTreeDef( treeIndex );
            if ( pTree != nullptr && pTree->findSkill( skillID ) != nullptr )
                return treeIndex;
        }
        return nullopt;
    }

    bool CharacterGrowthComponent::validateSkillRankList( const CharacterGrowthState& state )
    {
        if ( state._listSkillRank.empty() )
            return true;
        for ( const SkillRank& rank : state._listSkillRank )
        {
            if ( resolveSkillTreeIndex( rank._id ).has_value() == false )
                return false;
        }
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            if ( makeSkillState( state, treeIndex ).has_value() == false )
                return false;
        }
        return true;
    }

    void CharacterGrowthComponent::storeSkillRankList( const SkillTreeState& skills )
    {
        const SkillTreeDef* const pTree = skills.getTree();
        VectorUtil::removeIf( _state._listSkillRank, [pTree]( const SkillRank& rank )
        { return pTree->findSkill( rank._id ) != nullptr; } );
        vector<SkillRank> listRank;
        skills.captureRankList( listRank );
        for ( const SkillRank& rank : listRank )
        {
            _state._listSkillRank.push_back( rank );
        }
        _state._skillPoints = skills.getPoints();
        _state._skillPoints -= reclaimGrantedPoints( _state._listSkillRank, _state._listGrantedSkill );
    }

    int32 CharacterGrowthComponent::reclaimGrantedPoints( const vector<SkillRank>& listRank, vector<hashed_string>& inoutListGranted )
    {
        int32 points = 0;
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const SkillTreeDef* const pTree = loadSkillTreeDef( treeIndex );
            if ( pTree == nullptr )
                continue;
            for ( const SkillDef& skill : pTree->_listSkill )
            {
                const bool bDropped = VectorUtil::contains( inoutListGranted, skill._id ) && VectorUtil::containsBy<&SkillRank::_id>( listRank, skill._id ) == false;
                if ( bDropped == false )
                    continue;
                points += skill._cost;
                VectorUtil::removeIf( inoutListGranted, [&skill]( const hashed_string& granted )
                { return granted == skill._id; } );
            }
        }
        return points;
    }

    void CharacterGrowthComponent::collectTreeAbilities( vector<SkillRank>& outListAbility )
    {
        outListAbility.clear();
        vector<SkillRank> listTreeAbility;
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const optional<SkillTreeState> skills = makeSkillState( _state, treeIndex );
            if ( skills.has_value() == false )
                continue;
            skills->collectAbilities( listTreeAbility, _state._listSkillForm );
            for ( const SkillRank& ability : listTreeAbility )
            {
                SkillRank* const pFound = VectorUtil::findBy<&SkillRank::_id>( outListAbility, ability._id );
                if ( pFound != nullptr )
                    pFound->_rank += ability._rank;
                else
                    outListAbility.push_back( ability );
            }
        }
    }

    void CharacterGrowthComponent::syncOrRemoveAbility( const hashed_string& abilityID )
    {
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pAbility == nullptr )
            return;
        vector<SkillRank> listAbility;
        collectTreeAbilities( listAbility );
        if ( VectorUtil::containsBy<&SkillRank::_id>( listAbility, abilityID ) )
            syncAbility( *pAbility, abilityID );
        else
            (void)pAbility->removeLearnedAbility( abilityID );
    }

    bool CharacterGrowthComponent::trySpendResetCost( int64 cost )
    {
        if ( cost <= 0 )
            return true;
        WalletComponent* const pWallet = WalletComponent::findForObject( findManager(), getOwner() );
        if ( pWallet == nullptr )
        {
            SW_LOG_ERROR_ID( "CharacterGrowthComponent.NoWallet", "Character growth of '%#': resetting skills costs %# but there is no WalletComponent to pay it", getOwnerName().c_str(), cost );
            return false;
        }
        return pWallet->getWallet().trySpend( pWallet->getCurrency(), cost );
    }

    bool CharacterGrowthComponent::grantSkill( const hashed_string& skillID )
    {
        if ( findSkillRank( skillID ) > 0 )
            return false;
        for ( int32 treeIndex = 0; treeIndex < getSkillTreeCount(); ++treeIndex )
        {
            const SkillTreeDef* const pTree  = loadSkillTreeDef( treeIndex );
            const SkillDef* const     pSkill = pTree != nullptr ? pTree->findSkill( skillID ) : nullptr;
            if ( pSkill == nullptr )
                continue;
            const int32 pointsBefore = _state._skillPoints;
            _state._skillPoints += pSkill->_cost;
            if ( rankUpSkill( skillID ) == SkillResult::Ok )
            {
                _state._listGrantedSkill.push_back( skillID );
                return true;
            }
            _state._skillPoints = pointsBefore;
            return false;
        }
        return false;
    }

    void CharacterGrowthComponent::syncEffect( AbilitySystemComponent& ability, const hashed_string& effectID, int32 level ) const
    {
        if ( effectID.empty() )
            return;
        const ActiveEffectHandle handle = ability.effects().findFromSource( effectID, hashed_string( kEffectSource ) );
        if ( handle.isValid() )
        {
            (void)ability.setActiveEffectLevel( handle, level );
            return;
        }
        if ( level <= 1 )
            return;
        AbilityEffectSpec outgoing = ability.makeOutgoingSpecByID( effectID, level );
        if ( outgoing.isValid() == false )
            return; // 까닭은 안에서 알린다
        outgoing._context._sourceName = hashed_string( kEffectSource );
        (void)ability.applyEffectSpecToSelf( outgoing );
    }

    void CharacterGrowthComponent::syncAbility( AbilitySystemComponent& ability, const hashed_string& abilityID )
    {
        const int32       proficiencyLevel = findProficiencyLevel( resolveBaseAbilityID( abilityID ) );
        vector<SkillRank> listAbility;
        collectTreeAbilities( listAbility );
        const SkillRank* const pRank = VectorUtil::findBy<&SkillRank::_id>( listAbility, abilityID );
        if ( pRank != nullptr )
        {
            (void)ability.learnAbility( abilityID, pRank->_rank + proficiencyLevel - 1 );
            return;
        }
        // 트리 랭크가 없는 어빌리티(트리 밖, 다른 경로로 배운 것)는 있는 스펙의 레벨만 맞춘다.
        // shortcut: 그 레벨은 숙련 레벨이 정한다(세트가 1 보다 높게 준 것은 덮는다). 그런 세트가 생기면 세트 레벨을 더한다.
        const AbilitySpecHandle handle = ability.abilities().findHandle( abilityID );
        if ( handle.isValid() )
            (void)ability.setAbilityLevel( handle, proficiencyLevel );
    }

    void CharacterGrowthComponent::syncAttributes()
    {
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pAbility == nullptr )
            return;
        syncEffect( *pAbility, _levelEffect.key(), getLevel() );
        for ( const GrowthStatDef& stat : _listStat )
        {
            const GrowthStatPoints* const pAllocation = VectorUtil::findBy<&GrowthStatPoints::_statID>( _state._listAllocation, stat._statID );
            syncEffect( *pAbility, stat._effect.key(), ( pAllocation != nullptr ? pAllocation->_points : 0 ) + 1 );
        }
    }

    void CharacterGrowthComponent::handleAbilityEnded( const Ability& ability, bool bWasCancelled )
    {
        // 다시 세우는 발동(불러오기)이 끝나는 것은 이미 센 사용이다.
        if ( bWasCancelled || ability.isRestoringActivation() )
            return;
        // 부여하면 발동하는 패시브는 배우기 · 진화만으로 끝난다 — 사용이 아니다.
        if ( ability.getDef()._bActivateOnGranted == SW_TRUE )
            return;
        (void)addAbilityExperience( resolveBaseAbilityID( ability.getDef()._id ), _proficiencyExperiencePerUse ); // 숙련 대상이 아니면 아무 일도 없다
    }
} // namespace sw

#include "CharacterGrowthComponent.cpp.gen.inl"
