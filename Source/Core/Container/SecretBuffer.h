/**
 * @file SecretBuffer.h
 * @brief 비밀이 지나가는 바이트 버퍼입니다(토큰을 실은 받은 줄 · 키를 실은 HTTP 요청).
 * @details `vector` · `string` 은 늘릴 때 옛 블록을 지우지 않고 놓고, 앞을 `erase` 하면 밀고 남은 꼬리를 용량 안에 그대로 둔다. 그 바이트가 힙에 남는다.
 *          이 형식은 늘리기 · 앞 덜기 · 비우기 · 사라짐을 한 곳에서 하며 그때마다 놓는 바이트를 지운다(`Memory::secureZero`). 복사는 막는다(지울 책임 없는 사본이 생긴다).
 *          값을 보는 곳은 `view` · `data` 뿐이고, 꺼낸 사본은 꺼낸 쪽이 지운다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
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
        ~SecretBuffer() { secureZero(); }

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
                secureZero();
                _bytes = std::move( other._bytes );
                other._bytes.clear();
            }
            return *this;
        }

        /**
         * @brief 뒤에 덧붙입니다. 용량이 모자라면 새 블록으로 옮기고 옛 블록을 지운 뒤 놓습니다.
         * @details @p pData 가 담긴 바이트 안이면(`b.append( b.data(), n )`) 늘린 뒤 새 블록의 같은 자리에서 읽는다. 옛 블록은 늘리기가 지우고 놓았다.
         */
        void append( const void* pData, size_t size )
        {
            if ( size == 0 )
                return;
            const optional<size_t> inside = findOffsetInside( pData, size );
            uint8* const           pWrite = appendForWrite( size );
            Memory::copy( pWrite, inside.has_value() ? _bytes.data() + *inside : pData, size );
        }
        void append( string_view text ) { append( text.data(), text.size() ); }
        void appendByte( uint8 value ) { append( &value, 1 ); }
        /**
         * @brief 담긴 바이트를 지우고 @p pData 로 바꿉니다.
         * @details @p pData 가 담긴 바이트 안이면 그 구간만 앞으로 당겨 남긴다. 먼저 지우면 원본이 지워진 뒤 읽게 된다.
         */
        void assign( const void* pData, size_t size )
        {
            const optional<size_t> inside = findOffsetInside( pData, size );
            if ( size > 0 && inside.has_value() )
            {
                consumeFront( *inside );
                truncate( size );
                return;
            }
            secureZero();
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
            Memory::secureZero( _bytes.data() + rest, count );
            _bytes.resize( rest );
        }

        /**
         * @brief 담긴 바이트를 지우고 크기를 @p size(0 으로 채움)로 바꾼 뒤 쓸 자리를 줍니다. 바깥 코덱(압축 · 복원)이 결과를 바로 쓸 때만 씁니다.
         * @details 용량이 모자라면 지운 옛 블록을 놓고 새로 잡는다. 다 쓴 뒤 남는 꼬리는 `truncate` 로 지운다.
         */
        uint8* resetForWrite( size_t size )
        {
            secureZero();
            reserve( size );
            _bytes.resize( size );
            return _bytes.data();
        }
        /**
         * @brief 담긴 바이트를 지우고, 소켓 받기가 최대 @p maxSize 바이트를 바로 쓸 자리를 줍니다. 0 으로 채우지 않습니다. 다 쓴 뒤 `commitWrite` 로 쓴 크기를 정한다.
         * @details 데이터그램을 받을 때마다 최대 크기를 채우고 지우지 않게 하는 길이다(`resetForWrite` 와 갈린 까닭). 용량은 `reserve` 가 먼저 잡아 옛 블록을 지우지 않고 놓는 일이 없다.
         *          크기 밖 용량에는 지운 바이트나 새 블록만 있으니 드러나는 자리에 이 버퍼가 담았던 비밀은 없다.
         */
        uint8* beginWrite( size_t maxSize )
        {
            secureZero();
            reserve( maxSize );
            VectorUtil::resizeForOverwrite( _bytes, maxSize );
            return _bytes.data();
        }
        /**
         * @brief 담긴 바이트는 두고 뒤에 @p size 바이트 자리를 붙여 그 시작을 줍니다. 0 으로 채우지 않습니다(복호가 결과를 바로 쓴다).
         * @details 늘리는 길은 `append` 와 같다(옛 블록을 지우고 놓는다). 바깥이 다 쓰지 못했으면 `truncate` 로 붙인 자리를 지우고 덜어 낸다.
         */
        uint8* appendForWrite( size_t size )
        {
            const size_t oldSize = _bytes.size();
            grow( _bytes, oldSize + size );
            VectorUtil::resizeForOverwrite( _bytes, oldSize + size );
            return _bytes.data() + oldSize;
        }
        /**
         * @brief `beginWrite` 뒤 바깥이 쓴 앞 @p writtenSize 바이트만 남깁니다. 크기보다 크면 아무것도 하지 않습니다.
         * @details 뒤는 아무도 쓰지 않은 자리라 지우지 않는다. 바깥이 뒤까지 썼을 수 있으면(실패한 받기 · 잘린 데이터그램) `secureZero` 로 버린다.
         */
        void commitWrite( size_t writtenSize )
        {
            if ( writtenSize < _bytes.size() )
                VectorUtil::resizeForOverwrite( _bytes, writtenSize );
        }
        /** @brief 용량을 @p capacity 이상으로 잡습니다. 새 블록으로 옮기면 옛 블록을 지운 뒤 놓습니다(보내기 큐가 덩이 크기를 미리 잡는다). */
        void reserve( size_t capacity )
        {
            if ( _bytes.capacity() < capacity )
                regrow( _bytes, capacity );
        }
        /** @brief 앞 @p size 바이트만 남기고 뒤를 지웁니다. 크기보다 크면 아무것도 하지 않습니다. */
        void truncate( size_t size )
        {
            if ( size >= _bytes.size() )
                return;
            Memory::secureZero( _bytes.data() + size, _bytes.size() - size );
            _bytes.resize( size );
        }

        /** @brief 두 버퍼의 블록을 맞바꿉니다. 사본이 생기지 않고 두 용량을 모두 다시 쓴다(받는 쪽 · 꺼내는 쪽이 번갈아 쓰는 아레나). */
        void swap( SecretBuffer& other ) noexcept { _bytes.swap( other._bytes ); }

        /** @brief 담긴 바이트를 지우고 비웁니다(용량은 둔다). */
        void secureZero()
        {
            if ( _bytes.empty() == false )
                Memory::secureZero( _bytes.data(), _bytes.size() );
            _bytes.clear();
        }

        const uint8* data() const { return _bytes.data(); }
        /** @brief 크기 안을 제자리에서 고쳐 쓸 자리입니다(WebSocket 가리개 벗기기). 크기 밖으로는 쓰지 않으니 놓는 바이트가 생기지 않는다. */
        uint8*      data() { return _bytes.data(); }
        size_t      size() const { return _bytes.size(); }
        size_t      capacity() const { return _bytes.capacity(); }
        bool        empty() const { return _bytes.empty(); }
        string_view view() const { return string_view( reinterpret_cast<const utf8*>( _bytes.data() ), _bytes.size() ); }

        /**
         * @brief @p bytes 가 @p size 바이트를 담게 합니다. 모자라면 용량을 두 배(그래도 모자라면 @p size)로 잡은 새 블록에 옮기고 옛 블록을 지운 뒤 놓습니다.
         * @details 비밀 쓰개(`BitWriter::makeSecret`)처럼 vector 를 직접 쥔 쪽도 이 함수로 늘려, 늘리기 규칙이 한 곳에만 있게 한다.
         */
        static void grow( vector<uint8>& bytes, size_t size )
        {
            if ( size <= bytes.capacity() )
                return;
            const size_t doubled = bytes.capacity() * 2;
            regrow( bytes, doubled > size ? doubled : size );
        }

    private:
        /**
         * @brief [@p pData, @p pData + @p size) 가 담긴 바이트 안이면 그 시작 오프셋입니다. 밖이면 비었습니다.
         * @details 블록 안이지만 크기 밖을 걸친 원본은 부르는 쪽 결함이라 단언한다(크기 밖 용량은 지운 바이트뿐이다).
         */
        optional<size_t> findOffsetInside( const void* pData, size_t size ) const
        {
            const uintptr_t address = reinterpret_cast<uintptr_t>( pData );
            const uintptr_t begin   = reinterpret_cast<uintptr_t>( _bytes.data() );
            if ( address < begin || begin + _bytes.capacity() <= address )
                return nullopt;
            const size_t offset = static_cast<size_t>( address - begin );
            SW_ASSERT( offset <= _bytes.size() && size <= _bytes.size() - offset );
            return offset;
        }

        /** @brief 용량 @p capacity 의 새 블록에 @p bytes 를 옮기고, 옛 블록을 지운 뒤 놓습니다. 늘리는 길은 모두 여기를 지난다. */
        static void regrow( vector<uint8>& bytes, size_t capacity )
        {
            vector<uint8> grown;
            grown.reserve( capacity );
            grown.assign( bytes.begin(), bytes.end() );
            if ( bytes.empty() == false )
                Memory::secureZero( bytes.data(), bytes.size() );
            bytes.swap( grown ); // 지운 옛 블록은 `grown` 과 함께 놓인다
        }

    private:
        vector<uint8> _bytes{};
    };

    /**
     * @class SecretReceiveBuffer
     * @brief 받은 바이트를 뒤에 붙이고 앞에서 읽어 가는 버퍼입니다(프레임 해독기 `StreamFrameDecoder` · `WebSocketFrameDecoder`).
     * @details 읽은 앞부분은 크기의 절반 이상일 때만 덜어 낸다. 받을 때마다 당기면 작은 조각이 이어질 때 남은 바이트를 거듭 옮겨 O(n²) 다.
     *          남는 바이트는 프레임 하나보다 작으니 버퍼는 프레임 두 개 크기를 넘지 않는다(읽는 쪽이 프레임을 남긴 채 멈추면 그 앞의 `append` 몫이 더 남는다). 덜고 늘고 사라질 때 지우기는 `SecretBuffer` 가 맡는다.
     *          다 읽은 채 `kMaxIdleCapacity` 를 넘는 블록은 다음 `append` 가 놓는다 — 큰 프레임 한 번이 연결마다 그 용량을 붙잡으면 메모리가
     *          연결 수 × 가장 큰 프레임이 된다. 읽은 자리의 보기(프레임 몸)는 다음 `append` 까지만 유효하므로 놓는 때는 `consume` 이 아니라 `append` 다.
     */
    class SecretReceiveBuffer
    {
    public:
        void append( const uint8* pData, size_t size ) { prepareAppend().append( pData, size ); }
        /**
         * @brief 읽은 앞부분을 덜고 받은 바이트를 붙일 버퍼를 줍니다. 부른 쪽은 뒤에 붙이기만 합니다. 읽은 자리의 보기는 여기서 무효가 됩니다.
         * @details 복호가 평문을 다른 버퍼에 풀었다가 옮기지 않고 바로 쓰게 한다(`StreamPeer::readReceived`).
         */
        SecretBuffer& prepareAppend()
        {
            if ( _readOffset > 0 && _readOffset * 2 >= _bytes.size() )
            {
                _bytes.consumeFront( _readOffset );
                _readOffset = 0;
            }
            if ( _bytes.empty() && _bytes.capacity() > kMaxIdleCapacity )
                _bytes = SecretBuffer{}; // 덜어 내며 지웠다. 블록만 놓는다
            return _bytes;
        }
        /** @brief 앞 @p size 바이트를 읽었다고 표시합니다. 남은 것보다 크면 남은 것 전부입니다. */
        void consume( size_t size ) { _readOffset += size < getUnreadSize() ? size : getUnreadSize(); }

        const uint8* getUnreadData() const { return _bytes.data() + _readOffset; }
        uint8*       getUnreadData() { return _bytes.data() + _readOffset; }
        size_t       getUnreadSize() const { return _bytes.size() - _readOffset; }

    private:
        friend struct SecretReceiveBufferTestAccess; ///< 테스트만 블록 용량을 본다. 공개 API 에 진단 조회를 두지 않는다

        static constexpr size_t kMaxIdleCapacity = size_t{ 64 } * 1024; ///< 다 읽은 뒤에도 쥐고 있을 블록 용량의 상한(64 KiB — 스트림 프레임의 흔한 크기는 이 아래다)

    private:
        SecretBuffer _bytes{};
        size_t       _readOffset{ 0 };
    };
} // namespace sw
