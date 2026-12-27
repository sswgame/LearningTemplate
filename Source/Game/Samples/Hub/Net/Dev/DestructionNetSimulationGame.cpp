/**
 * @file DestructionNetSimulationGame.cpp
 * @brief 파괴 복제 키트(`Game_NetDestruction`)를 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다.
 * @details 월드마다 두 프로세스 확인 씬(`destruction_net.scene.xml` — `py -3 -m Scripts destruction-session run` 이 쓰는 그 씬)을 풀어 넣는다. 씬의 `DestructionNetSessionComponent` 가
 *          월드의 넷 링크로 역할을 받아 서버 월드는 사건 · 자세 · 해시를 보내고 클라이언트 월드는 받아 적용한다. 이 게임의 세션은 가진 메시지가 없다.
 *          - 두 프로세스 확인은 개발 명령(`object.damage`)으로 벽을 때린다. 여기서는 서버 월드의 세션이 클라이언트가 붙은 뒤 `kDamageInterval` 틱마다 벽(`BrickWall`)의 다른 자리를
 *            `kDamageCount` 번 때린다 — 명령은 활성 씬 하나만 보아 하니스 월드에 닿지 않는다.
 *          - 읽을 값(`Editor.NetSimulationValue`): `Events`(이 월드의 벽이 적용한 사건 수), 서버 `Damages`(때린 횟수).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Game/Network/NetSimulation/NetSimulationGameRegistry.h"
#include "Dev/Game/Network/NetSimulation/NetSimulationHarness.h"

#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/Fracture/FractureComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    /** @brief 파괴 복제 키트의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class DestructionNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName           = "Kit: destruction";                                   ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr const utf8* kScenePath      = "dev/game/maps/simulation/destruction_net.scene.xml"; ///< 두 프로세스 확인과 같은 씬
        static constexpr const utf8* kWallName       = "BrickWall";
        static constexpr uint32      kDamageInterval = 90;     ///< 서버가 벽을 때리는 틱 간격
        static constexpr uint32      kDamageCount    = 8;      ///< 때리는 횟수. 다 때린 뒤에는 해시만 오간다
        static constexpr float32     kDamageStrain   = 200.0f; ///< 한 번의 변형(두 프로세스 확인의 `object.damage` 와 같다)
        static constexpr float32     kDamageRadius   = 0.6f;
        static constexpr float32     kWallHalfWidth  = 1.5f; ///< 때리는 자리가 오가는 폭의 절반(벽은 반폭 2 m)
        static constexpr float32     kWallHitHeight  = 1.5f;
        static constexpr float32     kViewDistance   = 10.0f;
        static constexpr float32     kViewPitch      = 0.3f;

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    namespace
    {
        /** @brief 월드 하나의 세션입니다 — 서버 월드에서 벽을 때리고, 벽의 사건 수를 낸다. */
        class DestructionNetSimulationSession final : public INetSimulationSession
        {
        public:
            explicit DestructionNetSimulationSession( GameObjectManager& manager )
                : _pManager{ &manager }
                , _connectionScratchList{}
                , _damageCount{ 0 }
            {
            }

            void onTickBegin( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                const bool bDamageTick = world.isServer() && _damageCount < DestructionNetSimulationGame::kDamageCount && world.getLocalTick() % DestructionNetSimulationGame::kDamageInterval == 0;
                if ( bDamageTick == false )
                    return;
                world.getPeers().collectConnected( _connectionScratchList );
                FractureComponent* const pWall      = findWall();
                const bool               bWallReady = pWall != nullptr && pWall->isStateReady();
                if ( _connectionScratchList.empty() || bWallReady == false )
                    return; // 받을 클라이언트가 붙고 벽의 그래프가 선 뒤에 때린다
                // 자리를 벽의 폭 안에서 고르게 옮긴다 — 같은 자리만 때리면 둘째부터는 떨어져 나간 조각이라 사건이 구조를 바꾸지 않는다.
                const float32          step = 2.0f * DestructionNetSimulationGame::kWallHalfWidth / static_cast<float32>( DestructionNetSimulationGame::kDamageCount - 1 );
                DestructionDamageEvent damage;
                damage._type     = DestructionDamageType::Radial;
                damage._position = float3{ -DestructionNetSimulationGame::kWallHalfWidth + step * static_cast<float32>( _damageCount ), DestructionNetSimulationGame::kWallHitHeight, 0.0f };
                damage._strain   = DestructionNetSimulationGame::kDamageStrain;
                damage._radius   = DestructionNetSimulationGame::kDamageRadius;
                pWall->applyDamage( damage );
                ++_damageCount;
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key == "Damages" )
                {
                    outValue.setNumber( _damageCount );
                    return true;
                }
                const FractureComponent* const pWall = findWall();
                if ( key != "Events" || pWall == nullptr )
                    return false;
                outValue.setNumber( pWall->getState().getEventCount() );
                return true;
            }

        private:
            FractureComponent* findWall() const
            {
                GameObject* const pWall = _pManager->findGameObjectByName( hashed_string( DestructionNetSimulationGame::kWallName ) );
                return pWall != nullptr ? pWall->getComponent<FractureComponent>() : nullptr;
            }

        private:
            GameObjectManager* _pManager;              ///< 이 월드의 매니저(월드가 세션보다 오래 산다)
            vector<int32>      _connectionScratchList; ///< 때리는 틱에 채우는 연결 목록
            uint32             _damageCount;           ///< 서버가 벽을 때린 횟수
        };

        /** @brief 벽을 마주 보는 카메라입니다(씬이 자기 바닥을 가지므로 바닥은 깔지 않는다). */
        const NetSimulationPreviewFraming kDestructionFraming{
            float3{ 0.0f, DestructionNetSimulationGame::kWallHitHeight, 0.0f },
            DestructionNetSimulationGame::kViewDistance, 0.0f,
            DestructionNetSimulationGame::kViewPitch, 0.0f
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_destructionNetSimulationAutoRegister{ DestructionNetSimulationGame::kName, &DestructionNetSimulationGame::create, kDestructionFraming };
    } // namespace

    unique_ptr<INetSimulationSession> DestructionNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( world.instantiateScene( kScenePath ) == false )
            return nullptr; // 이유는 월드가 남겼다
        return make_unique<DestructionNetSimulationSession>( world.getObjectManager() );
    }

    unique_ptr<INetSimulationGame> DestructionNetSimulationGame::create()
    {
        return make_unique<DestructionNetSimulationGame>();
    }
} // namespace sw
