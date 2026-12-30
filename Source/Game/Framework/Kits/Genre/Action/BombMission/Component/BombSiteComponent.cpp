#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BombMission/Component/BombSiteComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    class BombSiteSystem final : public ComponentFrameSystem<BombSiteSystem, BombSiteComponent, &BombSiteComponent::advancePending>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "BombSiteSystem";
    };

    BombSiteComponent::BombSiteComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void BombSiteComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &BombSiteComponent::queueStep );
    }

    void BombSiteComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<BombSiteSystem>();
    }

    void BombSiteComponent::onUnregister( GameObjectManager& manager )
    {
        Component::onUnregister( manager );
        manager.releaseFrameSystem<BombSiteSystem>();
    }

    void BombSiteComponent::advancePending( GameObjectManager& /*manager*/ )
    {
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            advanceStep();
        }
        syncInteractable();
    }

    void BombSiteComponent::advanceStep()
    {
        if ( _series.isFinished() )
            return;
        if ( _series.getPhase() == RoundSeriesPhase::Intermission )
        {
            if ( _series.step() != RoundSeriesStepResult::RoundStarted )
                return;
            _elapsed      = 0.0f;
            _fuseProgress = 0.0f;
            _phase        = BombRoundPhase::Waiting;
            return;
        }

        BombRoundState::Rules times;
        times._round = _roundTime.toSecondsFloat32();
        times._fuse  = _fuseTime.toSecondsFloat32();

        BombRoundState state;
        state._elapsed = _elapsed;
        state._fuse    = _fuseProgress;
        state._phase   = _phase;
        state.advance( times, StepSeconds{ kTickInterval.toSecondsFloat32() } );
        _elapsed      = state._elapsed;
        _fuseProgress = state._fuse;
        _phase        = state._phase;
        if ( state.isOver() == false )
            return;
        _winner = BombSides::toTeam( state.getWinner(), isSwapped() );
        if ( _series.reportRoundWinner( _winner ) == RoundSeriesResult::Finished )
            _matchWinner = _series.getWinner();
    }

    const TagContainer& BombSiteComponent::getActingTags() const
    {
        return BombSides::isDefenderTeamActing( _phase, isSwapped() ) ? _defenderTags : _attackerTags;
    }

    void BombSiteComponent::onInteractionCompleted( const GameObject& user )
    {
        const bool bRoundOpen = _series.getPhase() == RoundSeriesPhase::RoundActive;
        if ( bRoundOpen == false || user.getTags().hasAllTags( getActingTags() ) == false )
            return;
        BombRoundState state;
        state._phase = _phase;
        // 결과 보고(`reportRoundWinner`)는 다음 걸음이 한다 — 상호작용을 끄는 일이 완료 알림 안에서 일어나지 않게.
        if ( state.tryPlant() || state.tryDefuse() )
            _phase = state._phase;
    }

    void BombSiteComponent::syncInteractable()
    {
        InteractableComponent* const pInteractable = getOwner().getComponent<InteractableComponent>();
        if ( pInteractable == nullptr )
            return;
        const bool bPlayable = _phase == BombRoundPhase::Waiting || _phase == BombRoundPhase::Planted;
        const bool bTagged   = _attackerTags.getTagCount() > 0 && _defenderTags.getTagCount() > 0; // 빈 태그는 아무나 손대게 된다
        const bool bOpen     = bTagged && bPlayable && _series.getPhase() == RoundSeriesPhase::RoundActive;
        if ( pInteractable->isActiveSelf() != bOpen )
            pInteractable->setActive( bOpen );
        if ( bOpen == false )
            return;
        const int32 stage = ( _phase == BombRoundPhase::Planted ? 1 : 0 ) + ( isSwapped() ? 2 : 0 );
        if ( stage == _appliedStage )
            return;
        _appliedStage                                       = stage; // 못 찾아도 같은 상태에서 오류를 되풀이하지 않는다
        const CatalogKey<InteractionDef>&          key      = _phase == BombRoundPhase::Planted ? _defuseInteraction : _plantInteraction;
        const shared_ptr<const InteractionCatalog> pCatalog = SharedAssetCache<InteractionCatalog>::load( _catalogPath ).snapshot();
        const InteractionDef*                      pDef     = pCatalog != nullptr ? pCatalog->findInteraction( key.key() ) : nullptr;
        if ( pDef == nullptr )
        {
            SW_LOG_ERROR_ID( "BombSite.InteractionNot", "Bomb site '%#': interaction '%#' is not in %#", getOwnerName().c_str(), key.c_str(), _catalogPath.c_str() );
            pInteractable->setActive( false );
            return;
        }
        InteractionDef actingDef = *pDef;
        for ( const TagID& tag : getActingTags().getTags() )
        {
            actingDef._requiredTags.addTag( tag );
        }
        pInteractable->setDefinition( actingDef );
    }

    void BombSiteComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        RoundSeriesRules rules;
        rules._winScore          = _roundsToWin;
        rules._intermissionTicks = MathUtil::roundToInt<int32>( _intermission.toSecondsFloat32() / kTickInterval.toSecondsFloat32() );
        // 저장에서 이어 여는 판은 실린 상태를 두고 설정만 다시 붙인다(설정은 실리지 않는다).
        if ( _series.isRunning() || _series.isFinished() )
            (void)_series.applySettings( rules ); // 범위 밖이면 함수가 오류를 남긴다
        else if ( _series.initialize( rules ) )
            (void)_series.start( 2 ); // 팀은 둘이라 실패하지 않는다

        _completedSubscription = InteractableComponent::registerCompleted<&BombSiteComponent::onInteractionCompleted>( *this );
        if ( _completedSubscription.isActive() == false )
            SW_LOG_ERROR_ID( "BombSite.NeedsInteractable", "Bomb site '%#' has no InteractableComponent - nothing can be planted", getOwnerName().c_str() );
        if ( _attackerTags.getTagCount() == 0 || _defenderTags.getTagCount() == 0 )
            SW_LOG_ERROR_ID( "BombSite.NeedsSideTags", "Bomb site '%#' needs both attacker and defender tags - it stays closed", getOwnerName().c_str() );
        syncInteractable();
    }
} // namespace sw
