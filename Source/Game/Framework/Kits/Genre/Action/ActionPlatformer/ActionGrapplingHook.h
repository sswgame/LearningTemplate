/**
 * @file ActionGrapplingHook.h
 * @brief 사슬 팔로 적 · 적 탄을 걸어 끌어오고 던지는 상태와, 조준 중 시간 감속의 남은 양입니다(산나비의 사슬 팔). 벽 · 갈고리 지점에 거는 것은 `ActionPlatformerMotor` 가 한다.
 * @details 대상의 자리와 피해는 디렉터(적 · 탄의 주인)가 옮긴다. 이 형식은 무엇을 쥐었고 어디에 있는지만 안다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 사슬이 쥔 것입니다. */
    ENUM()
    enum class ActionGrapplingHookTarget : uint8
    {
        None = 0,
        Enemy,
        Shot,
    };

    /** @brief 사슬의 상태입니다. */
    REFLECT()
    class SW_KIT_API ActionGrapplingHook
    {
    public:
        /** @brief 던져진 적의 한 틱입니다. */
        struct ThrowStep
        {
            float2          _position{};      ///< 이번 틱 뒤의 자리
            optional<int32> _hitIndex{};      ///< 부딪힌 다른 적(받은 목록의 번호)
            bool            _bEnded{ false }; ///< 부딪힘 · 벽 · 거리로 날기가 끝났다
        };

        REFLECT_BODY();

        ActionGrapplingHook();

        /**
         * @brief @p origin 에서 겨눈 방향(@p aim, 길이 1) @p range 안, 겨눈 줄에서 옆으로 @p width 안의 가장 가까운 자리 번호입니다. 없으면 값이 없습니다.
         *        바로 옆(겨눈 쪽으로 나아간 거리 0)은 `Bolt` 주문만 눈앞으로 치고 갈고리는 치지 않습니다(@p bIncludeBeside).
         */
        [[nodiscard]] static optional<int32> findTarget( const float2& origin, const float2& aim, float32 range, float32 width, bool bIncludeBeside, const vector<float2>& listPosition );
        /** @brief @p offset 을 겨눈 방향 @p aim(길이 1)으로 나아간 거리(x)와 겨눈 줄에서 옆으로 벗어난 거리(y, 0 이상)로 나눕니다. */
        [[nodiscard]] static float2 toAimSpace( const float2& offset, const float2& aim );

        /** @brief 건 적에게 돌진할 때 서는 자리입니다(적 앞 `holdDistance` 의 절반). */
        [[nodiscard]] static float2 computeDashPosition( const float2& target, int32 facing, const ActionGrapplingHookDef& def );

        /**
         * @brief 던져진 적을 @p step 만큼 옮깁니다. 다른 적(@p listOther, 지름 안)에 닿으면 그 자리에서, 벽이거나 남은 거리 @p leftRange 를 다 쓰면 끝납니다.
         */
        [[nodiscard]] static ThrowStep stepThrow( const float2& position, float32 step, float32 leftRange, float32 radius, const vector<float2>& listOther, const PlatformTileMap& map );

        /** @brief 적 @p enemyIndex 를 겁니다(그 자리에서 끌어오기 시작). */
        void attachEnemy( int32 enemyIndex, const float2& position );
        /** @brief 탄을 겁니다. 탄은 부르는 쪽이 시뮬레이션에서 빼고, 던질 때 @p damage 로 다시 쏜다. */
        void attachShot( const float2& position, float32 damage );
        /** @brief 쥔 것을 @p player 앞 `holdDistance` 자리로 `pullSpeed` 만큼 끌어옵니다. 다 끌려왔으면 true 입니다. */
        bool pull( const float2& player, int32 facing, const ActionGrapplingHookDef& def, float32 deltaTime );
        /** @brief 놓습니다. */
        void release();
        /**
         * @brief 조준 감속의 남은 양을 흘리고 이번 틱의 시간 배율을 냅니다. @p bAimActive 이고 남은 양이 있으면 `aimScale`, 아니면 1 입니다. 조준하지 않으면 남은 양이 `aimRecover` 로 찬다.
         */
        float32 updateAim( bool bAimActive, const ActionGrapplingHookDef& def, float32 deltaTime );
        /** @brief 판을 열 때 감속의 남은 양을 채우고 놓습니다. */
        void reset( const ActionGrapplingHookDef& def );

        ActionGrapplingHookTarget getTarget() const { return _target; }
        int32                     getEnemyIndex() const { return _enemyIndex; }
        const float2&             getPosition() const { return _position; }
        float32                   getShotDamage() const { return _shotDamage; }
        float32                   getAimLeft() const { return _aimLeft; }

    private:
        PROPERTY( RuntimeState )
        float2 _position{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _shotDamage{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _aimLeft{ 0.0f }; ///< 감속할 수 있는 남은 시간(초)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _enemyIndex{ 0 };
        PROPERTY( RuntimeState )
        ActionGrapplingHookTarget _target{ ActionGrapplingHookTarget::None };
    };
} // namespace sw
