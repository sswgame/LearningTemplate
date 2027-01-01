/**
 * @file FishingMatch.h
 * @brief 시간제 낚시 무게 대회 한 판의 규칙입니다. 던지기 → 입질 → 줄 장력 싸움 → 무게를 참가자마다 진행하고, 시간이 다하면 잡은 무게의 합으로 순위를 가립니다.
 * @details 조작은 버튼 하나다. 누르고 있다 떼면 던지고(세기 → 거리 → 깊이 띠), 입질 동안 누르면 걸리고, 걸린 뒤에는 누르는 동안 감는다.
 *          감으면 줄이 짧아지지만 장력이 오르고, 놓으면 장력이 내리지만 물고기가 달아난다. 장력이 1 이면 줄이 끊어지고, 느슨한 채 오래 두면 물고기가 바늘을 턴다.
 *          상대도 같은 버튼만 누른다(`updateBotHold`). 고정 걸음과 시드 난수를 쓰므로 같은 시드 · 같은 입력이면 같은 판이 나온다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/TimedReaction.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FishingCatalog;
    class ItemCatalog;
    struct FishingRivalDef;

    /** @brief 참가자가 하고 있는 일입니다. */
    ENUM()
    enum class FishingPhase : uint8
    {
        Idle = 0, ///< 줄을 거두었다
        Charging, ///< 던질 세기를 모은다
        Waiting,  ///< 줄이 물에 있다. 입질이면 `_bite` 가 열려 있다
        Fighting, ///< 물고기가 걸렸다
    };

    /** @brief `FishingEvent` 의 종류입니다. 사건별 소리 표(`EnumArray`)의 키입니다. */
    ENUM()
    enum class FishingEventType : uint8
    {
        Cast = 0,
        Bite,
        Missed, ///< 입질 전에 눌렀거나 입질을 놓쳤다
        Hooked,
        Landed,  ///< `_gram` 은 무게이다
        Snapped, ///< 줄이 끊어졌다
        Escaped, ///< 줄이 느슨해 바늘을 털었다
        Count,
    };

    /** @brief 판에서 일어난 일을 알리는 이벤트입니다. */
    struct FishingEvent
    {
        int32            _player{ 0 };
        int32            _gram{ 0 };
        FishingEventType _type{ FishingEventType::Cast };
    };

    /** @brief 참가자 한 명입니다. 점수(무게의 합)는 `MatchState` 의 팀이 듭니다. */
    REFLECT()
    struct FishingParticipant
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _fish{}; ///< 걸린 물고기의 아이템 id. 싸우는 동안만 있다
        PROPERTY( RuntimeState )
        TimedReaction _bite{};
        PROPERTY( RuntimeState )
        Countdown _recastTimer{}; ///< 다시 던질 수 있을 때까지
        PROPERTY( RuntimeState )
        Countdown _slackTimer{}; ///< 느슨한 줄에서 물고기가 바늘을 털 때까지. 줄이 팽팽하면 되감는다
        PROPERTY( RuntimeState )
        Countdown _staminaTimer{}; ///< 물고기가 지칠 때까지. 감는 동안만 흐른다
        PROPERTY( RuntimeState )
        Countdown _botReactionTimer{}; ///< 상대가 입질을 보고 누를 때까지
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _charge{ 0.0f }; ///< 세기를 모은 시간의 비율. 1 에서 가득 차고 2 에서 도로 빈다
        PROPERTY( RuntimeState, Min = 0.0, Max = 1.0 )
        float32 _botCastPower{ 0.0f }; ///< 상대가 이번에 노리는 세기
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _lineLength{ 0.0f }; ///< 감아야 할 줄(m)
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _tension{ 0.0f }; ///< 1 이면 끊어진다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _zone{ 0 }; ///< 줄이 놓인 깊이 띠
        PROPERTY( RuntimeState, Min = 0 )
        int32 _gram{ 0 }; ///< 걸린 물고기의 무게
        PROPERTY( RuntimeState, Min = 0 )
        int32 _catchCount{ 0 };
        PROPERTY( RuntimeState )
        FishingPhase _phase{ FishingPhase::Idle };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBot{ SW_FALSE }; ///< 켜졌으면 버튼을 상대의 규칙이 누른다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHeld{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bWasHeld{ SW_FALSE }; ///< 앞 걸음의 버튼. 눌린 순간을 가린다
    };

    /**
     * @class FishingMatch
     * @brief 사람 한 명(0 번)과 카탈로그의 상대들이 겨루는 한 판입니다.
     */
    REFLECT()
    class SW_KIT_API FishingMatch
    {
    public:
        REFLECT_BODY();

        FishingMatch();

        /**
         * @brief 판을 준비합니다. 카탈로그 둘은 빌려 쓰므로 판보다 오래 살아야 합니다.
         * @return 대회 날에 낚이는 물고기가 없거나, 낚이는 물고기에 `<FishFight>` 조각이 없으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool initialize( const FishingCatalog& catalog, const ItemCatalog& items, uint32 seed );
        void               start() { _match.start(); }

        /** @brief @p player 의 버튼을 사람이 누르게 하고 지금 눌렸는지 적습니다. 없는 번호면 아무것도 하지 않습니다. */
        void setInput( int32 player, bool bHeld );
        /** @brief @p player 의 버튼을 상대의 규칙에 맡깁니다. 0 번은 첫 상대처럼 누릅니다. */
        void setBot( int32 player );
        /** @brief 프레임 시간을 고정 걸음으로 나눠 진행합니다. 끝난 판은 흐르지 않습니다. */
        void update( GameSeconds frameTime );
        /** @brief 지난 꺼냄 뒤의 사건입니다. 다음 호출까지 유효합니다. */
        [[nodiscard]] const vector<FishingEvent>& takeEvents() { return _eventBuffer.takeAll(); }

        const MatchState& getMatch() const { return _match; }
        bool              isOver() const { return _match.getPhase() == MatchPhase::Ended; }
        /** @brief 참가자들입니다. 번호는 `MatchState` 의 팀 번호와 같고 0 번이 사람입니다. */
        const vector<FishingParticipant>& getParticipants() const { return _listParticipant; }
        /** @brief @p player 가 지금까지 잡은 무게(g)의 합입니다. */
        int32 getScore( int32 player ) const;
        /** @brief @p player 의 순위(1 부터)입니다. 무게가 같으면 같은 순위입니다. */
        int32 computePlacement( int32 player ) const;
        /** @brief @p player 가 모으고 있는 세기(0..1)입니다. */
        float32 getCastPower( int32 player ) const;

        /** @brief 참가자, 경기, 난수, 고정 걸음을 싣습니다. 카탈로그는 `initialize` 가 받은 것이라 싣지 않고, 알림은 읽을 때 비웁니다. */
        SW_DECLARE_STATE_IO();

    private:
        FUNCTION( TestCallable )
        void                   step();
        void                   updateParticipant( int32 player );
        void                   updateBotHold( int32 player );
        void                   updateWaiting( int32 player, bool bPressed );
        void                   updateFight( int32 player );
        void                   startCharge( int32 player );
        void                   castLine( int32 player );
        void                   hookFish( int32 player );
        void                   reelIn( int32 player, FishingEventType reason );
        const FishingRivalDef& getRivalDef( int32 player ) const;
        StepSeconds            getStep() const { return _timestep.getStep(); }

    private:
        PROPERTY( RuntimeState )
        vector<FishingParticipant> _listParticipant{};
        PROPERTY( NoSave )
        NotificationBuffer<FishingEvent> _eventBuffer;
        const FishingCatalog*            _pCatalog;     ///< 빌린 대회 데이터
        const ItemCatalog*               _pItemCatalog; ///< 빌린 물고기
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        FixedTimestep _timestep{};
        PROPERTY( RuntimeState )
        MatchState _match{};
    };
} // namespace sw
