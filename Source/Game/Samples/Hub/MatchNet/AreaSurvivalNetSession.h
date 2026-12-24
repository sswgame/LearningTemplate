/**
 * @file AreaSurvivalNetSession.h
 * @brief 구역 생존의 서버 권위 복제 — 명령 기록 복제(`CommandLogNetSession`)의 구역 생존 몫입니다.
 * @details 원격 자리는 호스트(생존자 0)를 뺀 모두다. 상대 팀의 첫 사람부터 팀을 돌아가며 앉힌다(혼자인 호스트의 동료는 마지막까지 봇이다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Game/Samples/Hub/MatchNet/CommandLogNetSession.h"

namespace sw
{
    class AreaSurvivalCatalog;
    class BitReader;
    class BitWriter;

    /** @brief 구역 생존의 명령 본문 · 자리 · 봇 · 로그입니다. */
    struct AreaSurvivalNetTraits
    {
        using Command = SurvivalCommand;
        using Catalog = AreaSurvivalCatalog;
        using Match   = AreaSurvivalMatch;

        /** @brief 명령 본문을 씁니다. 장비 id(`Craft` · `Equip` · `Use`)는 카탈로그 장비 목록 번호 + 1(없으면 0)입니다. */
        static void               writeCommand( BitWriter& writer, const AreaSurvivalCatalog& catalog, const SurvivalCommand& command );
        [[nodiscard]] static bool readCommand( BitReader& reader, const AreaSurvivalCatalog& catalog, SurvivalCommand& outCommand );
        /** @brief @p order 번째(0 부터)로 온 원격 연결이 앉는 생존자 번호입니다. 자리가 없으면 `constant::invalid_index::kInt32` 입니다. */
        static int32 findSeatSurvivor( int32 order, int32 teamCount, int32 teamSize );
        static int32 findSeat( const AreaSurvivalCatalog& catalog, int32 order );
        static int32 countSlots( const AreaSurvivalCatalog& catalog );
        static void  setSlot( SurvivalCommand& command, int32 survivor ) { command._survivor = survivor; }
        static bool  isBotCommand( const SurvivalCommand& command ) { return command._kind == SurvivalCommandKind::SetBot; }
        static bool  isBot( const AreaSurvivalMatch& match, int32 survivor );
        /** @brief 화면이 후보를 차례로 내고 첫 true 에서 멈추는 명령(상자 열기 · 만들기 · 먹기)입니다. */
        static bool isCandidateCommand( const SurvivalCommand& command )
        {
            const bool bMake = command._kind == SurvivalCommandKind::Craft || command._kind == SurvivalCommandKind::Use;
            return bMake || command._kind == SurvivalCommandKind::Open;
        }
        static SurvivalCommand makeBotCommand( int32 survivor, bool bBot );
        static bool            isEnded( const AreaSurvivalMatch& match ) { return match.isEnded(); }
        static void            reportHandlerTaken();
        static void            reportSeated( int32 connectionID, int32 survivor );
        static void            reportPeerLeft( int32 connectionID );
        static void            reportDesync( uint32 step );
    };

    using AreaSurvivalNetSession = CommandLogNetSession<AreaSurvivalNetTraits>;
} // namespace sw
