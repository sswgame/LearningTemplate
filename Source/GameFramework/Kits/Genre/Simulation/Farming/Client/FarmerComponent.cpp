#include "pch.h"

#include "Core/Foundation/TypeAliases.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "GameFramework/Runtime/Foundation/GameMode/GameFrameworkComponent.h"

namespace sw
{
    /** @brief 농부 뷰가 따라가는 것입니다. */
    ENUM()
    enum class FarmerViewKind : uint8
    {
        Farmer = 0, ///< 농부 자리
        Target,     ///< 농부가 바라보는 칸(밭 밖이면 숨긴다)
    };

    /**
     * @class FarmerComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터를 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 디렉터는 핸들(씬의 PROPERTY)로 들고 매 프레임 풉니다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farmer View", Tooltip = "Follows the farm game mode farmer or the tile the farmer faces" )
    class FarmerComponent : public GameFrameworkComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 디렉터(PrePhysics)가 이 프레임의 이동을 끝낸 뒤에 읽는다.

        FarmerComponent();
        ~FarmerComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Category = "Farmer", DisplayName = "Height Offset", Tooltip = "Lift above the ground point", Units = m )
        float32 _heightOffset{ 0.5f };
        PROPERTY( Category = "Farmer", DisplayName = "Kind", Tooltip = "Follow the farmer or the faced tile" )
        FarmerViewKind      _kind{ FarmerViewKind::Farmer };
        SW_TRANSIENT uint32 _lastToolUseCount; ///< 몸이 동작으로 옮긴 마지막 도구 사용 수(디렉터의 수가 오르면 그 도구의 트리거를 건다)
    };

    namespace
    {
        /**
         * @brief 도구마다 농부 몸이 한 번 하는 동작의 그래프 트리거입니다(`ubc_farmer.animgraph.xml` 의 매개변수 — UAL2 농사 클립).
         * @details 괭이질 클립이 묶음에 없어 괭이는 씨앗 심기와 같은 웅크린 동작을 쓴다.
         */
        const AnimationTriggerParameter& getToolTrigger( FarmTool tool )
        {
            static constexpr AnimationTriggerParameter kSow{ "Sow" };
            static constexpr AnimationTriggerParameter kWater{ "Water" };
            static constexpr AnimationTriggerParameter kHarvest{ "Harvest" };
            switch ( tool )
            {
                case FarmTool::Hoe:
                case FarmTool::Seeds:
                    return kSow;
                case FarmTool::WateringCan:
                    return kWater;
                case FarmTool::Hand:
                    return kHarvest;
            }
            return kHarvest;
        }
    } // namespace

    FarmerComponent::FarmerComponent()
        : _lastToolUseCount{ 0 }
    {
        setCanEverTick( true );
    }

    void FarmerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        GameObject*    pOwner = getOwner();
        MeshComponent* pMesh  = pOwner != nullptr ? pOwner->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        const FarmGameModeComponent* pGameMode = findGameMode<FarmGameModeComponent>();
        if ( pGameMode == nullptr )
            return;
        const float3 lift{ 0.0f, _heightOffset, 0.0f };
        if ( _kind == FarmerViewKind::Farmer )
        {
            pMesh->setLocalPosition( context.getManager().getWorldOrigin().toLocal( pGameMode->getPlayerPosition() + lift ) );
            // 도구를 쓸 때마다 몸이 그 동작을 한 번 한다(그래프가 끝나면 이동으로 돌아간다). 애니메이터가 없는 몸(정적 메시)은 동작이 없다.
            SkeletalAnimatorComponent* pAnimator = pOwner->getComponent<SkeletalAnimatorComponent>();
            if ( pAnimator != nullptr && pGameMode->getToolUseCount() != _lastToolUseCount )
                pAnimator->getParameters().fire( getToolTrigger( pGameMode->getLastUsedTool() ) );
            _lastToolUseCount = pGameMode->getToolUseCount();
            return;
        }
        int32      x       = 0;
        int32      y       = 0;
        const bool bOnTile = pGameMode->findTargetTile( x, y );
        if ( pMesh->isVisible() != bOnTile )
            pMesh->setVisible( bOnTile );
        if ( bOnTile )
            pMesh->setLocalPosition( context.getManager().getWorldOrigin().toLocal( FarmGameModeComponent::computeTileCenter( x, y ) + lift ) );
    }
} // namespace sw

#include "FarmerComponent.cpp.gen.inl"
