/**
 * @file PokerTable.h
 * @brief 텍사스 홀덤 한 판을 진행합니다. 블라인드, 체크, 콜, 레이즈(최소 증액), 폴드, 올인, 스트리트 진행, 쇼다운과 사이드 팟 분배를 다룹니다.
 * @details 규칙만 가진 상태 클래스이며 엔진과 씬에 의존하지 않는다. 네트워크 게임은 행동을 `CardAction` 로 바이트로 만들어 턴 중계에 싣고,
 *          받은 쪽에서 `applyAction` 으로 같은 순서대로 적용하면 모두 같은 판이 된다(덱은 같은 시드로 섞는다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;

    /** @brief 족보입니다. 아래로 갈수록 약하고 위로 갈수록 셉니다. */
    enum class PokerHandRank : uint8
    {
        HighCard = 0,
        OnePair,
        TwoPair,
        ThreeOfAKind,
        Straight, ///< A-2-3-4-5(휠)를 포함한다. 휠의 높은 카드는 5 이다
        Flush,
        FullHouse,
        FourOfAKind,
        StraightFlush,
        RoyalFlush
    };

    /**
     * @struct PokerHandValue
     * @brief 판정 결과입니다. `_score` 하나로 크기를 비교합니다(족보 << 20 | 비교 숫자 5개 x 4비트).
     * @details 비교 숫자는 먼저 비교할 것부터 담는다. 풀하우스는 트리플과 페어, 투페어는 높은 페어, 낮은 페어, 키커 순이다. 에이스는 14 이다.
     */
    struct SW_KIT_API PokerHandValue
    {
        Card          _arrBest[5]{};     ///< 고른 5장이다
        uint32        _score{ 0 };       ///< 클수록 센 패이고, 같으면 무승부이다
        uint8         _arrTieBreak[5]{}; ///< 비교 숫자이다(2..14, 0 은 없음)
        PokerHandRank _rank{ PokerHandRank::HighCard };

        static constexpr uint8 kAceHigh = 14;

        /** @brief 트럼프 숫자(에이스 = 1)를 포커 숫자(에이스 = 14)로 바꿉니다. */
        static uint8 toPokerRank( uint8 rank ) { return rank == StandardRank::kAce ? kAceHigh : rank; }
        /** @brief 정확히 5장의 족보를 판정합니다. */
        static PokerHandValue evaluateFive( const Card* pCard );
        /** @brief @p count 장(5..7) 중 가장 센 5장을 판정합니다. 5장보다 적으면 점수 0 인 빈 결과를 반환합니다. */
        static PokerHandValue evaluateBest( const Card* pCard, int32 count );
        /** @brief 음수이면 @p lhs 가 약하고, 0 이면 무승부이고, 양수이면 @p lhs 가 센 것입니다. */
        static int32 compareHands( const PokerHandValue& lhs, const PokerHandValue& rhs );
    };
} // namespace sw

namespace sw
{
    class Archive;

    /** @brief 스트리트입니다. */
    ENUM()
    enum class PokerStreet : uint8
    {
        Preflop = 0,
        Flop,
        Turn,
        River,
        HandOver ///< 판이 끝났다(쇼다운이거나 한 명만 남음). 다음 `startHand` 를 기다린다
    };

    /** @brief 행동의 종류입니다(`CardAction::_kind`). */
    enum class PokerActionKind : uint8
    {
        Fold = 0,
        Check,
        Call,
        Raise, ///< `_amount` 는 이번 스트리트에 낼 총액이다(레이즈 투)
        AllIn
    };

    /**
     * @brief 판 설정입니다.
     * @details 범위는 필드의 `PROPERTY( Min )` 이고, 벗어난 값은 `PokerTable::initialize` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API PokerRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 1 )
        int32 _smallBlind{ 1 };
        PROPERTY( Min = "_smallBlind" )
        int32 _bigBlind{ 2 }; ///< 작은 블라인드보다 작을 수 없다
    };
} // namespace sw

namespace sw
{
    /** @brief 자리 하나입니다. */
    REFLECT()
    struct PokerSeat
    {
        REFLECT_BODY();

        PROPERTY()
        array<Card, 2> _arrHole{};
        PROPERTY( Min = 0 )
        int32 _stack{ 0 }; ///< 앞에 남은 칩
        PROPERTY( Min = 0 )
        int32 _committed{ 0 }; ///< 이번 스트리트에 낸 칩
        PROPERTY( Min = 0 )
        int32 _contributed{ 0 }; ///< 이번 판에 낸 칩 전부이다(팟 계산에 쓴다)
        PROPERTY( Min = 0 )
        int32 _won{ 0 }; ///< 지난 판에 받은 칩
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bInHand{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bFolded{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAllIn{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bActed{ SW_FALSE }; ///< 마지막 레이즈 뒤에 행동했는지 나타낸다
    };
} // namespace sw

namespace sw
{
    /** @brief 팟 하나(메인 또는 사이드)입니다. */
    REFLECT()
    struct SW_KIT_API PokerPot
    {
        REFLECT_BODY();

        PROPERTY()
        vector<int32> _listEligibleSeat{}; ///< 이 팟을 가져갈 수 있는 자리이다(폴드하지 않았고 이만큼 냈다)
        PROPERTY( Min = 0 )
        int32 _amount{ 0 };

        /**
         * @brief 자리별로 낸 금액에서 메인 팟과 사이드 팟을 만듭니다. 폴드한 자리의 칩은 팟에 들어가지만 가져갈 수 없습니다.
         * @details 가져갈 사람이 같은 이웃 팟은 하나로 합친다. 아무도 가져갈 수 없는 꼭대기(폴드한 사람만 낸 몫)는 아래 팟에 붙는다.
         */
        static void makePots( const vector<int32>& listContribution, const vector<uint8>& listFolded, vector<PokerPot>& outListPot );
        /**
         * @brief 팟마다 가장 높은 점수(`PokerHandValue::_score`)를 가진 자리들이 나눠 갖습니다. 나눠지지 않는 칩은 @p firstSeat 부터
         *        자리 순서로 한 개씩 줍니다(버튼 왼쪽부터). @p outListWon 은 자리별로 받은 칩입니다.
         */
        static void distributePots( const vector<PokerPot>& listPot, const vector<uint32>& listScore, int32 firstSeat, vector<int32>& outListWon );
    };
} // namespace sw

namespace sw
{
    /** @brief 테이블에서 일어난 일을 알리는 이벤트입니다. */
    struct PokerEvent
    {
        enum class Kind : uint8
        {
            Blind = 0, ///< `_seat` 와 `_amount` 를 쓴다
            Fold,
            Check,
            Call,   ///< `_amount` 는 이번에 더 낸 칩이다
            Raise,  ///< `_amount` 는 레이즈 투이다
            AllIn,  ///< `_amount` 는 레이즈 투이다(콜에 못 미칠 수도 있다)
            Street, ///< `_amount` 는 새 스트리트(PokerStreet)이다
            Win     ///< `_seat` 와 `_amount` 를 쓰며, `_amount` 는 받은 칩이다
        };
        optional<int32> _seat{};
        int32           _amount{ 0 };
        Kind            _kind{ Kind::Blind };
    };
} // namespace sw

namespace sw
{
    /** @brief `PokerTable` 이 다음 자리를 찾을 때 거르는 조건입니다. */
    enum class PokerSeatFilter : uint8
    {
        InHand = 0, ///< 핸드에 남은(폴드하지 않은) 자리
        CanAct      ///< 그중 지금 행동할 수 있는 자리
    };

    /**
     * @class PokerTable
     * @brief 한 테이블을 진행합니다. 자리마다 칩을 가지고 시작하고, `startHand` 로 판을 열면 차례인 자리가 `act` 합니다.
     * @details 버튼은 판마다 칩이 있는 다음 자리로 옮겨 간다. 둘이면 버튼이 스몰 블라인드이고 프리플롭에 먼저 행동한다.
     *          최소 레이즈는 "직전 레이즈 크기만큼 더"(처음에는 빅 블라인드)이다(TDA 43). 그보다 작은 올인은 받아 주되 최소 증액을 바꾸지 않고, 이미 행동한 사람에게
     *          베팅을 다시 열지 않는다 — 차례가 돌아왔을 때 맞춰야 할 칩이 온전한 레이즈 하나보다 적으면 콜과 폴드만 한다(여러 올인을 합쳐 그만큼이면 열린다, TDA 47).
     *          빅 블라인드가 모자라게 올인해도 들어오려면 온전한 빅 블라인드를 내고, 레이즈는 그 두 배부터다(Robert's Rules of Poker 14-2). 겨룰 상대가 모두 올인이고
     *          이미 그만큼 낸 한 사람은 행동하지 않는다. 카드를 태우지(burn) 않는다.
     */
    REFLECT()
    class SW_KIT_API PokerTable
    {
    public:
        REFLECT_BODY();

        PokerTable();

        /**
         * @brief 자리 수는 @p listStack 의 길이입니다. 버튼은 마지막 자리에서 시작하므로 첫 판에는 0번이 됩니다.
         * @return 설정이 선언된 범위 안이고 칩이 모두 0 이상이면 true 입니다. 밖이면 오류를 남기고 false 이며 상태를 바꾸지 않습니다.
         */
        [[nodiscard]] bool initialize( const PokerRules& settings, const vector<int32>& listStack );
        /** @brief 덱을 섞어 판을 엽니다. 판이 진행 중이거나 칩이 있는 자리가 둘 미만이면 false 를 반환하고 칩은 그대로입니다. */
        [[nodiscard]] bool startHand( DeterministicRandom32& random );
        /** @brief `startHand` 와 같되 키를 모르면 순서를 알 수 없게(`CardPile::shuffleSecret`) 섞습니다. 패를 숨기는 온라인 판의 서버가 씁니다. 같은 키와 판 번호(@p dealID)면 같은 판입니다. */
        [[nodiscard]] bool startHandSecret( const SipHashKey& shuffleKey, uint64 dealID );
        /** @brief 주어진 덱(맨 위부터 나눕니다)으로 판을 엽니다. 테스트와 리플레이용입니다. 홀과 보드를 다 깔 장수가 없는 덱도 거절합니다. */
        [[nodiscard]] bool startHandWithDeck( const CardPile& deck );

        /** @brief 차례인 @p seat 의 행동을 처리합니다. 규칙에 어긋나면(차례가 아님, 체크 불가, 최소 레이즈 미달, 다시 열리지 않은 레이즈, 칩 부족) false 를 반환하고 아무것도 바꾸지 않습니다. */
        [[nodiscard]] bool act( int32 seat, PokerActionKind kind, int32 amount = 0 );
        /** @brief 중계로 받은 행동을 적용합니다(`_kind` 는 PokerActionKind 이고 `_amount` 를 함께 씁니다). */
        [[nodiscard]] bool applyAction( int32 seat, const CardAction& action );

        /**
         * @brief 자리(홀 카드, 칩, 낸 칩, 상태 표시), 지난 팟, 덱, 보드, 버튼, 차례, 베팅, 스트리트를 씁니다. 설정은 `initialize` 에서 받으므로 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 자리 수가 다르거나, 음수 칩, 트럼프에 없거나 겹친 카드, 다섯 장을 넘는 보드, 범위 밖 값이 있거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        int32            getSeatCount() const { return static_cast<int32>( _listSeat.size() ); }
        const PokerSeat& getSeat( int32 seat ) const { return _listSeat[static_cast<size_t>( seat )]; }
        PokerStreet      getStreet() const { return _street; }
        int32            getCurrentSeat() const { return _currentSeat; }
        int32            getButton() const { return _button; }
        int32            getCurrentBet() const { return _currentBet; }
        /** @brief 지금 레이즈하려면 최소한 이만큼(레이즈 투)을 걸어야 합니다. */
        int32 getMinRaiseTo() const { return _currentBet + _lastRaiseSize; }
        /** @brief @p seat 에게 레이즈가 열려 있으면 true 입니다. 이미 행동했고 온전한 레이즈보다 적게 맞춰야 하면(모자란 올인) 닫혀 있습니다. */
        bool            canRaise( int32 seat ) const;
        int32           computePotTotal() const;
        const CardPile& getBoard() const { return _board; }
        /** @brief 지난 쇼다운(또는 혼자 남은 판)의 팟을 반환합니다. */
        const vector<PokerPot>& getLastPots() const { return _listLastPot; }
        void                    pollEvents( vector<PokerEvent>& outListEvent );

    private:
        [[nodiscard]] bool openHand();
        /** @brief @p fromSeat 다음(시계 방향)의 @p filter 에 맞는 자리입니다. 없으면 비어 있습니다. */
        optional<int32> findNextSeat( int32 fromSeat, PokerSeatFilter filter ) const;
        bool            canAct( int32 seat ) const;
        bool            needsAction( int32 seat ) const;
        void            commitChips( int32 seat, int32 amount );
        void            afterAction( int32 seat );
        void            beginStreet( PokerStreet street );
        void            dealBoard( int32 count );
        void            finishShowdown();
        void            finishUncontested( int32 winnerSeat );

    private:
        PROPERTY( RuntimeState )
        vector<PokerSeat> _listSeat{};
        PROPERTY( RuntimeState )
        vector<PokerPot> _listLastPot{};
        PROPERTY( Transient )
        NotificationBuffer<PokerEvent> _eventBuffer;
        PROPERTY( Transient )
        PokerRules _settings; ///< `initialize` 가 넣는 설정이라 싣지 않는다
        PROPERTY( RuntimeState, Min = -1 )
        int32 _button{ constant::invalid_index::kInt32 };
        PROPERTY( RuntimeState, Min = -1 )
        int32 _currentSeat{ constant::invalid_index::kInt32 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _currentBet{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _lastRaiseSize{ 0 };
        PROPERTY( RuntimeState )
        PokerStreet _street{ PokerStreet::HandOver };
        PROPERTY( RuntimeState )
        CardPile _deck{};
        PROPERTY( RuntimeState )
        CardPile _board{};
    };
} // namespace sw
