/**
 * @file BattleRoyaleVehicle.h
 * @brief 판의 차 한 대입니다 — 좌석, 연료, 엔진 · 타이어 손상. 주행 성능은 게임 공통 부위 손상 규칙(`VehicleDamageSummary`)이 정합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;
    struct BattleRoyaleVehicleDef;

    /** @brief 차 한 대의 상태입니다. 좌석은 운전석(`_driver`) 하나와 승객석입니다. */
    REFLECT()
    struct SW_KIT_API BattleRoyaleVehicle
    {
        REFLECT_BODY();

        static constexpr int32 kTireCount = 4; ///< 0 · 1 왼쪽, 2 · 3 오른쪽

        PROPERTY()
        float2 _position{};
        PROPERTY()
        float32 _fuel{ 0.0f };
        PROPERTY()
        float32 _engineDamage{ 0.0f };
        PROPERTY()
        vector<float32> _listTireDamage{};
        PROPERTY()
        int32 _driver{ constant::invalid_index::kInt32 };
        PROPERTY()
        vector<int32> _listPassenger{};

        static BattleRoyaleVehicle makeAt( const BattleRoyaleVehicleDef& def, const float2& position );

        /** @brief @p person 이 탑니다(운전석이 비었으면 운전석). 자리가 없거나 이미 탔으면 false 입니다. */
        [[nodiscard]] bool board( int32 person, const BattleRoyaleVehicleDef& def );
        /** @brief 내립니다. 타고 있지 않았으면 false 입니다. */
        [[nodiscard]] bool leave( int32 person );
        /** @brief 운전석 ↔ 승객석을 바꿉니다. 운전석이 차 있는데 승객이 가려 하면 false 입니다. */
        [[nodiscard]] bool switchSeat( int32 person );
        bool               isOccupant( int32 person ) const;

        /** @brief 지금 낼 수 있는 속도입니다. 연료가 없거나 엔진이 부서졌으면 0 입니다. */
        float32 computeSpeed( const BattleRoyaleVehicleDef& def ) const;
        void    consumeFuel( const BattleRoyaleVehicleDef& def, float32 distance );
        void    addFuel( const BattleRoyaleVehicleDef& def, float32 amount );
        /** @brief 피해 하나를 엔진이나 타이어 하나(@p random 이 고른다)에 줍니다. */
        void applyHit( const BattleRoyaleVehicleDef& def, float32 amount, DeterministicRandom32& random );
        /** @brief 안전 구역 밖에서 시간이 지난 만큼 연료가 새고 부품이 상합니다. */
        void  applyZoneDamage( const BattleRoyaleVehicleDef& def, float32 deltaTime, DeterministicRandom32& random );
        int32 countBrokenTires( const BattleRoyaleVehicleDef& def ) const;

    private:
        friend struct BattleRoyaleVehicleTestAccess; ///< 테스트만 비공개 멤버를 본다

        int32 countOccupants() const { return static_cast<int32>( _listPassenger.size() ) + ( _driver >= 0 ? 1 : 0 ); }
    };
} // namespace sw
