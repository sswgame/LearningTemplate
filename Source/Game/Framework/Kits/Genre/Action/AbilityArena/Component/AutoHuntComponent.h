/**
 * @file AutoHuntComponent.h
 * @brief 플레이어가 게임 안에서 켜고 끄는 자동 사냥의 상태와 규칙(범위 · 줍기 · 멈춤 · 수동 복귀)입니다. 디렉터 오브젝트에 붙이며, 붙이지 않은 게임은 자동 사냥을 허용하지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Blackboard;
    class GameObject;
    class GameObjectManager;

    /** @brief 자동 사냥이 꺼진 까닭입니다. */
    ENUM()
    enum class AutoHuntStopReason : uint8
    {
        None = 0,   ///< 멈춘 적이 없거나 켜져 있다
        Manual,     ///< 플레이어가 끄거나 조작했다
        Died,       ///< 몸이 쓰러졌다
        BagFull,    ///< 줍는 것을 가방이 받지 않았다
        OutOfRange, ///< 시작 자리에서 `_leashRadius` 밖으로 나갔다
    };

    /**
     * @class AutoHuntComponent
     * @brief 켜져 있는 동안 디렉터가 플레이어 폰을 자동 전투 AI 에 빙의시키고, 그 AI 가 감각을 낼 때 `updateHunt` 를 부릅니다. 판단(대상 · 스킬 · 물약 · 줍기의 우선순위)은 AI 의 행동 트리 데이터입니다.
     * @details 온라인은 서버가 정본이라 권한 없는 월드에서는 켜지지 않는다. 시작 자리는 저장하지 않는다(되살린 뒤 지금 자리에서 다시 잡는다).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Auto Hunt", Tooltip = "Lets the player switch on auto hunting; a director without it does not allow auto hunt" )
    class SW_KIT_API AutoHuntComponent : public Component
    {
    public:
        REFLECT_BODY();

        /** @brief 켬 · 멈춘 까닭을 코덱 상태 바이트로 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit AutoHuntComponent( GameObject& owner );
        ~AutoHuntComponent() override = default;

        /** @brief 플레이어의 이번 입력을 적용합니다. @p bToggle 이면 켬을 뒤집고, 켜져 있는 동안의 조작(@p bAction 버튼, @p moveAmount 이동 축 크기)은 수동으로 돌립니다. */
        void applyPlayerInput( bool bToggle, bool bAction, float32 moveAmount );

        FUNCTION( Watch = "AutoHunt.On", Tooltip = "True while the player's auto hunt is switched on" )
        bool isOn() const { return _bOn == SW_TRUE; }
        FUNCTION( Watch = "AutoHunt.StopReason", Tooltip = "Why the last auto hunt ended" )
        AutoHuntStopReason   getStopReason() const { return _stopReason; }
        const hashed_string& getToggleAction() const { return _toggleAction; }

        /** @brief @p position 이 사냥 범위 안입니다. 시작 자리를 잡기 전(꺼짐)에는 어디든 안입니다. */
        bool isInLeash( const float3& position ) const;
        /**
         * @brief 켜져 있는 동안의 감각입니다. 시작 자리를 잡고, 멈춤 조건을 보고, 범위 안의 줍는 것(`PickupComponent::collectNearest`)을 칸에 적거나 줍습니다.
         * @details AI 의 `updateBlackboard`(게임 스레드, 틱 앞)가 부른다. @p pBagOwner 가 없으면 줍지 않는다. 꺼져 있으면 줍는 칸을 지우기만 합니다.
         */
        void updateHunt( Blackboard& blackboard, GameObjectManager& manager, const GameObject* pBagOwner, const float3& position, bool bAlive );

        void onWorldOriginShifted( const float3& delta ) override;

        SW_DECLARE_STATE_IO_OR_REVERT() { io.reflected( *this ); }

    private:
        friend struct AutoHuntComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 켜져 있으면 까닭 @p reason 으로 멈춥니다. */
        void stop( AutoHuntStopReason reason );
        /** @brief 켜거나 끕니다. 끄면 까닭은 `Manual` 입니다. 권한 없는 월드(접속한 클라이언트)에서는 켜지 않습니다. */
        void setOn( bool bOn );

    private:
        PROPERTY( Required, Category = "Auto Hunt", DisplayName = "Toggle Action", Tooltip = "Input action that switches auto hunt on and off" )
        hashed_string _toggleAction{}; ///< 액션 이름은 그 미니게임의 입력 맵과 씬이 적는다(코드에 사본을 두지 않는다)
        PROPERTY( Category = "Auto Hunt", DisplayName = "Leash Radius", Tooltip = "Hunting and looting stay this close to where auto hunt started; leaving it stops", Min = 1.0, Units = m )
        float32 _leashRadius{ 12.0f };
        PROPERTY( Category = "Auto Hunt", DisplayName = "Pickup Reach", Tooltip = "Distance at which the pickup is taken", Min = 0.1, Units = m )
        float32 _pickupReach{ 1.0f };
        PROPERTY( Category = "Auto Hunt", DisplayName = "Manual Move Threshold", Tooltip = "A move axis beyond this returns control to the player", Min = 0.0, Max = 1.0 )
        float32 _manualMoveThreshold{ 0.2f };
        PROPERTY( RuntimeState )
        AutoHuntStopReason _stopReason{ AutoHuntStopReason::None };
        PROPERTY( Transient )
        float3 _anchor{};
        PROPERTY( Transient )
        GameObjectHandle _refusedPickup{};
        PROPERTY( RuntimeState )
        uint8 _bOn : 1;
        PROPERTY( Transient )
        uint8                  _bAnchored : 1;
        [[maybe_unused]] uint8 _reserved  : 6;
    };
} // namespace sw
