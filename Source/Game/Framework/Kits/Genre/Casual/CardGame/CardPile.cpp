#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    void CardPile::pushBottom( const Card& card )
    {
        _cards.insert( _cards.begin(), card );
    }

    bool CardPile::draw( Card& outCard )
    {
        if ( _cards.empty() )
            return false;
        outCard = _cards.back();
        _cards.pop_back();
        return true;
    }

    int32 CardPile::drawInto( CardPile& target, int32 count )
    {
        int32 movedCount = 0;
        Card  card;
        while ( movedCount < count && draw( card ) )
        {
            target.push( card );
            ++movedCount;
        }
        return movedCount;
    }

    bool CardPile::takeByID( uint16 cardID, Card& outCard )
    {
        const optional<int32> index = findIndexByID( cardID );
        if ( index.has_value() == false )
            return false;
        outCard = removeAt( *index );
        return true;
    }

    Card CardPile::removeAt( int32 index )
    {
        const Card card = _cards[static_cast<size_t>( index )];
        VectorUtil::removeAt( _cards, static_cast<size_t>( index ) );
        return card;
    }

    optional<int32> CardPile::findIndexByID( uint16 cardID ) const
    {
        return VectorUtil::findIndexBy<&Card::_id, int32>( _cards, cardID );
    }

    void CardPile::shuffle( DeterministicRandom32& random )
    {
        random.shuffle( _cards );
    }

    void CardPile::shuffleSecret( const SipHashKey& key, uint64 dealID, uint32 shuffleIndex )
    {
        // PRF 입력: 판 번호 · 섞은 차례 · 카드 칸
        uint8  rawBytes[sizeof( uint64 ) + sizeof( uint32 ) * 2];
        uint8* pShuffle = rawBytes + sizeof( uint64 );
        uint8* pIndex   = pShuffle + sizeof( uint32 );
        ByteOrderCodec::writeUint64( rawBytes, dealID );
        ByteOrderCodec::writeUint32( pShuffle, shuffleIndex );
        DeterministicRandom32::shuffleWithIndex( _cards, [&]( size_t count )
        {
            ByteOrderCodec::writeUint32( pIndex, static_cast<uint32>( count ) );
            const uint64 value = SecureUtil::sipHash24( key, rawBytes, sizeof( rawBytes ) ); // 64 비트라 한 덱 크기로 나눈 치우침은 무시할 만하다
            return static_cast<size_t>( value % count );
        } );
    }

    bool CardPile::deal( vector<CardPile>& inoutHands, int32 cardsEach )
    {
        Card card;
        for ( int32 round = 0; round < cardsEach; ++round )
        {
            for ( CardPile& hand : inoutHands )
            {
                if ( draw( card ) == false )
                    return false;
                hand.push( card );
            }
        }
        return true;
    }

    void CardPile::validateRead( ValidationContext& context ) const
    {
        // 더미에는 빈 카드가 들어가지 않는다. 겹친 번호는 `takeByID` 가 앞의 것만 찾아 뒤의 것이 남는다.
        if ( isPileSetValid( { this }, []( const Card& card )
        { return card.isValid(); } ) == false )
            context.addError( "CardPile: an empty card or a repeated card id in the pile" );
    }

    bool CardPile::isStandardCard( const Card& card )
    {
        constexpr int32 kRankCount = StandardRank::kKing;
        if ( card._id >= StandardSuit::kCount * kRankCount )
            return false;
        // `makeStandardDeck` 의 번호 규칙 — 번호만 보면 같은 에이스를 번호만 달리해 여러 장 만들 수 있다.
        return card._suit == card._id / kRankCount && card._rank == card._id % kRankCount + StandardRank::kAce;
    }

    string CardPile::makeStandardCardText( const Card& card )
    {
        constexpr utf8 kSuitMarks[] = { 'c', 'd', 'h', 's' };
        if ( card._suit >= StandardSuit::kCount )
            return string( "JK" );
        StringBuilder text;
        switch ( card._rank )
        {
            case StandardRank::kAce:
                text.append( 'A' );
                break;
            case StandardRank::kJack:
                text.append( 'J' );
                break;
            case StandardRank::kQueen:
                text.append( 'Q' );
                break;
            case StandardRank::kKing:
                text.append( 'K' );
                break;
            default:
                text.append( static_cast<int32>( card._rank ) );
                break;
        }
        text.append( kSuitMarks[card._suit] );
        return text.toString();
    }

    bool CardPile::hasDuplicateID( const vector<const CardPile*>& piles )
    {
        vector<uint16> ids;
        for ( const CardPile* pPile : piles )
        {
            for ( const Card& card : pPile->_cards )
            {
                ids.push_back( card._id );
            }
        }
        VectorUtil::sort( ids ); // 꾸민 바이트의 긴 목록이 제곱 시간을 쓰지 않게 정렬해 본다
        return std::adjacent_find( ids.begin(), ids.end() ) != ids.end();
    }

    void CardPile::makeStandardDeck( CardPile& outPile, int32 jokerCount )
    {
        outPile.clear();
        uint16 cardID = 0;
        for ( int32 suit = 0; suit < StandardSuit::kCount; ++suit )
        {
            for ( int32 rank = StandardRank::kAce; rank <= StandardRank::kKing; ++rank )
            {
                outPile.push( Card{ cardID++, static_cast<uint8>( suit ), static_cast<uint8>( rank ) } );
            }
        }
        for ( int32 jokerIndex = 0; jokerIndex < jokerCount; ++jokerIndex )
        {
            outPile.push( Card{ cardID++, StandardSuit::kJoker, 0 } );
        }
    }

    void CardPile::makePileInDrawOrder( const vector<Card>& cardsInDrawOrder, CardPile& outPile )
    {
        outPile.clear();
        for ( size_t index = cardsInDrawOrder.size(); index > 0; --index )
        {
            outPile.push( cardsInDrawOrder[index - 1] );
        }
    }

    void CardAction::encodeAction( const CardAction& action, vector<uint8>& outBuffer )
    {
        outBuffer.clear();
        outBuffer.reserve( kEncodedSize );
        outBuffer.push_back( kTag );
        outBuffer.push_back( action._type );
        ByteOrderCodec::appendUint16( outBuffer, action._cardID );
        ByteOrderCodec::appendUint16( outBuffer, action._targetID );
        ByteOrderCodec::appendUint32( outBuffer, static_cast<uint32>( action._amount ) );
    }

    bool CardAction::decodeAction( const vector<uint8>& buffer, CardAction& outAction )
    {
        if ( static_cast<int32>( buffer.size() ) != kEncodedSize || buffer[0] != kTag )
            return false;
        ByteReader reader( buffer.data(), buffer.size() );
        (void)reader.readUint8(); // 위에서 본 표식
        outAction._type     = reader.readUint8();
        outAction._cardID   = reader.readUint16();
        outAction._targetID = reader.readUint16();
        outAction._amount   = static_cast<int32>( reader.readUint32() );
        return true;
    }
} // namespace sw
