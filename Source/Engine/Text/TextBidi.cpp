#include "pch.h"

#include "Engine/Text/TextBidi.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kLeftDoubleAngleQuote  = 0x00ABu; ///< «
        constexpr uint32 kRightDoubleAngleQuote = 0x00BBu; ///< »
        constexpr uint32 kLeftSingleAngleQuote  = 0x2039u; ///< ‹
        constexpr uint32 kRightSingleAngleQuote = 0x203Au; ///< ›
    } // namespace

    void TextBidi::reorderVisually( const vector<uint8>& listLevel, vector<uint32>& outListIndex )
    {
        const uint32 count = static_cast<uint32>( listLevel.size() );
        outListIndex.resize( count );
        uint8 highest = 0;
        uint8 lowest  = count > 0 ? listLevel[0] : 0;
        for ( uint32 index = 0; index < count; ++index )
        {
            outListIndex[index] = index;
            highest             = listLevel[index] > highest ? listLevel[index] : highest;
            lowest              = listLevel[index] < lowest ? listLevel[index] : lowest;
        }
        // 가장 낮은 홀수 수준은 가장 낮은 수준을 홀수로 올린 것이다. 짝수(2)만 있는 줄은 뒤집지 않는다(두 번 뒤집혀 제자리가 된다).
        const uint8 lowestOdd = static_cast<uint8>( lowest | 1u );
        for ( uint32 level = highest; level >= lowestOdd; --level )
        {
            uint32 index = 0;
            while ( index < count )
            {
                // 눈에 보이는 위치 index 의 수준은 그 위치에 놓인 논리 번호의 수준이다.
                if ( listLevel[outListIndex[index]] < level )
                {
                    ++index;
                    continue;
                }
                uint32 runEnd = index;
                while ( runEnd < count && listLevel[outListIndex[runEnd]] >= level )
                {
                    ++runEnd;
                }
                for ( uint32 left = index, right = runEnd - 1; left < right; ++left, --right )
                {
                    const uint32 swapped = outListIndex[left];
                    outListIndex[left]   = outListIndex[right];
                    outListIndex[right]  = swapped;
                }
                index = runEnd;
            }
        }
    }

    uint32 TextBidi::getMirroredCodepoint( uint32 codepoint )
    {
        switch ( codepoint )
        {
            case '(':
                return ')';
            case ')':
                return '(';
            case '<':
                return '>';
            case '>':
                return '<';
            case '[':
                return ']';
            case ']':
                return '[';
            case '{':
                return '}';
            case '}':
                return '{';
            case kLeftDoubleAngleQuote:
                return kRightDoubleAngleQuote;
            case kRightDoubleAngleQuote:
                return kLeftDoubleAngleQuote;
            case kLeftSingleAngleQuote:
                return kRightSingleAngleQuote;
            case kRightSingleAngleQuote:
                return kLeftSingleAngleQuote;
            default:
                return codepoint;
        }
    }
} // namespace sw
