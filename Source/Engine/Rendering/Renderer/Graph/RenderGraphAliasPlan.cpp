#include "pch.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraphAliasPlan.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/UnionFind.h"

namespace sw
{
    void RenderGraphAliasPlan::joinLifetimes( vector<RenderGraphAliasCandidate>& candidates, const vector<RenderGraphAliasJoin>& joins )
    {
        const uint32 count = static_cast<uint32>( candidates.size() );
        UnionFind    joinSets( count );
        for ( const RenderGraphAliasJoin& join : joins )
        {
            joinSets.unite( join._source, join._target ); // 범위 밖이면 UnionFind 가 단언한다
        }
        // 뿌리마다 묶음 구간을 모은 뒤 모든 후보에 나눠 준다.
        vector<uint32> firstList( count, 0xFFFFFFFFu );
        vector<uint32> lastList( count, 0u );
        for ( uint32 index = 0; index < count; ++index )
        {
            const uint32 root = joinSets.findRoot( index );
            firstList[root]   = MathUtil::min( firstList[root], candidates[index]._firstLevel );
            lastList[root]    = MathUtil::max( lastList[root], candidates[index]._lastLevel );
        }
        for ( uint32 index = 0; index < count; ++index )
        {
            const uint32 root             = joinSets.findRoot( index );
            candidates[index]._firstLevel = firstList[root];
            candidates[index]._lastLevel  = lastList[root];
        }
    }

    RenderGraphAliasPlan RenderGraphAliasPlan::make( const vector<RenderGraphAliasCandidate>& candidates )
    {
        RenderGraphAliasPlan result;
        // 서술 키 · 첫 레벨 · 목록 순으로 본다 — 같은 키 안에서 먼저 시작하는 후보가 칸을 먼저 연다.
        vector<size_t> orders( candidates.size() );
        for ( size_t index = 0; index < orders.size(); ++index )
        {
            orders[index] = index;
        }
        VectorUtil::sort<SortStability::Stable>( orders, [&candidates]( size_t left, size_t right )
        {
            const RenderGraphAliasCandidate& a = candidates[left];
            const RenderGraphAliasCandidate& b = candidates[right];
            if ( a._descKey != b._descKey )
                return a._descKey < b._descKey;
            return a._firstLevel < b._firstLevel;
        } );

        /** @brief 텍스처 하나(칸)입니다 — 주인 이름과 지금까지 그 칸을 쓴 마지막 레벨. */
        struct Slot
        {
            hashed_string _owner;
            uint64        _descKey;
            uint32        _firstLevel;
            uint32        _lastLevel;
            uint8         _bPlaceable;
            uint32        _attachmentIndex;
        };
        vector<Slot> slots;
        for ( size_t orderIndex : orders )
        {
            const RenderGraphAliasCandidate& candidate = candidates[orderIndex];
            // 엄격히 앞 레벨에서 끝난 칸만 — 같은 레벨은 병렬로 기록되어 GPU 에서 겹칠 수 있다.
            Slot* pReuse = VectorUtil::findIf( slots, [&candidate]( const Slot& slot )
            { return slot._descKey == candidate._descKey && slot._lastLevel < candidate._firstLevel; } );
            if ( pReuse == nullptr )
            {
                slots.push_back( Slot{ candidate._name, candidate._descKey, candidate._firstLevel, candidate._lastLevel, candidate._bPlaceable, candidate._attachmentIndex } );
                continue;
            }
            result._aliasToOwner[candidate._name] = pReuse->_owner;
            pReuse->_lastLevel                    = candidate._lastLevel;
            pReuse->_bPlaceable                   = pReuse->_bPlaceable != 0 && candidate._bPlaceable != 0 ? 1 : 0;
        }
        result._ownerCount = static_cast<uint32>( slots.size() );
        for ( const Slot& slot : slots )
        {
            if ( slot._bPlaceable != 0 )
                result._placeables.push_back( RenderGraphAliasCandidate{ slot._owner, slot._descKey, slot._firstLevel, slot._lastLevel, 1, slot._attachmentIndex } );
        }
        return result;
    }
} // namespace sw
