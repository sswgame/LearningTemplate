/**
 * @file StringBuilder.h
 * @brief 고정 크기 스택 버퍼로 시작해 용량을 넘으면 힙으로 늘어나는 문자열 빌더(sw::StringBuilder)입니다.
 *
 * [구조와 최적화]
 * 1. 스택 · 힙 혼합 저장: 템플릿 인자 `Capacity` 크기의 스택 배열(`_arrStaticBuffer`)에서 할당 없이 시작합니다.
 * 2. 용량 증가(`ensureCapacity`): 스택 용량을 넘을 때만 힙 버퍼(`_dynamicBuffer`)를 두 배씩 늘려 할당하고 포인터를 바꿉니다.
 * 3. 제자리 포맷(`appendFormat`): 타입 안전 포맷터로 스택 · 힙 버퍼에 바로 포맷해 임시 std::string 을 만들지 않습니다.
 * 4. 이동: 힙 버퍼를 가지고 있으면 복사 없이 포인터만 넘깁니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

namespace sw
{
    template <uint32 Capacity = 256>
    /**
     * @class StringBuilder
     * @brief 처음에는 고정 용량 스택 버퍼로 할당 없이 동작하고, 필요하면 힙 버퍼로 자동으로 늘어나는 문자열 빌더입니다.
     */
    class StringBuilder
    {
    public:
        /**
         * @brief 스택 버퍼(_arrStaticBuffer)를 처음 버퍼로 두고 널 문자로 끝냅니다.
         * @note `_arrStaticBuffer` 는 일부러 값 초기화하지 않습니다. 아래에서 `[0] = '\0'` 으로 널 종료를 세우고, 이후 모든
         *       쓰기가 `_length` 와 종료 문자를 함께 유지하므로 `Capacity` 바이트를 0 으로 채우는 것은 낭비입니다. 직렬화는
         *       스칼라 값 하나마다 StringBuilder<8192> 를 만들기 때문에, 0 으로 채우면 값 하나를 쓸 때마다 8KB memset 이 됩니다.
         */
        StringBuilder() noexcept
            : _dynamicBuffer{}
            , _pBuffer{ _arrStaticBuffer }
            , _capacity{ Capacity }
            , _length{ 0 }
        {
            _arrStaticBuffer[0] = '\0';
        }

        /**
         * @brief 힙 버퍼(`_dynamicBuffer`)는 소유 형식이 해제합니다.
         */
        ~StringBuilder() = default;

        /** @brief 복사를 금지합니다. */
        StringBuilder( const StringBuilder& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        StringBuilder& operator=( const StringBuilder& ) = delete;

        /**
         * @brief 힙 버퍼를 가지고 있으면 포인터를 넘겨받고, 스택 버퍼면 내용을 복사합니다.
         */
        StringBuilder( StringBuilder&& other ) noexcept
            : _dynamicBuffer{}
            , _pBuffer{ _arrStaticBuffer }
            , _capacity{ Capacity }
            , _length{ 0 }
        {
            takeBufferFrom( other );
        }

        /**
         * @brief 가지고 있던 힙 버퍼를 정리한 뒤, 상대의 버퍼를 넘겨받습니다.
         */
        StringBuilder& operator=( StringBuilder&& other ) noexcept
        {
            if ( this != &other )
                takeBufferFrom( other );
            return *this;
        }

        /**
         * @brief 힙 버퍼를 할당하거나 용량을 늘립니다(두 배씩 늘립니다).
         * @return 요청한 만큼 담을 수 있으면 true. false 면 버퍼는 손대지 않은 그대로입니다.
         * @details 할당이 실패하면(nullptr) 아무것도 바꾸지 않습니다 — 결과를 확인하지 않고 복사하면 `_pBuffer` 가 nullptr 인 채로
         *          `_capacity` 만 커져서 그 뒤의 모든 append 가 nullptr 에 씁니다. 지금까지 쌓은 내용이 그대로 남고,
         *          호출하는 쪽은 잘린 문자열을 보게 됩니다.
         *
         *          여기서 로그를 남기지 않는 이유는 로거 자신이 이 클래스를 쓰기 때문입니다(`formatString.h` 가 stderr 로 직접
         *          출력하는 것과 같은 이유입니다).
         *          빠른 길(비교 하나)은 인라인이고 늘리는 길만 `growCapacity` 를 부른다. 통째로 인라인하지 않으면 스택 버퍼 안의 append 마다 함수 호출이다.
         */
        [[nodiscard]] SW_INLINE bool ensureCapacity( uint32 additionalSize )
        {
            const uint32 requiredCapacity = _length + additionalSize + 1;
            if ( requiredCapacity <= _capacity )
                return true;
            return growCapacity( requiredCapacity );
        }

        /** @brief string_view 문자열을 뒤에 이어 붙입니다. */
        SW_INLINE StringBuilder& append( string_view sv )
        {
            if ( sv.empty() )
                return *this;

            const uint32 svSize = static_cast<uint32>( sv.size() );
            // 자기 내용을 이어 붙이면(`sb.append( sb.view() )`) 늘리는 순간 원본이 해제된다. 위치를 떠 뒀다가 새 버퍼에서 다시 가리킨다.
            const utf8*  pSource      = sv.data();
            const bool   bInside      = ( _pBuffer <= pSource ) && ( pSource < _pBuffer + _capacity );
            const size_t sourceOffset = bInside ? static_cast<size_t>( pSource - _pBuffer ) : 0;
            if ( ensureCapacity( svSize ) == false )
                return *this;
            if ( bInside )
                pSource = _pBuffer + sourceOffset;

            std::memcpy( _pBuffer + _length, pSource, svSize ); // 길이 · 포인터는 위에서 봤다 — 검사 있는 `Memory::copy` 를 거치지 않는다
            _length += svSize;
            _pBuffer[_length] = '\0';
            return *this;
        }

        /** @brief 널 종료 C 문자열을 뒤에 이어 붙입니다. */
        SW_INLINE StringBuilder& append( const utf8* pStr )
        {
            if ( pStr == nullptr )
                return *this;

            const uint32 strLength = StringUtil::strlen( pStr );
            return append( pStr, strLength );
        }

        /** @brief 길이가 정해진 C 문자열을 뒤에 이어 붙입니다(strlen 비용을 아낍니다). */
        SW_INLINE StringBuilder& append( const utf8* pStr, const uint32 strLength )
        {
            if ( pStr == nullptr || strLength == 0 )
                return *this;

            // `append( string_view )` 와 같은 이유로 자기 버퍼를 가리키면 늘린 뒤 다시 가리킨다.
            const bool   bInside      = ( _pBuffer <= pStr ) && ( pStr < _pBuffer + _capacity );
            const size_t sourceOffset = bInside ? static_cast<size_t>( pStr - _pBuffer ) : 0;
            if ( ensureCapacity( strLength ) == false )
                return *this;
            if ( bInside )
                pStr = _pBuffer + sourceOffset;

            std::memcpy( _pBuffer + _length, pStr, strLength );
            _length += strLength;
            _pBuffer[_length] = '\0';
            return *this;
        }

        /** @brief 문자 하나를 뒤에 붙입니다. */
        SW_INLINE StringBuilder& append( const utf8 c )
        {
            if ( ensureCapacity( 1 ) == false )
                return *this;

            _pBuffer[_length++] = c;
            _pBuffer[_length]   = '\0';
            return *this;
        }

        /**
         * @brief 32비트 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const int32 value )
        {
            if ( ensureCapacity( constant::buffer::kMax16 ) == false )
                return *this;

            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /**
         * @brief 32비트 부호 없는 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const uint32 value )
        {
            if ( ensureCapacity( constant::buffer::kMax16 ) == false )
                return *this;

            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /**
         * @brief 64비트 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const int64 value )
        {
            if ( ensureCapacity( constant::buffer::kMax32 ) == false )
                return *this;

            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /**
         * @brief 64비트 부호 없는 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const uint64 value )
        {
            if ( ensureCapacity( constant::buffer::kMax32 ) == false )
                return *this;

            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /** @brief 32비트 실수를 버퍼에 할당 없이 포맷해 이어 붙입니다. */
        SW_INLINE StringBuilder& append( const float32 value )
        {
            if ( ensureCapacity( constant::buffer::kMax32 ) == false )
                return *this;

            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /** @brief 64비트 실수를 버퍼에 할당 없이 포맷해 이어 붙입니다. */
        SW_INLINE StringBuilder& append( const float64 value )
        {
            if ( ensureCapacity( constant::buffer::kMax64 ) == false )
                return *this;

            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /** @brief 포맷 문자열과 가변 인자를 포맷해 이어 붙입니다. */
        template <typename... Args>
        SW_INLINE StringBuilder& appendFormat( string_view format, Args&&... args )
        {
            if ( format.empty() )
                return *this;

            uint32 available = _capacity - _length;
            if ( available < 2 )
            {
                if ( ensureCapacity( 256 ) == false )
                    return *this;

                available = _capacity - _length;
            }

            for ( ;; )
            {
                // 재시도 루프라서 forward 하지 않는다. std::forward 는 한 번만 쓰기로 한 약속인데, 여기서는 버퍼가 모자라면
                // 같은 인자 팩을 다시 넘긴다. formatstring 이 인자를 읽기만 해서 문제가 없지만, 인자를 옮길 여지가 생기는
                // 순간 두 번째 시도가 빈 값을 출력한다.
                formatstring( _pBuffer + _length, available, format, args... );
                const uint32 written = StringUtil::strlen( _pBuffer + _length );

                // formatstring 이 available - 1 근처까지 채웠다면 버퍼가 모자랐을 수 있으므로, 늘린 뒤 다시 시도한다. 잘릴 때 UTF-8 글자 시작까지
                // 최대 3 바이트 물러나 끝까지 채우지 않으므로 그 여유만큼 먼저 본다 — 예전에는 한글이 경계에 걸려 잘린 출력을 다 들어갔다고 봤다(감사 C-10).
                constexpr uint32 kMaxUTF8BackOffBytes = 3;
                if ( written + kMaxUTF8BackOffBytes < available - 1 )
                {
                    _length += written;
                    return *this;
                }

                _pBuffer[_length] = '\0';

                // 늘리지 못하면 여기서 끝낸다. 실패를 확인하지 않으면 `available` 이 그대로라, 같은 크기로 다시 포맷하고
                // 다시 늘리려는 루프가 끝없이 돈다.
                if ( ensureCapacity( available ) == false )
                    return *this;

                available = _capacity - _length;
            }
        }

        /** @brief 널 종료 C 문자열 포인터를 반환합니다. */
        SW_INLINE const utf8* c_str() const noexcept { return _pBuffer; }

        /** @brief 현재 내용을 string_view 로 반환합니다. */
        SW_INLINE string_view view() const noexcept { return string_view( _pBuffer, _length ); }

        /** @brief 현재 문자열 길이를 반환합니다(널 문자 제외). */
        SW_INLINE uint32 size() const noexcept { return _length; }

        /** @brief 현재 버퍼 용량을 반환합니다. */
        SW_INLINE uint32 capacity() const noexcept { return _capacity; }

        /** @brief 내용을 비웁니다(버퍼 메모리는 그대로 둡니다). */
        SW_INLINE void clear() noexcept
        {
            _length     = 0;
            _pBuffer[0] = '\0';
        }

    private:
        /** @brief 용량을 @p requiredCapacity 이상으로 두 배씩 늘립니다(`ensureCapacity` 의 느린 길 — 인라인하지 않는다). 할당이 실패하면 false 이고 버퍼는 그대로입니다. */
        [[nodiscard]] SW_NOINLINE bool growCapacity( uint32 requiredCapacity )
        {
            uint32 newCapacity = MathUtil::max( _capacity * 2, 32u );
            while ( newCapacity < requiredCapacity )
            {
                newCapacity *= 2;
            }

            MemoryBlock newBuffer = MemoryBlock::allocate( newCapacity * sizeof( utf8 ) );
            if ( newBuffer.isValid() == false )
                return false;

            Memory::copy( newBuffer.get(), _pBuffer, _length + 1 );

            _dynamicBuffer = std::move( newBuffer ); // 옛 힙 버퍼는 여기서 풀린다
            _pBuffer       = _dynamicBuffer.getAs<utf8>();
            _capacity      = newCapacity;
            return true;
        }

        /**
         * @brief 상대의 내용을 넘겨받고 상대를 빈 스택 버퍼 상태로 되돌립니다. 힙 버퍼는 포인터째 가져오고, 스택 버퍼는 복사합니다.
         * @note 지금 가진 힙 버퍼는 넘겨받는 대입에서 소유 형식이 풉니다.
         */
        void takeBufferFrom( StringBuilder& other ) noexcept
        {
            const bool bOtherHeap = other._dynamicBuffer.isValid();
            _dynamicBuffer        = std::move( other._dynamicBuffer );
            _capacity             = other._capacity;
            _length               = other._length;
            if ( bOtherHeap )
            {
                _pBuffer        = _dynamicBuffer.getAs<utf8>();
                other._pBuffer  = other._arrStaticBuffer;
                other._capacity = Capacity;
            }
            else
            {
                Memory::copy( _arrStaticBuffer, other._arrStaticBuffer, other._length + 1 );
                _pBuffer = _arrStaticBuffer;
            }
            other._length             = 0;
            other._arrStaticBuffer[0] = '\0';
        }

    private:
        utf8        _arrStaticBuffer[Capacity];
        MemoryBlock _dynamicBuffer;
        utf8*       _pBuffer;
        uint32      _capacity;
        uint32      _length;
    };
} // namespace sw
