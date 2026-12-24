#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/JointComponent.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class WinchComponent
     * @brief 같은 오브젝트의 도르래 관절(`JointComponent`, Pulley) 로프를 `_reelSpeed` 로 감고 풉니다. 바퀴는 `RopeWheelComponent` 가 돌립니다.
     * @details 로프 길이는 `_startLength` 에 지금까지 푼 길이(상태 칸)를 더해 [`_minLength`, `_maxLength`] 로 자른 값입니다. 물리 구속의 길이는 상태에 들지 않아 매 틱 다시 줍니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Winch", Tooltip = "Reels the rope of this object's pulley joint in and out" )
    class WinchComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WinchComponent );

        /** @brief 푼 길이(상태 칸)를 코덱 상태로도 싣는다(`StateIO::reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit WinchComponent( GameObject& owner );
        ~WinchComponent() override = default;

        void onTick( TickContext& context ) override;
        SW_DECLARE_STATE_IO_OR_REVERT();

        /** @brief 지금 로프 길이(m, 양쪽의 합)입니다. */
        float32 getRopeLength() const { return _startLength + _paidOut; }

    private:
        PROPERTY( Category = "Winch", DisplayName = "Reel Speed", Units = "m/s", Tooltip = "Positive pays out, negative winds in" )
        float32 _reelSpeed{ 0.0f };
        PROPERTY( Category = "Winch", DisplayName = "Start Length", Units = "m", Min = 0.0, Tooltip = "Total rope length at start" )
        float32 _startLength{ 4.0f };
        PROPERTY( Category = "Winch", DisplayName = "Min Length", Units = "m", Min = 0.0 )
        float32 _minLength{ 1.0f };
        PROPERTY( Category = "Winch", DisplayName = "Max Length", Units = "m", Min = 0.0 )
        float32 _maxLength{ 10.0f };

        PROPERTY( RuntimeState )
        float32 _paidOut{ 0.0f };
        PROPERTY( Transient )
        float32 _pendingSeconds;
    };
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 윈치가 푼 길이를 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentRegistrar<WinchComponent> s_winchComponentStateRegistration{ "WinchComponent" };
    } // namespace

    WinchComponent::WinchComponent( GameObject& owner )
        : Component{ owner }
        , _pendingSeconds{ 0.0f }
    {
    }

    void WinchComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 물리 씬 쓰기는 게임 스레드의 틱 뒤에 한다.
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( WinchComponent& winch, GameObjectManager& )
        {
            const float32 seconds  = winch._pendingSeconds;
            winch._pendingSeconds  = 0.0f;
            const float32 length   = MathUtil::clamp( winch.getRopeLength() + winch._reelSpeed * seconds, winch._minLength, winch._maxLength );
            winch._paidOut         = length - winch._startLength;
            JointComponent* pJoint = winch.getOwner().getComponent<JointComponent>();
            if ( pJoint != nullptr )
                pJoint->setRopeLength( length );
        } );
    }

    void WinchComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }
} // namespace sw

#include "WinchComponent.cpp.gen.inl"
