#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class KartFocusComponent
     * @brief 경기의 차 한 대를 카메라 초점으로 내놓습니다 — 화면 분할의 둘째 카메라(`FollowCameraComponent`)가 `_gameMode` 에 이 오브젝트를 적습니다.
     * @details 디렉터는 첫 사람의 차만 초점으로 내놓아(`ICameraFocusSource` 는 오브젝트마다 하나) 둘째 차는 오브젝트를 따로 둡니다. 디렉터는 이 컴포넌트의 `_gameMode` 입니다.
     */
    REFLECT( Category = "KartRacing", DisplayName = "Kart Focus", Tooltip = "Camera focus on one kart of the race (second camera of split screen)" )
    class KartFocusComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        explicit KartFocusComponent( GameObject& owner )
            : GameComponent{ owner }
        {
        }
        ~KartFocusComponent() override = default;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
        {
            const GameObjectManager* const     pManager  = findManager();
            const GameObject* const            pDirector = pManager != nullptr ? pManager->resolveGameObject( getGameMode() ) : nullptr;
            const KartGameModeComponent* const pMode     = pDirector != nullptr ? pDirector->getComponent<KartGameModeComponent>() : nullptr;
            if ( pMode == nullptr || pMode->getRace().findRacer( _racer ) == nullptr )
                return false;
            outFocusObject   = GameObjectHandle{};
            outFocusPosition = pMode->getRacerPosition( _racer )._value;
            return true;
        }

    private:
        PROPERTY( Category = "KartRacing", DisplayName = "Kart", Tooltip = "Kart number this focus follows", Min = 0 )
        int32 _racer{ 1 };
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<KartFocusComponent> _cameraFocusPort{ *this };
    };
} // namespace sw

#include "KartFocusComponent.cpp.gen.inl"
