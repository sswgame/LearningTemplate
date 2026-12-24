#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/CharacterGrowthComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<CharacterGrowthComponent> s_characterGrowthStateRegistration{ "CharacterGrowthComponent" };

        struct CharacterGrowthInternal
        {
            static CharacterGrowthComponent* findTarget( const ActionContext& context )
            {
                GameObject* const pTarget = context._world.find<ActionTargetSlot>();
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

    SW_GAME_ACTION( GrowthAddExperience, "growth.addExperience", GrowthExperienceParams, &CharacterGrowthInternal::runAddExperience );
    SW_GAME_ACTION( GrowthAllocateStat, "growth.allocateStat", GrowthStatParams, &CharacterGrowthInternal::runAllocateStat );
    SW_GAME_ACTION( GrowthRankUpSkill, "growth.rankUpSkill", GrowthSkillParams, &CharacterGrowthInternal::runRankUpSkill );
    SW_GAME_ACTION( GrowthRankDownSkill, "growth.rankDownSkill", GrowthSkillParams, &CharacterGrowthInternal::runRankDownSkill );
    SW_GAME_ACTION( GrowthAddAbilityExperience, "growth.addAbilityExperience", GrowthProficiencyParams, &CharacterGrowthInternal::runAddAbilityExperience );
} // namespace sw

namespace sw
{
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
        _abilityEndedSubscription = pAbility->registerAbilityEnded( SW_DELEGATE_METHOD( AbilitySystemComponent::AbilityEndedDelegate, &CharacterGrowthComponent::handleAbilityEnded, this ) );
        PlayerStats* const pStats = findStats();
        // shortcut: 다시 읽힌 통계 카탈로그는 새 `PlayerStats` 를 만들어 이 구독이 끊긴다. 개발 중 핫 리로드만 해당하고 다음 플레이에서 다시 잇는다.
        const bool bLinked = pStats != nullptr && ( _linkRecord.empty() == false || _listLink.empty() == false );
        if ( bLinked == false )
            return;
        _statChangedSubscription = pStats->registerChangeListener( SW_DELEGATE_METHOD( PlayerStats::ChangeDelegate, &CharacterGrowthComponent::handleStatChanged, this ) );
        syncLinks();
    }

    void CharacterGrowthComponent::onEndPlay()
    {
        _abilityEndedSubscription = Subscription{};
        _statChangedSubscription  = Subscription{};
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
        if ( state._listSkillRank.empty() == false && makeSkillState( state ).has_value() == false )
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
            syncLinks();
        }
        return gained;
    }

    PlayerStats* CharacterGrowthComponent::findStats() const
    {
        if ( _pStatsOverride != nullptr )
            return _pStatsOverride;
        PlayerStatsSubsystem* const pSubsystem = game::findSubsystem<PlayerStatsSubsystem>();
        return pSubsystem != nullptr && pSubsystem->isActive() ? &pSubsystem->requireStats() : nullptr;
    }

    void CharacterGrowthComponent::handleStatChanged( const StatChange& change )
    {
        if ( VectorUtil::findBy<&GrowthLinkDef::_statID>( _listLink, change._id ) != nullptr )
            syncLinks();
    }

    void CharacterGrowthComponent::syncLinks()
    {
        PlayerStats* const            pStats   = findStats();
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pStats == nullptr || pAbility == nullptr )
            return;
        if ( _linkRecord.empty() == false )
            (void)pStats->submit( _linkRecord, static_cast<float64>( getLevel() ) ); // 최고 기록만 남는다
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
        optional<SkillTreeState> skills = makeSkillState( _state );
        if ( skills.has_value() == false )
            return SkillResult::UnknownSkill;
        const SkillResult result = skills->rankUp( skillID, getLevel() );
        if ( result != SkillResult::Ok )
            return result;
        skills->captureRankList( _state._listSkillRank );
        _state._skillPoints                    = skills->getPoints();
        const SkillDef* const         pSkill   = skills->getTree()->findSkill( skillID );
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pAbility != nullptr && pSkill->_ability.empty() == false )
            syncAbility( *pAbility, pSkill->_ability );
        return result;
    }

    SkillResult CharacterGrowthComponent::rankDownSkill( const hashed_string& skillID )
    {
        optional<SkillTreeState> skills = makeSkillState( _state );
        if ( skills.has_value() == false )
            return SkillResult::UnknownSkill;
        const SkillResult result = skills->rankDown( skillID );
        if ( result != SkillResult::Ok )
            return result;
        skills->captureRankList( _state._listSkillRank );
        _state._skillPoints                    = skills->getPoints();
        const SkillDef* const         pSkill   = skills->getTree()->findSkill( skillID );
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pAbility != nullptr && pSkill->_ability.empty() == false )
        {
            vector<SkillRank> listAbility;
            skills->collectAbilities( listAbility );
            // 랭크가 0 이 된 어빌리티만 잊는다(`resetSkills` 도 같은 규칙).
            if ( VectorUtil::containsBy<&SkillRank::_id>( listAbility, pSkill->_ability ) )
                syncAbility( *pAbility, pSkill->_ability );
            else
                (void)pAbility->removeLearnedAbility( pSkill->_ability );
        }
        return result;
    }

    bool CharacterGrowthComponent::resetSkills()
    {
        optional<SkillTreeState> skills = makeSkillState( _state );
        if ( skills.has_value() == false || skills->getSpentPoints() == 0 )
            return false;
        vector<SkillRank> listAbility;
        skills->collectAbilities( listAbility ); // 랭크가 있던 스킬의 어빌리티만 잊는다. 다른 경로로 배운 것은 남는다
        (void)skills->refundAll();               // 돌려받은 점수는 아래 `getPoints` 에 들어 있다
        skills->captureRankList( _state._listSkillRank );
        _state._skillPoints                    = skills->getPoints();
        AbilitySystemComponent* const pAbility = findAbilitySystem();
        if ( pAbility == nullptr )
            return true;
        for ( const SkillRank& ability : listAbility )
        {
            (void)pAbility->removeLearnedAbility( ability._id );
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
            syncAbility( *pAbility, abilityID );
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

    const SkillTreeDef* CharacterGrowthComponent::acquireSkillTree()
    {
        const SkillTreeCatalog* pCatalog = _pCatalogOverride;
        if ( pCatalog == nullptr )
        {
            if ( _pSkillTreeShared.get() == nullptr && _skillTreeCatalog.path().empty() == false )
                _pSkillTreeShared = SharedAssetCache<SkillTreeCatalog>::acquire( _skillTreeCatalog.path() );
            pCatalog = _pSkillTreeShared.get();
        }
        return pCatalog != nullptr ? pCatalog->find( _skillTree.key() ) : nullptr;
    }

    optional<SkillTreeState> CharacterGrowthComponent::makeSkillState( const CharacterGrowthState& state )
    {
        const SkillTreeDef* const pTree = acquireSkillTree();
        if ( pTree == nullptr )
            return nullopt;
        SkillTreeState skills;
        skills.initialize( pTree );
        if ( skills.restoreRankList( state._listSkillRank, state._skillPoints, state._level.getLevel() ) == false )
            return nullopt;
        return skills;
    }

    void CharacterGrowthComponent::syncEffect( AbilitySystemComponent& ability, const hashed_string& effectID, int32 level ) const
    {
        if ( effectID.empty() )
            return;
        const ActiveEffectHandle handle = ability.findActiveEffectFromSource( effectID, hashed_string( kEffectSource ) );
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
        (void)ability.applyGameplayEffectSpecToSelf( outgoing );
    }

    void CharacterGrowthComponent::syncAbility( AbilitySystemComponent& ability, const hashed_string& abilityID )
    {
        const int32               proficiencyLevel = findProficiencyLevel( abilityID );
        const SkillTreeDef* const pTree            = acquireSkillTree();
        const bool                bFromTree        = pTree != nullptr && VectorUtil::containsBy<&SkillDef::_ability>( pTree->_listSkill, abilityID );
        if ( bFromTree )
        {
            const optional<SkillTreeState> skills = makeSkillState( _state );
            if ( skills.has_value() == false )
                return;
            vector<SkillRank> listAbility;
            skills->collectAbilities( listAbility );
            const SkillRank* const pRank = VectorUtil::findBy<&SkillRank::_id>( listAbility, abilityID );
            if ( pRank != nullptr )
            {
                (void)ability.learnAbility( abilityID, pRank->_rank + proficiencyLevel - 1 );
                return;
            }
        }
        // 트리 랭크가 없는 어빌리티(트리 밖, 다른 경로로 배운 것)는 있는 스펙의 레벨만 맞춘다.
        // shortcut: 그 레벨은 숙련 레벨이 정한다(세트가 1 보다 높게 준 것은 덮는다). 그런 세트가 생기면 세트 레벨을 더한다.
        const AbilitySpecHandle handle = ability.findAbilitySpecHandle( abilityID );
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
        (void)addAbilityExperience( ability.getDef()._id, _proficiencyExperiencePerUse ); // 숙련 대상이 아니면 아무 일도 없다
    }
} // namespace sw
