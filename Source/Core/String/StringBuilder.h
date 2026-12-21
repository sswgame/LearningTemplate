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
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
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
         * @brief 뒤에 @p additionalSize 바이트를 더 담을 칸을 잡습니다(모자라면 힙으로 두 배씩 늘립니다).
         * @details 늘리지 못하면(할당 실패 · 4 GiB 넘음) 멈춘다. 잘린 글을 돌려주면 로그 · 경로 · 키가 조용히 틀린 값이 된다
         *          (언리얼 `TStringBuilder` 도 자르지 않고 늘리며, 할당 실패는 메모리 부족 크래시다).
         *          빠른 길(비교 하나)은 인라인이고 늘리는 길만 `growCapacity` 를 부른다. 통째로 인라인하지 않으면 스택 버퍼 안의 append 마다 함수 호출이다.
         */
        SW_INLINE void ensureCapacity( size_t additionalSize )
        {
            const size_t requiredCapacity = static_cast<size_t>( _length ) + additionalSize + 1;
            if ( requiredCapacity > _capacity )
                (void)growCapacity( requiredCapacity ); // 옛 힙 버퍼는 여기서 풀린다
        }

        /** @brief string_view 문자열을 뒤에 이어 붙입니다. */
        SW_INLINE StringBuilder& append( string_view sv )
        {
            if ( sv.empty() )
                return *this;

            // 자기 내용을 이어 붙이면(`sb.append( sb.view() )`) 늘리는 순간 원본이 해제된다. 위치를 떠 뒀다가 새 버퍼에서 다시 가리킨다.
            const utf8*  pSource      = sv.data();
            const bool   bInside      = ( _pBuffer <= pSource ) && ( pSource < _pBuffer + _capacity );
            const size_t sourceOffset = bInside ? static_cast<size_t>( pSource - _pBuffer ) : 0;
            ensureCapacity( sv.size() );
            const uint32 svSize = static_cast<uint32>( sv.size() ); // 위에서 4 GiB 아래로 잡혔다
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
            ensureCapacity( strLength );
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
            ensureCapacity( 1 );
            _pBuffer[_length++] = c;
            _pBuffer[_length]   = '\0';
            return *this;
        }

        /**
         * @brief 32비트 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const int32 value )
        {
            ensureCapacity( constant::buffer::kMax16 );
            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /**
         * @brief 32비트 부호 없는 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const uint32 value )
        {
            ensureCapacity( constant::buffer::kMax16 );
            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /**
         * @brief 64비트 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const int64 value )
        {
            ensureCapacity( constant::buffer::kMax32 );
            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /**
         * @brief 64비트 부호 없는 정수를 버퍼에 할당 없이 포맷해 이어 붙입니다.
         */
        SW_INLINE StringBuilder& append( const uint64 value )
        {
            ensureCapacity( constant::buffer::kMax32 );
            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /** @brief 32비트 실수를 버퍼에 할당 없이 포맷해 이어 붙입니다. */
        SW_INLINE StringBuilder& append( const float32 value )
        {
            ensureCapacity( constant::buffer::kMax32 );
            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /** @brief 64비트 실수를 버퍼에 할당 없이 포맷해 이어 붙입니다. */
        SW_INLINE StringBuilder& append( const float64 value )
        {
            ensureCapacity( constant::buffer::kMax64 );
            _length += StringUtil::formatNumber( _pBuffer + _length, _capacity - _length, value );
            return *this;
        }

        /** @brief 포맷 문자열과 가변 인자를 포맷해 이어 붙입니다. */
        template <typename... Args>
        SW_INLINE StringBuilder& appendFormat( string_view format, Args&&... args )
        {
            if ( format.empty() )
                return *this;

            // 모자라면 같은 인자 팩을 한 번 더 넘기므로 forward 하지 않는다(옮긴 인자는 두 번째에 빈 값이 된다).
            // 첫 쓰기가 다 쓰는 데 드는 길이를 알려 주므로 그만큼 늘려 한 번만 다시 쓴다(언리얼 `TStringBuilder::Appendf` 는 두 배씩 늘려 되풀이한다).
            const FormatResult result = formatInto( _pBuffer + _length, _capacity - _length, format, args... );
            if ( result.isTruncated() == false )
            {
                _length += result.getLength();
                return *this;
            }

            // 글 인자가 자기 `view()` 일 수 있다. 옛 힙 버퍼는 다시 쓴 뒤에 놓는다(`append( string_view )` 의 다시 가리키기와 같은 까닭).
            const MemoryBlock  previousBuffer = growCapacity( static_cast<size_t>( _length ) + result.getRequiredLength() + 1 );
            const FormatResult retried        = formatInto( _pBuffer + _length, _capacity - _length, format, args... );
            _length += retried.getLength();
            return *this;
        }

        /**
         * @brief 서식 글을 @p inoutText 뒤에 붙입니다. `string` 대상의 서식 이어 붙이기 정본이다 — 호출부마다 임시 빌더를 만들어 `view()` 를 붙이지 않는다.
         * @details 서식은 이 빌더 크기의 지역 빌더에 한 번 쓴다(`StringUtil` 은 이 헤더가 include 하므로 거기에 둘 수 없다). 부르는 모양: `StringBuilder<>::appendFormatTo( text, "%#", value )`.
         */
        template <typename... Args>
        static void appendFormatTo( string& inoutText, string_view format, Args&&... args )
        {
            StringBuilder part;
            part.appendFormat( format, args... );
            inoutText.append( part.view() );
        }

        /**
         * @brief 서식 글 한 줄을 @p outListText(`vector<string>` 류) 뒤에 더합니다. 줄 목록(문제 · 실패 · 인자)을 짓는 호출부가 임시 빌더 · `appendFormat` · `emplace_back( view() )` 세 줄을 쓰지 않게 한다.
         * @details 부르는 모양: `StringBuilder<>::emplaceFormatTo( listProblem, "%#: %#", label, name )`.
         */
        template <typename TTextList, typename... Args>
        static void emplaceFormatTo( TTextList& outListText, string_view format, Args&&... args )
        {
            StringBuilder line;
            line.appendFormat( format, args... );
            outListText.emplace_back( line.view() );
        }

        /** @brief 널 종료 C 문자열 포인터를 반환합니다. */
        SW_INLINE const utf8* c_str() const noexcept { return _pBuffer; }

        /** @brief 현재 내용을 string_view 로 반환합니다. */
        SW_INLINE string_view view() const noexcept { return string_view( _pBuffer, _length ); }

        /** @brief 현재 내용을 소유 문자열로 복사해 반환합니다(언리얼 `TStringBuilder::ToString`). */
        [[nodiscard]] string toString() const { return string( _pBuffer, _length ); }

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

        /**
         * @brief 비밀 값을 담았던 버퍼를 통째로 지운 뒤 비웁니다(스택 버퍼와 힙 버퍼의 용량 전체).
         * @details 비밀이 든 글을 `toString` 으로 꺼낸 뒤 부릅니다.
         *          shortcut: 힙으로 두 번 이상 늘며 놓인 옛 힙 블록은 지우지 않는다(스택 버퍼 용량 안에 드는 글은 늘지 않아 해당 없음), 비밀을 스택 용량을 넘겨 쓰게 되면 늘리기에서 옛 블록을 지우게 올린다.
         */
        void secureZero() noexcept
        {
            Memory::secureZero( _arrStaticBuffer, Capacity );
            if ( _dynamicBuffer.isValid() )
                Memory::secureZero( _pBuffer, _capacity );
            _length     = 0;
            _pBuffer[0] = '\0';
        }

    private:
        /**
         * @brief 용량을 @p requiredCapacity 이상으로 두 배씩 늘립니다(`ensureCapacity` 의 느린 길 — 인라인하지 않는다).
         * @details 길이가 `uint32` 라 4 GiB 를 넘거나 할당이 실패하면 멈춘다. 멈춤 보고는 stderr 에 먼저 쓰므로, 로거가 이 클래스를 다시 써서
         *          또 실패해도 첫 줄은 남는다. 옛 힙 버퍼(스택 버퍼였으면 빈 블록)를 돌려주므로 부르는 쪽이 놓을 때를 정한다.
         */
        [[nodiscard]] SW_NOINLINE MemoryBlock growCapacity( size_t requiredCapacity )
        {
            constexpr size_t kMaxCapacity = std::numeric_limits<uint32>::max();
            if ( requiredCapacity > kMaxCapacity )
                SW_LOW_LEVEL_FATAL( "StringBuilder: %zu bytes exceed the uint32 length limit", requiredCapacity );

            size_t newCapacity = MathUtil::max( static_cast<size_t>( _capacity ) * 2, size_t{ 32 } );
            while ( newCapacity < requiredCapacity )
            {
                newCapacity *= 2;
            }
            newCapacity = MathUtil::min( newCapacity, kMaxCapacity );

            MemoryBlock newBuffer = MemoryBlock::allocate( newCapacity * sizeof( utf8 ) );
            Memory::copy( newBuffer.get(), _pBuffer, _length + 1 );

            MemoryBlock previousBuffer = std::move( _dynamicBuffer );
            _dynamicBuffer             = std::move( newBuffer );
            _pBuffer                   = _dynamicBuffer.getAs<utf8>();
            _capacity                  = static_cast<uint32>( newCapacity );
            return previousBuffer;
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
