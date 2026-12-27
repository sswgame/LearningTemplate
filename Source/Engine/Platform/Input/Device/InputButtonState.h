/**
 * @file InputButtonState.h
 * @brief 이벤트로 눌림이 들어오는 장치(키보드 · 마우스 · 터치)의 버튼 비트입니다. 눌림, 이번 프레임에 누른 순간, 뗀 순간을 함께 쥔다.
 * @details 패드는 폴링한 버튼 값을 지난 프레임 값과 견주어 순간을 내므로(`GamepadDevice`) 이 형식을 쓰지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 버튼 @p kButtonCount 개의 눌림 · 누른 순간 · 뗀 순간 비트입니다. 범위 밖 번호는 읽으면 false, 쓰면 무시한다. */
    template <size_t kButtonCount>
    class InputButtonState
    {
    public:
        InputButtonState()
            : _downArray{}
            , _pressedArray{}
            , _releasedArray{}
        {
        }

        bool isDown( size_t index ) const { return hasBit( _downArray, index ); }
        bool wasPressed( size_t index ) const { return hasBit( _pressedArray, index ); }
        bool wasReleased( size_t index ) const { return hasBit( _releasedArray, index ); }
        /** @brief 이번 프레임에 어느 버튼이든 새로 눌렸으면 true 입니다(입력 글리프 감지). */
        bool wasAnyPressed() const
        {
            return ContainerUtil::containsIf( _pressedArray, []( const uint64 word )
            { return word != 0; } );
        }

        /** @brief 버튼 @p index 의 눌림을 바꾸고, 바뀐 쪽의 순간 비트(누름 · 뗌)를 켠다. */
        void setDown( size_t index, bool bDown )
        {
            if ( index >= kButtonCount )
                return;
            const size_t word     = index / kWordBits;
            const uint64 bit      = 1ULL << ( index % kWordBits );
            const bool   bWasDown = ( _downArray[word] & bit ) != 0;
            if ( bDown && bWasDown == false )
            {
                _downArray[word] |= bit;
                _pressedArray[word] |= bit;
            }
            else if ( bDown == false && bWasDown )
            {
                _downArray[word] &= ~bit;
                _releasedArray[word] |= bit;
            }
        }
        /** @brief 순간 비트를 지운다(프레임 시작 · 끝). 눌림은 그대로다. */
        void clearEdges()
        {
            for ( size_t word = 0; word < kWordCount; ++word )
            {
                _pressedArray[word]  = 0;
                _releasedArray[word] = 0;
            }
        }
        /** @brief 눌림까지 모두 지운다(포커스를 잃음 · 재동기화). */
        void reset()
        {
            clearEdges();
            for ( uint64& word : _downArray )
            {
                word = 0;
            }
        }

    private:
        static constexpr size_t kWordBits  = 64;
        static constexpr size_t kWordCount = ( kButtonCount + kWordBits - 1 ) / kWordBits;

        static bool hasBit( const uint64 ( &words )[kWordCount], size_t index ) { return index < kButtonCount && ( words[index / kWordBits] & ( 1ULL << ( index % kWordBits ) ) ) != 0; }

        uint64 _downArray[kWordCount];
        uint64 _pressedArray[kWordCount];
        uint64 _releasedArray[kWordCount];
    };
} // namespace sw
