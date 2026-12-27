#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSCommandInputComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RTSDragBoxComponent
     * @brief `TickGroup::PostUpdate` 에서 디렉터 오브젝트의 명령 입력을 읽기만 하고 자기 오브젝트의 메시에만 씁니다.
     */
    REFLECT( Category = "RealTimeStrategy", DisplayName = "RTS Drag Box", Tooltip = "Shows the drag-select box of the RTS Command Input on the game mode object" )
    class RTSDragBoxComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 명령 입력은 틱 뒤에 끌기를 정한다 — 여기서 읽는 것은 지난 프레임의 끌기다.

        explicit RTSDragBoxComponent( GameObject& owner );
        ~RTSDragBoxComponent() override = default;

        void onTick( TickContext& context ) override;
    };

    RTSDragBoxComponent::RTSDragBoxComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void RTSDragBoxComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const GameObject* const               pDirectorObject = context.getManager().resolveGameObject( getGameMode() );
        const RTSCommandInputComponent* const pCommandInput   = pDirectorObject != nullptr ? pDirectorObject->getTickSafeComponent<RTSCommandInputComponent>() : nullptr;
        float3                                center{};
        float3                                scale{};
        const bool                            bShown = pCommandInput != nullptr && pCommandInput->tryGetDragBox( center, scale );
        pMesh->setVisible( bShown );
        if ( bShown == false )
            return;
        pMesh->setZeroOriginPosition( center ); // 끌기 자리는 RTS 월드의 절대 자리다
        pMesh->setLocalScale( scale );
    }
} // namespace sw

#include "RTSDragBoxComponent.cpp.gen.inl"
