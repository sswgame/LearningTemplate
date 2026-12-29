/**
 * @file WinchComponent.h
 * @brief 도르래 관절의 로프를 감고 풀며, 가까운 물건에 갈고리를 걸어 끌어당기는 윈치입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class WinchComponent
     * @brief 같은 오브젝트의 도르래 관절(`JointComponent`, Pulley) 로프를 `_reelSpeed` 로 감고 풉니다. 바퀴는 `RopeWheelComponent` 가 돌립니다.
     * @details 로프 길이는 `_startLength` 에 지금까지 푼 길이(상태 칸)를 더해 [`_minLength`, `_maxLength`] 로 자른 값입니다. 물리 구속의 길이는 상태에 들지 않아 매 틱 다시 줍니다.
     *          `_hookRange` 가 0 보다 크면 그 안의 가장 가까운 동적 강체에 갈고리를 겁니다(언차티드 4 의 윈치). 걸린 물건은 이 오브젝트의 자식이 되어 도르래의 짐이 되고, 놓으면 떨어져 나갑니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Winch", Tooltip = "Reels the rope of this object's pulley joint in and out, and hooks nearby bodies" )
    class SW_GAME_API WinchComponent : public Component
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

        /** @brief 갈고리에 걸린 물건이 있으면 true 입니다. */
        FUNCTION( Watch = "Winch.Hooked", Tooltip = "1 while a body hangs on the hook" )
        bool isHooked() const { return _hookedObjectID != 0; }
        /**
         * @brief 걸린 것이 없으면 `_hookRange` 안의 가장 가까운 동적 강체를 걸고, 있으면 놓습니다. 씬 계층을 바꾸므로 게임 스레드의 틱 밖에서 부릅니다.
         * @details 부모가 있는 물건, 이미 로프의 짐이 있는 윈치, 닿지 않는 거리(`_hookRange` · `_maxLength`)는 false 입니다.
         */
        FUNCTION( DevCommand = "winch.hook", Tooltip = "Hook the nearest loose body, or release the hooked one" )
        bool toggleHook();

    private:
        friend struct WinchComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        bool releaseHook();
        bool throwHook( const GameObjectManager& manager );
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
        PROPERTY( Category = "Hook", DisplayName = "Hook Range", Units = "m", Min = 0.0, Tooltip = "Farthest loose body the hook reaches (0: no hook)" )
        float32 _hookRange{ 0.0f };
        PROPERTY( Category = "Hook", DisplayName = "Hook Action", Tooltip = "Input action that hooks and releases (empty: console command only)" )
        hashed_string _hookAction{};

        PROPERTY( RuntimeState )
        float32 _paidOut{ 0.0f };
        PROPERTY( CustomState )
        uint64 _hookedObjectID{ 0 }; ///< 갈고리에 걸린 오브젝트(0 은 없음). 손 본문이 지금 id 로 옮겨 싣는다
        PROPERTY( Transient )
        float32 _pendingSeconds;
    };
} // namespace sw
