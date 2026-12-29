/**
 * @file ProfileNameArena.h
 * @brief 계측 지점 · 그래프 이름을 프로세스 수명으로 복사해 두는 고정 크기 저장소입니다(`ProfilerBackend` 의 이름 저장소).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"

#include <cstring>

namespace sw
{
    /**
     * @class ProfileNameArena
     * @brief 문자열을 복사해 두고 같은 문자열이면 같은 주소를 돌려줍니다. 잠금은 쓰는 쪽이 잡습니다.
     * @details 지점 하나는 이름 · 함수 · 파일 셋을 함께 담는다(`internAll`). 하나라도 못 담으면 아무것도 담지 않는다.
     *          외부 뷰어(Tracy)는 함수 · 파일 칸을 nullptr 검사 없이 문자열로 읽기 때문이다.
     *          같은 문자열 찾기는 저장소 전체를 훑는다. 지점 수백 개를 한 번씩 등록하는 일이라 비용이 되지 않는다.
     */
    template <uint32 kBytes>
    class ProfileNameArena
    {
    public:
        /** @brief @p pText 를 담고 그 주소를 돌려줍니다. nullptr 는 빈 문자열로 담습니다. 자리가 없으면 nullptr 입니다. */
        [[nodiscard]] const utf8* intern( const utf8* pText )
        {
            const utf8* const textArray[] = { pText };
            const utf8*       outArray[]  = { nullptr };
            return internAll( textArray, outArray ) ? outArray[0] : nullptr;
        }

        /**
         * @brief @p textList 를 모두 담고 주소를 @p outList 의 같은 자리에 적습니다. 모두 담을 자리가 없으면 아무것도 담지 않고 false 입니다.
         * @details nullptr 는 빈 문자열로 담는다.
         */
        [[nodiscard]] bool internAll( span<const utf8* const> textList, span<const utf8*> outList )
        {
            SW_ASSERT( textList.size() == outList.size() );
            size_t needBytes = 0;
            for ( size_t index = 0; index < textList.size(); ++index )
            {
                const utf8* const pText = orEmpty( textList[index] );
                if ( find( pText ) != nullptr || isEarlierInBatch( textList, index ) )
                    continue;
                needBytes += std::strlen( pText ) + 1u;
            }
            if ( _usedBytes + needBytes > kBytes )
                return false;
            for ( size_t index = 0; index < textList.size(); ++index )
            {
                outList[index] = append( orEmpty( textList[index] ) );
            }
            return true;
        }

    private:
        friend struct ProfileNameArenaTestAccess; ///< 테스트만 비공개 멤버를 본다

        static const utf8* orEmpty( const utf8* pText ) { return pText != nullptr ? pText : ""; }

        static bool isEarlierInBatch( span<const utf8* const> textList, size_t index )
        {
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( std::strcmp( orEmpty( textList[earlier] ), orEmpty( textList[index] ) ) == 0 )
                    return true;
            }
            return false;
        }

        const utf8* find( const utf8* pText ) const
        {
            const size_t length = std::strlen( pText );
            uint32       cursor = 0;
            while ( cursor < _usedBytes )
            {
                const utf8*  pExisting      = &_byteArray[cursor];
                const size_t existingLength = std::strlen( pExisting );
                if ( existingLength == length && Memory::compare( pExisting, pText, length ) == 0 )
                    return pExisting;
                cursor += static_cast<uint32>( existingLength ) + 1u;
            }
            return nullptr;
        }

        /** @brief 자리는 `internAll` 이 이미 셌다. */
        const utf8* append( const utf8* pText )
        {
            const utf8* const pExisting = find( pText );
            if ( pExisting != nullptr )
                return pExisting;
            const size_t length = std::strlen( pText );
            utf8* const  pCopy  = &_byteArray[_usedBytes];
            Memory::copy( pCopy, pText, length );
            pCopy[length] = '\0';
            _usedBytes += static_cast<uint32>( length ) + 1u;
            return pCopy;
        }

        /** @brief 담은 바이트 수입니다. */
        uint32 getUsedBytes() const { return _usedBytes; }

    private:
        utf8   _byteArray[kBytes]{};
        uint32 _usedBytes{ 0 };
    };
} // namespace sw
