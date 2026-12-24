/**
 * @file SquadMemberState.h
 * @brief 분대원 위치 부활의 규칙입니다(배틀필드 분대 부활). 살아 있고 교전 중이 아닌 같은 분대원만 부활 지점이 됩니다. 씬을 모르는 값 셈입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 부활 판정에 보는 병사 하나입니다. */
    struct SquadMemberState
    {
        float3 _position{};
        int32  _team{ 0 };
        int32  _squad{ 0 };
        bool   _bAlive{ true };

        /** @brief @p member 의 수평 @p radius 안에 살아 있는 적이 있으면 교전 중입니다. */
        static bool isEngaged( const vector<SquadMemberState>& listSoldier, const SquadMemberState& member, float32 radius )
        {
            for ( const SquadMemberState& other : listSoldier )
            {
                if ( other._team == member._team || other._bAlive == false )
                    continue;
                float3 offset = other._position - member._position;
                offset._y     = 0.0f;
                if ( offset.getLength() <= radius )
                    return true;
            }
            return false;
        }

        /** @brief @p self 가 부활할 수 있는 분대원의 첨자를 @p outListIndex 에 담습니다. */
        static void collectSpawnCandidates( const vector<SquadMemberState>& listSoldier, int32 self, float32 engagedRadius, vector<int32>& outListIndex )
        {
            outListIndex.clear();
            const SquadMemberState& selfState = listSoldier[static_cast<size_t>( self )];
            for ( int32 index = 0; index < static_cast<int32>( listSoldier.size() ); ++index )
            {
                const SquadMemberState& other      = listSoldier[static_cast<size_t>( index )];
                const bool              bSameSquad = other._team == selfState._team && other._squad == selfState._squad;
                const bool              bStanding  = index != self && other._bAlive;
                const bool              bCandidate = bSameSquad && bStanding;
                if ( bCandidate && isEngaged( listSoldier, other, engagedRadius ) == false )
                    outListIndex.push_back( index );
            }
        }
    };
} // namespace sw
