/**
 * @file LaneBattleNetSession.h
 * @brief 공격로 대전의 서버 권위 복제 — 명령 기록 복제(`CommandLogNetSession`)의 공격로 대전 몫입니다.
 * @details 원격 자리는 호스트(챔피언 0)를 뺀 모두다. 서버가 온 차례대로 두 팀을 번갈아 앉힌다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"
#include "Game/Samples/Hub/MatchNet/CommandLogNetSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 명령(`LaneCommand`)의 넷 본문입니다. 챔피언(`Draft`) · 아이템(`Buy` · `Sell`) id 는 카탈로그 목록 번호 + 1 로 싣고, 없으면 0 입니다. */
    REFLECT()
    struct LaneCommandBody
    {
        REFLECT_BODY();
        PROPERTY()
        LaneCommandType _type{ LaneCommandType::Move };
        PROPERTY()
        int32 _champion{ 0 };
        PROPERTY()
        int32 _slot{ 0 };
        PROPERTY()
        int32 _value{ 0 };
        PROPERTY()
        float2 _point{};
        PROPERTY()
        uint32 _idCode{ 0 };
        PROPERTY()
        uint32 _step{ 0 };
    };

    /** @brief 공격로 대전의 명령 본문 · 자리 · 봇 · 로그입니다. */
    REFLECT( DevReflect )
    struct LaneBattleNetTraits
    {
        REFLECT_BODY( DevReflect );
        using Command = LaneCommand;
        using Body    = LaneCommandBody;
        using Catalog = LaneBattleCatalog;
        using Match   = LaneBattleMatch;

        static LaneCommandBody makeBody( const LaneBattleCatalog& catalog, const LaneCommand& command );
        /** @brief 받은 본문을 명령으로 바꿉니다. id 번호가 목록 밖이거나, id 를 쓰지 않는 종류에 번호가 실렸으면 false 입니다. */
        [[nodiscard]] static bool tryFromBody( const LaneBattleCatalog& catalog, const LaneCommandBody& body, LaneCommand& outCommand );
        static int32              findSeat( const LaneBattleCatalog& catalog, int32 order );
        static int32              countSlots( const LaneBattleCatalog& catalog );
        static int32              getSlot( const LaneCommand& command ) { return command._champion; }
        static void               setSlot( LaneCommand& command, int32 champion ) { command._champion = champion; }
        static bool               isBotCommand( const LaneCommand& command ) { return command._type == LaneCommandType::SetBot; }
        /** @brief 화면이 후보를 차례로 내고 첫 true 에서 멈추는 명령(챔피언 고르기 · 아이템 사기)입니다. */
        static bool        isCandidateCommand( const LaneCommand& command ) { return command._type == LaneCommandType::Draft || command._type == LaneCommandType::Buy; }
        static bool        isBot( const LaneBattleMatch& match, int32 champion );
        static LaneCommand makeBotCommand( int32 champion, bool bBot );
        static bool        isEnded( const LaneBattleMatch& match ) { return match.getPhase() == LanePhase::Ended; }
        static void        reportSeated( int32 connectionID, int32 champion );
        static void        reportPeerLeft( int32 connectionID );
        static void        reportDesync( uint32 step );

    private:
        /** @brief @p order 번째(0 부터)로 온 원격 연결이 앉는 챔피언 번호입니다. 자리가 없으면 `kNoLaneIndex` 입니다. */
        FUNCTION( TestCallable )
        static int32 findSeatChampion( int32 order, int32 teamSize );
    };

    using LaneBattleNetSession = CommandLogNetSession<LaneBattleNetTraits>;
} // namespace sw
