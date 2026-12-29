/**
 * @file RemotePawnTable.h
 * @brief 클라이언트가 보는 남의 폰(시뮬레이티드 프록시) 모습 목록입니다. 프레임마다 보이는 복제 객체 id 를 받아 빠진 것을 거두고, 새로 보이는 것을 세웁니다.
 * @details 언리얼의 시뮬레이티드 프록시(서버 자리 사이를 보간해 그리는 남의 폰), Godot `MultiplayerSynchronizer` 의 보간 대상 목록과 같은 자리다.
 *          보간 · 바닥에 얹기 · 몸에 옮기기는 게임이 한다. 이 형식은 세우기 · 거두기 차례만 맡는다.
 *          항목의 수명은 받은 복제 id 목록(`retainVisible`)만 정한다. 언리얼 프록시가 채널이 닫혀야 사라지듯, 그 프레임의 표본 읽기 · 바닥 찾기가 실패해도
 *          몸을 지우지 않는다. 그 프레임에 자리를 정하지 않은 항목까지 거두면 자리 계산의 `continue` 하나가 몸을 지웠다 다시 세우고,
 *          두 클라이언트 시나리오는 그 한 프레임을 상대가 나간 것으로 읽는다(`hub_walk_south` 의 끝 대기).
 * @tparam TRemote `_netObjectID`(uint32) · `_object`(GameObjectHandle) 칸이 있는 게임의 항목 형식.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include <algorithm>

namespace sw
{
    template <typename TRemote>
    class RemotePawnTable
    {
    public:
        /**
         * @brief 이번 프레임에 보이는 복제 객체 id @p listVisibleNetObjectID 에 없는 항목을 @p destroy( const TRemote& ) 로 거두고 목록에서 뺍니다. 자리를 계산하기 전에 부릅니다.
         * @param listVisibleNetObjectID id 오름차순 목록입니다(`ReplicationClient::collectVisibleNetObjects` 가 스냅샷 차례로 준다). 다른 종류(자기 폰 · 말 · 기믹)의 id 가 섞여도 된다.
         */
        template <typename TDestroy>
        void retainVisible( const vector<uint32>& listVisibleNetObjectID, TDestroy&& destroy )
        {
            SW_ASSERT( std::is_sorted( listVisibleNetObjectID.begin(), listVisibleNetObjectID.end() ) );
            const auto isGone = [&listVisibleNetObjectID]( const TRemote& remote )
            { return std::binary_search( listVisibleNetObjectID.begin(), listVisibleNetObjectID.end(), remote._netObjectID ) == false; };
            for ( const TRemote& remote : _listRemote )
            {
                if ( isGone( remote ) )
                    destroy( remote );
            }
            VectorUtil::removeIf( _listRemote, isGone );
        }

        /**
         * @brief 복제 객체 @p netObjectID 의 항목을 돌려줍니다. 없으면 항목을 더하고 @p spawn( TRemote& ) 이 몸을 세웁니다.
         * @details 세우지 못해도 항목은 남는다. 프레임마다 다시 세우려 하지 않는다(오류는 세우는 쪽이 한 번 알린다).
         */
        template <typename TSpawn>
        TRemote& getOrCreate( uint32 netObjectID, TSpawn&& spawn )
        {
            auto found = VectorUtil::lowerBoundBy<&TRemote::_netObjectID>( _listRemote, netObjectID );
            if ( found == _listRemote.end() || found->_netObjectID != netObjectID )
            {
                found               = _listRemote.insert( found, TRemote{} );
                found->_netObjectID = netObjectID;
                spawn( *found );
            }
            return *found;
        }

        /** @brief 모든 항목을 @p destroy 로 거두고 비웁니다(역할을 놓을 때). */
        template <typename TDestroy>
        void clear( TDestroy&& destroy )
        {
            for ( const TRemote& remote : _listRemote )
            {
                destroy( remote );
            }
            _listRemote.clear();
        }

        /** @brief 항목은 복제 객체 id 오름차순입니다. */
        const vector<TRemote>& getEntries() const { return _listRemote; }
        size_t                 getCount() const { return _listRemote.size(); }

    private:
        vector<TRemote> _listRemote{};
    };
} // namespace sw
