/**
 * @file LaneBattleNetSession.h
 * @brief 공격로 대전의 서버 권위 복제 — 명령 기록 복제(`CommandLogNetSession`)의 공격로 대전 몫입니다.
 * @details 원격 자리는 호스트(챔피언 0)를 뺀 모두다. 서버가 온 차례대로 두 팀을 번갈아 앉힌다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"
#include "Game/Samples/Hub/MatchNet/CommandLogNetSession.h"

namespace sw
{
    class BitReader;
    class BitWriter;

    /** @brief 공격로 대전의 명령 본문 · 자리 · 봇 · 로그입니다. */
    struct LaneBattleNetTraits
    {
        using Command = LaneCommand;
        using Catalog = LaneBattleCatalog;
        using Match   = LaneBattleMatch;

        /** @brief 명령 본문을 씁니다. 아이템 · 챔피언 id 는 카탈로그 목록 번호 + 1(없으면 0)입니다. */
        static void               writeCommand( BitWriter& writer, const LaneBattleCatalog& catalog, const LaneCommand& command );
        [[nodiscard]] static bool readCommand( BitReader& reader, const LaneBattleCatalog& catalog, LaneCommand& outCommand );
        /** @brief @p order 번째(0 부터)로 온 원격 연결이 앉는 챔피언 번호입니다. 자리가 없으면 `kNoLaneIndex` 입니다. */
        static int32 findSeatChampion( int32 order, int32 teamSize );
        static int32 findSeat( const LaneBattleCatalog& catalog, int32 order );
        static int32 countSlots( const LaneBattleCatalog& catalog );
        static void  setSlot( LaneCommand& command, int32 champion ) { command._champion = champion; }
        static bool  isBotCommand( const LaneCommand& command ) { return command._kind == LaneCommandKind::SetBot; }
        /** @brief 화면이 후보를 차례로 내고 첫 true 에서 멈추는 명령(챔피언 고르기 · 아이템 사기)입니다. */
        static bool        isCandidateCommand( const LaneCommand& command ) { return command._kind == LaneCommandKind::Draft || command._kind == LaneCommandKind::Buy; }
        static bool        isBot( const LaneBattleMatch& match, int32 champion );
        static LaneCommand makeBotCommand( int32 champion, bool bBot );
        static bool        isEnded( const LaneBattleMatch& match ) { return match.getPhase() == LanePhase::Ended; }
        static void        reportHandlerTaken();
        static void        reportSeated( int32 connectionID, int32 champion );
        static void        reportPeerLeft( int32 connectionID );
        static void        reportDesync( uint32 step );
    };

    using LaneBattleNetSession = CommandLogNetSession<LaneBattleNetTraits>;
} // namespace sw
