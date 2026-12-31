/**
 * @file ShooterNetSimulationGame.cpp
 * @brief 사격장 를 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다.
 * @details 월드마다 아레나 씬(미니게임 `shooter3d` 의 맵)을 그 월드의 씬에 풀어 넣는다. 씬 안의 `ShooterNetPawnComponent` 는 전역 세션이 아니라
 *          월드가 올린 넷 링크(`SceneNetContextSubsystem`)로 서버 · 클라이언트 역할을 받으므로, 서버 월드 하나와 클라이언트 월드 N 이 서로 다른 역할로 같은 컴포넌트를 돌린다.
 *          - 서버 월드 · 클라이언트 월드 모두 같은 아레나 씬이다. 적은 서버 몫이고 클라이언트 월드의 감독은 넷 링크 역할을 보고 복제 모습만 그린다(`ShooterGameModeComponent`).
 *          - 입력은 입력 초점이 있는 월드의 폰만 읽는다(`NetSimulationWorld::hasInputFocus`). 나머지 월드의 몸 이동은 멈춤(`suspend` 구독)이라 입력이 0 이다.
 *          - 이 게임의 세션은 가진 메시지가 없다 — 복제는 컴포넌트가 넷 링크의 라우터에 직접 단 키트(`ReplicationServer` · `ReplicationClient`)가 한다.
 *          게임 모듈이 올라오면 `NetSimulationGameRegistry` 에 등록하고, 내려가기 전에 뺀다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Character/Hit/MeleeSweepHistory.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Samples/Hub/Network/Dev/MinigameNetSimulationMap.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    /** @brief 사격장 의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class ShooterNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName     = "Hub: shooter3d arena"; ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr const utf8* kMinigame = "shooter3d";            ///< 맵을 가진 미니게임(`hub.minigames.xml`)

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    /** @brief `-gv_shooterNetSimulationProjectile=1`: 서버 월드의 몸에 날아가는 탄(`marksman_round`)을 장전합니다(네트 탄도 되감기 시나리오). */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_shooterNetSimulationProjectile, 0, "Hub shooter3d: 네트 재생의 서버 몸에 날아가는 탄 장전 (1=켜기)" );

    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterNetSimulationField{};
        template <>
        constexpr PrivateField<&MeleeSweepHistory::_listRecord> kShooterNetSimulationField<struct ShooterNetMeleeSweepRecords>{};

        /**
         * @class ShooterNetSimulationSession
         * @brief 월드 하나의 사격장 세션입니다 — 메시지는 없고, 클라이언트 월드의 몸 이동을 입력 초점에 맞춰 멈추고 푼다.
         */
        class ShooterNetSimulationSession final : public INetSimulationSession
        {
        public:
            ShooterNetSimulationSession( GameObjectManager& manager, GameObjectHandle pawnObject )
                : _pManager{ &manager }
                , _pawnObject{ pawnObject }
                , _bodySuspension{}
                , _bProjectileLoaded{ SW_FALSE }
            {
            }

            /** @brief 시나리오가 보는 이 월드의 값입니다(`Editor.NetSimulationValue`). */
            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                const GameObject*              pPawn    = _pManager->resolveGameObject( _pawnObject );
                const ShooterPlayerComponent*  pPlayer  = pPawn != nullptr ? pPawn->getComponent<ShooterPlayerComponent>() : nullptr;
                const ShooterNetPawnComponent* pNetPawn = pPawn != nullptr ? pPawn->getComponent<ShooterNetPawnComponent>() : nullptr;
                if ( pPlayer == nullptr || pNetPawn == nullptr )
                    return false;
                if ( key == "ShotCount" )
                    outValue.setNumber( pPlayer->getShotCount() );
                else if ( key == "HitCount" )
                    outValue.setNumber( pPlayer->getHitCount() );
                else if ( key == "RewoundShots" )
                    outValue.setNumber( pNetPawn->getRewoundShotCount() );
                else if ( key == "RewoundHits" )
                    outValue.setNumber( pNetPawn->getRewoundHitCount() );
                else if ( key == "BulletHits" )
                    outValue.setNumber( pNetPawn->getRewoundBulletHitCount() );
                else if ( key == "RewindTicks" )
                    outValue.setNumber( pNetPawn->getLastRewindTicks() );
                else if ( key == "Corrections" )
                    outValue.setNumber( pNetPawn->getCorrectionCount() );
                else if ( key == "ClaimsSent" )
                    outValue.setNumber( pNetPawn->getSentClaimCount() );
                else if ( key == "ClaimsConfirmed" )
                    outValue.setNumber( pNetPawn->getConfirmedClaimCount() );
                else if ( key == "ClaimsRejected" )
                    outValue.setNumber( pNetPawn->getRejectedClaimCount() );
                else if ( key == "MeleeSweeps" )
                    outValue.setNumber( countMeleeSweeps() );
                else if ( key == "EnemyCount" )
                    outValue.setNumber( countEnemies( *pPlayer ) );
                else
                    return false;
                return true;
            }

            void onTickBegin( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                // 서버 월드의 몸은 클라이언트 입력으로 움직인다. 클라이언트 월드는 입력 초점이 있는 하나만 입력(의도)을 읽는다.
                if ( world.isServer() )
                {
                    loadFlyingProjectile();
                    return;
                }
                GameObject*                   pPawn     = world.getObjectManager().resolveGameObject( _pawnObject );
                ShooterBodyMovementComponent* pMovement = pPawn != nullptr ? pPawn->getComponent<ShooterBodyMovementComponent>() : nullptr;
                if ( pMovement == nullptr || world.hasInputFocus() )
                    _bodySuspension.reset();
                else if ( _bodySuspension.isActive() == false )
                    _bodySuspension = pMovement->suspend();
            }

        private:
            /** @brief 스위치가 켜지면 몸이 소총(슬롯 0)을 든 때에 한 번 장전합니다. 다른 총을 든 틱에는 기다립니다(산탄총은 이 탄을 받지 않는다). */
            void loadFlyingProjectile()
            {
                if ( gv_shooterNetSimulationProjectile == 0 || _bProjectileLoaded == SW_TRUE )
                    return;
                GameObject*             pPawn   = _pManager->resolveGameObject( _pawnObject );
                ShooterPlayerComponent* pPlayer = pPawn != nullptr ? pPawn->getComponent<ShooterPlayerComponent>() : nullptr;
                if ( pPlayer != nullptr && pPlayer->getWeaponIndex() == 0 )
                    _bProjectileLoaded = pPlayer->loadProjectile( hashed_string( "marksman_round" ) ) ? SW_TRUE : SW_FALSE;
            }

            size_t countMeleeSweeps() const
            {
                const MeleeSweepHistory* pHistory = MeleeSweepHistory::find( *_pManager );
                return pHistory != nullptr ? kShooterNetSimulationField<ShooterNetMeleeSweepRecords>.read( *pHistory ).size() : 0u;
            }

            size_t countEnemies( const ShooterPlayerComponent& player ) const
            {
                const ShooterGameModeComponent* pGameMode = player.findMutableGameMode<ShooterGameModeComponent>( *_pManager );
                return pGameMode != nullptr ? pGameMode->getEnemyViews().size() : 0u;
            }

        private:
            GameObjectManager* _pManager;       ///< 이 월드의 매니저(월드가 세션보다 오래 산다)
            GameObjectHandle   _pawnObject;     ///< 이 월드의 플레이어 몸(넷 폰 컴포넌트가 달린 오브젝트)
            Subscription       _bodySuspension; ///< 입력 초점이 없는 동안의 몸 멈춤
            uint8              _bProjectileLoaded;
        };

        /** @brief 이 매니저에서 넷 폰 컴포넌트가 달린 오브젝트(아레나 씬에 하나 — 이 월드의 플레이어 몸)를 찾습니다. 없거나 둘 이상이면(오류) 빈 핸들입니다. */
        GameObjectHandle findPawnObject( GameObjectManager& manager )
        {
            const ShooterNetPawnComponent* pPawn   = manager.getComponentRegistry().findUnique<ShooterNetPawnComponent>( []( const ShooterNetPawnComponent& )
            { return true; } );
            const GameObject*              pObject = pPawn != nullptr ? &pPawn->getOwner() : nullptr;
            return pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
        }

        /** @brief 아레나를 비스듬히 내려다보는 카메라입니다(씬이 자기 바닥을 가지므로 바닥은 깔지 않는다). */
        const NetSimulationPreviewFraming kShooterFraming{
            float3{ 0.0f, 0.0f, 0.0f },
            40.0f, 0.0f, 0.9f, 0.0f
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_shooterNetSimulationAutoRegister{ ShooterNetSimulationGame::kName, &ShooterNetSimulationGame::create, kShooterFraming };
    } // namespace

    unique_ptr<INetSimulationSession> ShooterNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( MinigameNetSimulationMap::instantiate( world, kMinigame ) == false )
            return nullptr; // 이유는 월드가 남겼다
        GameObjectManager&     manager    = world.getObjectManager();
        const GameObjectHandle pawnObject = findPawnObject( manager );
        if ( manager.resolveGameObject( pawnObject ) == nullptr )
            SW_LOG_WARNING_ID( "ShooterNetSimulationGame.ShooterNetSimulationArena3", "Shooter net sim: the arena scene has no object with a ShooterNetPawnComponent - the world has no player body" );
        return make_unique<ShooterNetSimulationSession>( manager, pawnObject );
    }

    unique_ptr<INetSimulationGame> ShooterNetSimulationGame::create()
    {
        return make_unique<ShooterNetSimulationGame>();
    }
} // namespace sw
