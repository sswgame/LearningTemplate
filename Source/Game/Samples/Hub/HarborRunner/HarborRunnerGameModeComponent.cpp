#include "pch.h"

#include "Game/Samples/Hub/HarborRunner/HarborRunnerGameModeComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"

#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/WalkAndTalkComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawPursuitComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Samples/Hub/HarborRunner/HarborGunnerComponent.h"
#include "Game/Samples/Hub/HarborRunner/HarborRunnerHUDViewModel.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    struct HarborRunnerSenses
    {
        float3  _position{};         ///< 씬 자리
        float3  _absolutePosition{}; ///< 체크포인트 · 다시 하기에 적는 절대 자리(원점이 옮겨져도 그대로다)
        float32 _yaw{ 0.0f };
        bool    _bDriving{ false };
    };

    struct HarborMissionType
    {
        const utf8* _pType; ///< 퀘스트 데이터의 `<Objective type>`
        bool ( HarborRunnerGameModeComponent::*_arm )( const QuestObjective& );
        HarborMissionResult ( HarborRunnerGameModeComponent::*_evaluate )( const QuestObjective&, const HarborRunnerSenses&, GameSeconds );
    };

    namespace
    {
        struct HarborRunnerGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "HRUN" };

            /** @brief 단계 보상(`<Reward money="…"/>`)에서 지갑에 넣는 이름입니다. */
            static const hashed_string& getMoneyReward()
            {
                static const hashed_string s_name( "money" );
                return s_name;
            }
        };
    } // namespace

    HarborRunnerGameModeComponent::HarborRunnerGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pQuestCatalog{}
        , _pLawCatalog{}
        , _pLaw{}
        , _respawn{}
        , _witnesses{}
        , _questEvents{}
        , _hudViewModel{}
    {
    }

    HarborRunnerGameModeComponent::~HarborRunnerGameModeComponent() = default;

    const HarborMissionType* HarborRunnerGameModeComponent::findMissionType( const hashed_string& type )
    {
        // 목표 종류의 표다. 새 종류는 여기 한 줄이고, 걸기 · 판정 함수가 그 종류의 구현이다. 판정이 없는 종류는 일지가 스스로 센다.
        static constexpr HarborMissionType kTypes[] = {
            { "Drive", &HarborRunnerGameModeComponent::armArrival, &HarborRunnerGameModeComponent::evaluateDrive},
            { "Reach", &HarborRunnerGameModeComponent::armArrival, &HarborRunnerGameModeComponent::evaluateReach},
            {  "Tail",    &HarborRunnerGameModeComponent::armTail,  &HarborRunnerGameModeComponent::evaluateTail},
            { "Evade",   &HarborRunnerGameModeComponent::armEvade, &HarborRunnerGameModeComponent::evaluateEvade},
            {"Defeat",  &HarborRunnerGameModeComponent::armDefeat,                                       nullptr},
        };
        for ( const HarborMissionType& row : kTypes )
        {
            if ( hashed_string::isSameNameText( type.view(), row._pType ) )
                return &row;
        }
        return nullptr;
    }

    bool HarborRunnerGameModeComponent::startGame()
    {
        // 일지는 처음 열 때의 카탈로그를 계속 빌린다(`QuestLogComponent::initialize` 는 첫 호출만 듣는다) — 그 판을 쥔다.
        const bool bQuestsLoaded = _pQuestCatalog != nullptr || loadRequiredSnapshot( _questDataPath, _pQuestCatalog );
        const bool bLawLoaded    = loadRequired( _lawDataPath, _pLawCatalog );
        if ( bQuestsLoaded == false || bLawLoaded == false )
            return false; // 까닭은 받기가 남겼다
        const GameObject* const  pPlayerState = requirePlayerState();
        QuestLogComponent* const pQuestLog    = pPlayerState != nullptr ? PlayerComponentUtil::openOn<QuestLogComponent>( *pPlayerState, *_pQuestCatalog ) : nullptr;
        if ( pQuestLog == nullptr )
            return false; // 까닭은 찾기가 남겼다
        if ( validateSetup() == false )
            return false;
        if ( _respawn.initialize( makeRetryRules() ) == false )
            return false; // 까닭은 부활 흐름이 남겼다
        _pLaw      = make_unique<LawState>( *_pLawCatalog );
        _lawRegion = _streetRegion;

        const QuestLog&        log    = pQuestLog->requireQuestLog();
        const bool             bFresh = log.getStatus( _questID ) == QuestStatus::NotStarted;
        const QuestStartResult offer  = bFresh ? log.evaluateStart( _questID, 0 ) : QuestStartResult::Ok;
        if ( offer == QuestStartResult::Ok )
            return true;
        SW_LOG_ERROR_ID( "HarborRunner.QuestRefused", "항구 심부름 '%#': 퀘스트 '%#' 를 받을 수 없다(%#) - 퀘스트 데이터를 확인한다", getOwnerName().c_str(), _questID.c_str(), getEnumName( offer ) );
        return false;
    }

    bool HarborRunnerGameModeComponent::validateSetup() const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pRunner  = findGameObject( _runner );
        const GameObject* const        pCustody = findGameObject( _custodySpot );
        const bool                     bFighter = pRunner != nullptr && pRunner->getComponent<AbilitySystemComponent>() != nullptr && pRunner->getComponent<HarborGunnerComponent>() != nullptr;
        const bool                     bSpots   = pCustody != nullptr && pManager != nullptr && pManager->findGameObjectByName( _questID ) != nullptr;
        const bool                     bLaw     = _pLawCatalog->findCrime( _stolenCarCrime ) != nullptr && _pLawCatalog->findRegion( _streetRegion ) != nullptr;
        const bool                     bWallet  = findOnPlayerState<WalletComponent>() != nullptr;
        const bool                     bScene   = bFighter && bSpots;
        const bool                     bRules   = bLaw && bWallet;
        if ( bScene && bRules )
            return true;
        SW_LOG_ERROR_ID( "HarborRunner.SetupIncomplete",
                         "항구 심부름 '%#': 판을 열지 않는다 - 심부름꾼의 체력 · 총(%#), 유치장 자리 · '%#' 표식(%#), 법 데이터의 '%#' · '%#'(%#), 조종자의 지갑(%#) 가운데 거짓인 것이 빠졌다",
                         getOwnerName().c_str(), bFighter, _questID.c_str(), bSpots, _stolenCarCrime.c_str(), _streetRegion.c_str(), bLaw, bWallet );
        return false;
    }

    RespawnRules HarborRunnerGameModeComponent::makeRetryRules() const
    {
        RespawnPolicyEntry retry;
        retry._type    = RespawnPolicyType::LastCheckpoint;
        retry._maxUses = _retryLimit;
        RespawnRules rules;
        rules._policies.push_back( retry );
        rules._delay = _retryDelay;
        return rules;
    }

    void HarborRunnerGameModeComponent::onEndPlay()
    {
        IHUDViewModelBinder::release( getOwner(), _hudViewModel );
        MatchGameModeComponent::onEndPlay();
    }

    bool HarborRunnerGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        const GameObject* const pRunner  = findGameObject( _runner );
        const optional<float3>  position = pRunner != nullptr ? pRunner->findWorldPosition() : nullopt;
        if ( isStarted() == false || position.has_value() == false )
            return false;
        outFocusObject   = _runner;
        outFocusPosition = *position;
        return true;
    }

    int32 HarborRunnerGameModeComponent::getWantedLevel() const
    {
        return _pLaw != nullptr ? _pLaw->getWantedLevel( _lawRegion ) : 0;
    }

    int32 HarborRunnerGameModeComponent::getDrivingValue() const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pRunner  = findGameObject( _runner );
        const bool                     bInScene = pManager != nullptr && pRunner != nullptr;
        const VehicleSeatComponent*    pSeat    = bInScene ? VehicleSeatComponent::findSeatOf( *pManager, pRunner->getHandle() ) : nullptr;
        return pSeat != nullptr && pSeat->isDriverSeat() ? 1 : 0;
    }

    void HarborRunnerGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        QuestLogComponent* const       pQuestLog = findOnPlayerState<QuestLogComponent>();
        GameObject* const              pRunner   = findGameObject( _runner );
        const SceneComponent* const    pScene    = pRunner != nullptr ? pRunner->getPrimarySceneComponent() : nullptr;
        const GameObjectManager* const pManager  = findManager();
        const bool                     bLogOpen  = pQuestLog != nullptr && pQuestLog->isOpen();
        const bool                     bInScene  = pScene != nullptr && pManager != nullptr;
        const bool                     bPlayable = bLogOpen && bInScene && _pLaw != nullptr;
        if ( bPlayable == false )
            return;
        QuestLog& log = pQuestLog->requireQuestLog();
        payRewards( log );
        const QuestStatus status = log.getStatus( _questID );
        if ( status == QuestStatus::Completed || status == QuestStatus::Failed )
        {
            // 일지가 정한 끝이다 — 다 한 줄은 이기고, 제한 시간 · 다시 하기 한도로 실패한 줄은 진다.
            finishMatch( status == QuestStatus::Completed ? MatchResult::Win : MatchResult::Lose );
            refreshHUD( log );
            return;
        }

        HarborRunnerSenses senses;
        senses._position         = pScene->getWorldPosition();
        senses._absolutePosition = pManager->getWorldOrigin().toAbsolute( senses._position );
        senses._yaw              = pScene->getLocalRotation()._y;
        senses._bDriving         = getDrivingValue() != 0;
        updateStolenCar();
        updateLaw( senses, frameTime );
        updateOffers( log, senses );
        // 붙잡힘 · 쓰러짐은 심부름을 맡았든 아니든 같은 판정이다 — 맡았으면 그 단계를 다시 하고, 아니면 유치장 앞에서 다시 선다.
        const bool bArrested = _rules.evaluateEscape( getWantedLevel(), findLawmanDistance( senses ) ) == HarborMissionResult::Failed;
        const bool bOut      = bArrested || TargetFilter::isSelectable( *pRunner ) == false;
        if ( _respawn.isDead() )
            updateRetry( *pRunner, frameTime );
        else if ( bOut && _activeQuest.empty() )
            sendToCustody( *pRunner );
        else if ( bOut )
            failMission( log, senses );
        else if ( _activeQuest.empty() == false )
            stepMission( log, senses, frameTime );
        refreshHUD( log );
    }

    void HarborRunnerGameModeComponent::payRewards( QuestLog& log )
    {
        WalletComponent* const pWallet = findOnPlayerState<WalletComponent>();
        log.pollEvents( _questEvents );
        for ( const QuestEvent& event : _questEvents )
        {
            const bool bRewarded = event._type == QuestEvent::Type::StageEntered && event._pReward != nullptr;
            if ( bRewarded == false || pWallet == nullptr )
                continue;
            for ( const StatValue& reward : event._pReward->_values.getValues() )
            {
                if ( reward._name == HarborRunnerGameModeComponentInternal::getMoneyReward() )
                    pWallet->getWallet().add( pWallet->getCurrency(), static_cast<int64>( reward._value ) );
            }
        }
    }

    void HarborRunnerGameModeComponent::updateStolenCar()
    {
        const GameObjectManager* const    pManager = findManager();
        const VehicleSeatComponent* const pSeat    = pManager != nullptr ? VehicleSeatComponent::findSeatOf( *pManager, _runner ) : nullptr;
        const bool                        bDriving = pSeat != nullptr && pSeat->isDriverSeat();
        const bool                        bTraffic = bDriving && pSeat->getOwner().getComponent<TrafficVehicleComponent>() != nullptr;
        if ( bTraffic == false || pSeat->getOwner().getHandle() == _stolenCar )
            return;
        _stolenCar = pSeat->getOwner().getHandle();
        (void)_pLaw->reportCrime( _stolenCarCrime, _lawRegion ); // 범죄 · 지역은 판을 열 때 봤다. 0 은 그 지역이 눈감는 범죄다(`_ignoredCrimes`)
    }

    void HarborRunnerGameModeComponent::updateLaw( const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        LawWitnessComponent::collect( *pManager, _witnesses );
        _pLaw->updateSeenByLaw( _lawRegion, senses._position, _witnesses, LawPerceptionSight{ AIPerceptionSettings{}, nullptr } );
        _pLaw->update( frameTime );
        // 수배가 풀리거나 지워지면 추적 단계가 없다 — 0 명을 보내 초소가 모두 거두게 한다.
        const LawPursuitDef* const pPursuit    = _pLaw->findPursuit( _lawRegion );
        const int32                lawmanCount = pPursuit != nullptr ? pPursuit->_lawmen : 0;
        const bool                 bSeen       = _pLaw->isSeenByLaw( _lawRegion );
        for ( LawPursuitComponent* pPost : pManager->getComponentRegistry().getAll<LawPursuitComponent>() )
        {
            pPost->update( *pManager, lawmanCount, senses._position, bSeen );
        }
    }

    optional<float32> HarborRunnerGameModeComponent::findLawmanDistance( const HarborRunnerSenses& senses ) const
    {
        // 이번 걸음의 목격 후보(`updateLaw`)만 본다. 초소에 돌아가 꺼진 추적자는 후보에 없다.
        optional<float32> nearest;
        for ( const LawWitness& witness : _witnesses )
        {
            if ( witness._bLawman == SW_FALSE )
                continue;
            const float32 distance = float3::getHorizontalDistance( witness._position, senses._position );
            if ( nearest.has_value() == false || distance < *nearest )
                nearest = distance;
        }
        return nearest;
    }

    void HarborRunnerGameModeComponent::updateOffers( QuestLog& log, const HarborRunnerSenses& senses )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        if ( _activeQuest.empty() == false && log.getStatus( _activeQuest ) != QuestStatus::Active )
            leaveMission();
        const bool    bFree = _activeQuest.empty() && _respawn.isDead() == false;
        hashed_string accepted;
        for ( const QuestDef& quest : _pQuestCatalog->getAll() )
        {
            GameObject* const      pMarker  = pManager->findGameObjectByName( quest._id );
            const optional<float3> position = pMarker != nullptr ? pMarker->findWorldPosition() : nullopt;
            if ( position.has_value() == false )
                continue; // 표식이 없는 퀘스트는 걸어서 받지 않는다
            const bool bOffered = bFree && log.evaluateStart( quest._id, 0 ) == QuestStartResult::Ok;
            if ( pMarker->isActiveSelf() != bOffered )
                pMarker->setActive( bOffered );
            if ( bOffered && _rules.canAccept( float3::getHorizontalDistance( senses._position, *position ), senses._bDriving ) )
                accepted = quest._id;
        }
        if ( accepted.empty() == false )
            acceptMission( log, accepted );
    }

    void HarborRunnerGameModeComponent::leaveMission()
    {
        const QuestDef* const pEnded = _pQuestCatalog->find( _activeQuest );
        _activeQuest                 = hashed_string{};
        if ( pEnded == nullptr )
            return;
        for ( const QuestStep& stage : pEnded->_stages )
        {
            for ( const QuestObjective& objective : stage._objectives )
            {
                if ( objective._tag.isValid() )
                    (void)setFoesActive( objective._tag, false ); // 찾은 수는 걸 때만 본다
            }
        }
    }

    void HarborRunnerGameModeComponent::acceptMission( QuestLog& log, const hashed_string& questID )
    {
        AbilitySystemComponent* const pHealth = findOn<AbilitySystemComponent>( _runner );
        HarborGunnerComponent* const  pGunner = findOn<HarborGunnerComponent>( _runner );
        const bool                    bReady  = pHealth != nullptr && pGunner != nullptr && _respawn.initialize( makeRetryRules() );
        if ( bReady == false || log.start( questID, 0 ) != QuestStartResult::Ok )
            return; // 표식을 켤 때 받을 수 있음을 봤다 — 심부름꾼이 사라지는 중일 때만 온다
        _activeQuest = questID;
        _armedStage  = hashed_string{};
        _checkpoints = CheckpointState{};
        (void)pHealth->resetToSpawnState(); // 되돌린 결과는 하나뿐이다(체력 세트를 다시 준다)
        pGunner->rearm();
    }

    void HarborRunnerGameModeComponent::updateRetry( GameObject& runner, GameSeconds frameTime )
    {
        RespawnContext context;
        context._pCheckpoints               = &_checkpoints;
        const optional<RespawnResult> spawn = _respawn.update( frameTime, context );
        if ( spawn.has_value() == false )
            return;
        const GameObjectManager* const pManager = findManager();
        if ( pManager != nullptr )
            standRunner( runner, pManager->getWorldOrigin().toLocal( spawn->_position ) );
        _armedStage = hashed_string{}; // 다음 걸음이 이 단계를 처음부터 다시 건다
    }

    void HarborRunnerGameModeComponent::sendToCustody( GameObject& runner )
    {
        const GameObject* const pSpot    = findGameObject( _custodySpot );
        const optional<float3>  position = pSpot != nullptr ? pSpot->findWorldPosition() : nullopt;
        WalletComponent* const  pWallet  = findOnPlayerState<WalletComponent>();
        if ( pWallet != nullptr )
        {
            Wallet&     wallet = pWallet->getWallet();
            const int64 fine   = HarborMissionRules::computeFine( _pLaw->getBounty( _lawRegion ), wallet.getBalance( pWallet->getCurrency() ) );
            (void)wallet.trySpend( pWallet->getCurrency(), fine ); // 가진 돈을 넘지 않게 셌다
        }
        _pLaw->clearRecord( _lawRegion );
        standRunner( runner, position.value_or( runner.findWorldPosition().value_or( float3{} ) ) ); // 자리가 사라졌으면 그 자리에서 일어선다
    }

    void HarborRunnerGameModeComponent::standRunner( GameObject& runner, const float3& position )
    {
        // 차에 탄 채였으면 내려서 선다 — 차는 그 자리에 남는다. 강제 하차(물리로 떨어짐)가 아니다.
        PawnComponent* const pPawn = runner.getComponent<PawnComponent>();
        if ( pPawn != nullptr )
            (void)VehicleSeatComponent::dismount( *pPawn, false ); // 앉아 있지 않았으면 할 일이 없다
        SceneComponent* const pScene = runner.getPrimarySceneComponent();
        if ( pScene != nullptr )
            pScene->teleportTo( position, TeleportType::ResetPhysics );
        AbilitySystemComponent* const pHealth = runner.getComponent<AbilitySystemComponent>();
        if ( pHealth != nullptr )
            (void)pHealth->resetToSpawnState(); // 되돌린 결과는 하나뿐이다(쓰러짐 표시째 걷고 체력 세트를 다시 준다)
        HarborGunnerComponent* const pGunner = runner.getComponent<HarborGunnerComponent>();
        if ( pGunner != nullptr )
            pGunner->rearm();
    }

    void HarborRunnerGameModeComponent::stepMission( QuestLog& log, const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        const QuestStep* const pStage = log.findCurrentStage( _activeQuest );
        if ( pStage == nullptr )
            return;
        if ( _armedStage != pStage->_id )
        {
            armStage( log, *pStage, senses );
            return; // 건 걸음에는 판정하지 않는다 — 걸기가 바꾼 법 · 걷는 이는 다음 걸음에 보인다
        }
        for ( const QuestObjective& objective : pStage->_objectives )
        {
            const HarborMissionType* const pType   = findMissionType( objective._type );
            const bool                     bJudged = pType != nullptr && pType->_evaluate != nullptr;
            if ( bJudged == false || log.isObjectiveOpen( _activeQuest, objective._type, objective.getTargetName() ) == false )
                continue;
            const HarborMissionResult result = ( this->*pType->_evaluate )( objective, senses, frameTime );
            if ( result == HarborMissionResult::Ongoing )
                continue;
            if ( result == HarborMissionResult::Done )
                (void)log.notifyQuest( _activeQuest, objective._type, objective.getTargetName() ); // 열린 목표임을 위에서 봤다 — 센 수는 쓰지 않는다
            else
                failMission( log, senses );
            return; // 단계가 넘어갔거나 다시 하기가 시작됐다 — 남은 목표는 다음 걸음이 새 처지로 본다
        }
    }

    void HarborRunnerGameModeComponent::armStage( QuestLog& log, const QuestStep& stage, const HarborRunnerSenses& senses )
    {
        _armedStage = stage._id;
        _tailTimer  = HarborTailTimer{};
        // 다시 할 자리는 단계에 처음 들어선 자리다 — 다시 걸 때는 처음 자리가 남는다(`CheckpointState::activate`).
        CheckpointDef checkpoint;
        checkpoint._id        = stage._id;
        checkpoint._order     = static_cast<int32>( _checkpoints.getActivated().size() );
        checkpoint._bReusable = true;
        (void)_checkpoints.activate( checkpoint, senses._absolutePosition, senses._yaw ); // 다시 걸 때의 `AlreadyCurrent` 도 정상이다
        for ( const QuestObjective& objective : stage._objectives )
        {
            const HarborMissionType* const pType = findMissionType( objective._type );
            if ( pType == nullptr || ( this->*pType->_arm )( objective ) )
                continue;
            SW_LOG_ERROR_ID( "HarborRunner.MissionUnarmed", "항구 심부름 '%#': 단계 '%#' 의 목표 %#('%#')를 걸지 못했다 - 대상 오브젝트와 법 데이터를 확인한다. 이 심부름을 실패로 끝낸다",
                             getOwnerName().c_str(), stage._id.c_str(), objective._type.c_str(), objective.getTargetName().c_str() );
            (void)log.fail( _activeQuest ); // 진행 중인 퀘스트다 — 본 심부름이면 다음 걸음이 진 판으로 끝낸다
            return;
        }
    }

    void HarborRunnerGameModeComponent::failMission( QuestLog& log, const HarborRunnerSenses& senses )
    {
        // 들키거나 놓치거나 붙잡히면 수배 기록을 지운다 — 다시 할 때 새로 신고되고, 그동안 추적은 초소로 돌아간다.
        _pLaw->clearRecord( _lawRegion );
        const bool bRetryLeft = _retryLimit == 0 || getRetryCount() < _retryLimit;
        if ( bRetryLeft && _respawn.notifyDied( senses._absolutePosition, senses._yaw ) )
            return;
        (void)log.fail( _activeQuest ); // 한도를 넘었다 — 본 심부름이면 다음 걸음이 진 판으로 끝낸다
    }

    void HarborRunnerGameModeComponent::refreshHUD( const QuestLog& log )
    {
        if ( _hudViewModel == nullptr )
            _hudViewModel = make_unique<HarborRunnerHUDViewModel>();
        IHUDViewModelBinder::bindIfPresent( getOwner(), _hudViewModel.get() ); // 같은 뷰모델이면 아무 일도 하지 않는다. 전용 서버에는 창구가 없다
        const QuestStep* const     pStage      = log.findCurrentStage( _activeQuest );
        const QuestProgress* const pProgress   = log.findProgress( _activeQuest );
        const bool                 bStageKnown = pStage != nullptr && pProgress != nullptr;
        const bool                 bTimed      = bStageKnown && pStage->_timeLimit > Duration::zero();
        const float32              timeLeft    = bTimed ? MathUtil::max( pStage->_timeLimit.toSecondsFloat32() - pProgress->_stageTime, 0.0f ) : 0.0f;
        const int32                retriesLeft = MathUtil::max( _retryLimit - getRetryCount(), 0 );
        HarborRunnerHUDViewModel&  hud         = *_hudViewModel;
        hud.set( hud._objective, pStage != nullptr ? string_view( pStage->_text ) : string_view{} );
        hud.set( hud._timeLeft, static_cast<int32>( timeLeft ) );
        hud.set( hud._wantedLevel, getWantedLevel() );
        hud.set( hud._retriesLeft, retriesLeft );
        const WalletComponent* const       pWallet = findOnPlayerState<WalletComponent>();
        const HarborGunnerComponent* const pGunner = findOn<HarborGunnerComponent>( _runner );
        const GameObject* const            pRunner = findGameObject( _runner );
        const IHealthSource* const         pHealth = pRunner != nullptr ? pRunner->findInterface<IHealthSource>() : nullptr;
        hud.set( hud._money, pWallet != nullptr ? static_cast<int32>( pWallet->getWallet().getBalance( pWallet->getCurrency() ) ) : 0 );
        hud.set( hud._healthPercent, pHealth != nullptr ? MathUtil::roundToInt<int32>( pHealth->getHealthRatio() * constant::ratio::kPercent<float32> ) : 0 );
        hud.set( hud._ammo, pGunner != nullptr ? pGunner->getAmmo() : 0 );
        hud.setShown( hud._freeVisibility, _activeQuest.empty() );
        hud.setShown( hud._tooCloseVisibility, _tailTimer._tooCloseTime > 0.0f );
        hud.setShown( hud._tooFarVisibility, _tailTimer._tooFarTime > 0.0f );
        hud.setShown( hud._retryVisibility, _respawn.isDead() );
        hud.setMatchResult( getMatchResult() );
    }

    const GameObject* HarborRunnerGameModeComponent::findMissionObject( const QuestObjective& objective ) const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr ? pManager->findGameObjectByName( objective.getTargetName() ) : nullptr;
    }

    HarborMissionResult HarborRunnerGameModeComponent::evaluateArrival( const QuestObjective& objective, const HarborRunnerSenses& senses, bool bNeedsVehicle ) const
    {
        const GameObject* const pSpot    = findMissionObject( objective );
        const optional<float3>  position = pSpot != nullptr ? pSpot->findWorldPosition() : nullopt;
        if ( position.has_value() == false )
            return HarborMissionResult::Ongoing; // 걸기가 본 지점이 사라졌다 — 제한 시간이 판을 끝낸다
        return _rules.evaluateArrival( float3::getHorizontalDistance( senses._position, *position ), senses._bDriving, bNeedsVehicle );
    }

    bool HarborRunnerGameModeComponent::armArrival( const QuestObjective& objective )
    {
        const GameObject* const pSpot = findMissionObject( objective );
        return pSpot != nullptr && pSpot->findWorldPosition().has_value();
    }

    bool HarborRunnerGameModeComponent::armTail( const QuestObjective& objective )
    {
        GameObjectManager* const    pManager      = findMutableManager();
        GameObject* const           pWalkerObject = pManager != nullptr ? pManager->findGameObjectByName( objective.getTargetName() ) : nullptr;
        WalkAndTalkComponent* const pWalker       = pWalkerObject != nullptr ? pWalkerObject->getComponent<WalkAndTalkComponent>() : nullptr;
        if ( pWalker == nullptr )
            return false;
        // 걷는 이는 미행 단계 전까지 꺼져 있다. 다시 할 때는 길의 처음으로 돌아간다.
        pWalker->restart();
        pWalkerObject->setActive( true );
        return true;
    }

    bool HarborRunnerGameModeComponent::armEvade( const QuestObjective& objective )
    {
        _lawRegion = objective.getTargetName();
        return _pLaw->reportCrime( _alarmCrime, _lawRegion ) != 0; // 0 은 법 데이터에 없는 범죄 · 지역이다
    }

    bool HarborRunnerGameModeComponent::armDefeat( const QuestObjective& objective )
    {
        return setFoesActive( objective._tag, true ) >= objective._count;
    }

    int32 HarborRunnerGameModeComponent::setFoesActive( TagID tag, bool bActive )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return 0;
        TagContainer required;
        required.addTag( tag );
        vector<GameObject*> foes; // 색인은 꺼진 오브젝트도 돌려준다
        pManager->getTagIndex().findObjectsWithTags( required, foes );
        for ( GameObject* const pFoe : foes )
        {
            AbilitySystemComponent* const pHealth = pFoe->getComponent<AbilitySystemComponent>();
            if ( bActive && pHealth != nullptr )
                (void)pHealth->resetToSpawnState(); // 되돌린 결과는 하나뿐이다(쓰러짐 표시째 걷고 체력 세트를 다시 준다)
            if ( bActive || TargetFilter::isSelectable( *pFoe ) )
                pFoe->setActive( bActive );
        }
        return static_cast<int32>( foes.size() );
    }

    HarborMissionResult HarborRunnerGameModeComponent::evaluateDrive( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds /*frameTime*/ )
    {
        return evaluateArrival( objective, senses, true );
    }

    HarborMissionResult HarborRunnerGameModeComponent::evaluateReach( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds /*frameTime*/ )
    {
        return evaluateArrival( objective, senses, false );
    }

    HarborMissionResult HarborRunnerGameModeComponent::evaluateTail( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        const GameObject* const           pWalkerObject = findMissionObject( objective );
        const WalkAndTalkComponent* const pWalker       = pWalkerObject != nullptr ? pWalkerObject->getComponent<WalkAndTalkComponent>() : nullptr;
        const optional<float3>            position      = pWalkerObject != nullptr ? pWalkerObject->findWorldPosition() : nullopt;
        if ( pWalker == nullptr || position.has_value() == false )
            return HarborMissionResult::Ongoing; // 걸기가 본 대상이 사라졌다 — 제한 시간이 판을 끝낸다
        return _rules.evaluateTail( _tailTimer, float3::getHorizontalDistance( senses._position, *position ), pWalker->hasArrived(), frameTime );
    }

    HarborMissionResult HarborRunnerGameModeComponent::evaluateEvade( const QuestObjective& /*objective*/, const HarborRunnerSenses& /*senses*/, GameSeconds /*frameTime*/ )
    {
        return _rules.evaluateEscape( getWantedLevel(), nullopt ); // 붙잡힘은 심부름과 무관하게 `updateMatch` 가 먼저 본다
    }

    void HarborRunnerGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( HarborRunnerGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 법은 판을 열 때 카탈로그로 만든다(칸이 아니다). 목격자 id 는 법이 읽으며 지금 오브젝트 id 로 옮긴다.
        if ( _pLaw == nullptr )
        {
            SW_LOG_ERROR_ID( "HarborRunner.StateNeedsRun", "항구 심부름: 판을 열기 전에 상태를 읽거나 쓸 수 없다" );
            io.fail();
            return;
        }
        // 체크포인트 칸은 이미 읽혀 있다 — 칸 사이 규칙은 주인이 본다(안쪽 반사 구조체는 범위만 검사된다).
        if ( io.validate( _checkpoints.isConsistent() ) == false )
            return;
        io.value( *_pLaw );
        // 다시 하기 흐름은 같은 규칙으로 초기화한 새 값에 읽는다(규칙은 바이트에 없다).
        const bool bRetryRead = io.valueInitialized( _respawn, [this]( RespawnFlow& respawn )
        { return respawn.initialize( makeRetryRules() ); } );
        if ( bRetryRead == false )
            return;
        io.end();
    }
} // namespace sw
