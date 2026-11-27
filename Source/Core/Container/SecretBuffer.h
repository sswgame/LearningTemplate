/**
 * @file SecretBuffer.h
 * @brief 비밀이 지나가는 바이트 버퍼입니다(토큰을 실은 받은 줄 · 키를 실은 HTTP 요청).
 * @details `vector` · `string` 은 늘릴 때 옛 블록을 지우지 않고 놓고, 앞을 `erase` 하면 밀고 남은 꼬리를 용량 안에 그대로 둔다. 그 바이트가 힙에 남는다.
 *          이 형식은 늘리기 · 앞 덜기 · 비우기 · 사라짐을 한 곳에서 하며 그때마다 놓는 바이트를 지운다(`Memory::wipe`). 복사는 막는다(지울 책임 없는 사본이 생긴다).
 *          값을 보는 곳은 `view` · `data` 뿐이고, 꺼낸 사본은 꺼낸 쪽이 지운다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /**
     * @class SecretBuffer
     * @brief 지우며 늘고 주는 바이트 버퍼입니다. 크기 밖 용량에는 비밀이 남지 않습니다.
     */
    class SecretBuffer
    {
    public:
        SecretBuffer() = default;
        ~SecretBuffer() { wipe(); }

        SecretBuffer( const SecretBuffer& )            = delete;
        SecretBuffer& operator=( const SecretBuffer& ) = delete;
        // 옮기기는 블록을 넘기기만 해 사본이 생기지 않는다(연결 목록의 `erase` · 재할당이 쓴다)
        SecretBuffer( SecretBuffer&& other ) noexcept
            : _bytes{ std::move( other._bytes ) }
        {
            other._bytes.clear();
        }
        SecretBuffer& operator=( SecretBuffer&& other ) noexcept
        {
            if ( this != &other )
            {
                wipe();
                _bytes = std::move( other._bytes );
                other._bytes.clear();
            }
            return *this;
        }

        /** @brief 뒤에 덧붙입니다. 용량이 모자라면 새 블록으로 옮기고 옛 블록을 지운 뒤 놓습니다. */
        void append( const void* pData, size_t size )
        {
            if ( size == 0 )
                return;
            const size_t oldSize = _bytes.size();
            if ( _bytes.capacity() - oldSize < size )
            {
                const size_t  doubled = _bytes.capacity() * 2;
                vector<uint8> grown;
                grown.reserve( doubled > oldSize + size ? doubled : oldSize + size );
                grown.assign( _bytes.begin(), _bytes.end() );
                wipe();
                _bytes.swap( grown ); // 지운 옛 블록은 `grown` 과 함께 놓인다
            }
            const uint8* const pBytes = static_cast<const uint8*>( pData );
            _bytes.insert( _bytes.end(), pBytes, pBytes + size );
        }
        void append( string_view text ) { append( text.data(), text.size() ); }
        void appendByte( uint8 value ) { append( &value, 1 ); }
        /** @brief 담긴 바이트를 지우고 @p pData 로 바꿉니다. */
        void assign( const void* pData, size_t size )
        {
            wipe();
            append( pData, size );
        }

        /** @brief 앞 @p size 바이트(크기보다 크면 전부)를 덜어 냅니다. 남은 바이트를 앞으로 밀고, 밀려 빈 꼬리를 지웁니다. */
        void consumeFront( size_t size )
        {
            const size_t count = size < _bytes.size() ? size : _bytes.size();
            if ( count == 0 )
                return; // 덜 것이 없으면 남은 바이트를 제자리로 옮기지 않는다(HTTP/2 는 프레임이 덜 왔을 때마다 0 을 부른다)
            const size_t rest = _bytes.size() - count;
            if ( rest > 0 )
                Memory::move( _bytes.data(), _bytes.data() + count, rest );
            Memory::wipe( _bytes.data() + rest, count );
            _bytes.resize( rest );
        }

        /**
         * @brief 담긴 바이트를 지우고 크기를 @p size(0 으로 채움)로 바꾼 뒤 쓸 자리를 줍니다. 바깥 코덱(압축 · 복원)이 결과를 바로 쓸 때만 씁니다.
         * @details 용량이 모자라면 지운 옛 블록을 놓고 새로 잡는다. 다 쓴 뒤 남는 꼬리는 `truncate` 로 지운다.
         */
        uint8* resetForWrite( size_t size )
        {
            wipe();
            if ( _bytes.capacity() < size )
            {
                vector<uint8> grown;
                grown.reserve( size );
                _bytes.swap( grown ); // 지운 옛 블록은 `grown` 과 함께 놓인다
            }
            _bytes.resize( size );
            return _bytes.data();
        }
        /** @brief 앞 @p size 바이트만 남기고 뒤를 지웁니다. 크기보다 크면 아무것도 하지 않습니다. */
        void truncate( size_t size )
        {
            if ( size >= _bytes.size() )
                return;
            Memory::wipe( _bytes.data() + size, _bytes.size() - size );
            _bytes.resize( size );
        }

        /** @brief 두 버퍼의 블록을 맞바꿉니다. 사본이 생기지 않고 두 용량을 모두 다시 쓴다(받는 쪽 · 꺼내는 쪽이 번갈아 쓰는 아레나). */
        void swap( SecretBuffer& other ) noexcept { _bytes.swap( other._bytes ); }

        /** @brief 담긴 바이트를 지우고 비웁니다(용량은 둔다). */
        void wipe()
        {
            if ( _bytes.empty() == false )
                Memory::wipe( _bytes.data(), _bytes.size() );
            _bytes.clear();
        }

        const uint8* data() const { return _bytes.data(); }
        size_t       size() const { return _bytes.size(); }
        bool         empty() const { return _bytes.empty(); }
        string_view  view() const { return string_view( reinterpret_cast<const utf8*>( _bytes.data() ), _bytes.size() ); }

    private:
        vector<uint8> _bytes{};
    };
} // namespace sw
