#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"

#include "Engine/Animation/Component/MotionWarpingComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Character/CharacterDataCache.h"
#include "Engine/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/Character/PairedAnimation/PairedAnimationSystem.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/IInteractionAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct InteractorComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "INTR" };
            /** @brief 복원한 페어드 진행이 참가자의 클립 로딩을 기다리는 최대 틱 수입니다(`PairedAnimationComponent` 의 시작 재시도와 같다). */
            static constexpr uint16 kMaxPairedResumeFrames{ 300 };

            /**
             * @brief 상호작용 정의가 이름 붙인 이펙트를 하는 쪽에 겁니다(건 길 @p sourceName). 이름이 비면 아무것도 하지 않습니다.
             * @details 하는 쪽에 AbilitySystemComponent 가 없는데 정의가 이펙트를 적었으면 데이터와 개체가 맞지 않는 것이라 오류다(대신 아무 일도 없는 것으로 넘기지 않는다).
             */
            static void applyInteractionEffect( GameObject& owner, const InteractionDef& def, const hashed_string& effectID, const hashed_string& sourceName, bool bEndsWithSession )
            {
                if ( effectID.size() == 0 )
                    return;
                AbilitySystemComponent* const pAbility = owner.getComponent<AbilitySystemComponent>();
                if ( pAbility == nullptr )
                {
                    SW_LOG_ERROR_ID( "Interactor.EffectWithoutAbilityComponent", "interaction '%#' applies effect '%#' but the interactor '%#' has no AbilitySystemComponent", def._id.c_str(),
                                     effectID.c_str(), owner.getName().c_str() );
                    return;
                }
                AbilityEffectSpec effect = pAbility->makeOutgoingSpecByID( effectID ); // 카탈로그에 없으면 경고를 남기고 빈 스펙이다
                if ( effect.isValid() == false )
                    return;
                effect._context._sourceName      = sourceName;
                effect._context._bTransientOwner = bEndsWithSession ? SW_TRUE : SW_FALSE; // 세션은 저장하지 않는다 — 진행 동안만의 효과가 세이브에 남으면 지울 쪽이 없다
                (void)pAbility->applyGameplayEffectSpecToTarget( effect, pAbility );      // 거부되면 까닭이 대상의 이펙트 기록에 남는다
            }

            /** @brief 상호작용 @p def 의 건 길입니다 — 시작 효과는 `interaction:<id>`(끝날 때 지운다), 완료 · 취소 효과는 뒤에 `:complete` · `:cancel`(남는다). */
            static hashed_string makeSourceName( const InteractionDef& def, const utf8* pSuffix )
            {
                StringBuilder<constant::buffer::kMax256> name;
                name.appendFormat( "interaction:%#%#", def._id.c_str(), pSuffix );
                return hashed_string( name.view() );
            }

            /** @brief 진행 동안만 걸린 시작 효과를 지웁니다(`_bEndStartEffect`, 채널링 중 이동 금지 같은 것). */
            static void endStartEffect( GameObject& owner, const InteractionDef& def )
            {
                if ( def._startEffect.size() == 0 || def._bEndStartEffect == SW_FALSE )
                    return;
                // 하는 쪽 자신의 어빌리티 컴포넌트라 자기 틱에서 바로 쓴다. 한 오브젝트의 틱 항목은 한 워커가 돌아서 경쟁이 없다(`AbilitySystemComponent::canMutateNow` 와 같은 판정).
                if ( AbilitySystemComponent* const pAbility = owner.getComponent<AbilitySystemComponent>() )
                    (void)pAbility->removeActiveEffectsFromSource( makeSourceName( def, "" ) );
            }

            /**
             * @brief 하는 쪽에 모션 워핑이 있으면 대상의 맞춤 지점을 마커 이름(없으면 "Interaction")의 워프 목표로 넣습니다. 상호작용 클립의
             *        `MotionWarp` 창이 그 위치와 방향에 닿도록 이동을 보정합니다.
             */
            static void setAlignmentWarpTarget( GameObject& interactor, const InteractableComponent& target, const InteractionDef& def )
            {
                MotionWarpingComponent* pWarping = interactor.getComponent<MotionWarpingComponent>();
                if ( pWarping == nullptr )
                    return;
                static const hashed_string s_defaultTarget( "Interaction" );
                float3                     position{};
                float32                    yaw{ 0.0f };
                (void)target.computeAlignmentPoint( position, yaw );
                pWarping->setWarpTarget( def._alignmentMarker.empty() ? s_defaultTarget : def._alignmentMarker, position, yaw );
            }

            /**
             * @brief 단계에 몽타주(상태 · 클립 이름)가 있으면 하는 쪽의 애니메이터가 한 번 재생합니다. 처음 틀 때 그 전 상태를 @p inoutResumeState 에 적어 둡니다.
             * @details 상태는 그래프에서 끝나면 나가는 전환을 가진 것이어야 합니다 — 몽타주가 끝난 뒤 돌아가는 일은 애니메이터 그래프가 한다. 취소만 `restoreMontage` 가 되돌린다.
             */
            static void playStepMontage( GameObject& interactor, const InteractionStepDef& step, hashed_string& inoutResumeState )
            {
                if ( step._montage.empty() )
                    return;
                SkeletalAnimatorComponent* pAnimator = interactor.getComponent<SkeletalAnimatorComponent>();
                if ( pAnimator == nullptr )
                    return;
                if ( inoutResumeState.empty() )
                    inoutResumeState = pAnimator->getCurrentStateName();
                (void)pAnimator->play( step._montage, LoopMode::Once ); // 그래프에 없는 이름이면 재생하지 않는다 — 상호작용은 애니메이션 없이도 간다
            }

            /** @brief 취소된 상호작용이 튼 몽타주를 끊고 그 전 상태로 돌아갑니다. */
            static void restoreMontage( GameObject& interactor, hashed_string& inoutResumeState )
            {
                if ( inoutResumeState.empty() )
                    return;
                SkeletalAnimatorComponent* pAnimator = interactor.getComponent<SkeletalAnimatorComponent>();
                if ( pAnimator != nullptr )
                    (void)pAnimator->play( inoutResumeState, LoopMode::Loop ); // 돌아갈 상태가 그래프에서 사라졌으면 그대로 둔다
                inoutResumeState = hashed_string{};
            }
        };

        /** @brief 진행 중인 상호작용과 연 페어드 세션을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        const StatefulComponentRegistrar<InteractorComponent> s_interactorComponentStateRegistration{ "InteractorComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    InteractorComponent::InteractorComponent()
        : _bUseLineOfSight{ SW_TRUE }
        , _session{}
        , _interactIndex{}
        , _resumeState{}
        , _montageStep{ constant::invalid_index::kInt32 }
        , _pairedSessionID{ 0 }
        , _prompt{}
        , _listCandidate{}
        , _listCandidateComponent{}
        , _listSessionEvent{}
        , _focusComponent{}
        , _highlightComponent{}
        , _bHeld{ SW_FALSE }
        , _bWasHeld{ SW_FALSE }
        , _bPressed{ SW_FALSE }
        , _bPairedStartPending{ SW_FALSE }
        , _bSpatialIndexUser{ SW_FALSE }
        , _listGridTarget{}
        , _pairedAnimationPath{}
        , _restore{}
        , _pendingPairedBytes{}
        , _pairedResumeFrames{ 0 }
        , _bPairedAbortOnCancel{ SW_FALSE }
    {
    }

    void InteractorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
        {
            pManager->getSubsystem<SceneSpatialGridSubsystem>().addLayerReader( InteractableComponent::getSpatialLayer( _space ) );
            _bSpatialIndexUser = SW_TRUE;
        }
        // 시작 전에 받은 상태는 대상 정의가 읽힌 뒤(대상의 `onPostLoad`)인 지금 적용한다.
        (void)_restore.open( *this );
        if ( pOwner == nullptr || _interactButton.empty() )
            return;
        const PawnComponent* pPawn = pOwner->getComponent<PawnComponent>();
        _interactIndex             = pPawn != nullptr ? pPawn->findButton( _interactButton ) : nullopt;
        if ( _interactIndex.has_value() == false )
            SW_LOG_ERROR_ID( "Interactor.ButtonNotOnPawn", "Interactor '%#' reads the intent button '%#', which its pawn does not have - it never interacts", pOwner->getName().c_str(), _interactButton.c_str() );
    }

    void InteractorComponent::onEndPlay()
    {
        _restore.close();
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        setFocus( GameObjectHandle{}, TComponentHandle<InteractableComponent>{} );
        if ( pManager != nullptr )
            syncHighlight( *pManager );
        if ( pManager != nullptr && _bSpatialIndexUser == SW_TRUE )
            pManager->getSubsystem<SceneSpatialGridSubsystem>().removeLayerReader( InteractableComponent::getSpatialLayer( _space ) );
        _bSpatialIndexUser = SW_FALSE;
        Component::onEndPlay();
    }

    void InteractorComponent::setSpace( InteractionSpace space )
    {
        if ( space == _space )
            return;
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        // 세어진 공간과 `_space` 가 어긋나면 뗄 때 다른 공간의 수를 줄인다. 사용자를 함께 옮긴다.
        if ( pManager != nullptr && _bSpatialIndexUser == SW_TRUE )
        {
            SceneSpatialGridSubsystem& grid = pManager->getSubsystem<SceneSpatialGridSubsystem>();
            grid.addLayerReader( InteractableComponent::getSpatialLayer( space ) );
            grid.removeLayerReader( InteractableComponent::getSpatialLayer( _space ) );
        }
        _space = space;
    }

    void InteractorComponent::setInput( bool bHeld )
    {
        _bHeld = bHeld ? SW_TRUE : SW_FALSE;
        if ( bHeld && _bWasHeld == SW_FALSE )
            _bPressed = SW_TRUE;
        _bWasHeld = _bHeld;
    }

    void InteractorComponent::cancelInteraction()
    {
        _session.cancel();
    }

    string InteractorComponent::describeFocus() const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*        pFocus   = pManager != nullptr ? pManager->resolveGameObject( _focus ) : nullptr;
        return pFocus != nullptr ? string( pFocus->getName().c_str() ) : string( "none" );
    }

    string InteractorComponent::describeStepMode() const
    {
        const InteractionStepDef* pStep = _session.getStep();
        return pStep != nullptr ? string( getEnumName( pStep->_mode ) ) : string( "none" );
    }

    void InteractorComponent::makeView( InteractionView& outViewer ) const
    {
        const GameObject*     pOwner = getOwner();
        const SceneComponent* pScene = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        outViewer._space             = _space;
        outViewer._objectID          = pOwner != nullptr ? pOwner->getObjectID() : 0;
        if ( pScene == nullptr )
            return;
        outViewer._position = pScene->getWorldPosition() + _eyeOffset;
        outViewer._forward  = _space == InteractionSpace::Space2D ? _facing2D : float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
    }

    void InteractorComponent::gatherCandidates( const GameObjectManager& manager, const GameObject& owner, const InteractionView& viewer )
    {
        _listCandidate.clear();
        _listCandidateComponent.clear();
        // 하는 쪽이 여럿이면 씬 공간 색인(`SceneSpatialGridSubsystem` — 대상마다 반 크기 = 도달 거리 상자)에서 눈이 든 상자만 받는다. 아니면 등록된 대상 목록(`ComponentRegistry`)을
        // 한 번 돈다. 둘 다 씬 전체는 돌지 않고, 닿는지 · 쓸 수 있는지는 `considerCandidate` 한 곳이 현재 위치로 판정한다. 색인의 자리는 지난 `SpatialIndex` 단계의 것이다.
        const SceneSpatialGridSubsystem& grid  = manager.getSubsystem<SceneSpatialGridSubsystem>();
        const SpatialGridLayerDesc&      layer = InteractableComponent::getSpatialLayer( viewer._space );
        if ( grid.isActive( layer ) )
        {
            float32 planeX{ 0.0f };
            float32 planeY{ 0.0f };
            SceneSpatialGridSubsystem::projectToPlane( layer, viewer._position, planeX, planeY );
            grid.query( layer, planeX, planeY, planeX, planeY, _listGridTarget );
            for ( Component* pTarget : _listGridTarget )
            {
                // 이 층의 열쇠는 대상 자신이다(`InteractableComponent::onRegister`). 해제가 항목을 빼므로 살아 있다.
                considerCandidate( *static_cast<const InteractableComponent*>( pTarget ), owner, viewer );
            }
            return;
        }
        for ( const InteractableComponent* pInteractable : manager.getComponentRegistry().getAll<InteractableComponent>() )
        {
            if ( pInteractable != nullptr )
                considerCandidate( *pInteractable, owner, viewer );
        }
    }

    void InteractorComponent::considerCandidate( const InteractableComponent& interactable, const GameObject& owner, const InteractionView& viewer )
    {
        const GameObject*     pObject = interactable.getOwner();
        const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        const bool            bUsable = pScene != nullptr && pObject != &owner && interactable.isPendingDestroy() == false && interactable.isActive() &&
                             pObject->isActiveInHierarchy() && interactable.getDefinition() != nullptr;
        if ( bUsable == false || interactable.isAvailableFor( owner ) == false )
            return;
        const InteractionDef* pDef = interactable.getDefinition();
        InteractionCandidate  candidate;
        candidate._position             = pScene->getWorldPosition();
        candidate._objectID             = pObject->getObjectID();
        candidate._maxDistance          = pDef->_maxDistance;
        candidate._maxAngle             = pDef->_maxAngle.radians();
        candidate._priority             = interactable.getPriority();
        candidate._bRequiresLineOfSight = pDef->_bLineOfSight;
        float32 distance{ 0.0f };
        if ( InteractionView::isInReach( viewer, candidate, distance ) == false )
            return;
        _listCandidate.push_back( candidate );
        _listCandidateComponent.push_back( TComponentHandle<InteractableComponent>{ &interactable } );
    }

    void InteractorComponent::setFocus( GameObjectHandle focus, TComponentHandle<InteractableComponent> focusComponent )
    {
        _focus          = focus;
        _focusComponent = focusComponent;
    }

    void InteractorComponent::syncHighlight( GameObjectManager& manager )
    {
        if ( _highlightComponent == _focusComponent )
            return;
        if ( InteractableComponent* pOld = manager.resolveComponent( _highlightComponent ) )
            pOld->setHighlightRequested( false );
        _highlightComponent = _focusComponent;
        if ( InteractableComponent* pNew = manager.resolveComponent( _highlightComponent ) )
            pNew->setHighlightRequested( true );
    }

    void InteractorComponent::finishSession( TickContext& context, const GameObject& owner )
    {
        const TComponentHandle<InteractableComponent> target     = _focusComponent;
        const GameObjectHandle                        interactor = owner.getHandle();
        context.deferPostTickOnScene( [target, interactor]( GameObjectManager& manager )
        {
            InteractableComponent* pInteractable = manager.resolveComponent( target );
            const GameObject*      pInteractor   = manager.resolveGameObject( interactor );
            if ( pInteractable != nullptr && pInteractor != nullptr )
                pInteractable->completeInteraction( *pInteractor );
        } );
    }

    void InteractorComponent::deferPairedAnimationStart( TickContext& context, const InteractionStepDef& step )
    {
        const TComponentHandle<InteractorComponent>   self{ this };
        const TComponentHandle<InteractableComponent> target = _focusComponent;
        _bPairedStartPending                                 = SW_TRUE;
        // 세션은 다른 오브젝트(대상)의 애니메이터를 바꾸므로 틱 워커가 아닌 틱 뒤 게임 스레드에서 시작한다.
        context.deferPostTickOnScene( [self, target, step]( GameObjectManager& manager )
        {
            InteractorComponent* pSelf = manager.resolveComponent( self );
            if ( pSelf != nullptr )
                pSelf->startPairedAnimation( manager, target, step );
        } );
    }

    void InteractorComponent::startPairedAnimation( GameObjectManager& manager, TComponentHandle<InteractableComponent> target, const InteractionStepDef& step )
    {
        // 같은 틱에 상호작용이 취소됐으면 시작하지 않는다(누름 단계는 누름으로 이미 끝났을 수 있다 — 끝남은 막지 않는다).
        if ( _bPairedStartPending == SW_FALSE )
            return;
        _bPairedStartPending                       = SW_FALSE;
        GameObject*                pOwner          = getOwner();
        InteractableComponent*     pTarget         = manager.resolveComponent( target );
        GameObject*                pTargetObject   = pTarget != nullptr ? pTarget->getOwner() : nullptr;
        SkeletalAnimatorComponent* pAnimator       = pOwner != nullptr ? pOwner->getComponent<SkeletalAnimatorComponent>() : nullptr;
        SkeletalAnimatorComponent* pTargetAnimator = pTargetObject != nullptr ? pTargetObject->getComponent<SkeletalAnimatorComponent>() : nullptr;
        if ( pAnimator == nullptr || pTargetAnimator == nullptr )
        {
            SW_LOG_ERROR_ID( "Interaction.InteractionPairedAnimationNeeds", "'%#': interaction paired animation needs a SkeletalAnimatorComponent on the interactor and the interactable", pOwner != nullptr ? pOwner->getName().c_str() : "(no owner)" );
            _session.cancel();
            return;
        }
        vector<shared_ptr<const PairedAnimationDef>> listDef;
        listDef.reserve( step._listPairedAnimationPath.size() );
        for ( const string& path : step._listPairedAnimationPath )
        {
            shared_ptr<const PairedAnimationDef> def = SharedAssetCache<PairedAnimationDef>::acquire( path ).snapshot();
            if ( def == nullptr )
            {
                // 읽기 오류는 로더가 줄마다 남겼다. 남은 세트로 고르지 않는다.
                SW_LOG_ERROR_ID( "Interaction.InteractionPairedAnimationCould", "'%#': interaction paired animation '%#' could not be loaded", pOwner->getName().c_str(), path.c_str() );
                _session.cancel();
                return;
            }
            listDef.push_back( std::move( def ) );
        }
        const vector<PairedAnimationBinding> listBinding = {
            PairedAnimationBinding{  step._interactorRole,       TComponentHandle<SkeletalAnimatorComponent>( pAnimator )},
            PairedAnimationBinding{step._interactableRole, TComponentHandle<SkeletalAnimatorComponent>( pTargetAnimator )},
        };
        uint32                           sessionID = 0;
        uint32                           setIndex  = 0;
        const PairedAnimationStartResult result    = PairedAnimationSystem::getOrCreate( manager ).startMatchingSession( manager, listDef, listBinding, sessionID, setIndex );
        // 거절(자리에 맞는 세트 없음, 너무 멂, 다른 세션 중)은 진행 중인 상호작용을 취소한다 — 애니메이션 없이 진행하지 않는다. 데이터 결함은 세션이 오류로 남겼다.
        if ( result != PairedAnimationStartResult::Started )
        {
            SW_LOG_WARNING_ID( "Interaction.InteractionPairedAnimationRefused", "'%#': interaction paired animation was refused (result %#)", pOwner->getName().c_str(), static_cast<uint32>( result ) );
            _session.cancel();
            return;
        }
        // 세션 주인은 시스템이고, 연 쪽은 세션이 끝날 때까지 진행을 상태에 싣는다. 이미 끝난 상호작용(누름 단계)의 세션은 다음 상호작용의 취소가 끊지 않는다.
        _pairedSessionID      = sessionID;
        _pairedAnimationPath  = step._listPairedAnimationPath[setIndex];
        _bPairedAbortOnCancel = _session.isActive() ? SW_TRUE : SW_FALSE;
        PairedAnimationSystem::getOrCreate( manager ).collectRoleObjects( sessionID, manager, _listPairedRoleObject );
    }

    void InteractorComponent::deferPairedAnimationAbort( TickContext& context )
    {
        _bPairedStartPending = SW_FALSE;
        if ( _pairedSessionID == 0 || _bPairedAbortOnCancel == SW_FALSE )
            return;
        const uint32 sessionID = _pairedSessionID;
        _pairedSessionID       = 0;
        _bPairedAbortOnCancel  = SW_FALSE;
        _pendingPairedBytes.clear();
        _listPairedRoleObject.clear();
        _pairedAnimationPath.clear();
        context.deferPostTickOnScene( [sessionID]( GameObjectManager& manager )
        {
            PairedAnimationSystem* pSystem = PairedAnimationSystem::find( manager );
            if ( pSystem != nullptr )
                pSystem->abortSession( manager, sessionID );
        } );
    }

    void InteractorComponent::updateActiveSession( const GameObjectManager& manager, const InteractionView& viewer, GameSeconds frameTime, bool bHeld, bool bPressed )
    {
        const InteractableComponent* pTarget = manager.resolveComponent( _focusComponent );
        bool                         bKeep   = pTarget != nullptr && pTarget->isActive() && pTarget->getDefinition() != nullptr;
        if ( bKeep )
        {
            InteractionCandidate candidate;
            const GameObject*    pTargetObject = pTarget->getOwner();
            candidate._position                = pTargetObject->getPrimarySceneComponent() != nullptr ? pTargetObject->getPrimarySceneComponent()->getWorldPosition() : float3{};
            candidate._maxDistance             = pTarget->getDefinition()->_maxDistance * _keepDistanceScale;
            float32 distance{ 0.0f };
            bKeep = InteractionView::isInReach( viewer, candidate, distance );
        }
        if ( bKeep )
            _session.update( frameTime, bHeld, bPressed );
        else
            _session.cancel();
    }

    void InteractorComponent::updateFocusAndBegin( const GameObjectManager& manager, GameObject& owner, const InteractionView& viewer, bool bPressed )
    {
        const WorldLineOfSightQuery lineOfSight{ manager };
        const optional<int32>       best = InteractionView::selectBest( viewer, _listCandidate, _bUseLineOfSight ? &lineOfSight : nullptr );
        if ( best.has_value() )
        {
            const size_t            index  = static_cast<size_t>( *best );
            const GameObject* const pFocus = manager.findGameObjectByID( _listCandidate[index]._objectID );
            setFocus( pFocus != nullptr ? pFocus->getHandle() : GameObjectHandle{}, _listCandidateComponent[index] );
        }
        else
        {
            setFocus( GameObjectHandle{}, TComponentHandle<InteractableComponent>{} );
        }
        const InteractableComponent* pTarget = best.has_value() ? manager.resolveComponent( _focusComponent ) : nullptr;
        if ( bPressed == false || pTarget == nullptr )
            return;
        const InteractionDef*  pDef       = pTarget->getDefinition();
        IInteractionAuthority* pAuthority = pDef->_authority == GameplayAuthority::Server ? game::findSubsystem<IInteractionAuthority>() : nullptr;
        InteractionRequest     request;
        request._interactor   = owner.getHandle();
        request._interactable = _focus;
        request._interaction  = pDef->_id;
        const bool bAllowed   = pAuthority == nullptr || pAuthority->canBeginInteraction( request );
        // 하는 쪽 번호는 반응 단계의 난수 씨앗에 든다 — 오브젝트 id 는 앞서 돈 씬에 달렸으므로 씬이 정한 이름으로 낸다.
        const string_view interactorName = owner.getName().c_str();
        if ( bAllowed && _session.begin( pTarget->shareDefinition(), Hash::compute<HashAlgorithm::FNV1a32>( interactorName.data(), interactorName.size(), TextCase::Exact ) ) )
            InteractorComponentInternal::setAlignmentWarpTarget( owner, *pTarget, *pDef );
    }

    void InteractorComponent::handleSessionEvents( TickContext& context, GameObject& owner )
    {
        _listSessionEvent.clear();
        _session.pollEvents( _listSessionEvent );
        // 세션이 쥔 정의로 본다 — 대상이 진행 중에 사라지거나(파괴 · 스트리밍) 표를 다시 읽어도 시작할 때 건 것을 끝이 지운다.
        const InteractionDef* pEventDef = _session.getDefinition();
        for ( const InteractionSessionEvent event : _listSessionEvent )
        {
            if ( event == InteractionSessionEvent::Started )
            {
                _montageStep = 0;
                if ( pEventDef != nullptr )
                    InteractorComponentInternal::applyInteractionEffect( owner, *pEventDef, pEventDef->_startEffect, InteractorComponentInternal::makeSourceName( *pEventDef, "" ), pEventDef->_bEndStartEffect == SW_TRUE );
            }
            else if ( event == InteractionSessionEvent::StepCompleted )
            {
                ++_montageStep;
            }
            const bool bStepStarts       = event == InteractionSessionEvent::Started || event == InteractionSessionEvent::StepCompleted;
            const bool bStartMontageStep = bStepStarts && pEventDef != nullptr && 0 <= _montageStep && _montageStep < static_cast<int32>( pEventDef->_listStep.size() );
            if ( bStartMontageStep )
            {
                const InteractionStepDef& step = pEventDef->_listStep[static_cast<size_t>( _montageStep )];
                InteractorComponentInternal::playStepMontage( owner, step, _resumeState );
                if ( step._listPairedAnimationPath.empty() == false )
                    deferPairedAnimationStart( context, step );
            }
            if ( event == InteractionSessionEvent::Cancelled && pEventDef != nullptr )
            {
                InteractorComponentInternal::endStartEffect( owner, *pEventDef );
                InteractorComponentInternal::applyInteractionEffect( owner, *pEventDef, pEventDef->_cancelEffect, InteractorComponentInternal::makeSourceName( *pEventDef, ":cancel" ), false );
            }
            if ( event == InteractionSessionEvent::Completed && pEventDef != nullptr )
            {
                InteractorComponentInternal::endStartEffect( owner, *pEventDef );
                InteractorComponentInternal::applyInteractionEffect( owner, *pEventDef, pEventDef->_completeEffect, InteractorComponentInternal::makeSourceName( *pEventDef, ":complete" ), false );
            }
            if ( event == InteractionSessionEvent::Cancelled )
            {
                InteractorComponentInternal::restoreMontage( owner, _resumeState );
                _montageStep = constant::invalid_index::kInt32;
                deferPairedAnimationAbort( context );
            }
            if ( event == InteractionSessionEvent::Completed )
            {
                // 페어드 애니메이션은 상호작용이 끝나도 자기 타임라인 끝까지 간다(세션은 계속 쥐어 진행을 싣고, 다음 상호작용의 취소로는 끊지 않는다).
                _resumeState          = hashed_string{};
                _montageStep          = constant::invalid_index::kInt32;
                _bPairedAbortOnCancel = SW_FALSE;
                finishSession( context, owner );
            }
        }
    }

    void InteractorComponent::updatePrompt( const GameObjectManager& manager )
    {
        const InteractableComponent* pFocus = manager.resolveComponent( _focusComponent );
        const InteractionStepDef*    pStep  = _session.getStep();
        const InteractionDef*        pDef   = pFocus != nullptr ? pFocus->getDefinition() : nullptr;
        _prompt                             = InteractionPrompt{};
        _prompt._target                     = _focus;
        _prompt._bVisible                   = pDef != nullptr ? SW_TRUE : SW_FALSE;
        _prompt._bInteracting               = _session.isActive() ? SW_TRUE : SW_FALSE;
        _prompt._progress                   = _session.getStepProgress();
        _prompt._bReactionOpen              = _session.isReactionOpen() ? SW_TRUE : SW_FALSE;
        _prompt._stepIndex                  = _session.isActive() ? _session.getStepIndex() : 0;
        _prompt._stepCount                  = pDef != nullptr ? static_cast<int32>( pDef->_listStep.size() ) : 0;
        const bool bFallbackToFirstStep     = pStep == nullptr && pDef != nullptr && pDef->_listStep.empty() == false;
        if ( bFallbackToFirstStep )
            pStep = &pDef->_listStep.front();
        if ( pStep != nullptr )
        {
            _prompt._prompt = pStep->_prompt;
            _prompt._mode   = pStep->_mode;
        }
    }

    void InteractorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 복원한 페어드 진행이 참가자의 클립을 기다리면 틱 뒤(게임 스레드)에 다시 시도한다.
        if ( _pendingPairedBytes.empty() == false )
        {
            context.deferPostTickOnComponent( *this, []( InteractorComponent& self, GameObjectManager& sceneManager )
            { self.resumePairedAnimation( sceneManager ); } );
        }
        GameObject&              owner    = context.getSelf();
        const GameObjectManager& manager  = context.getManager();
        const PawnComponent*     pPawn    = _interactIndex.has_value() ? owner.getComponent<PawnComponent>() : nullptr;
        const bool               bPressed = pPawn != nullptr ? pPawn->wasButtonTriggered( _interactIndex ) : _bPressed == SW_TRUE;
        const bool               bHeld    = pPawn != nullptr ? pPawn->isButtonDown( _interactIndex ) : _bHeld == SW_TRUE;
        _bPressed                         = SW_FALSE;

        InteractionView viewer;
        makeView( viewer );
        // 쓰러진 몸은 상호작용하지 않는다 — 조종은 그대로라 누른 채 죽으면 쥐고 있던 상호작용이 끝까지 간다.
        const bool bDead = owner.hasTag( TargetFilter::getDeadTag(), TagMatch::Exact );
        if ( bDead )
            _listCandidate.clear();
        else
            gatherCandidates( manager, owner, viewer );
        if ( _session.isActive() && bDead )
            _session.cancel();
        else if ( _session.isActive() )
            updateActiveSession( manager, viewer, context.getDeltaTime(), bHeld, bPressed );
        else
            updateFocusAndBegin( manager, owner, viewer, bPressed );
        handleSessionEvents( context, owner );
        updatePrompt( manager );
        // 대상의 강조는 남의 컴포넌트라 틱 뒤(같은 프레임)에 맞춘다.
        if ( _highlightComponent != _focusComponent )
        {
            context.deferPostTickOnComponent( *this, []( InteractorComponent& self, GameObjectManager& sceneManager )
            { self.syncHighlight( sceneManager ); } );
        }
    }

    void InteractorComponent::serializeState( StateIO& io )
    {
        if ( io.isWriting() )
        {
            vector<uint8>                pairedBytes    = _pendingPairedBytes; // 참가자를 기다리는 동안은 그 바이트가 곧 진행이다
            const GameObjectManager*     pManager       = getOwner() != nullptr ? getOwner()->getManager() : nullptr;
            const PairedAnimationSystem* pSystem        = pManager != nullptr ? PairedAnimationSystem::find( *pManager ) : nullptr;
            const bool                   bPairedSession = pSystem != nullptr && _pairedSessionID != 0;
            if ( pairedBytes.empty() && bPairedSession )
                pSystem->captureResumeBytes( _pairedSessionID, pairedBytes );
            serializeBody( io, _session, pairedBytes );
            return;
        }
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( io.check( pManager != nullptr ) == false )
            return;
        // 재생 중에 받았으면 지금 쥔 페어드 세션을 뺀다. 참가자 애니메이터는 복원이 되돌렸으니 중단의 종료 크로스페이드로 덮지 않는다.
        PairedAnimationSystem* pSystem = PairedAnimationSystem::find( *pManager );
        if ( pSystem != nullptr && _pairedSessionID != 0 )
            pSystem->dropSession( _pairedSessionID );
        _pairedSessionID     = 0;
        _bPairedStartPending = SW_FALSE;
        _pairedResumeFrames  = 0;
        _pendingPairedBytes.clear();
        // 진행 중 대상은 `_focus` 다. 컴포넌트 핸들은 이 실행의 대상에서 다시 찾는다.
        GameObject*            pFocus  = pManager->resolveGameObject( _focus );
        InteractableComponent* pTarget = pFocus != nullptr ? pFocus->getComponent<InteractableComponent>() : nullptr;
        setFocus( pFocus != nullptr ? _focus : GameObjectHandle{}, pTarget != nullptr ? TComponentHandle<InteractableComponent>{ pTarget } : TComponentHandle<InteractableComponent>{} );

        InteractionSession restored;
        vector<uint8>      pairedBytes;
        serializeBody( io, restored, pairedBytes );
        io.end();
        if ( io.isOk() == false )
        {
            // 본문은 몽타주 단계 · 되돌릴 상태를 제자리에 읽는다. 반쯤 읽은 값으로 잇지 않는다.
            _session              = InteractionSession{};
            _montageStep          = constant::invalid_index::kInt32;
            _resumeState          = hashed_string{};
            _bPairedAbortOnCancel = SW_FALSE;
            _pairedAnimationPath.clear();
            return;
        }
        _session            = std::move( restored );
        _pendingPairedBytes = std::move( pairedBytes );
    }

    void InteractorComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return;
        // 읽기 전에 들어와 아직 쓰지 않은 누름은 읽은 판의 것이 아니라 비운다. 누르고 있는지(`_bHeld`)는 장치의 지금 값이라 둔다(비우면 다음 입력이 새 누름이 된다).
        _bPressed                         = SW_FALSE;
        GameObjectManager* const pManager = getOwner() != nullptr ? getOwner()->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            resumePairedAnimation( *pManager );
    }

    void InteractorComponent::serializeBody( StateIO& io, InteractionSession& inoutSession, vector<uint8>& inoutPairedBytes )
    {
        io.header( InteractorComponentInternal::kStateFormat );
        const InteractionDef* pDef  = inoutSession.getDefinition();
        hashed_string         defID = pDef != nullptr ? pDef->_id : hashed_string{};
        io.value( defID );
        shared_ptr<const InteractionDef> def;
        const bool                       bReadOk = io.isReading() && io.isOk();
        if ( bReadOk && defID.empty() == false )
        {
            // 정의는 싣지 않고 대상(`_focus`, 상태 칸)의 것을 id 로 대조해 쥔다. 표를 다시 읽었어도 같은 id 면 새 판으로 잇는다.
            GameObjectManager*           pManager = getOwner() != nullptr ? getOwner()->getMutableManager() : nullptr;
            GameObject*                  pFocus   = pManager != nullptr ? pManager->resolveGameObject( _focus ) : nullptr;
            const InteractableComponent* pTarget  = pFocus != nullptr ? pFocus->getComponent<InteractableComponent>() : nullptr;
            def                                   = pTarget != nullptr ? pTarget->shareDefinition() : nullptr;
            if ( def != nullptr && def->_id != defID )
                def = nullptr;
            // 끝난 세션은 대상이 사라져도(주운 물건) 정의 없이 읽는다. 정의가 있어야 하는지는 세션이 상태 · 남은 이벤트로 가린다.
        }
        inoutSession.serializeState( io, std::move( def ) );
        io.value( _montageStep );
        io.value( _resumeState );
        io.flag( _bWasHeld );
        io.flag( _bPairedAbortOnCancel );
        io.value( _pairedAnimationPath );
        io.list( inoutPairedBytes );
    }

    void InteractorComponent::resumePairedAnimation( GameObjectManager& manager )
    {
        if ( _pendingPairedBytes.empty() )
            return;
        shared_ptr<const PairedAnimationDef> def       = _pairedAnimationPath.empty() ? nullptr : SharedAssetCache<PairedAnimationDef>::acquire( _pairedAnimationPath ).snapshot();
        uint32                               sessionID = 0;
        const PairedAnimationStartResult     result    = def != nullptr ? PairedAnimationSystem::getOrCreate( manager ).resumeSession( manager, std::move( def ), _listPairedRoleObject, _pendingPairedBytes, sessionID )
                                                                        : PairedAnimationStartResult::AssetNotLoaded;
        if ( result == PairedAnimationStartResult::ParticipantNotReady && _pairedResumeFrames < InteractorComponentInternal::kMaxPairedResumeFrames )
        {
            ++_pairedResumeFrames; // 바이트를 둔 채 다음 틱 뒤에 다시 시도한다
            return;
        }
        _pendingPairedBytes.clear();
        _pairedResumeFrames = 0;
        if ( result == PairedAnimationStartResult::Started )
        {
            _pairedSessionID = sessionID;
            return;
        }
        _bPairedAbortOnCancel = SW_FALSE;
        SW_LOG_WARNING_ID( "Interactor.SavedPairedAnimationRefused", "'%#': the saved paired animation '%#' of the interaction was not resumed (result %#)",
                           getOwner() != nullptr ? getOwner()->getName().c_str() : "(no owner)", _pairedAnimationPath.c_str(), static_cast<uint32>( result ) );
    }
} // namespace sw
