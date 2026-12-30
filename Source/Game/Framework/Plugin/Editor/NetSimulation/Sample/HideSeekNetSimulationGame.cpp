/**
 * @file HideSeekNetSimulationGame.cpp
 * @brief 숨바꼭질 복제를 서버 월드와 클라이언트 월드로 돌리는 본보기 게임입니다(`Sample: hide and seek`). 월드마다 `hide_seek` 씬을 풀고, 복제는 씬의 `HideSeekNetSessionComponent` 가 합니다.
 * @details 여기서는 시나리오가 볼 값을 내고(`Editor.NetSimulationValue`, 씬의 `GamePaint` 판) 두 가지만 대신합니다. 첫 클라이언트(PaintHider 자리)는 첫 상태를 받으면 자세 · 복제 행동을 한 번 보내고,
 *          서버는 술래 편이 이긴 뒤 PaintSeeker 를 옮겨 클라이언트가 받은 위치를 적용하는지 보게 합니다.
 */
#include "pch.h"

#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Game/Base/Network/NetSimulationGameRegistry.h"
#include "Dev/Game/Base/Network/NetSimulationHarness.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekNetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekState.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeek/HideSeekViewComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHideSeekNetSimulationGameField{};
        template <>
        constexpr PrivateField<&HideSeekViewComponent::_pose> kHideSeekNetSimulationGameField<struct PoseNumber>{};
    } // namespace

    /** @brief 숨바꼭질의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class HideSeekNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName  = "Sample: hide and seek"; ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr const utf8* kScene = "dev/game/maps/gameplay/hide_seek.scene.xml";

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 가 부르는 만드는 함수입니다. */
        static unique_ptr<INetSimulationGame> create();

    private:
        class HideSeekNetSimulationSession final : public INetSimulationSession
        {
        public:
            static constexpr float3 kMovedSeekerPosition{ -5.0f, 0.05f, 100.0f }; ///< 처음 자리(x 0)와 다른 판 안의 자리

            explicit HideSeekNetSimulationSession( GameObjectManager& manager )
                : _pManager{ &manager }
                , _bDone{ SW_FALSE }
            {
            }

            /** @brief `Seekers` · `Winner` 는 `GamePaint` 판, `Pose` · `Clones` 는 `PaintHider` 의 값입니다. */
            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                const HideSeekComponent*     pGame   = findComponent<HideSeekComponent>( "GamePaint" );
                const HideSeekViewComponent* pAvatar = findComponent<HideSeekViewComponent>( "PaintHider" );
                if ( pGame == nullptr || pAvatar == nullptr )
                    return false;
                if ( key == "Seekers" )
                    outValue.setNumber( pGame->getSeekerCount() );
                else if ( key == "Winner" )
                    outValue.setNumber( pGame->getWinner() );
                else if ( key == "Pose" )
                    outValue.setNumber( kHideSeekNetSimulationGameField<PoseNumber>.read( *pAvatar ) );
                else if ( key == "Clones" )
                    outValue.setNumber( pAvatar->getCloneCount() );
                else
                    return false;
                return true;
            }

            void onTickBegin( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                const HideSeekComponent* pGame = findComponent<HideSeekComponent>( "GamePaint" );
                if ( _bDone == SW_TRUE || pGame == nullptr )
                    return;
                if ( world.isServer() )
                    moveSeekerAfterWin( *pGame );
                else
                    sendHiderActions( *pGame );
            }

        private:
            template <typename TComponent>
            TComponent* findComponent( const utf8* pObjectName ) const
            {
                const GameObject* pObject = _pManager->findGameObjectByName( hashed_string( pObjectName ) );
                return pObject != nullptr ? pObject->getComponent<TComponent>() : nullptr;
            }

            void moveSeekerAfterWin( const HideSeekComponent& game )
            {
                const GameObject* pObject = _pManager->findGameObjectByName( hashed_string( "PaintSeeker" ) );
                SceneComponent*   pSeeker = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
                if ( game.getWinner() != HideSeekState::kSeekerTeam || pSeeker == nullptr )
                    return;
                pSeeker->teleportTo( kMovedSeekerPosition );
                _bDone = SW_TRUE;
            }

            /** @brief 첫 상태(술래 수는 받은 값으로만 찬다)와 자리를 받은 뒤 자세 · 복제를 한 번 보냅니다. */
            void sendHiderActions( const HideSeekComponent& game )
            {
                SeatNetSessionComponent* pNet       = findComponent<HideSeekNetSessionComponent>( "GamePaint" );
                const PawnComponent*     pPawn      = findComponent<PawnComponent>( "PaintHider" );
                const bool               bNotLoaded = pNet == nullptr || pPawn == nullptr;
                if ( game.getSeekerCount() == 0 || bNotLoaded )
                    return;
                // 컴포넌트가 자리를 받은 세션이다. 상태(비신뢰)가 자리 알림(신뢰)보다 먼저 올 수 있고, 자리가 없으면 `sendAction` 은 버린다.
                const PropertyInfo& property = SeatNetSessionComponent::StaticType()->requireCodeProperty( hashed_string( "_client" ) );
                SeatSessionClient&  client   = *property.getValuePointer<SeatSessionClient>( static_cast<void*>( pNet ) );
                if ( client.getSeat() == SeatSessionMessage::kNoSeat )
                    return;
                // 자세를 먼저 처리해야 복제가 자세의 크기를 따른다(`HideSeekComponent` 의 버튼 차례).
                for ( const utf8* pButton : { CommonInputActions::kHSPose, CommonInputActions::kHSClone } )
                {
                    const optional<int32> button = pPawn->findButton( hashed_string( pButton ) );
                    if ( button.has_value() )
                        client.sendAction( static_cast<uint32>( *button ), 0 );
                }
                _bDone = SW_TRUE;
            }

        private:
            GameObjectManager* _pManager; ///< 이 월드의 매니저(월드가 세션보다 오래 산다)
            uint8              _bDone : 1;
        };
    };

    unique_ptr<INetSimulationSession> HideSeekNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( world.instantiateScene( kScene ) == false )
            return nullptr; // 이유는 월드가 남겼다
        return make_unique<HideSeekNetSimulationSession>( world.getObjectManager() );
    }

    unique_ptr<INetSimulationGame> HideSeekNetSimulationGame::create()
    {
        return make_unique<HideSeekNetSimulationGame>();
    }

    namespace
    {
        constexpr float3  kPaintArenaCenter{ 0.0f, 0.0f, 100.0f }; ///< 씬의 `GamePaint` 자리
        constexpr float32 kCameraDistance                       = 12.0f;
        constexpr float32 kHideSeekNetSimulationGameCameraPitch = 0.6f;

        // 씬이 바닥을 가져 뷰포트 바닥은 깔지 않는다(크기 0).
        const NetSimulationGameAutoRegister s_hideSeekNetSimulationAutoRegister{
            HideSeekNetSimulationGame::kName, &HideSeekNetSimulationGame::create,
            NetSimulationPreviewFraming{ kPaintArenaCenter, kCameraDistance, 0.0f, kHideSeekNetSimulationGameCameraPitch, 0.0f }
        };
    } // namespace
} // namespace sw
