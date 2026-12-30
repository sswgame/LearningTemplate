/**
 * @file RemoteSeatTable.h
 * @brief 서버가 원격 연결에 맡긴 자리의 표입니다. 자리 세션(`SeatSessionServer`) · 판 상태 복제 · 명령 기록 복제가 함께 씁니다.
 * @details 연결은 온 차례대로 빈 자리 가운데 채울 순서가 가장 앞인 것을 맡는다. 호스트 몫의 자리는 순서에 넣지 않는다.
 *          연결마다 더 들고 있을 값(보낸 수 · 마지막 입력)은 `RemoteSeat` 를 물려받은 형식의 칸으로 둔다 — 연결 · 자리 목록을 옆에 또 만들지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief 원격 연결 하나와 그 자리입니다. 자리가 다 찼을 때 온 연결은 `kNoSeat` 입니다(구경). */
    struct RemoteSeat
    {
        static constexpr int32 kNoSeat = constant::InvalidIndex::kInt32;

        int32 _connection{ 0 };
        int32 _seat{ kNoSeat };
    };

    /**
     * @class RemoteSeatTable
     * @brief 연결 → 자리 표입니다. 게임 스레드에서 씁니다.
     * @tparam TSeat 연결마다 드는 값. `RemoteSeat` 이거나 그것을 물려받은 형식입니다
     */
    template <typename TSeat = RemoteSeat>
    class RemoteSeatTable
    {
        static_assert( std::is_base_of_v<RemoteSeat, TSeat>, "a seat record derives from RemoteSeat" );

    public:
        /** @brief 비우고 @p firstSeat 부터 @p endSeat 앞까지를 번호 순서로 채우게 합니다. */
        void initialize( int32 firstSeat, int32 endSeat )
        {
            vector<int32> listSeatOrder;
            for ( int32 seat = firstSeat; seat < endSeat; ++seat )
            {
                listSeatOrder.push_back( seat );
            }
            initialize( std::move( listSeatOrder ) );
        }
        /** @brief 비우고 @p listSeatOrder 의 차례로 채우게 합니다(팀을 번갈아 앉히는 판). */
        void initialize( vector<int32> listSeatOrder )
        {
            _listSeatOrder = std::move( listSeatOrder );
            _listSeat.clear();
        }
        /** @brief 앉은 연결을 모두 잊습니다. 채우는 순서는 그대로입니다. */
        void clear() { _listSeat.clear(); }

        /**
         * @brief @p connectionID 의 줄입니다. 없으면 만들고, 아직 자리가 없으면 빈 자리를 맡깁니다.
         * @details 다 찼으면 자리 없는 줄이고, 뒤에 다시 부르면 그 사이 난 자리를 맡는다. 돌려준 참조는 다음 `assign` · `release` 까지만 쓴다.
         */
        TSeat& assign( int32 connectionID )
        {
            TSeat& entry = VectorUtil::getOrCreateBy<&TSeat::_connection>( _listSeat, connectionID );
            if ( entry._seat != RemoteSeat::kNoSeat )
                return entry;
            for ( const int32 seat : _listSeatOrder )
            {
                if ( isSeated( seat ) )
                    continue;
                entry._seat = seat;
                SW_LOG_INFO_ID( "RemoteSeat.Taken", "[RemoteSeat] 연결 %# 가 자리 %# 를 맡았습니다", connectionID, seat );
                break;
            }
            return entry;
        }
        void release( int32 connectionID ) { (void)VectorUtil::removeSingleBy<&TSeat::_connection>( _listSeat, connectionID ); }

        /** @brief @p connectionID 의 줄입니다. 없으면 nullptr 입니다. */
        TSeat*       find( int32 connectionID ) { return VectorUtil::findBy<&TSeat::_connection>( _listSeat, connectionID ); }
        const TSeat* find( int32 connectionID ) const { return VectorUtil::findBy<&TSeat::_connection>( _listSeat, connectionID ); }
        /** @brief 자리 @p seat 에 앉은 연결의 줄입니다. 빈 자리이거나 `RemoteSeat::kNoSeat` 이면 nullptr 입니다. */
        TSeat* findBySeat( int32 seat )
        {
            return seat != RemoteSeat::kNoSeat ? VectorUtil::findBy<&TSeat::_seat>( _listSeat, seat ) : nullptr;
        }
        const TSeat* findBySeat( int32 seat ) const
        {
            return seat != RemoteSeat::kNoSeat ? VectorUtil::findBy<&TSeat::_seat>( _listSeat, seat ) : nullptr;
        }
        bool isSeated( int32 seat ) const { return findBySeat( seat ) != nullptr; }

        /** @brief 온 차례대로의 줄 모두입니다. 자리 없는 연결도 든다. */
        vector<TSeat>&       getMutableAll() { return _listSeat; }
        const vector<TSeat>& getAll() const { return _listSeat; }

    private:
        vector<TSeat> _listSeat{};
        vector<int32> _listSeatOrder{}; ///< 채우는 순서. 여기에 없는 자리(호스트)는 맡기지 않는다
    };
} // namespace sw
