#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/TeamBrain.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        /** @struct TeamBrainInternal @brief 가까운 사람을 고르는 조각입니다. */
        struct TeamBrainInternal
        {
            /** @brief 아직 맡은 일이 없는 선수의 표시입니다. `assignOrders` 안에서만 쓰고 답에는 남지 않는다. */
            static constexpr FieldOrderType kNoOrder = FieldOrderType::Count;

            /** @brief 맡은 일이 없는 선수 가운데 @p target 에 가장 가까운 한 명입니다. 거리가 같으면 앞 번호다. */
            static optional<int32> findNearestFree( const TeamBrain& brain, const vector<FieldOrder>& listOrder, const float3& target )
            {
                optional<int32> nearest;
                float32         nearestDistance = MathUtil::kMaxFloat;
                for ( int32 player = 0; player < static_cast<int32>( listOrder.size() ); ++player )
                {
                    const float32 distance = float3::getHorizontalDistanceSquared( brain._listTeammate[player], target );
                    if ( listOrder[player]._type != kNoOrder || distance >= nearestDistance )
                        continue;
                    nearest         = player;
                    nearestDistance = distance;
                }
                return nearest;
            }
        };
    } // namespace

    void TeamBrain::assignOrders( vector<FieldOrder>& outListOrder ) const
    {
        outListOrder.clear();
        for ( const float3& position : _listTeammate )
        {
            FieldOrder order;
            order._target = position;
            order._type   = TeamBrainInternal::kNoOrder;
            outListOrder.push_back( order );
        }
        if ( _carrier.has_value() )
            outListOrder[*_carrier]._type = FieldOrderType::Carry;
        if ( _bBallLoose == SW_TRUE )
        {
            const optional<int32> chasing = TeamBrainInternal::findNearestFree( *this, outListOrder, _ball );
            if ( chasing.has_value() )
            {
                outListOrder[*chasing]._type   = FieldOrderType::Chase;
                outListOrder[*chasing]._target = _ball;
            }
        }

        const vector_reference<const float3> listTarget = _bAttacking == SW_TRUE ? _listSpot : _listOpponent;
        for ( int32 index = 0; index < static_cast<int32>( listTarget.size() ); ++index )
        {
            const float3&         target = listTarget[index];
            const optional<int32> player = TeamBrainInternal::findNearestFree( *this, outListOrder, target );
            if ( player.has_value() == false )
                break;
            FieldOrder& order = outListOrder[*player];
            if ( _bAttacking == SW_TRUE )
            {
                order._type   = FieldOrderType::Support;
                order._target = target;
                continue;
            }
            order._type     = FieldOrderType::Mark;
            order._opponent = index;
            order._target   = float3::moveToward( target, _goal, _markDistance );
        }
        for ( FieldOrder& order : outListOrder )
        {
            if ( order._type == TeamBrainInternal::kNoOrder )
                order._type = FieldOrderType::Support;
        }
    }
} // namespace sw
