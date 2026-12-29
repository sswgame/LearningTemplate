#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Matgo/MatgoGame.h"

#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 판의 시작 배치입니다(테스트와 리플레이용). 더미는 맨 위(끝)부터 뒤집습니다. */
    struct MatgoLayout
    {
        vector<CardPile> _listHand{};
        vector<CardPile> _listCaptured{}; ///< 이미 먹은 패이다(비우면 없다, 채우면 인원 수와 같아야 한다. 이어 하기와 테스트용)
        CardPile         _floor{};
        CardPile         _drawPile{};
        int32            _firstPlayer{ 0 };
    };

    /** @brief 이긴 쪽이 진 쪽 한 명에게 받는 점수의 내역입니다. */
    struct MatgoPayout
    {
        int32 _baseScore{ 0 };  ///< 점수에 고 가산을 더한 값이다
        int32 _multiplier{ 1 }; ///< 고 배수 x 박 배수이다
        int32 _total{ 0 };
        uint8 _bPibak{ SW_FALSE };
        uint8 _bGwangbak{ SW_FALSE };
        uint8 _bMeongbak{ SW_FALSE };
    };

    namespace
    {
        struct MatgoGameInternal
        {
            static constexpr int32 kDealAttemptCount = 16;
            static constexpr int32 kRibbonCount      = 4;
            static constexpr int32 kNoPriority       = -1; ///< 어떤 먹기 우선순위(0 이상)보다 낮은 시작값

            /** @brief 같은 월 바닥 패 중 먼저 먹을 우선순위 값을 반환합니다(광 > 열끗 > 띠 > 쌍피 > 피). */
            static int32 computeCapturePriority( uint16 cardID )
            {
                const HwatuCardInfo& info = HwatuDeck::getInfo( cardID );
                return ( 3 - static_cast<int32>( info._type ) ) * 4 + info._piValue;
            }

            static void collectSameMonth( const CardPile& floor, uint8 month, vector<uint16>& outListCardID )
            {
                outListCardID.clear();
                for ( const Card& card : floor.getCards() )
                {
                    if ( MatgoGameInternal::getMonth( card ) == month )
                        outListCardID.push_back( card._id );
                }
            }

            static bool hasFourOfMonth( const CardPile& floor )
            {
                int32 arrCount[HwatuDeck::kMonthCount + 1]{};
                for ( const Card& card : floor.getCards() )
                {
                    if ( ++arrCount[MatgoGameInternal::getMonth( card )] >= 4 )
                        return true;
                }
                return false;
            }

            /** @brief 섞은 @p deck 을 사람마다 손패, 바닥, 남은 더미 순으로 나눕니다. */
            static void dealLayout( const MatgoRules& settings, CardPile&& deck, MatgoLayout& outLayout )
            {
                outLayout._listHand.clear();
                outLayout._listHand.resize( static_cast<size_t>( settings._playerCount ) );
                outLayout._floor.clear();
                (void)deck.deal( outLayout._listHand, settings._handSize );
                (void)deck.drawInto( outLayout._floor, settings._floorSize );
                outLayout._drawPile = std::move( deck );
            }

            /** @brief 덱을 @p shuffle( 덱, 시도 번호 ) 로 섞어 나누고, 바닥에 같은 월 넷이 나오면 다시 섞습니다. */
            template <typename ShuffleFn>
            static void dealUntilValid( const MatgoRules& settings, ShuffleFn&& shuffle, MatgoLayout& outLayout )
            {
                for ( int32 attempt = 0; attempt < kDealAttemptCount; ++attempt )
                {
                    CardPile deck;
                    HwatuDeck::makeDeck( deck );
                    shuffle( deck, attempt );
                    dealLayout( settings, std::move( deck ), outLayout );
                    if ( hasFourOfMonth( outLayout._floor ) == false )
                        break;
                }
            }

            static int32 computeCountScore( int32 count, int32 threshold ) { return count >= threshold ? count - threshold + 1 : 0; }

            /**
             * @brief 설정이 선언된 범위 안이고 나눌 패가 덱에 있는지 봅니다. 밖이면 오류를 남기고 false 입니다(맞추지 않는다).
             * @details 인원 × 손패 + 바닥이 덱을 넘거나 뒤집을 더미가 남지 않으면 나누기가 모자라 손패가 조용히 짧아지거나 첫 차례부터 뒤집을 패가 없다.
             */
            [[nodiscard]] static bool acceptSettings( const MatgoRules& settings )
            {
                if ( ConfigRangeUtil::validateRanges( settings, "MatgoGame" ) == false )
                    return false;
                const int32 dealtCount = settings._playerCount * settings._handSize + settings._floorSize;
                if ( dealtCount >= HwatuDeck::kCardCount )
                {
                    SW_LOG_ERROR_ID( "MatgoGame.MatgoGameRefusedSettingsPlayers", "MatgoGame: refused settings - %# players x %# cards + %# floor cards leaves no draw pile (deck has %# cards)", settings._playerCount,
                                     settings._handSize, settings._floorSize, HwatuDeck::kCardCount );
                    return false;
                }
                return true;
            }

            static constexpr int32 kCardsPerMonth = 4;

            static HwatuCardInfo makeInfo( int32 month, HwatuType type, HwatuRibbon ribbon = HwatuRibbon::None, uint8 piValue = 0 )
            {
                HwatuCardInfo info;
                info._month  = static_cast<uint8>( month );
                info._type   = type;
                info._ribbon = ribbon;
                if ( type == HwatuType::Pi )
                    info._piValue = piValue > 0 ? piValue : 1;
                return info;
            }

            /** @brief 한 장에만 붙는 표시입니다(고도리 새 · 9 월 열끗 · 비광). */
            ENUM()
            enum class Mark : uint8
            {
                None,
                Godori,
                SeptemberYeol,
                RainGwang,
            };

            /** @brief 피가 아닌 장 하나입니다 — 월, 월 안의 자리, 종류, 띠, 피 값, 표시. */
            struct SpecialCard
            {
                int32       _month;
                int32       _indexInMonth;
                HwatuType   _type;
                HwatuRibbon _ribbon;
                uint8       _piValue;
                Mark        _mark;
            };

            // 월마다 앞의 둘은 특별한 장(광, 열끗, 띠), 뒤는 피이다. 12월만 넷이 다르다.
            static constexpr SpecialCard kArrSpecialCard[] = {
                { 1, 0, HwatuType::Gwang,   HwatuRibbon::None, 0,          Mark::None},
                { 1, 1,   HwatuType::Tti,   HwatuRibbon::Hong, 0,          Mark::None},
                { 2, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0,        Mark::Godori},
                { 2, 1,   HwatuType::Tti,   HwatuRibbon::Hong, 0,          Mark::None},
                { 3, 0, HwatuType::Gwang,   HwatuRibbon::None, 0,          Mark::None},
                { 3, 1,   HwatuType::Tti,   HwatuRibbon::Hong, 0,          Mark::None},
                { 4, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0,        Mark::Godori},
                { 4, 1,   HwatuType::Tti,    HwatuRibbon::Cho, 0,          Mark::None},
                { 5, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0,          Mark::None},
                { 5, 1,   HwatuType::Tti,    HwatuRibbon::Cho, 0,          Mark::None},
                { 6, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0,          Mark::None},
                { 6, 1,   HwatuType::Tti, HwatuRibbon::Cheong, 0,          Mark::None},
                { 7, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0,          Mark::None},
                { 7, 1,   HwatuType::Tti,    HwatuRibbon::Cho, 0,          Mark::None},
                { 8, 0, HwatuType::Gwang,   HwatuRibbon::None, 0,          Mark::None},
                { 8, 1,  HwatuType::Yeol,   HwatuRibbon::None, 0,        Mark::Godori},
                { 9, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0, Mark::SeptemberYeol},
                { 9, 1,   HwatuType::Tti, HwatuRibbon::Cheong, 0,          Mark::None},
                {10, 0,  HwatuType::Yeol,   HwatuRibbon::None, 0,          Mark::None},
                {10, 1,   HwatuType::Tti, HwatuRibbon::Cheong, 0,          Mark::None},
                {11, 0, HwatuType::Gwang,   HwatuRibbon::None, 0,          Mark::None},
                {11, 1,    HwatuType::Pi,   HwatuRibbon::None, 2,          Mark::None},
                {12, 0, HwatuType::Gwang,   HwatuRibbon::None, 0,     Mark::RainGwang},
                {12, 1,  HwatuType::Yeol,   HwatuRibbon::None, 0,          Mark::None},
                {12, 2,   HwatuType::Tti,   HwatuRibbon::None, 0,          Mark::None},
                {12, 3,    HwatuType::Pi,   HwatuRibbon::None, 2,          Mark::None},
            };

            struct Table
            {
                HwatuCardInfo _arrInfo[HwatuDeck::kCardCount]{};

                Table()
                {
                    for ( int32 month = 1; month <= HwatuDeck::kMonthCount; ++month )
                    {
                        set( month, 2, makeInfo( month, HwatuType::Pi ) );
                        set( month, 3, makeInfo( month, HwatuType::Pi ) );
                    }
                    for ( const SpecialCard& card : kArrSpecialCard )
                    {
                        HwatuCardInfo info = makeInfo( card._month, card._type, card._ribbon, card._piValue );
                        if ( card._mark == Mark::Godori )
                            info._bGodori = SW_TRUE;
                        else if ( card._mark == Mark::SeptemberYeol )
                            info._bSeptemberYeol = SW_TRUE;
                        else if ( card._mark == Mark::RainGwang )
                            info._bRainGwang = SW_TRUE;
                        set( card._month, card._indexInMonth, info );
                    }
                }

                void set( int32 month, int32 indexInMonth, const HwatuCardInfo& info ) { _arrInfo[( month - 1 ) * kCardsPerMonth + indexInMonth] = info; }
            };

            static const Table& getTable()
            {
                static const Table s_table;
                return s_table;
            }

            static uint8 getMonth( const Card& card ) { return HwatuDeck::getInfo( card._id )._month; }

            /** @brief 이긴 쪽(@p winner, 고 @p goCount 번)이 진 쪽(@p loser)에게 받을 점수를 계산합니다. 1고와 2고는 +1, +2 이고 3고부터는 2배씩 늘며, 박마다 2배입니다. */
            static MatgoPayout computePayout( const HwatuScore& winner, const HwatuScore& loser, int32 goCount, const MatgoRules& settings )
            {
                MatgoPayout payout;
                payout._baseScore    = winner._total + MathUtil::max( 0, goCount );
                payout._multiplier   = goCount >= 3 ? ( 1 << ( goCount - 2 ) ) : 1;
                const bool bPibak    = settings._bPibak == SW_TRUE && winner._pi > 0 && loser._piCount < settings._pibakBelow;
                const bool bGwangbak = settings._bGwangbak == SW_TRUE && winner._gwang > 0 && loser._gwangCount == 0;
                const bool bMeongbak = settings._bMeongbak == SW_TRUE && winner._yeolCount >= settings._meongbakYeolCount;
                payout._bPibak       = bPibak ? SW_TRUE : SW_FALSE;
                payout._bGwangbak    = bGwangbak ? SW_TRUE : SW_FALSE;
                payout._bMeongbak    = bMeongbak ? SW_TRUE : SW_FALSE;
                payout._multiplier *= ( bPibak ? 2 : 1 ) * ( bGwangbak ? 2 : 1 ) * ( bMeongbak ? 2 : 1 );
                payout._total = payout._baseScore * payout._multiplier;
                return payout;
            }
        };
    } // namespace

    MatgoGame::MatgoGame()
        : _eventBuffer{}
        , _settings{}
    {
    }

    bool MatgoGame::initialize( const MatgoRules& settings, uint32 seed )
    {
        if ( MatgoGameInternal::acceptSettings( settings ) == false )
            return false;
        DeterministicRandom32 random( seed );
        MatgoLayout           layout;
        MatgoGameInternal::dealUntilValid( settings, [&random]( CardPile& deck, int32 )
        { deck.shuffle( random ); }, layout );
        return initializeFromLayout( settings, layout );
    }

    bool MatgoGame::initializeSecret( const MatgoRules& settings, const SipHashKey& shuffleKey, uint64 dealID )
    {
        if ( MatgoGameInternal::acceptSettings( settings ) == false )
            return false;
        MatgoLayout layout;
        MatgoGameInternal::dealUntilValid( settings, [&shuffleKey, dealID]( CardPile& deck, int32 attempt )
        { deck.shuffleSecret( shuffleKey, dealID, static_cast<uint32>( attempt ) ); }, layout );
        return initializeFromLayout( settings, layout );
    }

    bool MatgoGame::initializeFromLayout( const MatgoRules& settings, const MatgoLayout& layout )
    {
        if ( MatgoGameInternal::acceptSettings( settings ) == false )
            return false;
        const size_t playerCount = static_cast<size_t>( settings._playerCount );
        if ( layout._listHand.size() != playerCount )
        {
            SW_LOG_ERROR_ID( "MatgoGame.MatgoGameRefusedLayoutHands", "MatgoGame: refused layout - %# hands for %# players", layout._listHand.size(), playerCount );
            return false;
        }
        if ( layout._listCaptured.empty() == false && layout._listCaptured.size() != playerCount )
        {
            SW_LOG_ERROR_ID( "MatgoGame.MatgoGameRefusedLayoutCaptured", "MatgoGame: refused layout - %# captured piles for %# players (leave it empty for none)", layout._listCaptured.size(), playerCount );
            return false;
        }
        if ( layout._firstPlayer < 0 || layout._firstPlayer >= settings._playerCount )
        {
            SW_LOG_ERROR_ID( "MatgoGame.MatgoGameRefusedLayoutFirst", "MatgoGame: refused layout - first player %# is outside 0..%#", layout._firstPlayer, settings._playerCount - 1 );
            return false;
        }
        _settings = settings;
        _listPlayer.clear();
        _listPlayer.resize( playerCount );
        for ( size_t player = 0; player < playerCount; ++player )
        {
            _listPlayer[player]._hand = layout._listHand[player];
            if ( layout._listCaptured.empty() == false )
                _listPlayer[player]._captured = layout._listCaptured[player];
        }
        _floor         = layout._floor;
        _drawPile      = layout._drawPile;
        _currentPlayer = layout._firstPlayer;
        _winner        = constant::invalid_index::kInt32;
        _phase         = MatgoPhase::Play;
        _listSettlement.clear();
        _listSettlement.resize( _listPlayer.size(), 0 );
        _eventBuffer.clear();
        return true;
    }

    bool MatgoGame::playCard( int32 player, uint16 cardID, uint16 targetID )
    {
        if ( _phase != MatgoPhase::Play || player != _currentPlayer )
            return false;
        Card played;
        if ( _listPlayer[static_cast<size_t>( player )]._hand.takeByID( cardID, played ) == false )
            return false;
        _eventBuffer.push( MatgoEvent{ player, 0, played._id, MatgoEvent::Type::Played } );

        const uint8    month = MatgoGameInternal::getMonth( played );
        vector<uint16> listSameMonth;
        MatgoGameInternal::collectSameMonth( _floor, month, listSameMonth );
        const int32 matchCount = static_cast<int32>( listSameMonth.size() );

        Card       flipped;
        const bool bFlipped = _drawPile.draw( flipped );
        if ( bFlipped )
            _eventBuffer.push( MatgoEvent{ player, 0, flipped._id, MatgoEvent::Type::Flipped } );

        if ( bFlipped && MatgoGameInternal::getMonth( flipped ) == month )
        {
            if ( matchCount == 1 )
            {
                // 뻑: 셋이 바닥에 남는다.
                _floor.push( played );
                _floor.push( flipped );
                _eventBuffer.push( MatgoEvent{ player, 0, played._id, MatgoEvent::Type::Ppeok } );
            }
            else
            {
                // 쪽(바닥에 없었다)과 따닥(바닥에 둘): 다 먹고 피를 뺏는다.
                for ( const uint16 floorCardID : listSameMonth )
                {
                    captureFloorCard( player, floorCardID );
                }
                captureCard( player, played );
                captureCard( player, flipped );
                _eventBuffer.push( MatgoEvent{ player, 0, played._id, matchCount == 0 ? MatgoEvent::Type::Jjok : MatgoEvent::Type::Ttadak } );
                stealPi( player );
            }
        }
        else
        {
            resolveCard( player, played, targetID );
            if ( bFlipped )
                resolveCard( player, flipped, Card::kNoCard );
        }
        finishTurn( player );
        return true;
    }

    void MatgoGame::resolveCard( int32 player, const Card& card, uint16 targetID )
    {
        vector<uint16> listSameMonth;
        MatgoGameInternal::collectSameMonth( _floor, MatgoGameInternal::getMonth( card ), listSameMonth );
        const int32 matchCount = static_cast<int32>( listSameMonth.size() );
        if ( matchCount == 0 )
        {
            _floor.push( card );
            return;
        }
        if ( matchCount == 2 )
        {
            uint16 chosenID     = listSameMonth[0];
            int32  bestPriority = MatgoGameInternal::kNoPriority;
            for ( const uint16 floorCardID : listSameMonth )
            {
                const int32 priority = MatgoGameInternal::computeCapturePriority( floorCardID );
                if ( floorCardID == targetID )
                {
                    chosenID = floorCardID;
                    break;
                }
                if ( priority > bestPriority )
                {
                    bestPriority = priority;
                    chosenID     = floorCardID;
                }
            }
            captureFloorCard( player, chosenID );
            captureCard( player, card );
            return;
        }
        // 한 장이면 그것을, 셋(뻑)이면 다 먹고 피를 뺏는다.
        for ( const uint16 floorCardID : listSameMonth )
        {
            captureFloorCard( player, floorCardID );
        }
        captureCard( player, card );
        if ( matchCount >= 3 )
        {
            _eventBuffer.push( MatgoEvent{ player, 0, card._id, MatgoEvent::Type::PpeokEaten } );
            stealPi( player );
        }
    }

    void MatgoGame::captureCard( int32 player, const Card& card )
    {
        _listPlayer[static_cast<size_t>( player )]._captured.push( card );
        _eventBuffer.push( MatgoEvent{ player, 0, card._id, MatgoEvent::Type::Captured } );
    }

    void MatgoGame::captureFloorCard( int32 player, uint16 cardID )
    {
        Card card;
        if ( _floor.takeByID( cardID, card ) )
            captureCard( player, card );
    }

    void MatgoGame::stealPi( int32 player )
    {
        for ( int32 other = 0; other < getPlayerCount(); ++other )
        {
            if ( other == player )
                continue;
            CardPile& captured  = _listPlayer[static_cast<size_t>( other )]._captured;
            int32     bestIndex = constant::invalid_index::kInt32;
            // 홑피를 먼저 뺏고, 없으면 쌍피를 뺏는다.
            for ( int32 index = 0; index < captured.getCount(); ++index )
            {
                const HwatuCardInfo& info = HwatuDeck::getInfo( captured.getAt( index )._id );
                if ( info._type != HwatuType::Pi )
                    continue;
                if ( bestIndex < 0 || info._piValue < HwatuDeck::getInfo( captured.getAt( bestIndex )._id )._piValue )
                    bestIndex = index;
            }
            if ( bestIndex < 0 )
                continue;
            const Card stolen = captured.removeAt( bestIndex );
            _listPlayer[static_cast<size_t>( player )]._captured.push( stolen );
            _eventBuffer.push( MatgoEvent{ player, other, stolen._id, MatgoEvent::Type::PiStolen } );
        }
    }

    bool MatgoGame::isEveryHandEmpty() const
    {
        for ( const MatgoPlayer& matgoPlayer : _listPlayer )
        {
            if ( matgoPlayer._hand.isEmpty() == false )
                return false;
        }
        return true;
    }

    void MatgoGame::finishTurn( int32 player )
    {
        if ( _floor.isEmpty() )
        {
            _eventBuffer.push( MatgoEvent{ player, 0, Card::kNoCard, MatgoEvent::Type::Sweep } );
            stealPi( player );
        }
        const MatgoPlayer& matgoPlayer = _listPlayer[static_cast<size_t>( player )];
        const int32        score       = computePlayerScore( player )._total;
        const bool         bCanStop    = score >= _settings._goThreshold && score > matgoPlayer._scoreAtLastGo;
        if ( bCanStop )
        {
            if ( isEveryHandEmpty() )
            {
                finishGame( player ); // 마지막 패라 고를 할 수 없으므로 스톱으로 끝낸다
                return;
            }
            _phase = MatgoPhase::GoStopChoice;
            _eventBuffer.push( MatgoEvent{ player, score, Card::kNoCard, MatgoEvent::Type::GoStopChoice } );
            return;
        }
        if ( isEveryHandEmpty() )
        {
            _phase  = MatgoPhase::Finished;
            _winner = constant::invalid_index::kInt32;
            _eventBuffer.push( MatgoEvent{ nullopt, 0, Card::kNoCard, MatgoEvent::Type::Nagari } );
            return;
        }
        _currentPlayer = ( player + 1 ) % getPlayerCount();
    }

    bool MatgoGame::declareGo( int32 player )
    {
        if ( _phase != MatgoPhase::GoStopChoice || player != _currentPlayer )
            return false;
        MatgoPlayer& matgoPlayer   = _listPlayer[static_cast<size_t>( player )];
        matgoPlayer._scoreAtLastGo = computePlayerScore( player )._total;
        ++matgoPlayer._goCount;
        _eventBuffer.push( MatgoEvent{ player, matgoPlayer._goCount, Card::kNoCard, MatgoEvent::Type::Go } );
        _phase         = MatgoPhase::Play;
        _currentPlayer = ( player + 1 ) % getPlayerCount();
        return true;
    }

    bool MatgoGame::declareStop( int32 player )
    {
        if ( _phase != MatgoPhase::GoStopChoice || player != _currentPlayer )
            return false;
        finishGame( player );
        return true;
    }

    void MatgoGame::finishGame( int32 winner )
    {
        const HwatuScore winnerScore = computePlayerScore( winner );
        const int32      goCount     = _listPlayer[static_cast<size_t>( winner )]._goCount;
        int32            firstTotal  = 0;
        for ( int32 offset = 1; offset < getPlayerCount(); ++offset )
        {
            const int32       loser  = ( winner + offset ) % getPlayerCount();
            const MatgoPayout payout = MatgoGameInternal::computePayout( winnerScore, computePlayerScore( loser ), goCount, _settings );
            _listSettlement[static_cast<size_t>( loser )] -= payout._total;
            _listSettlement[static_cast<size_t>( winner )] += payout._total;
            if ( offset == 1 )
                firstTotal = payout._total;
        }
        _winner = winner;
        _phase  = MatgoPhase::Finished;
        _eventBuffer.push( MatgoEvent{ winner, firstTotal, Card::kNoCard, MatgoEvent::Type::Stop } );
    }

    bool MatgoGame::applyAction( int32 player, const CardAction& action )
    {
        switch ( static_cast<MatgoActionType>( action._type ) )
        {
            case MatgoActionType::Play:
                return playCard( player, action._cardID, action._targetID );
            case MatgoActionType::Go:
                return declareGo( player );
            case MatgoActionType::Stop:
                return declareStop( player );
        }
        return false; // 네트워크에서 온 바이트라 열거자가 아닐 수 있다
    }

    HwatuScore MatgoGame::computeScore( const CardPile& captured, const MatgoRules& settings )
    {
        HwatuScore score;
        bool       bRainGwang  = false;
        int32      godoriCount = 0;
        int32      arrRibbonCount[MatgoGameInternal::kRibbonCount]{};
        for ( const Card& card : captured.getCards() )
        {
            const HwatuCardInfo& info = HwatuDeck::getInfo( card._id );
            switch ( info._type )
            {
                case HwatuType::Gwang:
                {
                    ++score._gwangCount;
                    bRainGwang = bRainGwang || info._bRainGwang == SW_TRUE;
                    break;
                }
                case HwatuType::Yeol:
                {
                    if ( info._bSeptemberYeol == SW_TRUE && settings._bSeptemberYeolAsDoublePi == SW_TRUE )
                    {
                        score._piCount += 2;
                        break;
                    }
                    ++score._yeolCount;
                    godoriCount += info._bGodori == SW_TRUE ? 1 : 0;
                    break;
                }
                case HwatuType::Tti:
                {
                    ++score._ttiCount;
                    ++arrRibbonCount[static_cast<int32>( info._ribbon )];
                    break;
                }
                case HwatuType::Pi:
                {
                    score._piCount += info._piValue;
                    break;
                }
            }
        }
        if ( score._gwangCount >= 5 )
            score._gwang = settings._gwangFiveScore;
        else if ( score._gwangCount == 4 )
            score._gwang = settings._gwangFourScore;
        else if ( score._gwangCount == 3 )
            score._gwang = bRainGwang ? settings._gwangRainThreeScore : settings._gwangThreeScore;
        score._godori = godoriCount >= 3 ? settings._godoriScore : 0;
        for ( int32 ribbon = static_cast<int32>( HwatuRibbon::Hong ); ribbon < MatgoGameInternal::kRibbonCount; ++ribbon )
        {
            score._dan += arrRibbonCount[ribbon] >= 3 ? settings._danScore : 0;
        }
        score._yeol  = MatgoGameInternal::computeCountScore( score._yeolCount, settings._yeolThreshold );
        score._tti   = MatgoGameInternal::computeCountScore( score._ttiCount, settings._ttiThreshold );
        score._pi    = MatgoGameInternal::computeCountScore( score._piCount, settings._piThreshold );
        score._total = score._gwang + score._godori + score._dan + score._yeol + score._tti + score._pi;
        return score;
    }

    void MatgoGame::serializeState( StateIO& io )
    {
        const size_t savedPlayerCount = _listPlayer.size(); // 사람 수는 설정이 정한다 — 읽은 목록도 같은 수여야 한다
        io.reflected( *this );                              // 차례 · 이긴 사람 · 단계 · 사람마다 패 · 고 · 정산 · 바닥 · 더미 — 바닥은 칸의 `PROPERTY( Min )`
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 정산은 사람 번호로 꺼낸다(`_listSettlement[player]`).
        if ( io.validate( _listPlayer.size() == savedPlayerCount && _listSettlement.size() == savedPlayerCount ) == false )
            return;
        for ( const MatgoPlayer& entry : _listPlayer )
        {
            // 고는 한 차례에 한 번이라 손패 수를 넘지 못한다. 터무니없는 고 횟수는 `computePayout` 의 시프트를 넘친다.
            if ( io.validate( entry._goCount <= _settings._handSize ) == false )
                return;
        }
        const int32 playerCount = static_cast<int32>( _listPlayer.size() );
        io.validate( _currentPlayer < playerCount && _winner < playerCount ); // 상한은 사람 수가 정한다

        // 이긴 사람과 정산은 끝난 판에만 있고, 정산은 받은 쪽과 낸 쪽의 합이 0 이다(`finishGame`).
        int64 settlementSum = 0;
        bool  bSettled      = false;
        for ( const int32 settlement : _listSettlement )
        {
            settlementSum += settlement;
            bSettled = bSettled || settlement != 0;
        }
        io.validate( settlementSum == 0 && ( _phase == MatgoPhase::Finished || ( _winner < 0 && bSettled == false ) ) );
        vector<const CardPile*> listPile{ &_floor, &_drawPile };
        for ( const MatgoPlayer& entry : _listPlayer )
        {
            listPile.push_back( &entry._hand );
            listPile.push_back( &entry._captured );
        }
        io.validate( CardPile::isPileSetValid( listPile, &HwatuDeck::isDeckCard ) );
        _eventBuffer.clear();
    }

    void HwatuDeck::makeDeck( CardPile& outPile )
    {
        outPile.clear();
        for ( int32 month = 1; month <= kMonthCount; ++month )
        {
            for ( int32 indexInMonth = 0; indexInMonth < MatgoGameInternal::kCardsPerMonth; ++indexInMonth )
            {
                outPile.push( makeCard( month, indexInMonth ) );
            }
        }
    }

    const HwatuCardInfo& HwatuDeck::getInfo( uint16 cardID )
    {
        static const HwatuCardInfo s_emptyInfo{};
        if ( cardID >= kCardCount )
            return s_emptyInfo;
        return MatgoGameInternal::getTable()._arrInfo[cardID];
    }

    bool HwatuDeck::isDeckCard( const Card& card )
    {
        if ( card._id >= kCardCount )
            return false;
        return card == makeCard( card._id / MatgoGameInternal::kCardsPerMonth + 1, card._id % MatgoGameInternal::kCardsPerMonth );
    }

    Card HwatuDeck::makeCard( int32 month, int32 indexInMonth )
    {
        const uint16         cardID = static_cast<uint16>( ( month - 1 ) * MatgoGameInternal::kCardsPerMonth + indexInMonth );
        const HwatuCardInfo& info   = getInfo( cardID );
        return Card{ cardID, static_cast<uint8>( info._type ), info._month };
    }
} // namespace sw

#include "MatgoGame.cpp.gen.inl"
