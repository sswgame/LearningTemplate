/**
 * @file HarborRunnerGameModeComponent.h
 * @brief 항구 심부름꾼 미니게임(`hub.minigames.xml` 의 `harborrunner`)의 디렉터입니다. 표식에서 고른 퀘스트의 단계를 심부름으로 돌리고, 법과 돈을 셉니다.
 * @details 무대 `game/maps/harbor_runner/harbor.scene.xml`, 심부름 `game/definitions/harbor_runner/harbor.quests.xml`, 법 `game/definitions/harbor_runner/harbor.law.xml`,
 *          시나리오 `dev/game/automation/harbor_runner/` 의 `harbor_runner_slice`(본 심부름) · `harbor_runner_city`(차 빼앗기 · 총격 · 돈).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/CheckpointState.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"
#include "Game/Samples/Hub/HarborRunner/HarborMissionRules.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class HarborRunnerHUDViewModel;
    /** @brief 목표 종류 하나의 걸기 · 판정입니다(표와 정의는 .cpp). */
    struct HarborMissionType;
    /** @brief 한 걸음 동안 씬에서 읽은 심부름꾼의 처지입니다(정의는 .cpp). */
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
        HarborMissionResult evaluateArrival( const QuestObjective& objective, const HarborRunnerSenses& senses, bool bNeedsVehicle ) const;
        /** @brief `Drive` · `Reach` 걸기 — 닿을 오브젝트가 씬에 있는지 봅니다. */
        [[nodiscard]] bool armArrival( const QuestObjective& objective );
        /** @brief `Tail` 걸기 — 걷는 이를 켜고 길의 처음부터 걷게 합니다. */
        [[nodiscard]] bool armTail( const QuestObjective& objective );
        /** @brief `Evade` 걸기 — 대상 지역에 `_alarmCrime` 을 신고합니다(목격 없이 법이 바로 안다). */
        [[nodiscard]] bool armEvade( const QuestObjective& objective );
        /** @brief `Defeat` 걸기 — 대상 태그의 사람들을 켭니다. 목표 수보다 적으면 false 입니다. */
        [[nodiscard]] bool  armDefeat( const QuestObjective& objective );
        HarborMissionResult evaluateDrive( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );
        HarborMissionResult evaluateReach( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );
        HarborMissionResult evaluateTail( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );
        HarborMissionResult evaluateEvade( const QuestObjective& objective, const HarborRunnerSenses& senses, GameSeconds frameTime );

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
        PROPERTY( RuntimeState )
        GameObjectHandle _stolenCar{}; ///< 마지막으로 신고된 통행 차(다시 타도 또 신고하지 않는다)
        PROPERTY( RuntimeState )
        HarborTailTimer _tailTimer{};
        PROPERTY( RuntimeState )
        CheckpointState _checkpoints{}; ///< 단계에 들어선 자리들(절대 자리)

        shared_ptr<const QuestCatalog> _pQuestCatalog; ///< 처음 연 때의 판 — 일지가 빌린다(일지는 첫 카탈로그만 쓴다)
        BoundAssetRef<LawCatalog>      _pLawCatalog;
        PROPERTY( CustomState )
        unique_ptr<LawState> _pLaw; ///< 판을 열 때 카탈로그로 만든다
        PROPERTY( CustomState )
        RespawnFlow _respawn; ///< 다시 하기 흐름. 규칙(`makeRetryRules`)은 판을 열 때와 상태를 읽을 때 건다
        PROPERTY( Transient )
        vector<LawWitness> _listWitness; ///< 걸음마다 쓰는 목격 후보 버퍼(저장하지 않는다)
        PROPERTY( Transient )
        vector<QuestEvent> _listQuestEvent; ///< 걸음마다 쓰는 일지 알림 버퍼
        PROPERTY( Transient )
        unique_ptr<HarborRunnerHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 디렉터가 소유하고 HUD 는 빌려 쓴다)

        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<HarborRunnerGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
