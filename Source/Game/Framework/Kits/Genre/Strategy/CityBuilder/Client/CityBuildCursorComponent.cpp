#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityBuildInputComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CityBuildCursorComponent
     * @brief `TickGroup::PostUpdate` 에서 짓기 입력(디렉터와 같은 오브젝트 — `_gameMode`)을 읽기만 하고 자기 오브젝트의 메시에만 씁니다. 커서가 땅 밖이면 숨깁니다.
     */
    REFLECT( Category = "CityBuilder", DisplayName = "City Build Cursor", Tooltip = "Shows the build cursor of the City Build Input on the game mode object" )
    class CityBuildCursorComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 짓기 입력은 틱 뒤에 커서 칸을 정한다 — 지난 프레임 것을 읽는다.

        explicit CityBuildCursorComponent( GameObject& owner );
        ~CityBuildCursorComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Category = "Cursor", DisplayName = "Height", Tooltip = "Box centre above the ground", Units = m )
        float32 _height{ 0.1f };
        PROPERTY( Category = "Cursor", DisplayName = "Thickness", Tooltip = "Box height", Units = m )
        float32 _thickness{ 0.12f };
    };

    CityBuildCursorComponent::CityBuildCursorComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void CityBuildCursorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const CityBuildInputComponent* pBuildInput = findGameMode<CityBuildInputComponent>();
        int2                           tile{};
        int32                          size   = 1;
        const bool                     bShown = pBuildInput != nullptr && pBuildInput->tryGetCursor( tile, size );
        pMesh->setVisible( bShown );
        if ( bShown == false )
            return;
        const float32 extent = static_cast<float32>( size );
        const float3  center{ static_cast<float32>( tile._x ) + extent * 0.5f, _height, static_cast<float32>( tile._y ) + extent * 0.5f };
        pMesh->setZeroOriginPosition( center );
        pMesh->setLocalScale( float3{ extent, _thickness, extent } );
    }
} // namespace sw

#include "CityBuildCursorComponent.cpp.gen.inl"
