/**
 * @file ServerRegistration.h
 * @brief 이 서버 프로세스를 등록합니다. 하트비트 주기마다(상태나 부하가 바뀌면 바로) 기록(시한)과 종류 색인을 다시 쓰고, 정상 종료 때 지웁니다.
 * @details 서비스 스레드 하나(라우터와 같은 스레드)에서 쓴다. 쓰기의 답은 보지 않는다. 놓친 쓰기는 다음 하트비트가 메운다.
 *          프로세스가 죽으면 기록은 시한(`kRecordTTL`) 뒤 사라지고 색인의 낡은 멤버는 읽는 쪽(`ServerDirectoryReader`)이 지운다.
 *          오케스트레이터(Agones, 쿠버네티스) 없이 두 플랫폼에서 도는 "서버가 스스로 보내는 하트비트" 구조다. 오케스트레이터를 연결하면 등록만 그쪽 상태로 바꾼다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"

namespace sw
{
    class CacheStoreRouter;

    /**
     * @class ServerRegistration
     * @brief 서버 하나의 등록입니다.
     */
    class SW_GAME_API ServerRegistration
    {
    public:
        static constexpr Duration kHeartbeatPeriod = Duration::fromSeconds( 5 );
        static constexpr Duration kRecordTTL       = Duration::fromSeconds( 15 ); ///< 하트비트 셋을 놓치면 사라진다

        ServerRegistration();

        /** @brief 종류 · 지역 이름이 규칙 밖이거나 서버 id 가 0 이거나 주소가 길거나 게임 포트 수가 1 ~ `kMaxPortCount` 밖(또는 끝 포트가 65535 를 넘으면)이면 오류 로그와 함께 false 입니다. 첫 기록은 다음 `update` 에. */
        [[nodiscard]] bool initialize( CacheStoreRouter* pRouter, const ServerDescriptor& descriptor );
        /** @brief 기록과 색인을 지웁니다. 정상 종료 때 불러 다른 서버의 목록에서 바로 사라지게 합니다. */
        void shutdown();

        /** @brief 하트비트 주기가 됐거나 상태 · 부하가 바뀌었으면 다시 씁니다. */
        void update( UnixMilliseconds now );

        void setState( ServerState state );
        void setLoad( int32 load );
        /** @brief 정원을 바꿉니다(게임 서버가 씬을 연 뒤 자리 수를 정하는 매치 서버 — Agones SDK `SetPlayerCapacity` 와 같은 자리). */
        void setCapacity( int32 capacity );
        /**
         * @brief 예약된 좌석 @p seatCount 개가 들어와 부하(`setLoad`)에 잡혔음을 알립니다 — 서버 사이의 예약 셈에서 뺍니다. 예약 창(@p reservationTTL)이 지났으면 셈은 이미 없다.
         * @details 부하와 예약을 둘 다 세면 같은 사람이 두 번 자리를 차지한다. 부하를 올린 뒤 부른다.
         */
        void confirmSeats( int32 seatCount, Duration reservationTTL );

        const ServerStatus& getStatus() const { return _status; }
        /** @brief `initialize` 가 받아들였고 `shutdown` 이 아직 지우지 않았으면 true 입니다. 하트비트 · 부하 알림은 이때만 뜻이 있다. */
        bool isActive() const { return _pRouter != nullptr; }

    private:
        void writeRecord( UnixMilliseconds now );

    private:
        ServerStatus      _status;
        CacheStoreRouter* _pRouter;
        UnixMilliseconds  _lastWrittenMs;
        uint8             _bDirty;
    };
} // namespace sw
