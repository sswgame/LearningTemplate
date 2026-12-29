/**
 * @file HarborRunnerGameModeComponent.cpp
 * @brief 항구 심부름꾼 미니게임(`hub.minigames.xml` 의 `harborrunner`)의 디렉터입니다. 표식에서 고른 퀘스트의 단계를 심부름으로 돌리고, 법과 돈을 셉니다.
 * @details 무대 `game/maps/harbor_runner/harbor.scene.xml`, 심부름 `game/definitions/harbor_runner/harbor.quests.xml`, 법 `game/definitions/harbor_runner/harbor.law.xml`,
 *          시나리오 `dev/game/automation/harbor_runner/` 의 `harbor_runner_slice`(본 심부름) · `harbor_runner_city`(차 빼앗기 · 총격 · 돈).
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/WalkAndTalkComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawPursuitComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/CheckpointState.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Samples/Hub/HarborRunner/HarborGunnerComponent.h"
#include "Game/Samples/Hub/HarborRunner/HarborMissionRules.h"
#include "Game/Samples/Hub/HarborRunner/HarborRunnerHUDViewModel.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HarborMissionType;
    struct HarborRunnerSenses;

    /**
     * @class HarborRunnerGameModeComponent
     * @brief 심부름꾼(`_runner`) 한 명의 항구 생활을 돌립니다. 본 심부름(`_questID`)을 끝내면 이기고, 실패하면(단계의 제한 시간 · 다시 하기 한도) 집니다.
     * @details 고르기: 퀘스트와 같은 이름의 씬 오브젝트가 그 심부름의 표식이다. 맡은 심부름이 없으면 받을 수 있는 퀘스트의 표식만 켜고, 걸어서 닿으면 받는다. 심부름을 더하는 일은 퀘스트 한 줄과 표식 하나다.
     *          심부름은 데이터다 — 맡은 퀘스트의 단계가 목표 종류로 무엇을 할지 적고, 디렉터는 종류마다 판정을 돌려 일지(조종자 오브젝트의 `QuestLogComponent`)에 센다.
     *          - `Drive` · `Reach`: 대상 이름의 씬 오브젝트에 닿는다. `Drive` 는 운전석에 앉아 닿아야 한다(배달).
     *          - `Tail`: 대상 이름의 걷는 이(`WalkAndTalkComponent`)를 들키지도 놓치지도 않고 길 끝까지 따라간다(미행). 단계에 들어설 때 처음부터 걷게 한다.
     *          - `Evade`: 대상 이름의 법 지역에 `_alarmCrime` 이 신고되고, 수배가 풀릴 때까지 붙잡히지 않는다(도주). 추적은 씬의 초소(`LawPursuitComponent`)가 보낸다.
     *          - `Defeat`: 대상 태그의 사람들을 켜고 체력을 채운다. 쓰러뜨린 수는 일지가 스스로 센다(총격).
     *          제한 시간은 단계의 `time` 이고 일지가 센다. 들키거나 놓치거나 붙잡히거나 쓰러지면 그 단계에 들어선 자리(체크포인트)에서 다시 하고(`RespawnFlow`), 한도를 넘으면 퀘스트가 실패한다.
     *          통행 차(`TrafficVehicleComponent`)의 운전석에 앉으면 `_stolenCarCrime` 이 신고된다. 심부름 없이 붙잡히거나 쓰러지면 벌금을 물고 `_custodySpot` 에서 다시 선다.
     *          돈은 조종자 오브젝트의 지갑(`WalletComponent`)이고, 단계 보상의 `money` 가 들어온다.
     *          새 목표 종류는 .cpp 의 종류 표 한 줄이다.
     */
    REFLECT( Category = "Hub", DisplayName = "Harbor Runner Game Mode", Tooltip = "Runs the timed missions of one quest: drive to a spot, tail a walker, shake the law" )
    class HarborRunnerGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit HarborRunnerGameModeComponent( GameObject& owner );
        ~HarborRunnerGameModeComponent() override;

        /** @brief HUD 에서 뷰모델을 떼고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 카메라가 따라갈 초점(심부름꾼)입니다. 판이 열리지 않았거나 심부름꾼이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        FUNCTION( Watch = "HarborRunner.Wanted", Tooltip = "Wanted level of the runner on target in the region the law watches" )
        int32 getWantedLevel() const;
        FUNCTION( Watch = "HarborRunner.Retries", Tooltip = "Times the runner on target was put back at the start of an mission" )
        int32 getRetryCount() const { return _respawn.getPolicyUses( RespawnPolicyType::LastCheckpoint ); }
        FUNCTION( Watch = "HarborRunner.Driving", Tooltip = "1 while the runner on target sits in a driver seat" )
        int32 getDrivingValue() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 종류 이름 @p type 의 줄입니다. 이 디렉터가 돌리지 않는 종류(일지가 스스로 세는 것)면 nullptr 입니다. */
        static const HarborMissionType* findMissionType( const hashed_string& type );

        /** @brief 다시 하기의 규칙입니다 — 단계에 들어선 체크포인트에서 `_retryDelay` 뒤에 서고, `_retryLimit` 번까지다. */
        RespawnRules makeRetryRules() const;
        /** @brief 판이 쓰는 이름 · 오브젝트(심부름꾼의 체력 · 총, 지갑, 유치장 자리, 본 심부름의 표식, 범죄 · 법 지역)가 모두 있는지 봅니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateSetup() const;
        /** @brief 일지가 낸 단계 보상 가운데 `money` 를 지갑에 넣습니다. */
        void payRewards( QuestLog& log );
        /** @brief 심부름꾼이 새 통행 차의 운전석에 앉았으면 `_stolenCarCrime` 을 신고합니다. */
        void updateStolenCar();
        /** @brief 수배를 쫓는 보안관이 심부름꾼을 보는지 법에 알리고, 법의 시간을 흘리고, 초소의 추적을 보내거나 거둡니다. */
        void updateLaw( const HarborRunnerSenses& senses, GameSeconds frameTime );
        /** @brief 심부름꾼에게 가장 가까운 보안관까지의 거리입니다. 나와 있는 보안관이 없으면 비어 있습니다. */
        optional<float32> findLawmanDistance( const HarborRunnerSenses& senses ) const;
        /** @brief 맡은 심부름이 끝났으면 놓고, 표식을 받을 수 있는 심부름만큼 켭니다. 빈손으로 표식에 닿았으면 그 심부름을 받습니다. */
        void updateOffers( QuestLog& log, const HarborRunnerSenses& senses );
        /** @brief 끝난 심부름을 놓고 그 심부름의 적을 거둡니다. 쓰러진 사람은 그 자리에 남습니다. */
        void leaveMission();
        /** @brief 퀘스트 @p questID 를 받아 다시 하기 횟수 · 체크포인트 · 체력 · 탄을 새로 셉니다. */
        void acceptMission( QuestLog& log, const hashed_string& questID );
        /** @brief 다시 하기 대기를 흘리고, 설 때가 됐으면 심부름꾼을 체크포인트에 세워 그 단계를 다시 걸게 합니다. */
        void updateRetry( GameObject& runner, GameSeconds frameTime );
        /** @brief 심부름 없이 붙잡히거나 쓰러졌습니다 — 벌금을 물리고 기록을 지운 뒤 `_custodySpot` 에 세웁니다. */
        void sendToCustody( GameObject& runner );
        /** @brief 심부름꾼을 차에서 내려 @p position(씬 자리)에 세우고 체력과 탄을 채웁니다. */
        static void standRunner( GameObject& runner, const float3& position );
        /** @brief 지금 단계를 한 걸음 돌립니다 — 새 단계면 걸고, 건 단계면 열린 목표를 판정해 일지에 세거나 다시 하기를 시작합니다. */
        void stepMission( QuestLog& log, const HarborRunnerSenses& senses, GameSeconds frameTime );
        /** @brief 단계 @p stage 에 들어섰습니다 — 지금 자리를 체크포인트로 켜고 목표마다 걸기를 부릅니다. 걸지 못한 목표가 있으면 오류를 남기고 퀘스트를 실패시킵니다. */
        void armStage( QuestLog& log, const QuestStep& stage, const HarborRunnerSenses& senses );
        /** @brief 맡은 심부름이 실패했습니다 — 법 기록을 지우고 다시 하기를 시작합니다. 한도를 넘었으면 퀘스트를 실패시킵니다. */
        void failMission( QuestLog& log, const HarborRunnerSenses& senses );
        /** @brief 뷰모델을 HUD 에 걸고 지금 단계 · 남은 시간 · 수배 · 경고 · 결과를 넣습니다. */
        void refreshHUD( const QuestLog& log );
        /** @brief 태그 @p tag 를 가진 사람들을 켜고 체력을 채우거나(@p bActive), 아직 서 있는 사람을 끕니다. 찾은 수를 돌려줍니다. */
        int32 setFoesActive( TagID tag, bool bActive );

        /** @brief 목표의 대상 이름을 가진 씬 오브젝트입니다. 없으면 nullptr 입니다. */
        const GameObject* findMissionObject( const QuestObjective& objective ) const;
        /** @brief 목표의 대상 오브젝트에 닿았는지 봅니다(`evaluateDrive` · `evaluateReach` 의 몸). */
        ActionResult evaluateArrival( const QuestObjective& objective, const HarborRunnerSenses& senses, bool bNeedsVehicle ) const;
        /** @brief `Drive` · `Reach` 걸기 — 닿을 오브젝트가 씬에 있는지 봅니다. */
        [[nodiscard]] bool armArrival( const QuestObjective& objective );
        /** @brief `Tail` 걸기 — 걷는 이를 켜고 길의 처음부터 걷게 합니다. */
        [[nodiscard]] bool armTail( const QuestObjective& objective );
        /** @brief `Evade` 걸기 — 대상 지역에 `_alarmCrime` 을 신고합니다(목격 없이 법이 바로 안다). */
        [[nodiscard]] bool armEvade( const QuestObjective& objective );
        /** @brief `Defeat` 걸기 — 대상 태그의 사람들을 켭니다. 목표 수보다 적으면 false 입니다. */
        [[nodiscard]] bool armDefeat( const QuestObjective& objective );
        ActionResult       evaluateDrive( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );
        ActionResult       evaluateReach( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );
        ActionResult       evaluateTail( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );
        ActionResult       evaluateEvade( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Quest Data", Tooltip = "Quest catalog with the mission quest (*.quests.xml)" )
        AssetRef<QuestCatalog> _questDataPath{};
        PROPERTY( Required, Category = "Data", DisplayName = "Law Data", Tooltip = "Law catalog of the Evade missions (*.law.xml)" )
        AssetRef<LawCatalog> _lawDataPath{};
        PROPERTY( Required, Category = "Mission", DisplayName = "Main Quest", Tooltip = "Completing this quest wins the match, failing it loses" )
        hashed_string _questID{};
        PROPERTY( Category = "Mission", DisplayName = "Runner", Tooltip = "Pawn object of the person playing" )
        GameObjectHandle _runner{};
        PROPERTY( Required, Category = "Mission", DisplayName = "Alarm Crime", Tooltip = "Crime reported in the target region when an Evade mission starts" )
        hashed_string _alarmCrime{};
        PROPERTY( Required, Category = "Law", DisplayName = "Stolen Car Crime", Tooltip = "Crime reported when the runner takes the driver seat of a traffic car" )
        hashed_string _stolenCarCrime{};
        PROPERTY( Required, Category = "Law", DisplayName = "Street Region", Tooltip = "Law region of the streets until an Evade mission names another" )
        hashed_string _streetRegion{};
        PROPERTY( Category = "Law", DisplayName = "Custody Spot", Tooltip = "Object where the runner stands again after an arrest or a knockout outside a mission" )
        GameObjectHandle _custodySpot{};
        PROPERTY( Category = "Mission", DisplayName = "Rules", Tooltip = "Distances and grace times of the mission judgments" )
        HarborMissionRules _rules{};
        PROPERTY( Category = "Mission", DisplayName = "Retry Limit", Min = 0, Tooltip = "Times a failed mission restarts from where it began (0 = no limit)" )
        int32 _retryLimit{ 2 };
        PROPERTY( Category = "Mission", DisplayName = "Retry Delay", Min = 0.0, Units = s, Tooltip = "Wait before the runner stands at the mission start again" )
        Duration _retryDelay{ Duration::fromSeconds( 2 ) };

        PROPERTY( RuntimeState )
        hashed_string _armedStage{}; ///< 걸기를 마친 단계(지금 단계와 다르면 다음 걸음이 건다. 다시 하기가 비운다)
        PROPERTY( RuntimeState )
        hashed_string _lawRegion{}; ///< 지금 보는 법 지역. `_streetRegion` 에서 시작하고 `Evade` 심부름이 바꾼다
        PROPERTY( RuntimeState )
        hashed_string _activeQuest{}; ///< 맡은 심부름(비면 자유롭게 다닌다)
        PROPERTY( CustomSave )
        uint64 _stolenCarID{ 0 }; ///< 마지막으로 신고된 통행 차의 오브젝트 id(다시 타도 또 신고하지 않는다. 0 은 없음). 디렉터의 상태 바이트는 핸들을 싣지 못해 손 본문이 지금 id 로 옮긴다
        PROPERTY( RuntimeState )
        HarborTailTimer _tailTimer{};
        PROPERTY( RuntimeState )
        CheckpointState _checkpoints{}; ///< 단계에 들어선 자리들(절대 자리)

        shared_ptr<const QuestCatalog> _pQuestCatalog; ///< 처음 연 때의 판 — 일지가 빌린다(일지는 첫 카탈로그만 쓴다)
        BoundAssetRef<LawCatalog>      _pLawCatalog;
        PROPERTY( CustomSave )
        unique_ptr<LawState> _pLaw; ///< 판을 열 때 카탈로그로 만든다
        PROPERTY( CustomSave )
        RespawnFlow _respawn; ///< 다시 하기 흐름. 규칙(`makeRetryRules`)은 판을 열 때와 상태를 읽을 때 건다
        PROPERTY( NoSave )
        vector<LawWitness> _listWitness; ///< 걸음마다 쓰는 목격 후보 버퍼(저장하지 않는다)
        PROPERTY( NoSave )
        unique_ptr<HarborRunnerHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 디렉터가 소유하고 HUD 는 빌려 쓴다)

        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<HarborRunnerGameModeComponent> _cameraFocusPort{ *this };
    };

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
        ActionResult ( HarborRunnerGameModeComponent::*_evaluate )( const QuestObjective&, const HarborRunnerSenses&, GameSeconds );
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
        , _listWitness{}
        , _hudViewModel{}
    {
    }

    HarborRunnerGameModeComponent::~HarborRunnerGameModeComponent() = default;

    const HarborMissionType* HarborRunnerGameModeComponent::findMissionType( const hashed_string& type )
    {
        // 목표 종류의 표다. 새 종류는 여기 한 줄이고, 걸기 · 판정 함수가 그 종류의 구현이다. 판정이 없는 종류는 일지가 스스로 센다.
        static constexpr HarborMissionType kArrType[] = {
            { "Drive", &HarborRunnerGameModeComponent::armArrival, &HarborRunnerGameModeComponent::evaluateDrive},
            { "Reach", &HarborRunnerGameModeComponent::armArrival, &HarborRunnerGameModeComponent::evaluateReach},
            {  "Tail",    &HarborRunnerGameModeComponent::armTail,  &HarborRunnerGameModeComponent::evaluateTail},
            { "Evade",   &HarborRunnerGameModeComponent::armEvade, &HarborRunnerGameModeComponent::evaluateEvade},
            {"Defeat",  &HarborRunnerGameModeComponent::armDefeat,                                       nullptr},
        };
        for ( const HarborMissionType& row : kArrType )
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
        _pLaw        = make_unique<LawState>( *_pLawCatalog );
        _lawRegion   = _streetRegion;
        _stolenCarID = 0;

        const QuestLog&        log    = pQuestLog->requireQuestLog();
        const bool             bFresh = log.getStatus( _questID ) == QuestStatus::NotStarted;
        const QuestStartResult offer  = bFresh ? log.evaluateStart( _questID, 0 ) : QuestStartResult::Ok;
        if ( offer == QuestStartResult::Ok )
            return true;
        SW_LOG_ERROR_ID( "HarborRunner.QuestRefused", "항구 심부름 '%#': 퀘스트 '%#' 를 받을 수 없다(%#) - 퀘스트 데이터를 확인한다", getOwnerName().c_str(), _questID.c_str(), EnumNameCache::getEnumName( offer ) );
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
        const bool bArrested = _rules.evaluateEscape( getWantedLevel(), findLawmanDistance( senses ) ) == ActionResult::Failed;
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
        for ( const QuestEvent& event : log.takeEvents() )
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
        if ( bTraffic == false || pSeat->getOwner().getObjectID() == _stolenCarID )
            return;
        _stolenCarID = pSeat->getOwner().getObjectID();
        (void)_pLaw->reportCrime( _stolenCarCrime, _lawRegion ); // 범죄 · 지역은 판을 열 때 봤다. 0 은 그 지역이 눈감는 범죄다(`_listIgnoredCrime`)
    }

    void HarborRunnerGameModeComponent::updateLaw( const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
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

    optional<float32> HarborRunnerGameModeComponent::findLawmanDistance( const HarborRunnerSenses& senses ) const
    {
        // 이번 걸음의 목격 후보(`updateLaw`)만 본다. 초소에 돌아가 꺼진 추적자는 후보에 없다.
        optional<float32> nearest;
        for ( const LawWitness& witness : _listWitness )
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
        for ( const QuestStep& stage : pEnded->_listStage )
        {
            for ( const QuestObjective& objective : stage._listObjective )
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
        context._pCheckpoints                     = &_checkpoints;
        const optional<RespawnFlow::Result> spawn = _respawn.update( frameTime, context );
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
        for ( const QuestObjective& objective : pStage->_listObjective )
        {
            const HarborMissionType* const pType   = findMissionType( objective._type );
            const bool                     bJudged = pType != nullptr && pType->_evaluate != nullptr;
            if ( bJudged == false || log.isObjectiveOpen( _activeQuest, objective._type, objective.getTargetName() ) == false )
                continue;
            const ActionResult result = ( this->*pType->_evaluate )( objective, senses, frameTime );
            if ( result == ActionResult::Running )
                continue;
            if ( result == ActionResult::Succeeded )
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
        for ( const QuestObjective& objective : stage._listObjective )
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
        (void)IHUDViewModelBinder::ensureBound( getOwner(), _hudViewModel );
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

    ActionResult HarborRunnerGameModeComponent::evaluateArrival( const QuestObjective& objective, const HarborRunnerSenses& senses, bool bNeedsVehicle ) const
    {
        const GameObject* const pSpot    = findMissionObject( objective );
        const optional<float3>  position = pSpot != nullptr ? pSpot->findWorldPosition() : nullopt;
        if ( position.has_value() == false )
            return ActionResult::Running; // 걸기가 본 지점이 사라졌다 — 제한 시간이 판을 끝낸다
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
        vector<GameObject*> listFoe; // 색인은 꺼진 오브젝트도 돌려준다
        pManager->getTagIndex().findObjectsWithTags( required, listFoe );
        for ( GameObject* const pFoe : listFoe )
        {
            AbilitySystemComponent* const pHealth = pFoe->getComponent<AbilitySystemComponent>();
            if ( bActive && pHealth != nullptr )
                (void)pHealth->resetToSpawnState(); // 되돌린 결과는 하나뿐이다(쓰러짐 표시째 걷고 체력 세트를 다시 준다)
            if ( bActive || TargetFilter::isSelectable( *pFoe ) )
                pFoe->setActive( bActive );
        }
        return static_cast<int32>( listFoe.size() );
    }

    ActionResult HarborRunnerGameModeComponent::evaluateDrive( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds /*frameTime*/ )
    {
        return evaluateArrival( objective, senses, true );
    }

    ActionResult HarborRunnerGameModeComponent::evaluateReach( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds /*frameTime*/ )
    {
        return evaluateArrival( objective, senses, false );
    }

    ActionResult HarborRunnerGameModeComponent::evaluateTail( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime )
    {
        const GameObject* const           pWalkerObject = findMissionObject( objective );
        const WalkAndTalkComponent* const pWalker       = pWalkerObject != nullptr ? pWalkerObject->getComponent<WalkAndTalkComponent>() : nullptr;
        const optional<float3>            position      = pWalkerObject != nullptr ? pWalkerObject->findWorldPosition() : nullopt;
        if ( pWalker == nullptr || position.has_value() == false )
            return ActionResult::Running; // 걸기가 본 대상이 사라졌다 — 제한 시간이 판을 끝낸다
        return _rules.evaluateTail( _tailTimer, float3::getHorizontalDistance( senses._position, *position ), pWalker->hasArrived(), frameTime );
    }

    ActionResult HarborRunnerGameModeComponent::evaluateEvade( const QuestObjective& /*objective*/, const HarborRunnerSenses& /*senses*/, GameSeconds /*frameTime*/ )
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
        io.objectID( _stolenCarID );
        // 다시 하기 흐름은 같은 규칙으로 초기화한 새 값에 읽는다(규칙은 바이트에 없다).
        const bool bRetryRead = io.valueInitialized( _respawn, [this]( RespawnFlow& respawn )
        { return respawn.initialize( makeRetryRules() ); } );
        if ( bRetryRead == false )
            return;
        io.end();
    }
} // namespace sw

#include "HarborRunnerGameModeComponent.cpp.gen.inl"
