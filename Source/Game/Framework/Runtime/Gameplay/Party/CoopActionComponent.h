/**
 * @file CoopActionComponent.h
 * @brief 여럿이 함께 해야 끝나는 동작(둘이 들기 · 열기 · 발판 · 협동 스킬)입니다. 자리(역할)는 데이터이고, 자리에 선 폰이 버튼을 누르고 있으면 채워집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbilityEffectDef;

    /**
     * @class CoopActionComponent
     * @brief 모든 자리가 `_holdTime` 동안 함께 채워지면 한 번 끝납니다. 끝나면 참여자에게 `_rewardEffect` 를 걸고 같은 오브젝트의 기믹 트리거에 신호를 넣습니다.
     * @details 규칙은 폰의 위치와 의도만 읽어 사람과 AI 를 구별하지 않는다. 빈 자리를 돕는 AI 조종자는 `claimRole` 로 자리를 맡고 플레이어와 같은 버튼을 누른다.
     *          돕는 쪽만으로는 시작되지 않는다(맡지 않은 폰이 한 자리를 채워야 맡을 수 있다).
     */
    REFLECT( Category = "Framework", DisplayName = "Coop Action", Tooltip = "Completes when every role spot is held by a different pawn at the same time" )
    class SW_GAME_API CoopActionComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CoopActionComponent );

        /** @brief 끝났는지를 코덱 상태 바이트로 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit CoopActionComponent( GameObject& owner );
        ~CoopActionComponent() override = default;

        void onTick( TickContext& context ) override;

        /**
         * @brief 돕는 폰 @p helper 가 갈 자리의 월드 위치입니다. 맡지 않은 폰이 시작해 두었고 빈 자리가 있을 때만 있습니다. 한 번 맡은 자리는 시작한 쪽이 놓을 때까지 그대로다.
         * @details 게임 스레드, 틱 밖(AI 감각).
         */
        optional<float3> claimRole( const GameObjectHandle& helper );

        /** @brief @p helper 가 맡은 자리를 내놓습니다(대기 명령 · 그만 돕기). */
        void releaseRole( const GameObjectHandle& helper );

        /** @brief 지금 채워진 자리 수입니다. */
        FUNCTION( Watch = "Coop.FilledRoles", Tooltip = "Role spots held right now" )
        int32 getFilledRoleCount() const;
        /** @brief 함께 하기가 끝났는지입니다. */
        FUNCTION( Watch = "Coop.Completed", Tooltip = "True once every role was held long enough" )
        bool isCompleted() const { return _bCompleted; }

        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

    private:
        /** @brief 자리 @p roleIndex 의 월드 위치입니다. 오브젝트에 씬 컴포넌트가 없으면 없음. */
        optional<float3> findRolePosition( size_t roleIndex ) const;
        /** @brief 맡지 않았고 @p excluded 도 아닌 폰이 채운 자리가 있는지입니다. */
        bool isStartedByOther( const GameObjectHandle& excluded ) const;
        /** @brief 채운 폰들에게 보상 효과를 걸고 신호를 넣습니다. */
        void complete();
        /** @brief 자리를 누가 채웠는지 다시 보고, 모두 채운 시간을 @p deltaTime 만큼 셉니다. 게임 스레드, 틱 밖. */
        void updateRoles( float32 deltaTime );

    private:
        PROPERTY( Category = "Coop", DisplayName = "Role Offsets", Tooltip = "One spot per role, offset from this object in world axes", Units = m )
        vector<float3> _listRole{};
        PROPERTY( Category = "Coop", DisplayName = "Button", Tooltip = "Pawn button a participant keeps held" )
        hashed_string _button{};
        PROPERTY( Category = "Coop", DisplayName = "Radius", Tooltip = "A pawn fills a role this close to its spot", Min = 0.1, Units = m )
        float32 _radius{ 1.2f };
        PROPERTY( Category = "Coop", DisplayName = "Hold Time", Tooltip = "Every role must stay filled this long", Min = 0.0, Units = s )
        Duration _holdTime{ Duration::fromSeconds( 1.0f ) };
        PROPERTY( Category = "Coop", DisplayName = "Reward Effect", Tooltip = "Effect applied to every participant on completion; empty for none" )
        CatalogKey<AbilityEffectDef> _rewardEffect{};
        PROPERTY( RuntimeState )
        bool _bCompleted{ false }; // NOLINT(sw-bool-flag): PROPERTY 가 주소를 쓴다

        PROPERTY( NoSave )
        vector<GameObjectHandle> _listOccupant{}; ///< 자리마다 지금 채운 폰(없으면 빈 핸들). 갱신마다 다시 적는다
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listClaim{}; ///< 자리마다 맡은 돕는 폰. 실행 핸들이라 저장하지 않고 AI 가 다시 맡는다
        PROPERTY( RuntimeState )
        float32 _heldSeconds{ 0.0f };
        PROPERTY( NoSave )
        float32 _pendingSeconds{ 0.0f }; ///< 틱에서 모아 틱 뒤에 쓰는 시간
    };
} // namespace sw
