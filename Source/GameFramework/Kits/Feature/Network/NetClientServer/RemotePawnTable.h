/**
 * @file RemotePawnTable.h
 * @brief 클라이언트가 보는 남의 폰(시뮬레이티드 프록시) 모습 목록입니다. 프레임마다 보이는 복제 객체를 받아 새로 보이는 것을 세우고, 사라진 것을 거둡니다.
 * @details 언리얼의 시뮬레이티드 프록시(서버 자리 사이를 보간해 그리는 남의 폰), Godot `MultiplayerSynchronizer` 의 보간 대상 목록과 같은 자리다.
 *          보간 · 바닥에 얹기 · 몸에 옮기기는 게임이 한다 — 이 형식은 "누가 보이는가" 의 표시와 세우기 · 거두기 차례만 맡는다.
 *          허브 폰과 사격장 몸이 같은 표시(`_bSeen`) · 찾기 · 지우기 고리를 따로 적었다.
 * @tparam TRemote `_netObjectID`(uint32) · `_object`(GameObjectHandle) · `_bSeen`(uint8) 칸이 있는 게임의 항목 형식.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    template <typename TRemote>
    class RemotePawnTable
    {
    public:
        /** @brief 이번 프레임의 표시를 지웁니다. 다음에 `acquire` 하지 않은 항목은 `endFrame` 이 거둡니다. */
        void beginFrame()
        {
            for ( TRemote& remote : _listRemote )
            {
                remote._bSeen = SW_FALSE;
            }
        }

        /**
         * @brief 복제 객체 @p netObjectID 의 항목을 이번 프레임에 보인 것으로 표시해 돌려줍니다. 처음 보이면 항목을 더하고 @p spawn( TRemote& ) 이 몸을 세웁니다.
         * @details 세우지 못해도 항목은 남는다 — 프레임마다 다시 세우려 하지 않는다(오류는 세우는 쪽이 한 번 알린다).
         */
        template <typename TSpawn>
        TRemote& acquire( uint32 netObjectID, TSpawn&& spawn )
        {
            TRemote* pRemote = VectorUtil::findBy<&TRemote::_netObjectID>( _listRemote, netObjectID );
            if ( pRemote == nullptr )
            {
                pRemote               = &_listRemote.emplace_back();
                pRemote->_netObjectID = netObjectID;
                spawn( *pRemote );
            }
            pRemote->_bSeen = SW_TRUE;
            return *pRemote;
        }

        /** @brief 이번 프레임에 보이지 않은 항목을 @p destroy( const TRemote& ) 로 거두고 목록에서 뺍니다. */
        template <typename TDestroy>
        void endFrame( TDestroy&& destroy )
        {
            for ( const TRemote& remote : _listRemote )
            {
                if ( remote._bSeen == SW_FALSE )
                    destroy( remote );
            }
            VectorUtil::removeIf( _listRemote, []( const TRemote& remote )
            { return remote._bSeen == SW_FALSE; } );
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

        const vector<TRemote>& getEntries() const { return _listRemote; }
        size_t                 getCount() const { return _listRemote.size(); }

    private:
        vector<TRemote> _listRemote{};
    };
} // namespace sw
