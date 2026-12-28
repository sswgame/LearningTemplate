#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 농부 뷰가 따라가는 것입니다. */
    ENUM()
    enum class FarmerViewType : uint8
    {
        Farmer = 0, ///< 농부 자리
        Target,     ///< 농부가 바라보는 칸(밭 밖이면 숨긴다)
    };

    /**
     * @class FarmerViewComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터를 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 디렉터는 핸들(씬의 PROPERTY)로 들고 매 프레임 풉니다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farmer View", Tooltip = "Follows the farm game mode farmer or the tile the farmer faces" )
    class FarmerViewComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 디렉터(PrePhysics)가 이 프레임의 이동을 끝낸 뒤에 읽는다.

        explicit FarmerViewComponent( GameObject& owner );
        ~FarmerViewComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Category = "Farmer", DisplayName = "Height Offset", Tooltip = "Lift above the ground point", Units = m )
        float32 _heightOffset{ 0.5f };
        PROPERTY( Category = "Farmer", DisplayName = "Type", Tooltip = "Follow the farmer or the faced tile" )
        FarmerViewType _type{ FarmerViewType::Farmer };
        PROPERTY( Transient )
        uint32 _lastToolUseCount; ///< 몸이 동작으로 옮긴 마지막 도구 사용 수(디렉터의 수가 오르면 그 도구의 트리거를 건다)
    };

    FarmerViewComponent::FarmerViewComponent( GameObject& owner )
        : GameComponent{ owner }
        , _lastToolUseCount{ 0 }
    {
    }

    void FarmerViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const FarmGameModeComponent* pGameMode = findGameMode<FarmGameModeComponent>();
        if ( pGameMode == nullptr )
            return;
        const float3 lift{ 0.0f, _heightOffset, 0.0f };
        if ( _type == FarmerViewType::Farmer )
        {
            pMesh->setZeroOriginPosition( pGameMode->getPlayerPosition()._value + lift );
            // 도구를 쓸 때마다 몸이 그 동작을 한 번 한다(그래프가 끝나면 이동으로 돌아간다). 애니메이터가 없는 몸(정적 메시)은 동작이 없다.
            SkeletalAnimatorComponent* pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
            if ( pAnimator != nullptr && pGameMode->getToolUseCount() != _lastToolUseCount )
                pAnimator->getParameters().fire( FarmGameModeComponent::getToolTrigger( pGameMode->getLastUsedTool() ) );
            _lastToolUseCount = pGameMode->getToolUseCount();
            return;
        }
        int32      x       = 0;
        int32      y       = 0;
        const bool bOnTile = pGameMode->tryGetTargetTile( x, y );
        pMesh->setVisible( bOnTile );
        if ( bOnTile )
            pMesh->setZeroOriginPosition( FarmGameModeComponent::computeTileCenter( x, y )._value + lift );
    }
} // namespace sw

#include "FarmerViewComponent.cpp.gen.inl"
