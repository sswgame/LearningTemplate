/**
 * @file PawnFloorPlacement.h
 * @brief 폰이 디딘 움직이는 바닥과 그 바닥 기준 자리입니다. 허브 폰(`HubPawnReplicationComponent`)과 사격장 몸(`ShooterNetPawnComponent`)이 자기 폰과 남의 폰 모습에 함께 쓴다.
 * @details 바닥 자세(허브는 회전, 사격장은 Y 둘레 각)와 번호를 정하는 법은 게임마다 달라 그 계산은 컴포넌트에 남는다. 감시 값 이름(`Hub.PawnFloor*` · `Shooter.Floor*`)도
 *          컴포넌트의 `FUNCTION( Watch )` 에 남고, 몸통만 이 형식을 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

namespace sw
{
    /**
     * @struct PawnFloorPlacement
     * @brief 디딘 바닥의 번호(0 이면 바닥 밖)와 그 바닥 기준 자리입니다. 번호가 0 이면 자리는 뜻이 없다.
     */
    struct PawnFloorPlacement
    {
        float3 _localPosition{};
        uint8  _number{ 0 };

        int32             getNumber() const { return static_cast<int32>( _number ); }
        optional<float32> findX() const { return _number != 0 ? optional<float32>( _localPosition._x ) : nullopt; }
        optional<float32> findZ() const { return _number != 0 ? optional<float32>( _localPosition._z ) : nullopt; }

        /** @brief 남의 폰 목록 @p listRemote(`_floor` 칸이 있는 항목)에서 바닥 위에 보이는 첫 항목의 자리입니다. 없으면 바닥 밖입니다. */
        template <typename TRemote>
        static PawnFloorPlacement findFirstRider( const vector<TRemote>& listRemote )
        {
            for ( const TRemote& remote : listRemote )
            {
                if ( remote._floor._number != 0 )
                    return remote._floor;
            }
            return PawnFloorPlacement{};
        }
    };
} // namespace sw
