/**
 * @file SeaCrewRoster.h
 * @brief 항해의 호스트가 보는 원격 선원 명단입니다 — 선원마다 잡은 축과 그 조작을 어디까지 치렀는지를 듭니다.
 * @details 갑판의 사람과 키는 하나라, 축을 잡은 선원 가운데 먼저 온 사람의 것을 쓴다. 먼저 온 사람이 축을 놓거나 떠나면 다음 사람의 것이 이어진다.
 *          씬 오브젝트를 모르므로 디렉터(`SeaVoyageGameModeComponent`) 없이 테스트한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"

namespace sw
{
    /** @class SeaCrewRoster @brief 조작을 보낸 원격 선원들입니다(온 차례). 게임 스레드에서 씁니다. */
    class SeaCrewRoster
    {
    public:
        void clear() { _listSeat.clear(); }

        /** @brief 선원 @p crewID(부른 쪽이 정한 번호, 허브는 연결 번호)의 축과 예측 틱을 받습니다. 처음 보는 번호면 명단 끝에 넣습니다. 축은 다음 입력까지 유지합니다. */
        void receiveInput( int32 crewID, const SeaCrewInput& input )
        {
            Seat* pSeat = VectorUtil::findBy<&Seat::_crewID>( _listSeat, crewID );
            if ( pSeat == nullptr )
            {
                _listSeat.push_back( Seat{} );
                pSeat          = &_listSeat.back();
                pSeat->_crewID = crewID;
            }
            pSeat->_walk = input.computeWalk();
            pSeat->_helm = SeaCrewInput::clampStick( input.getHelm() );
            pSeat->_ack.receive( input._tick );
        }
        /** @brief 떠난 선원의 축을 놓습니다. 남은 선원의 것은 그대로입니다. */
        void release( int32 crewID ) { (void)VectorUtil::removeSingleBy<&Seat::_crewID>( _listSeat, crewID ); }
        /** @brief 걸린 조작으로 판이 @p frameTime 만큼 흘렀습니다. */
        void advance( GameSeconds frameTime )
        {
            for ( Seat& seat : _listSeat )
            {
                seat._ack.advance( frameTime );
            }
        }

        /** @brief 걷기를 잡은 첫 선원의 걷기입니다. 없으면 0 입니다. */
        float2 computeWalk() const
        {
            const Seat* const pWalking = findWalking();
            return pWalking != nullptr ? pWalking->_walk : float2{};
        }
        /** @brief 조타를 잡은 첫 선원의 조타입니다. 없으면 0 입니다. */
        float2 computeHelm() const
        {
            for ( const Seat& seat : _listSeat )
            {
                if ( SeaCrewInput::isStickHeld( seat._helm ) )
                    return seat._helm;
            }
            return float2{};
        }
        /** @brief 선원 @p crewID 의 조작이 치른 예측 틱(`NetInputAck::computeTick`)입니다. 조작을 받지 않았으면 0 입니다. */
        uint32 computeInputAck( int32 crewID ) const
        {
            const Seat* const pSeat = VectorUtil::findBy<&Seat::_crewID>( _listSeat, crewID );
            return pSeat != nullptr ? pSeat->_ack.computeTick() : 0u;
        }
        /** @brief 선원 @p crewID 가 아닌 선원의 걷기가 플레이어를 움직이면 true 입니다. */
        bool isOtherWalking( int32 crewID ) const
        {
            const Seat* const pWalking = findWalking();
            return pWalking != nullptr && pWalking->_crewID != crewID;
        }

    private:
        struct Seat
        {
            int32       _crewID{ 0 };
            float2      _walk{};
            float2      _helm{};
            NetInputAck _ack{};
        };

        const Seat* findWalking() const
        {
            for ( const Seat& seat : _listSeat )
            {
                if ( SeaCrewInput::isStickHeld( seat._walk ) )
                    return &seat;
            }
            return nullptr;
        }

    private:
        vector<Seat> _listSeat{};
    };
} // namespace sw
