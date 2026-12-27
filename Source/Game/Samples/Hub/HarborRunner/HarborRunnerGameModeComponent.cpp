#include "pch.h"

#include "Game/Samples/Hub/HarborRunner/HarborRunnerGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/WalkAndTalkComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawPursuitComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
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

    struct HarborMissionKind
    {
        const utf8* _pKind; ///< 퀘스트 데이터의 `<Objective kind>`
        bool ( HarborRunnerGameModeComponent::*_arm )( const QuestObjective& );
        HarborMissionResult ( HarborRunnerGameModeComponent::*_evaluate )( const QuestObjective&, const HarborRunnerSenses&, GameSeconds );
    };

    namespace
    {
        struct HarborRunnerGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "HRUN" };
        };
    } // namespace

    HarborRunnerGameModeComponent::HarborRunnerGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pQuestCatalog{}
        , _pLawCatalog{}
        , _pLaw{}
        , _respawn{}
        , _listWitness{}
        , _hudViewModel{}
    {
    }

    HarborRunnerGameModeComponent::~HarborRunnerGameModeComponent() = default;

    const HarborMissionKind* HarborRunnerGameModeComponent::findMissionKind( const hashed_string& kind )
    {
        // 목표 종류의 표다. 새 종류는 여기 한 줄이고, 걸기 · 판정 함수가 그 종류의 구현이다.
        static constexpr HarborMissionKind kArrKind[] = {
            {"Drive", &HarborRunnerGameModeComponent::armArrival, &HarborRunnerGameModeComponent::evaluateDrive},
            {"Reach", &HarborRunnerGameModeComponent::armArrival, &HarborRunnerGameModeComponent::evaluateReach},
            { "Tail",    &HarborRunnerGameModeComponent::armTail,  &HarborRunnerGameModeComponent::evaluateTail},
            {"Evade",   &HarborRunnerGameModeComponent::armEvade, &HarborRunnerGameModeComponent::evaluateEvade},
        };
        for ( const HarborMissionKind& row : kArrKind )
        {
            if ( hashed_string::isSameNameText( kind.view(), row._pKind ) )
                return &row;
        }
        return nullptr;
    }

    bool HarborRunnerGameModeComponent::startGame()
    {
        // 일지는 처음 열 때의 카탈로그를 계속 빌린다(`QuestLogComponent::initialize` 는 첫 호출만 듣는다) — 그 판을 쥔다.
        const bool bQuestsLoaded = _pQuestCatalog != nullptr || acquireRequiredSnapshot( _questDataPath, _pQuestCatalog );
        const bool bLawLoaded    = acquireRequired( _lawDataPath, _pLawCatalog );
        if ( bQuestsLoaded == false || bLawLoaded == false )
            return false; // 까닭은 받기가 남겼다
        const GameObject* const  pPlayerState = requirePlayerState();
        QuestLogComponent* const pQuestLog    = pPlayerState != nullptr ? PlayerComponentUtil::openOn<QuestLogComponent>( *pPlayerState, *_pQuestCatalog ) : nullptr;
        if ( pQuestLog == nullptr )
            return false; // 까닭은 찾기가 남겼다
        if ( findGameObject( _runner ) == nullptr )
        {
            SW_LOG_ERROR_ID( "HarborRunner.NoRunner", "항구 심부름 '%#': 심부름꾼 칸(_runner)이 오브젝트를 가리키지 않는다 - 판을 열지 않는다", getOwnerName().c_str() );
            return false;
        }
        if ( _respawn.initialize( makeRetryRules() ) == false )
            return false; // 까닭은 부활 흐름이 남겼다
        _pLaw = make_unique<LawState>( *_pLawCatalog );

        QuestLog&              log     = pQuestLog->requireQuestLog();
        const bool             bFresh  = log.getStatus( _questID ) == QuestStatus::NotStarted;
        const QuestStartResult started = bFresh ? log.start( _questID, 0 ) : QuestStartResult::Ok;
        if ( started == QuestStartResult::Ok )
            return true;
        SW_LOG_ERROR_ID( "HarborRunner.QuestRefused", "항구 심부름 '%#': 퀘스트 '%#' 를 시작하지 못했다(%#) - 퀘스트 데이터를 확인한다", getOwnerName().c_str(), _questID.c_str(), getEnumName( started ) );
        return false;
    }

    RespawnRules HarborRunnerGameModeComponent::makeRetryRules() const
    {
        RespawnPolicyEntry retry;
        retry._kind    = RespawnPolicyKind::LastCheckpoint;
        retry._maxUses = _retryLimit;
        RespawnRules rules;
        rules._listPolicy.push_back( retry );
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
        const bool bLawOpen = _pLaw != nullptr && _lawRegion.empty() == false;
        return bLawOpen ? _pLaw->getWantedLevel( _lawRegion ) : 0;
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
        QuestLog&         log    = pQuestLog->requireQuestLog();
        const QuestStatus status = log.getStatus( _questID );
        if ( status == QuestStatus::Completed || status == QuestStatus::Failed )
        {
            // 일지가 정한 끝이다 — 다 한 줄은 이기고, 제한 시간 · 다시 하기 한도로 실패한 줄은 진다.
            finishMatch( status == QuestStatus::Completed ? MatchResult::Win : MatchResult::Lose );
            refreshHUD( log );
            return;
        }
        if ( status != QuestStatus::Active )
            return;

        HarborRunnerSenses senses;
        senses._position         = pScene->getWorldPosition();
        senses._absolutePosition = pManager->getWorldOrigin().toAbsolute( senses._position );
        senses._yaw              = pScene->getLocalRotation()._y;
        senses._bDriving         = getDrivingValue() != 0;
        updateLaw( senses, frameTime );
        if ( _respawn.isDead() )
            updateRetry( *pRunner, frameTime );
        else
            stepMission( log, senses, frameTime );
        refreshHUD( log );
    }

    void HarborRunnerGameModeComponent::updateLaw( const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || _lawRegion.empty() )
            return;
        LawWitnessComponent::collect( *pManager, _listWitness );
        _pLaw->updateSeenByLaw( _lawRegion, senses._position, _listWitness, LawPerceptionSight{ AIPerceptionSettings{}, nullptr } );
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

    void HarborRunnerGameModeComponent::updateRetry( GameObject& runner, GameSeconds frameTime )
    {
        RespawnContext context;
        context._pCheckpoints               = &_checkpoints;
        const optional<RespawnResult> spawn = _respawn.update( frameTime, context );
        if ( spawn.has_value() == false )
            return;
        // 차에 탄 채 실패했으면 내려서 선다 — 차는 그 자리에 남는다. 쓰러진 것이 아니라 강제 하차(물리로 떨어짐)가 아니다.
        PawnComponent* const pPawn = runner.getComponent<PawnComponent>();
        if ( pPawn != nullptr )
            (void)VehicleSeatComponent::dismount( *pPawn, false ); // 앉아 있지 않았으면 할 일이 없다
        SceneComponent* const          pScene   = runner.getPrimarySceneComponent();
        const GameObjectManager* const pManager = findManager();
        if ( pScene != nullptr && pManager != nullptr )
            pScene->teleportTo( pManager->getWorldOrigin().toLocal( spawn->_position ), TeleportType::ResetPhysics );
        _armedStage = hashed_string{}; // 다음 걸음이 이 단계를 처음부터 다시 건다
    }

    void HarborRunnerGameModeComponent::stepMission( QuestLog& log, const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        const QuestStep* const pStage = log.findCurrentStage( _questID );
        if ( pStage == nullptr )
            return;
        if ( _armedStage != pStage->_id )
        {
            armStage( log, *pStage, senses );
            return; // 건 걸음에는 판정하지 않는다 — 걸기가 바꾼 법 · 걷는 이는 다음 걸음에 보인다
        }
        for ( const QuestObjective& objective : pStage->_listObjective )
        {
            const HarborMissionKind* const pKind = findMissionKind( objective._kind );
            if ( pKind == nullptr || log.isObjectiveOpen( _questID, objective._kind, objective.getTargetName() ) == false )
                continue;
            const HarborMissionResult result = ( this->*pKind->_evaluate )( objective, senses, frameTime );
            if ( result == HarborMissionResult::Ongoing )
                continue;
            if ( result == HarborMissionResult::Done )
                (void)log.notifyQuest( _questID, objective._kind, objective.getTargetName() ); // 열린 목표임을 위에서 봤다 — 센 수는 쓰지 않는다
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
        for ( const QuestObjective& objective : stage._listObjective )
        {
            const HarborMissionKind* const pKind = findMissionKind( objective._kind );
            if ( pKind == nullptr || ( this->*pKind->_arm )( objective ) )
                continue;
            SW_LOG_ERROR_ID( "HarborRunner.MissionUnarmed", "항구 심부름 '%#': 단계 '%#' 의 목표 %#('%#')를 걸지 못했다 - 대상 오브젝트와 법 데이터를 확인한다. 판을 진 것으로 끝낸다",
                             getOwnerName().c_str(), stage._id.c_str(), objective._kind.c_str(), objective.getTargetName().c_str() );
            (void)log.fail( _questID ); // 진행 중인 퀘스트다 — 다음 걸음이 진 판으로 끝낸다
            return;
        }
    }

    void HarborRunnerGameModeComponent::failMission( QuestLog& log, const HarborRunnerSenses& senses )
    {
        // 들키거나 놓치거나 붙잡히면 수배 기록을 지운다 — 다시 할 때 새로 신고되고, 그동안 추적은 초소로 돌아간다.
        if ( _lawRegion.empty() == false )
            _pLaw->clearRecord( _lawRegion );
        const bool bRetryLeft = _retryLimit == 0 || getRetryCount() < _retryLimit;
        if ( bRetryLeft && _respawn.notifyDied( senses._absolutePosition, senses._yaw ) )
            return;
        (void)log.fail( _questID ); // 한도를 넘었다 — 다음 걸음이 진 판으로 끝낸다
    }

    void HarborRunnerGameModeComponent::refreshHUD( const QuestLog& log )
    {
        if ( _hudViewModel == nullptr )
            _hudViewModel = make_unique<HarborRunnerHUDViewModel>();
        IHUDViewModelBinder::bindIfPresent( getOwner(), _hudViewModel.get() ); // 같은 뷰모델이면 아무 일도 하지 않는다. 전용 서버에는 창구가 없다
        const QuestStep* const     pStage      = log.findCurrentStage( _questID );
        const QuestProgress* const pProgress   = log.findProgress( _questID );
        const bool                 bStageKnown = pStage != nullptr && pProgress != nullptr;
        const bool                 bTimed      = bStageKnown && pStage->_timeLimit > Duration::zero();
        const float32              timeLeft    = bTimed ? MathUtil::max( pStage->_timeLimit.toSecondsFloat32() - pProgress->_stageTime, 0.0f ) : 0.0f;
        const int32                retriesLeft = MathUtil::max( _retryLimit - getRetryCount(), 0 );
        HarborRunnerHUDViewModel&  hud         = *_hudViewModel;
        hud.set( hud._objective, pStage != nullptr ? string_view( pStage->_text ) : string_view{} );
        hud.set( hud._timeLeft, static_cast<int32>( timeLeft ) );
        hud.set( hud._wantedLevel, getWantedLevel() );
        hud.set( hud._retriesLeft, retriesLeft );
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

    HarborMissionResult HarborRunnerGameModeComponent::evaluateEvade( const QuestObjective& /*objective*/, const HarborRunnerSenses& senses, GameSeconds /*frameTime*/ )
    {
        // 이번 걸음의 목격 후보(`updateLaw`) 가운데 가장 가까운 보안관이다. 초소에 돌아가 꺼진 추적자는 후보에 없다.
        optional<float32> lawmanDistance;
        for ( const LawWitness& witness : _listWitness )
        {
            if ( witness._bLawman == SW_FALSE )
                continue;
            const float32 distance = float3::getHorizontalDistance( witness._position, senses._position );
            if ( lawmanDistance.has_value() == false || distance < *lawmanDistance )
                lawmanDistance = distance;
        }
        return _rules.evaluateEscape( getWantedLevel(), lawmanDistance );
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
