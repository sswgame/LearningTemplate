/**
 * @file AreaSurvivalNetSession.h
 * @brief 구역 생존의 서버 권위 복제 — 명령 기록 복제(`CommandLogNetSession`)의 구역 생존 몫입니다.
 * @details 원격 자리는 호스트(생존자 0)를 뺀 모두다. 상대 팀의 첫 사람부터 팀을 돌아가며 앉힌다(혼자인 호스트의 동료는 마지막까지 봇이다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Game/Samples/Hub/MatchNet/CommandLogNetSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AreaSurvivalCatalog;

    /** @brief 명령(`SurvivalCommand`)의 넷 본문입니다. 장비 id(`Craft` · `Equip` · `Use`)는 카탈로그 장비 목록 번호 + 1 로 싣고, 없으면 0 입니다. */
    REFLECT()
    struct SurvivalCommandBody
    {
        REFLECT_BODY();
        PROPERTY()
        SurvivalCommandType _type{ SurvivalCommandType::Move };
        PROPERTY()
        int32 _survivor{ 0 };
        PROPERTY()
        int32 _value{ 0 };
        PROPERTY()
        float2 _point{};
        PROPERTY()
        uint32 _gearCode{ 0 };
        PROPERTY()
        uint32 _step{ 0 };
    };

    /** @brief 구역 생존의 명령 본문 · 자리 · 봇 · 로그입니다. */
    REFLECT( DevReflect )
    struct AreaSurvivalNetTraits
    {
        REFLECT_BODY( DevReflect );
        using Command = SurvivalCommand;
        using Body    = SurvivalCommandBody;
        using Catalog = AreaSurvivalCatalog;
        using Match   = AreaSurvivalMatch;

        static SurvivalCommandBody makeBody( const AreaSurvivalCatalog& catalog, const SurvivalCommand& command );
        /** @brief 받은 본문을 명령으로 바꿉니다. 장비 번호가 목록 밖이거나, 장비를 쓰지 않는 종류에 번호가 실렸으면 false 입니다. */
        [[nodiscard]] static bool tryFromBody( const AreaSurvivalCatalog& catalog, const SurvivalCommandBody& body, SurvivalCommand& outCommand );
        static int32              findSeat( const AreaSurvivalCatalog& catalog, int32 order );
        static int32              countSlots( const AreaSurvivalCatalog& catalog );
        static int32              getSlot( const SurvivalCommand& command ) { return command._survivor; }
        static void               setSlot( SurvivalCommand& command, int32 survivor ) { command._survivor = survivor; }
        static bool               isBotCommand( const SurvivalCommand& command ) { return command._type == SurvivalCommandType::SetBot; }
        static bool               isBot( const AreaSurvivalMatch& match, int32 survivor );
        /** @brief 화면이 후보를 차례로 내고 첫 true 에서 멈추는 명령(상자 열기 · 만들기 · 먹기)입니다. */
        static bool isCandidateCommand( const SurvivalCommand& command )
        {
            const bool bMake = command._type == SurvivalCommandType::Craft || command._type == SurvivalCommandType::Use;
            return bMake || command._type == SurvivalCommandType::Open;
        }
        static SurvivalCommand makeBotCommand( int32 survivor, bool bBot );
        static bool            isEnded( const AreaSurvivalMatch& match ) { return match.isEnded(); }
        static void            reportSeated( int32 connectionID, int32 survivor );
        static void            reportPeerLeft( int32 connectionID );
        static void            reportDesync( uint32 step );

    private:
        /** @brief @p order 번째(0 부터)로 온 원격 연결이 앉는 생존자 번호입니다. 자리가 없으면 `constant::invalid_index::kInt32` 입니다. */
        FUNCTION( TestCallable )
        static int32 findSeatSurvivor( int32 order, int32 teamCount, int32 teamSize );
    };

    using AreaSurvivalNetSession = CommandLogNetSession<AreaSurvivalNetTraits>;
} // namespace sw
