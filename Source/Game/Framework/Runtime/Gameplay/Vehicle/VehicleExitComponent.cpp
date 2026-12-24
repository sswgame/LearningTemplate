#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VehicleExitComponent
     * @brief 탈것 오브젝트(폰과 운전석)에 붙습니다. PrePhysics 틱에서 탈것 폰의 의도만 읽고, 내리기는 틱 뒤로 미룹니다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Exit", Tooltip = "Vehicle side: the Exit intent button gets the driver off" )
    class VehicleExitComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit VehicleExitComponent( GameObject& owner );
        ~VehicleExitComponent() override = default;

        /** @brief 버튼 이름의 인덱스를 찾고 PrePhysics 에서 틱합니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        /** @brief 틱 뒤에 실행합니다. 운전석 탑승자를 내립니다. */
        void exitDriver();

    private:
        PROPERTY( Required, Category = "Vehicle", DisplayName = "Exit Button", Tooltip = "Intent button of the vehicle pawn that gets the driver off" )
        hashed_string _exitButton{};

        PROPERTY( Transient )
        optional<int32> _exitIndex;
    };

    VehicleExitComponent::VehicleExitComponent( GameObject& owner )
        : Component{ owner }
        , _exitIndex{}
    {
    }

    void VehicleExitComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _exitIndex = PawnComponent::findOwnerButton( *this, _exitButton );
    }

    void VehicleExitComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* pPawn        = getOwner().getComponent<PawnComponent>();
        const bool           bNoExitInput = pPawn == nullptr || pPawn->wasButtonTriggered( _exitIndex ) == false;
        if ( bNoExitInput )
            return;
        context.deferPostTickOnComponent( *this, []( VehicleExitComponent& component )
        { component.exitDriver(); } );
    }

    void VehicleExitComponent::exitDriver()
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return; // 접속한 클라이언트에서는 서버의 탈것이 내린다
        const VehicleSeatComponent* pSeat = VehicleSeatComponent::findDriverSeat( &owner );
        if ( pSeat == nullptr || pSeat->isFree() )
            return;
        GameObject*    pRider     = pManager->resolveGameObject( pSeat->getOccupant() );
        PawnComponent* pRiderPawn = pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
        if ( pRiderPawn != nullptr )
            (void)VehicleSeatComponent::dismount( *pRiderPawn, false );
    }
} // namespace sw

#include "VehicleExitComponent.cpp.gen.inl"
