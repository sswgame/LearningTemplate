/**
 * @file SheenBidiTextBidi.cpp
 * @brief 복합 문자 빌드(`SW_ENABLE_COMPLEX_TEXT`)의 `TextBidi::resolveLevels` 입니다. 전체 UAX #9 수준을 SheenBidi 로 구합니다(다른 빌드는 `SimpleTextBidi.cpp`).
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Text/TextBidi.h"

#include <SheenBidi/SheenBidi.h>

namespace sw
{
    namespace
    {
        struct SheenBidiTextBidiInternal
        {
            static void* allocate( SBUInteger size, void* /*pInfo*/ ) { return Memory::allocate( static_cast<size_t>( size ) ); }
            static void* reallocate( void* pBlock, SBUInteger newSize, void* /*pInfo*/ ) { return Memory::reallocate( pBlock, static_cast<size_t>( newSize ) ); }
            static void  free( void* pBlock, void* /*pInfo*/ ) { Memory::free( pBlock ); }

            /**
             * @brief SheenBidi 의 기본 할당자를 엔진 할당기로 바꿉니다. 첫 객체보다 먼저 한 번 부르고 되돌리지 않습니다.
             * @details 출처: https://github.com/Tehreer/SheenBidi/blob/v3.1.0/Headers/SheenBidi/SBAllocator.h ("All functions are optional except allocateBlock and deallocateBlock")
             */
            static void installAllocator()
            {
                [[maybe_unused]] static const bool s_bRouted = []()
                {
                    SBAllocatorProtocol protocol{};
                    protocol.allocateBlock   = &SheenBidiTextBidiInternal::allocate;
                    protocol.reallocateBlock = &SheenBidiTextBidiInternal::reallocate;
                    protocol.deallocateBlock = &SheenBidiTextBidiInternal::free;
                    SBAllocatorSetDefault( SBAllocatorCreate( &protocol, nullptr ) );
                    return true;
                }();
            }
        };
    } // namespace

    void TextBidi::resolveLevels( const vector<uint32>& listCodepoint, TextDirection paragraphDirection, vector<uint8>& outListLevel )
    {
        const uint8 paragraphLevel = getParagraphLevel( paragraphDirection );
        outListLevel.assign( listCodepoint.size(), paragraphLevel );
        if ( listCodepoint.empty() )
            return;

        SheenBidiTextBidiInternal::installAllocator();
        // 코드 포인트 열을 UTF-32 로 넘기면 SheenBidi 의 위치가 곧 코드 포인트 번호다(바이트 위치로 바꿀 일이 없다).
        SBCodepointSequence sequence{};
        sequence.stringEncoding  = SBStringEncodingUTF32;
        sequence.stringBuffer    = const_cast<uint32*>( listCodepoint.data() );
        sequence.stringLength    = static_cast<SBUInteger>( listCodepoint.size() );
        SBAlgorithmRef algorithm = SBAlgorithmCreate( &sequence );
        const SBLevel  baseLevel = static_cast<SBLevel>( paragraphLevel );

        // 단락 구분(B 부류, `\n` 포함)마다 새 문단이다. 문단 수준은 위젯의 흐름 방향이 정한다(첫 강한 문자로 정하지 않는다. 단순 버전과 같은 계약).
        SBUInteger offset = 0;
        while ( offset < sequence.stringLength )
        {
            SBParagraphRef   paragraph = SBAlgorithmCreateParagraph( algorithm, offset, sequence.stringLength - offset, baseLevel );
            const SBUInteger length    = SBParagraphGetLength( paragraph );
            const SBLevel*   pLevel    = SBParagraphGetLevelsPtr( paragraph );
            for ( SBUInteger index = 0; index < length; ++index )
            {
                outListLevel[static_cast<size_t>( offset + index )] = static_cast<uint8>( pLevel[index] );
            }
            SBParagraphRelease( paragraph );
            SW_ASSERT( length > 0 ); // 문단은 적어도 한 코드 포인트다 — 아니면 이 반복이 끝나지 않는다
            if ( length == 0 )
                break;
            offset += length;
        }
        SBAlgorithmRelease( algorithm );
    }
} // namespace sw
