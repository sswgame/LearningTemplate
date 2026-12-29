/**
 * @file MountInteractionComponent.cpp
 * @brief 탑승자 쪽 타기 버튼입니다. 폰의 의도 버튼(`Interact`)이 발동하면 가까운 빈 좌석에 탑니다. 승객석에 앉아 있으면 같은 버튼으로 내립니다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MountInteractionComponent
     * @brief 탑승자 폰 오브젝트에 붙습니다. PrePhysics 틱에서 폰의 의도만 읽고(InputMap 은 읽지 않음), 타기와 내리기는 틱 뒤로 미룹니다(`deferPostTickOnComponent`).
     * @details 운전석에서 내리는 것은 탈것 쪽(`VehicleExitComponent`)이 처리한다. 빙의가 탈것에 있기 때문이다. 플레이어든 AI 든 같은 버튼 의도로 탄다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Mount Interaction", Tooltip = "Rider side: the Interact intent button gets on the nearest free seat (or off a passenger seat)" )
    class MountInteractionComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit MountInteractionComponent( GameObject& owner );
        ~MountInteractionComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        /** @brief 틱 뒤에 실행합니다. 앉아 있지 않으면 가까운 빈 좌석에 타고, 승객석에 앉아 있으면 내립니다. */
        void toggleMount();

    private:
        PROPERTY( Required, Category = "Vehicle", DisplayName = "Interact Button", Tooltip = "Intent button that gets on or off" )
        hashed_string _interactButton{};
    };

    MountInteractionComponent::MountInteractionComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void MountInteractionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* pPawn         = getOwner().getComponent<PawnComponent>();
        const bool           bNoMountInput = pPawn == nullptr || pPawn->wasNamedButtonTriggered( _interactButton ) == false;
        if ( bNoMountInput )
            return;
        // 버튼이 발동한 프레임에만 미룬다(좌석 · 탑승자 계층을 바꾸는 사건) — 매 프레임 일이 아니라 시스템으로 옮기지 않는다.
        context.deferPostTickOnComponent( *this, []( MountInteractionComponent& component )
        { component.toggleMount(); } );
    }

    void MountInteractionComponent::toggleMount()
    {
        GameObject&    owner = getOwner();
        PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *owner.getManager() ) == false )
            return; // 접속한 클라이언트의 버튼은 의도로 서버의 폰에 닿는다 — 타고 내리는 것은 서버가 정한다
        const VehicleSeatComponent* pCurrentSeat = VehicleSeatComponent::findSeatOf( *pPawn );
        if ( pCurrentSeat != nullptr )
        {
            // 운전석에서 내리는 것은 탈것 쪽 버튼이다. 여기서는 승객석만 처리한다.
            if ( pCurrentSeat->isDriverSeat() == false )
                (void)VehicleSeatComponent::dismount( *pPawn, false );
            return;
        }
        VehicleSeatComponent* pSeat = VehicleSeatComponent::findNearestFreeSeat( *pPawn );
        if ( pSeat != nullptr )
            (void)VehicleSeatComponent::mount( *pPawn, *pSeat ); // 태우지 못하면 아무것도 바뀌지 않는다 — 결과는 좌석 상태로 본다
    }
} // namespace sw

#include "MountInteractionComponent.cpp.gen.inl"
