/**
 * @file MeadowNetSimulationGame.cpp
 * @brief 초원 마을 미니게임(`maps/meadow_village`)의 맵을 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다 — 하우징 서버 권위 배치를 둘 이상의 월드로 본다.
 * @details 월드마다 마을 씬(미니게임 `meadowvillage` 의 맵)을 그 월드의 씬에 풀어 넣는다. 씬의 하우징 부지와 `HousingNetSessionComponent` 는 월드의 넷 링크로
 *          역할을 받으므로 서버 월드는 판정 · 방송하고 클라이언트 월드는 요청을 보낸다(자동 플레이의 집 디렉터가 짓는다). 늦게 붙은 클라이언트 월드도 같은 길로 서고
 *          다음 서버 틱에 부지 상태를 받는다. 이 게임의 세션은 가진 메시지가 없다 — 복제는 하우징 키트의 처리기가 넷 링크의 라우터에 직접 단다.
 *          게임 모듈이 올라오면 `NetSimulationGameRegistry` 에 등록하고, 내려가기 전에 뺀다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Samples/Hub/Network/Dev/MinigameNetSimulationMap.h"

namespace sw
{
    /** @brief 초원 마을의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class MeadowNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName         = "MeadowVillage: housing"; ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr const utf8* kMinigame     = "meadowvillage";          ///< 맵을 가진 미니게임(`hub.minigames.xml`)
        static constexpr float32     kViewTargetX  = 4.0f;                     ///< 밭과 집 부지 사이(m)
        static constexpr float32     kViewTargetZ  = -2.0f;                    ///< 집 부지(z -7 ~ -1)와 밭(z 0 ~ 2) 사이(m)
        static constexpr float32     kViewDistance = 24.0f;
        static constexpr float32     kViewPitch    = 0.9f; ///< 씬의 게임 카메라와 비슷한 내려다보기(라디안)

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    namespace
    {
        /**
         * @class MeadowNetSimulationSession
         * @brief 월드 하나의 초원 마을 세션입니다 — 메시지는 없고, 시나리오가 볼 부지 값을 낸다(`Editor.NetSimulationValue`).
         */
        class MeadowNetSimulationSession final : public INetSimulationSession
        {
        public:
            explicit MeadowNetSimulationSession( GameObjectManager& manager )
                : _pManager{ &manager }
            {
            }

            /**
             * @brief 이 월드의 열린 하우징 부지(월드에 하나) 값입니다. `PlacementCount` · `ViewCount` · `Funds` · `Owned`(이 월드의 플레이어가 주인이면 1) · `PendingRequests` ·
             *        `LastResult`(`HousingPlaceResult` 이름)입니다. 열린 부지가 없으면 값이 없다. `CoopHumans` 는 협동 파티 자리에 앉은 연결 수,
             *        `CoopPawns` 는 이 월드에 선 협동 자리의 폰(클라이언트는 몸) 수, `Pickups` 는 이 월드에 남아 보이는 줍기 오브젝트 수입니다(클라이언트는 서버에서 사라진 것을 감춘다).
             */
            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key == "Pickups" )
                {
                    uint32 count = 0;
                    for ( const PickupComponent* const pPickup : _pManager->getComponentRegistry().getAll<PickupComponent>() )
                    {
                        const GameObject& object = pPickup->getOwner();
                        count += object.isDestroyed() == false && object.isActiveInHierarchy() ? 1u : 0u;
                    }
                    outValue.setNumber( count );
                    return true;
                }
                if ( key == "CoopPawns" )
                {
                    uint32 count = 0;
                    for ( uint32 seat = 0; seat < CoopGroupComponent::kMaxSeat; ++seat )
                    {
                        count += _pManager->findGameObjectByName( CoopGroupComponent::makePawnName( seat ) ) != nullptr ? 1u : 0u;
                    }
                    outValue.setNumber( count );
                    return true;
                }
                if ( key == "CoopHumans" )
                {
                    const CoopGroupComponent* const pGroup = CoopGroupComponent::find( *_pManager );
                    if ( pGroup == nullptr )
                        return false;
                    outValue.setNumber( pGroup->getHumanCount() );
                    return true;
                }
                const HousingPlotComponent* pPlot = findPlot();
                if ( pPlot == nullptr )
                    return false;
                if ( key == "PlacementCount" )
                    outValue.setNumber( pPlot->getLayout().getPlacements().size() );
                else if ( key == "ViewCount" )
                    outValue.setNumber( pPlot->getViewCount() );
                else if ( key == "VisitCount" )
                    outValue.setNumber( pPlot->getLayout().getVisitCount() );
                else if ( key == "Funds" )
                    outValue.setNumber( pPlot->getFunds() );
                else if ( key == "Owned" )
                    outValue.setNumber( pPlot->isOwnedLocally() );
                else if ( key == "PendingRequests" )
                    outValue.setNumber( pPlot->getPendingRequestCount() );
                else if ( key == "LastResult" )
                    outValue.setEnum( pPlot->getLastResult() );
                else
                    return false;
                return true;
            }

            /** @brief `use <대상>` — 자리에 앉은 연결의 폰이 대상의 상호작용을 끝냅니다(`coop.use`). 클라이언트 폰에는 아직 상호작용 입력이 없어 서버 월드에서 시킨다. */
            bool runAction( string_view action, string_view argument ) override
            {
                CoopGroupComponent* const pGroup = CoopGroupComponent::find( *_pManager );
                if ( action != "use" || pGroup == nullptr )
                    return false;
                const hashed_string target{ argument };
                for ( uint32 connectionID = 0; connectionID < CoopGroupComponent::kMaxSeat; ++connectionID )
                {
                    if ( pGroup->useByConnection( static_cast<int32>( connectionID ), target ) )
                        return true;
                }
                return false;
            }

        private:
            const HousingPlotComponent* findPlot() const
            {
                // 마을 씬의 열린 부지는 월드에 하나다 — 둘이면 오류로 값이 없다(등록 순서로 고르지 않는다).
                return _pManager->getComponentRegistry().findUnique<HousingPlotComponent>( []( const HousingPlotComponent& plot )
                { return plot.isStarted(); } );
            }

        private:
            GameObjectManager* _pManager; ///< 이 월드의 매니저(월드가 세션보다 오래 산다)
        };

        /** @brief 마을을 내려다보는 카메라입니다(씬이 자기 땅을 가지므로 바닥은 깔지 않는다). */
        const NetSimulationPreviewFraming kMeadowFraming{
            float3{ MeadowNetSimulationGame::kViewTargetX, 0.0f, MeadowNetSimulationGame::kViewTargetZ },
            MeadowNetSimulationGame::kViewDistance, 0.0f,
            MeadowNetSimulationGame::kViewPitch, 0.0f
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_meadowNetSimulationAutoRegister{ MeadowNetSimulationGame::kName, &MeadowNetSimulationGame::create, kMeadowFraming };
    } // namespace

    unique_ptr<INetSimulationSession> MeadowNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( MinigameNetSimulationMap::instantiate( world, kMinigame ) == false )
            return nullptr; // 이유는 월드가 남겼다
        return make_unique<MeadowNetSimulationSession>( world.getObjectManager() );
    }

    unique_ptr<INetSimulationGame> MeadowNetSimulationGame::create()
    {
        return make_unique<MeadowNetSimulationGame>();
    }
} // namespace sw
