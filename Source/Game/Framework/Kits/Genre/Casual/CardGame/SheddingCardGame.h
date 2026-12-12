/**
 * @file SheddingCardGame.h
 * @brief 셰딩 카드 게임을 구현합니다. 숫자, 스킵, 리버스, +2, 와일드, 와일드 +4 카드를 다루고, 낼 수 있는 카드 판정, 차례 방향, 셰딩 카드 게임 선언 누락 벌칙, +2 쌓기(설정)를 지원합니다.
 * @details 카드는 `Card::_suit` 가 색(`SheddingCardColor`)이고 `Card::_rank` 가 값(`SheddingCardValue`)이다. 덱은 108장이며, 색마다 0 이 한 장, 1..9 와 스킵, 리버스, +2 가 두 장씩,
 *          와일드와 와일드 +4 가 네 장씩이다. 카드를 뽑으면 차례가 넘어간다(뽑은 패를 바로 내는 규칙은 없다).
 *          한 장을 남기며 마지막 한 장을 선언하지 않은 사람은 다음 사람이 행동하기 전까지 다른 사람이 `callLastCard` 로 잡을 수 있고(벌칙 장수만큼 뽑는다),
 *          본인이 먼저 `callLastCard` 하면 늦은 선언으로 처리한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Hash/SecureUtil.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /** @brief 색입니다. */
    ENUM()
    enum class SheddingCardColor : uint8
    {
        Red = 0,
        Yellow,
        Green,
        Blue,
        Wild ///< 와일드 카드의 색이거나 "고르지 않음" 을 뜻한다
    };

    /** @brief 값입니다(0..9 는 숫자 그대로입니다). */
    enum class SheddingCardValue : uint8
    {
        Zero = 0,
        Nine = 9,
        Skip = 10,
        Reverse,
        DrawTwo,
        Wild,
        WildDrawFour
    };

    /**
     * @brief 규칙 설정입니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `SheddingCardGame::initialize*` 가 오류로 거절한다(`ConfigRangeUtil`). 인원 × 손패 + 1 이 덱(108장)을 넘는 짝도 거절한다.
     *          값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API SheddingCardRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 2, Max = 10 )
        int32 _playerCount{ 4 };
        PROPERTY( Min = 1 )
        int32 _handSize{ 7 };
        PROPERTY( Min = 0 )
        int32 _lastCardPenalty{ 2 };           ///< 마지막 한 장을 선언하지 않아 잡히면 뽑는 장수
        uint8 _bStackDrawTwo{ SW_FALSE };      ///< +2 위에 +2 를 쌓아 넘길 수 있다
        uint8 _bStackDrawFour{ SW_FALSE };     ///< 쌓인 벌칙 위에 +4 를 쌓아 넘길 수 있다
        uint8 _bStrictWildDrawFour{ SW_TRUE }; ///< 지금 색의 카드가 있으면 +4 를 낼 수 없다
    };
} // namespace sw

namespace sw
{
    /** @brief 행동의 종류입니다(`CardAction::_kind`). */
    enum class SheddingCardActionKind : uint8
    {
        Play = 0, ///< `_cardID` 는 낼 카드이고, 와일드이면 `_targetID` 가 고른 색이다. `_amount` 가 0 이 아니면 셰딩 카드 게임 선언이다
        Draw,
        CallLastCard
    };

    /** @brief 판에서 일어난 일을 알리는 이벤트입니다. */
    struct SheddingCardEvent
    {
        enum class Kind : uint8
        {
            Played = 0, ///< `_cardID` 가 낸 카드이다
            Drew,       ///< `_value` 는 뽑은 장수이다
            Skipped,
            Reversed,
            ColorChosen, ///< `_value` 는 SheddingCardColor 이다
            LastCardDeclared,
            LastCardPenalty, ///< `_player` 는 벌칙을 받은 사람이고 `_value` 는 장수이다
            Reshuffled,
            Won
        };
        optional<int32> _player{};
        int32           _value{ 0 };
        uint16          _cardID{ Card::kNoCard };
        Kind            _kind{ Kind::Played };
    };
} // namespace sw

namespace sw
{
    /** @brief 판의 시작 배치입니다(테스트와 리플레이용). */
    struct SheddingCardLayout
    {
        vector<CardPile>  _listHand{};
        CardPile          _drawPile{};    ///< 맨 위(끝)부터 뽑는다
        CardPile          _discardPile{}; ///< 맨 위가 지금 낼 기준이 된다
        int32             _firstPlayer{ 0 };
        SheddingCardColor _color{ SheddingCardColor::Red };
    };
} // namespace sw

namespace sw
{
    /**
     * @class SheddingCardGame
     * @brief 셰딩 카드 게임 한 판을 진행합니다. 결과가 결정적입니다. 뽑을 더미가 떨어지면 버린 더미를 같은 난수로 섞습니다.
     */
    REFLECT()
    class SW_KIT_API SheddingCardGame
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kDeckCardCount = 108;

        SheddingCardGame();

        /**
         * @brief 108장을 @p seed 로 섞어 한 장씩 돌려 나누고, 와일드가 아닌 첫 장을 뒤집습니다(첫 장의 효과는 적용하지 않습니다).
         * @return 설정이 범위 안이면 true 입니다. 밖이면 오류를 남기고 false 이며 상태를 바꾸지 않습니다.
         */
        [[nodiscard]] bool initialize( const SheddingCardRules& settings, uint32 seed );
        /**
         * @brief `initialize` 와 같되 나눌 때 · 다시 섞을 때 비밀 키 @p shuffleKey 로 섞습니다(`CardPile::shuffleSecret`). 같은 키 · 판 번호 @p dealID 면 같은 판입니다.
         * @details 패를 숨기는 온라인 판의 서버가 쓴다. 키는 상태 바이트에 싣지 않는다. 이 판의 상태는 같은 키로 이 함수를 부른 판만 읽는다(`readState` 가 키 없는 판을 거절한다).
         */
        [[nodiscard]] bool initializeSecret( const SheddingCardRules& settings, const SipHashKey& shuffleKey, uint64 dealID );
        /** @brief 정해진 배치로 시작합니다. 설정이 범위 밖이거나 손패 수가 인원과 다르거나 첫 차례가 인원 밖이면 오류를 남기고 false 이며 상태를 바꾸지 않습니다. */
        [[nodiscard]] bool initializeFromLayout( const SheddingCardRules& settings, const SheddingCardLayout& layout, uint32 seed = GameRandom::kDefaultSeed );

        /** @brief 차례인 @p player 가 낼 수 있는 패 @p cardID 를 냅니다. 와일드는 @p chosenColor 가 네 색 중 하나여야 합니다. */
        [[nodiscard]] bool playCard( int32 player, uint16 cardID, SheddingCardColor chosenColor = SheddingCardColor::Wild, bool bDeclareLastCard = false );
        /** @brief 차례인 @p player 가 카드를 뽑습니다. 쌓인 벌칙이 있으면 그만큼, 없으면 한 장을 뽑으며, 차례가 넘어갑니다. */
        [[nodiscard]] bool drawCard( int32 player );
        /** @brief 선언 누락을 잡거나(다른 사람) 늦게 선언합니다(본인). 잡을 사람이 없으면 false 를 반환합니다. */
        [[nodiscard]] bool callLastCard( int32 caller );
        [[nodiscard]] bool applyAction( int32 player, const CardAction& action );

        /**
         * @brief 손패, 뽑을 더미, 버린 더미, 난수, 차례, 방향, 쌓인 벌칙, 선언 누락 대상, 이긴 사람, 색을 씁니다. 설정은 `initialize` 에서 받으므로 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 인원이 다르거나, 덱에 없거나 겹친 카드, 범위 밖 값이 있거나 데이터가 깨졌거나, 비밀 섞기 판인지가 읽는 판과 다르면(키를 받은 판인지) false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 지금 낼 수 있는 카드인지 반환합니다. 색, 값, 와일드를 따지며, 벌칙이 쌓였으면 쌓을 수 있는 카드만 낼 수 있습니다. */
        bool isPlayable( const Card& card ) const;
        /** @brief 108장(번호 0..107)을 채웁니다. */
        static void makeDeck( CardPile& outPile );
        /** @brief 손패 점수를 계산합니다. 숫자는 그 수, 스킵과 리버스와 +2 는 20, 와일드는 50 입니다. 이긴 사람이 남의 손패 점수를 받습니다. */
        static int32 computeHandPoints( const CardPile& hand );

        int32             getCurrentPlayer() const { return _currentPlayer; }
        int32             getDirection() const { return _direction; }
        SheddingCardColor getCurrentColor() const { return _color; }
        int32             getPendingDraw() const { return _pendingDraw; }
        Card              getTopCard() const { return _discardPile.getTop(); }
        int32             getPlayerCount() const { return static_cast<int32>( _listHand.size() ); }
        const CardPile&   getHand( int32 player ) const { return _listHand[static_cast<size_t>( player )]; }
        const CardPile&   getDrawPile() const { return _drawPile; }
        /** @brief 이긴 사람을 반환합니다. 아직 없으면 -1 입니다. */
        int32 getWinner() const { return _winner; }
        void  pollEvents( vector<SheddingCardEvent>& outListEvent );

    private:
        /** @brief 섞인 더미 @p deck 에서 손패를 나누고 첫 장을 뒤집은 배치를 만듭니다. */
        static void makeDealtLayout( const SheddingCardRules& settings, CardPile&& deck, SheddingCardLayout& outLayout );
        int32       findNextPlayer( int32 player, int32 steps ) const;
        int32       drawInto( int32 player, int32 count );
        bool        hasColor( int32 player, SheddingCardColor color, uint16 exceptCardID ) const;

    private:
        PROPERTY( Transient )
        NotificationBuffer<SheddingCardEvent> _eventBuffer;
        PROPERTY( Transient )
        SheddingCardRules _settings;
        PROPERTY( Transient )
        optional<SipHashKey> _shuffleKey; ///< 있으면 다시 섞을 때 난수 대신 이 키를 쓴다(`initializeSecret`)
        PROPERTY( RuntimeState )
        uint64 _dealID{ 0 }; ///< 비밀 섞기의 판 번호
        PROPERTY( RuntimeState )
        uint32 _shuffleCount{ 0 }; ///< 비밀 섞기를 한 횟수(섞을 때마다 순서가 다르게)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _currentPlayer{ 0 };
        PROPERTY( RuntimeState, Min = -1, Max = 1 )
        int32 _direction{ 1 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _pendingDraw{ 0 };
        PROPERTY( RuntimeState, Min = -1 )
        int32 _lastCardTarget{ constant::invalid_index::kInt32 }; ///< 마지막 한 장을 선언하지 않고 한 장을 남긴 사람이다(-1 이면 없다)
        PROPERTY( RuntimeState, Min = -1 )
        int32 _winner{ constant::invalid_index::kInt32 };
        PROPERTY( RuntimeState )
        SheddingCardColor _color{ SheddingCardColor::Red };
        PROPERTY( RuntimeState )
        vector<CardPile> _listHand{}; ///< 사람 수는 설정이 정한다 — 읽은 목록도 같은 수여야 한다
        PROPERTY( RuntimeState )
        CardPile _drawPile{};
        PROPERTY( RuntimeState )
        CardPile _discardPile{};
        PROPERTY( RuntimeState )
        GameRandom _random{};
    };
} // namespace sw
