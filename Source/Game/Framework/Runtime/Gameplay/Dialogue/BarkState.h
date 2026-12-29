/**
 * @file BarkState.h
 * @brief 상황 대사(동행의 귀띔 · 적끼리의 외침)를 고르는 규칙입니다. 대화창이 아닌 한 줄 외침이라 `DialogueRunnerComponent` 를 쓰지 않습니다.
 * @details 라스트 오브 어스의 상황 대사(barks)처럼 사건 이름으로 줄을 찾고, 줄마다 재사용 대기가 있으며, 말하는 중에는 더 높은 우선순위만 끊고 들어옵니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 대사 한 줄(데이터)입니다. */
    REFLECT()
    struct SW_GAME_API BarkLineDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _event{}; ///< 이 줄이 반응하는 사건
        PROPERTY( Meta = "Localizable" )
        hashed_string _speaker{};
        PROPERTY( Meta = "Localizable" )
        hashed_string _lineID{}; ///< 자막 · 음성을 찾는 id(자막이 그대로 현지화 키로 푼다)
        PROPERTY()
        int32 _priority{ 0 };
        PROPERTY( Units = s )
        Duration _cooldown{ Duration::fromSeconds( 8 ) };
        PROPERTY( Units = s )
        Duration _length{ Duration::fromSeconds( 2 ) };
    };

    /** @brief 액션 어드벤처의 싸움 · 탐험이 내는 대사 사건 이름(`BarkLineDef::_event`)입니다. */
    struct ActionBarkEvent
    {
        static constexpr utf8 kEnemyAlert[]   = "enemy_alert";   ///< 적이 플레이어를 알아챘다
        static constexpr utf8 kEnemyBody[]    = "enemy_body";    ///< 적이 쓰러진 동료를 봤다
        static constexpr utf8 kEnemyCall[]    = "enemy_call";    ///< 동료가 부른 적이 깼다
        static constexpr utf8 kEnraged[]      = "enraged";       ///< 플레이어가 분노를 켰다
        static constexpr utf8 kFinisher[]     = "finisher";      ///< 처형했다
        static constexpr utf8 kAssist[]       = "assist";        ///< 동행이 적을 붙잡았다
        static constexpr utf8 kPerfectCatch[] = "perfect_catch"; ///< 돌아온 무기를 때맞춰 받았다
        static constexpr utf8 kPuzzleSolved[] = "puzzle_solved"; ///< 동행이 장치를 풀었다
        static constexpr utf8 kCollectible[]  = "collectible";   ///< 수집품을 주웠다
    };

    /** @class BarkState @brief 지금 말하는 줄과 줄마다의 재사용 대기입니다. 줄 표는 부르는 쪽이 든다. */
    class SW_GAME_API BarkState
    {
    public:
        BarkState();

        /**
         * @brief 줄 표 @p listLine 과 부르는 쪽이 내는 사건 @p listEvent 가 서로 맞는지 봅니다. 줄이 없는 사건과 아무도 내지 않는 사건의 줄마다 오류를 남기고 false 입니다.
         * @details 게임을 시작할 때 부른다. `request` 의 nullptr 는 재사용 대기와 구분되지 않아 틀린 이름을 알리지 못한다.
         */
        [[nodiscard]] static bool validateEvents( const vector<BarkLineDef>& listLine, vector_reference<const utf8* const> listEvent, const utf8* pOwnerName );
        /**
         * @brief 사건 @p eventName 에 맞는 줄을 말합니다. 대기 중이 아닌 줄 가운데 우선순위가 가장 높고, 같으면 가장 오래 쉰 줄입니다.
         * @return 말한 줄. 맞는 줄이 없거나 지금 말하는 줄이 같거나 높은 우선순위면 nullptr 입니다.
         */
        const BarkLineDef* request( const vector<BarkLineDef>& listLine, const hashed_string& eventName );
        void               advance( GameSeconds deltaTime );
        /** @brief 지금 말하는 줄의 id 입니다. 조용하면 빈 이름입니다. */
        hashed_string getSpeakingLineID() const { return _busy.isActive() ? _speakingLineID : hashed_string{}; }

    private:
        struct LineRecord
        {
            hashed_string _lineID{};
            Countdown     _cooldown{};
            uint32        _order{ 0 }; ///< 몇 번째로 말했는지(작을수록 오래 쉬었다)
        };

        const LineRecord* findRecord( const hashed_string& lineID ) const;

    private:
        vector<LineRecord> _listRecord;
        hashed_string      _speakingLineID;
        Countdown          _busy;
        int32              _speakingPriority;
        uint32             _count;
    };
} // namespace sw
