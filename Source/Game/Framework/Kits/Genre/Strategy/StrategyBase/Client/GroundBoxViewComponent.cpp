#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/IGroundBoxSource.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GroundBoxViewComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터 오브젝트(`_gameMode`)의 땅 사각형(`IGroundBoxSource`)을 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 사각형이 없으면 숨깁니다.
     */
    REFLECT( Category = "Strategy", DisplayName = "Ground Box View", Tooltip = "Shows the ground box (build cursor, drag select) of the input component on the game mode object" )
    class GroundBoxViewComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 입력은 틱 뒤에 사각형을 정한다 — 지난 프레임 것을 읽는다.

        explicit GroundBoxViewComponent( GameObject& owner );
        ~GroundBoxViewComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Category = "Box", DisplayName = "Height", Tooltip = "Box centre above the ground", Units = m )
        float32 _height{ 0.1f };
        PROPERTY( Category = "Box", DisplayName = "Thickness", Tooltip = "Box height", Units = m )
        float32 _thickness{ 0.12f };
    };

    GroundBoxViewComponent::GroundBoxViewComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void GroundBoxViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const IGroundBoxSource* const pSource = context.readOtherInterface<IGroundBoxSource>( getGameMode() );
        float2                        center{};
        float2                        size{};
        const bool                    bShown = pSource != nullptr && pSource->tryGetGroundBox( center, size );
        pMesh->setVisible( bShown );
        if ( bShown == false )
            return;
        pMesh->setZeroOriginPosition( float3{ center._x, _height, center._y } ); // 전략 월드는 절대 자리다
        pMesh->setLocalScale( float3{ size._x, _thickness, size._y } );
    }
} // namespace sw

#include "GroundBoxViewComponent.cpp.gen.inl"
