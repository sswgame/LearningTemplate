#include "pch.h"

#include "Foundation/Compression/CompressionCodecInfo.h"

#include "Core/Base/expected.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"

// 코덱 셋을 한 TU 에 둔다(Godot `core/io/compression.cpp` 와 같은 자리) — 외부 라이브러리 헤더는 이 파일만 include 한다.
// ZSTD_customMem · ZSTD_createCCtx_advanced · ZSTD_createDCtx_advanced 는 zstd.h 의 정적 링크 전용 절에 있다(공유 라이브러리도 내보낸다).
#define ZSTD_STATIC_LINKING_ONLY
#include <lz4.h>
#include <lz4hc.h>
#include <zlib.h>
#include <zstd.h>

// 설정 검사(`CompressionCodecTypeInfo::isLevelSupported`)는 라이브러리 헤더를 보지 않으므로 상한을 여기서 맞춘다.
static_assert( sw::CompressionCodecTypeInfo::kMaxLZ4Level == LZ4HC_CLEVEL_MAX, "LZ4 HC 레벨 상한이 라이브러리와 같아야 한다" );
static_assert( sw::CompressionCodecTypeInfo::kMaxZlibLevel == Z_BEST_COMPRESSION, "zlib 레벨 상한이 라이브러리와 같아야 한다" );

namespace sw
{
    vector<shared_ptr<ICompressionCodec>> CompressionCodecInfo::makeCodecs()
    {
        // zstd 는 상한을 함수(`ZSTD_maxCLevel`)로만 공개해 컴파일 때 맞추지 못한다. 어긋나도 zstd 가 넘는 레벨을 상한으로 깎으므로 Debug 단언으로 둔다.
        SW_ASSERT( ZSTD_maxCLevel() == CompressionCodecTypeInfo::kMaxZstdLevel );
        return { sw::make_shared<NullCompressionCodec>(), sw::make_shared<RLECompressionCodec>(), sw::make_shared<LZ4CompressionCodec>(), sw::make_shared<ZstdCompressionCodec>(),
                 sw::make_shared<ZlibCompressionCodec>() };
    }

    namespace
    {
        /**
         * @brief 압축 문맥을 호출 사이에 다시 쓰는 유휴 목록입니다. 동시에 부르는 스레드마다 문맥 하나가 생깁니다.
         * @details `thread_local` 로 두지 않는 까닭: 메인 스레드의 것은 `Engine::shutdown` 의 누수 보고 뒤에야 풀린다. 코덱이 들면 레지스트리와 함께 사라진다.
         *          성공한 호출의 문맥만 돌려준다 — 실패한 문맥은 여기 오지 않고 소멸한다.
         */
        template <typename TContext>
        class CompressionContextPool
        {
        public:
            unique_ptr<TContext> take()
            {
                {
                    ScopedLock<mutex> lock{ _mutex };
                    if ( _listIdle.empty() == false )
                    {
                        unique_ptr<TContext> pContext = std::move( _listIdle.back() );
                        _listIdle.pop_back();
                        return pContext;
                    }
                }
                return make_unique<TContext>();
            }

            void release( unique_ptr<TContext> pContext )
            {
                ScopedLock<mutex> lock{ _mutex };
                _listIdle.push_back( std::move( pContext ) );
            }

        private:
            mutex                                  _mutex{};
            vector<unique_ptr<TContext>> _listIdle SW_GUARDED_BY( _mutex );
        };

        struct CompressionCodecInfoInternal
        {
            static void* allocate( void* /*pOpaque*/, size_t size ) { return Memory::allocate( size ); }
            static void  free( void* /*pOpaque*/, void* pAddress ) { Memory::free( pAddress ); }

            /** @brief 압축 · 해제 문맥의 작업 공간을 sw 할당자로 잡게 하는 zstd 할당 함수 묶음입니다. */
            static constexpr ZSTD_customMem kSwMemory{ &allocate, &free, nullptr };

            /** @brief 이보다 커진 압축 문맥은 돌려놓지 않고 놓는다(고레벨은 작업 공간이 수십 MB 다). 기본 레벨(3)은 1~2 MB 라 걸리지 않는다. */
            static constexpr size_t kMaxPooledContextBytes = size_t{ 8 } * constant::memory::kBytesPerMegabyte;

            /**
             * @brief zlib 스트림을 sw 할당자로 돌리는 도우미입니다. `compress2` · `uncompress` 는 스트림의 할당 함수를 고를 수 없어(CRT malloc 고정)
             *        같은 일을 `z_stream` 으로 직접 합니다. 반환 코드와 출력 크기는 두 함수와 같습니다.
             */

            static constexpr size_t kMaxChunkSize = static_cast<size_t>( static_cast<uInt>( -1 ) ); ///< `z_stream` 의 `avail_in` · `avail_out` 칸(uInt)에 들어가는 가장 큰 크기
            static voidpf           allocate( voidpf /*pOpaque*/, uInt itemCount, uInt itemSize )
            {
                return Memory::allocate( static_cast<size_t>( itemCount ) * static_cast<size_t>( itemSize ) );
            }

            /** @brief 할당 함수만 채운 빈 스트림입니다. */
            static z_stream makeStream()
            {
                z_stream stream{};
                stream.zalloc = &allocate;
                stream.zfree  = &free;
                stream.opaque = Z_NULL;
                return stream;
            }

            /** @brief 남은 바이트를 `uInt` 한 칸(avail_in · avail_out)에 담을 만큼 떼어 줍니다. 4 GB 를 넘는 버퍼는 여러 번에 나눠 넘깁니다. */
            static uInt takeChunk( size_t& inoutLeft )
            {
                const size_t chunk = MathUtil::min( inoutLeft, kMaxChunkSize );
                inoutLeft -= chunk;
                return static_cast<uInt>( chunk );
            }

            /** @brief `compress2` 와 같은 일을 합니다(반환 코드 · 출력 크기 포함). @p stream 은 초기화 · 리셋을 마친 것입니다. */
            static int32 deflateBuffer( z_stream& stream, Bytef* pDestination, size_t destinationCapacity, size_t& outWritten, const Bytef* pSource, size_t sourceSize )
            {
                outWritten             = 0;
                size_t destinationLeft = destinationCapacity;
                size_t sourceLeft      = sourceSize;
                stream.next_out        = pDestination;
                stream.next_in         = const_cast<Bytef*>( pSource );
                // 리셋은 두 칸을 지우지 않는다 — 앞 호출의 남은 값으로 새 버퍼 밖을 읽고 쓰지 않게 비운다
                stream.avail_out = 0;
                stream.avail_in  = 0;
                int32 result     = Z_OK;
                do
                {
                    if ( stream.avail_out == 0 )
                        stream.avail_out = takeChunk( destinationLeft );
                    if ( stream.avail_in == 0 )
                        stream.avail_in = takeChunk( sourceLeft );
                    result = deflate( &stream, sourceLeft > 0 ? Z_NO_FLUSH : Z_FINISH );
                } while ( result == Z_OK );

                outWritten = static_cast<size_t>( stream.next_out - pDestination );
                return result == Z_STREAM_END ? Z_OK : result;
            }

            /** @brief `uncompress` 와 같은 일을 합니다(반환 코드 · 출력 크기 포함). @p stream 은 초기화 · 리셋을 마친 것입니다. */
            static int32 inflateBuffer( z_stream& stream, Bytef* pDestination, size_t destinationCapacity, size_t& outWritten, const Bytef* pSource, size_t sourceSize )
            {
                outWritten             = 0;
                size_t destinationLeft = destinationCapacity;
                size_t sourceLeft      = sourceSize;
                stream.next_out        = pDestination;
                stream.next_in         = const_cast<Bytef*>( pSource );
                stream.avail_out       = 0; // 위 deflateBuffer 와 같다
                stream.avail_in        = 0;
                int32 result           = Z_OK;
                do
                {
                    if ( stream.avail_out == 0 )
                        stream.avail_out = takeChunk( destinationLeft );
                    if ( stream.avail_in == 0 )
                        stream.avail_in = takeChunk( sourceLeft );
                    result = inflate( &stream, Z_NO_FLUSH );
                } while ( result == Z_OK );

                outWritten = static_cast<size_t>( stream.next_out - pDestination );
                if ( result == Z_STREAM_END )
                    return Z_OK;
                if ( result == Z_NEED_DICT )
                    return Z_DATA_ERROR;
                // 출력 칸이 남았는데 더 나아가지 못했으면 입력이 잘린 것이다(대상이 작은 것과 구별한다).
                const bool bOutputLeft = destinationLeft + stream.avail_out > 0;
                if ( result == Z_BUF_ERROR && bOutputLeft )
                    return Z_DATA_ERROR;
                return result;
            }
        };

        // 문맥은 한 번 만들어 거듭 쓰고 동시에 쓰는 스레드마다 하나를 둔다(zstd.h `ZSTD_createCCtx` 주석)
        // https://github.com/facebook/zstd/blob/v1.5.7/lib/zstd.h
        struct ZstdCompressContext
        {
            ZSTD_CCtx* _pContext{ ZSTD_createCCtx_advanced( CompressionCodecInfoInternal::kSwMemory ) };

            ~ZstdCompressContext() { ZSTD_freeCCtx( _pContext ); }
        };

        struct ZstdDecompressContext
        {
            ZSTD_DCtx* _pContext{ ZSTD_createDCtx_advanced( CompressionCodecInfoInternal::kSwMemory ) };

            ~ZstdDecompressContext() { ZSTD_freeDCtx( _pContext ); }
        };

        // 리셋은 End 뒤 Init 과 같되 내부 상태를 다시 잡지 않고, 압축 레벨은 남긴다(zlib 설명서 deflateReset · inflateReset) https://zlib.net/manual.html
        // zlib 내부 상태가 `z_stream` 의 주소를 되가리키므로 두 형식은 힙에 두고 옮기지 않는다.
        struct ZlibDeflateStream
        {
            z_stream        _stream{};
            optional<int32> _level{}; ///< 초기화한 레벨. 비었으면 초기화 전이다

            ~ZlibDeflateStream()
            {
                if ( _level.has_value() )
                    deflateEnd( &_stream );
            }

            /** @brief @p level 로 새 스트림을 시작할 수 있게 합니다. 레벨이 같으면 리셋만 합니다. */
            int32 prepare( int32 level )
            {
                if ( _level == level )
                    return deflateReset( &_stream );
                if ( _level.has_value() )
                    deflateEnd( &_stream );
                _level.reset();
                _stream            = CompressionCodecInfoInternal::makeStream();
                const int32 result = deflateInit( &_stream, level );
                if ( result == Z_OK )
                    _level = level;
                return result;
            }
        };

        struct ZlibInflateStream
        {
            z_stream _stream{};
            bool     _bReady{ false };

            ~ZlibInflateStream()
            {
                if ( _bReady )
                    inflateEnd( &_stream );
            }

            /** @brief 새 스트림을 시작할 수 있게 합니다. */
            int32 prepare()
            {
                if ( _bReady )
                    return inflateReset( &_stream );
                _stream            = CompressionCodecInfoInternal::makeStream();
                const int32 result = inflateInit( &_stream );
                _bReady            = result == Z_OK;
                return result;
            }
        };

        // zlib 의 길이 타입은 `uLong`(= unsigned long) 이라 Windows 에서 32비트다. 이보다 큰
        // 크기를 그대로 캐스팅하면 조용히 잘린 값이 들어가고, compress2 는 그 잘린 만큼만 압축한
        // 뒤 Z_OK 를 반환한다. 성공을 보고하면서 데이터를 버리는 셈이다. 입구에서 막는다.
        constexpr size_t kZlibMaxSize = static_cast<size_t>( static_cast<uLong>( -1 ) );

        /** @brief zlib 의 길이 타입에 담기는 크기인지 봅니다. */
        bool isZlibRepresentableSize( size_t byteSize )
        {
            return byteSize <= kZlibMaxSize;
        }
    } // namespace

    CompressionCodecType LZ4CompressionCodec::getCodecType() const
    {
        return CompressionCodecType::LZ4;
    }

    const utf8* LZ4CompressionCodec::getCodecName() const
    {
        return "LZ4";
    }

    size_t LZ4CompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        // LZ4 는 int32 크기까지만 다룬다. 넘으면 0 을 돌려주므로 그대로 전달한다.
        if ( uncompressedSize > static_cast<size_t>( LZ4_MAX_INPUT_SIZE ) )
            return 0;
        return static_cast<size_t>( LZ4_compressBound( static_cast<int32>( uncompressedSize ) ) );
    }

    size_t LZ4CompressionCodec::decompressBound( size_t compressedSize ) const
    {
        // LZ4 블록에서 가장 많이 불어나는 것은 매치 길이의 덧붙임 바이트로, 한 바이트가 255 바이트를 더한다. 토큰 · 오프셋(3 바이트)은
        // 최대 19 바이트, 리터럴은 1 대 1 이므로 어느 바이트도 255 배를 넘지 못한다.
        constexpr size_t kMaxExpansionRatio = 255;
        return scaleBound( compressedSize, kMaxExpansionRatio );
    }

    bool LZ4CompressionCodec::compress( const void* pSource,
                                        size_t      sourceSize,
                                        void*       pDestination,
                                        size_t      destinationCapacity,
                                        size_t&     outCompressedSize,
                                        int32       compressionLevel )
    {
        outCompressedSize                = 0;
        const bool bInvalidCompressInput = pSource == nullptr || pDestination == nullptr || sourceSize == 0;
        if ( bInvalidCompressInput )
            return false;
        if ( sourceSize > static_cast<size_t>( LZ4_MAX_INPUT_SIZE ) )
        {
            SW_LOG_ERROR_ID( "Lz4Codec.LZ4InputExceedsLimit", "LZ4 input exceeds the limit (%# bytes > %# ).",
                             static_cast<uint64>( sourceSize ), static_cast<uint64>( LZ4_MAX_INPUT_SIZE ) );
            return false;
        }

        // 대상 용량은 한계까지만 알려 준다(위 decompress 와 같은 이유다).
        const utf8* pSourceBytes      = static_cast<const utf8*>( pSource );
        utf8*       pDestinationBytes = static_cast<utf8*>( pDestination );
        const int32 sourceBytes       = static_cast<int32>( sourceSize );
        const int32 destinationBytes  = static_cast<int32>( MathUtil::min( destinationCapacity, static_cast<size_t>( LZ4_MAX_INPUT_SIZE ) ) );

        // level 0 = 기본 속도 경로, 1 이상 = HC(고압축). 해제 속도는 둘이 같다.
        int32 written{ 0 };
        if ( compressionLevel > 0 )
        {
            // HC 는 상태(~256 KB)를 힙에 둔다. LZ4_compress_HC 는 그것을 CRT malloc 으로 잡으므로 상태를 sw 할당자로 잡아 넘긴다.
            const MemoryBlock state = MemoryBlock::allocate( static_cast<size_t>( LZ4_sizeofStateHC() ) );
            written                 = LZ4_compress_HC_extStateHC( state.get(), pSourceBytes, pDestinationBytes, sourceBytes, destinationBytes, compressionLevel );
        }
        else
        {
            written = LZ4_compress_default( pSourceBytes, pDestinationBytes, sourceBytes, destinationBytes );
        }

        if ( written <= 0 )
            return false;

        outCompressedSize = static_cast<size_t>( written );
        return true;
    }

    bool LZ4CompressionCodec::decompress( const void* pSource,
                                          size_t      sourceSize,
                                          void*       pDestination,
                                          size_t      destinationCapacity,
                                          size_t&     outUncompressedSize )
    {
        outUncompressedSize                = 0;
        const bool bInvalidDecompressInput = pSource == nullptr || pDestination == nullptr || sourceSize == 0;
        if ( bInvalidDecompressInput )
            return false;

        // 입력 크기를 여기서도 본다. 외부에서 온 바이트를 먹는 쪽은 이쪽이다. 2GB 를 넘는 값을 int32 로 캐스팅하면 음수가 되어 LZ4 에 그대로
        // 들어가고, 그때 동작은 정의되어 있지 않다. (대상 용량은 아래에서 좁은 쪽으로 자른다.)
        if ( sourceSize > static_cast<size_t>( LZ4_MAX_INPUT_SIZE ) )
        {
            SW_LOG_ERROR_ID( "Lz4Codec.LZ4DecompressionInputExceeds", "LZ4 decompression input exceeds the limit (%# bytes > %#).",
                             static_cast<uint64>( sourceSize ), static_cast<uint64>( LZ4_MAX_INPUT_SIZE ) );
            return false;
        }

        // `_safe` 를 쓴다. 입력 크기를 믿고 읽는 변형(`LZ4_decompress_fast`)은 손상된 데이터에
        // 대해 대상 버퍼 밖으로 쓴다. 팩 · 세이브는 외부에서 오는 바이트다.
        // 대상 용량은 한계까지만 알려 준다. 실제 버퍼보다 좁게 보는 것은 안전한 방향이다
        // (넘치면 LZ4 가 실패로 끝낸다). 그냥 캐스팅하면 음수가 될 수 있다.
        const int32 destinationBytes = static_cast<int32>( MathUtil::min( destinationCapacity, static_cast<size_t>( LZ4_MAX_INPUT_SIZE ) ) );
        const int32 written          = LZ4_decompress_safe( static_cast<const utf8*>( pSource ), static_cast<utf8*>( pDestination ),
                                                            static_cast<int32>( sourceSize ), destinationBytes );
        if ( written < 0 )
        {
            SW_LOG_ERROR_ID( "Lz4Codec.LZ4DecompressionFailedSrc", "LZ4 decompression failed (src %# -> dst %# bytes).",
                             static_cast<uint64>( sourceSize ), static_cast<uint64>( destinationCapacity ) );
            return false;
        }

        outUncompressedSize = static_cast<size_t>( written );
        return true;
    }

    struct ZstdCompressionCodec::State
    {
        CompressionContextPool<ZstdCompressContext>   _compress;
        CompressionContextPool<ZstdDecompressContext> _decompress;
    };

    ZstdCompressionCodec::ZstdCompressionCodec()
        : _pState{ make_unique<State>() }
    {
    }

    ZstdCompressionCodec::~ZstdCompressionCodec() = default;

    CompressionCodecType ZstdCompressionCodec::getCodecType() const
    {
        return CompressionCodecType::Zstd;
    }

    const utf8* ZstdCompressionCodec::getCodecName() const
    {
        return "Zstd";
    }

    size_t ZstdCompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        return ZSTD_compressBound( uncompressedSize );
    }

    size_t ZstdCompressionCodec::decompressBound( size_t compressedSize ) const
    {
        // 블록 하나는 많아야 ZSTD_BLOCKSIZE_MAX(128 KB)를 내고, 가장 작은 블록(헤더 3 바이트 + RLE 값 1 바이트)도 4 바이트다.
        // 프레임 헤더 · 건너뛰는 프레임은 아무것도 내지 않으므로 4 바이트마다 블록 하나로 잡으면 넉넉한 상한이다.
        constexpr size_t kMinBlockBytes = 4;
        return scaleBound( compressedSize / kMinBlockBytes, static_cast<size_t>( ZSTD_BLOCKSIZE_MAX ) );
    }

    bool ZstdCompressionCodec::compress( const void* pSource,
                                         size_t      sourceSize,
                                         void*       pDestination,
                                         size_t      destinationCapacity,
                                         size_t&     outCompressedSize,
                                         int32       compressionLevel )
    {
        outCompressedSize                = 0;
        const bool bInvalidCompressInput = pSource == nullptr || pDestination == nullptr || sourceSize == 0;
        if ( bInvalidCompressInput )
            return false;

        const int32                     level    = ( compressionLevel != 0 ) ? compressionLevel : ZSTD_defaultCLevel();
        unique_ptr<ZstdCompressContext> pContext = _pState->_compress.take();
        if ( pContext->_pContext == nullptr )
        {
            SW_LOG_ERROR_ID( "ZstdCodec.FailedCreateZstdCompression", "Failed to create the zstd compression context (src %# bytes)", static_cast<uint64>( sourceSize ) );
            return false;
        }
        // `ZSTD_compressCCtx` 는 부를 때마다 레벨만 남기고 새 프레임을 시작한다 — 앞 호출의 상태가 결과에 섞이지 않는다
        const size_t result = ZSTD_compressCCtx( pContext->_pContext, pDestination, destinationCapacity, pSource, sourceSize, level );
        if ( ZSTD_isError( result ) != 0 )
        {
            SW_LOG_ERROR_ID( "ZstdCodec.ZstdCompressionFailedSrc", "zstd compression failed: %# (src %# bytes, level %#)", ZSTD_getErrorName( result ),
                             static_cast<uint64>( sourceSize ), level );
            return false;
        }

        if ( ZSTD_sizeof_CCtx( pContext->_pContext ) <= CompressionCodecInfoInternal::kMaxPooledContextBytes )
            _pState->_compress.release( std::move( pContext ) );
        outCompressedSize = result;
        return true;
    }

    bool ZstdCompressionCodec::decompress( const void* pSource,
                                           size_t      sourceSize,
                                           void*       pDestination,
                                           size_t      destinationCapacity,
                                           size_t&     outUncompressedSize )
    {
        outUncompressedSize                = 0;
        const bool bInvalidDecompressInput = pSource == nullptr || pDestination == nullptr || sourceSize == 0;
        if ( bInvalidDecompressInput )
            return false;

        // ZSTD_decompressDCtx 는 프레임 헤더의 크기를 보고 대상 용량을 스스로 검사한다. 손상된 입력이
        // 버퍼 밖으로 쓰지 않는다. 실패는 에러 코드로 돌아온다.
        unique_ptr<ZstdDecompressContext> pContext = _pState->_decompress.take();
        if ( pContext->_pContext == nullptr )
        {
            SW_LOG_ERROR_ID( "ZstdCodec.FailedCreateZstdDecompression", "Failed to create the zstd decompression context (src %# bytes)", static_cast<uint64>( sourceSize ) );
            return false;
        }
        const size_t result = ZSTD_decompressDCtx( pContext->_pContext, pDestination, destinationCapacity, pSource, sourceSize );
        if ( ZSTD_isError( result ) != 0 )
        {
            SW_LOG_ERROR_ID( "ZstdCodec.ZstdDecompressionFailedSrc", "zstd decompression failed: %# (src %# -> dst %# bytes)", ZSTD_getErrorName( result ),
                             static_cast<uint64>( sourceSize ), static_cast<uint64>( destinationCapacity ) );
            return false;
        }

        _pState->_decompress.release( std::move( pContext ) );
        outUncompressedSize = result;
        return true;
    }

    struct ZlibCompressionCodec::State
    {
        CompressionContextPool<ZlibDeflateStream> _compress;
        CompressionContextPool<ZlibInflateStream> _decompress;
    };

    ZlibCompressionCodec::ZlibCompressionCodec()
        : _pState{ make_unique<State>() }
    {
    }

    ZlibCompressionCodec::~ZlibCompressionCodec() = default;

    CompressionCodecType ZlibCompressionCodec::getCodecType() const
    {
        return CompressionCodecType::Zlib;
    }

    const utf8* ZlibCompressionCodec::getCodecName() const
    {
        return "Zlib";
    }

    size_t ZlibCompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        // 담기지 않는 크기에는 0 을 준다. 잘린 크기의 한계를 반환하면 부르는 쪽이 그것을 믿는다.
        if ( isZlibRepresentableSize( uncompressedSize ) == false )
            return 0;
        return static_cast<size_t>( ::compressBound( static_cast<uLong>( uncompressedSize ) ) );
    }

    size_t ZlibCompressionCodec::decompressBound( size_t compressedSize ) const
    {
        // Deflate 의 이론상 최대 압축률은 1032 대 1 이다(zlib 기술 문서). zlib 머리 · 꼬리(6 바이트)는 아무것도 내지 않으므로 넉넉하다.
        constexpr size_t kMaxDeflateRatio = 1032;
        return scaleBound( compressedSize, kMaxDeflateRatio );
    }

    bool ZlibCompressionCodec::compress( const void* pSource,
                                         size_t      sourceSize,
                                         void*       pDestination,
                                         size_t      destinationCapacity,
                                         size_t&     outCompressedSize,
                                         int32       compressionLevel )
    {
        outCompressedSize                = 0;
        const bool bInvalidCompressInput = pSource == nullptr || pDestination == nullptr || sourceSize == 0;
        if ( bInvalidCompressInput )
            return false;
        if ( isZlibRepresentableSize( sourceSize ) == false || isZlibRepresentableSize( destinationCapacity ) == false )
        {
            SW_LOG_ERROR_ID( "ZlibCodec.ZlibInputExceedsULong", "zlib input exceeds the uLong limit (src %# / dst %# bytes > %#).",
                             static_cast<uint64>( sourceSize ), static_cast<uint64>( destinationCapacity ),
                             static_cast<uint64>( kZlibMaxSize ) );
            return false;
        }

        // 레벨 0 은 zlib 에서 "무압축" 이라 의미가 다르다. 우리 계약의 0 은 "기본" 이므로 9 로 읽는다
        // (쿠킹하는 쪽 파이썬도 level=9 로 쓴다).
        const int32 level = ( compressionLevel != 0 ) ? compressionLevel : Z_BEST_COMPRESSION;

        unique_ptr<ZlibDeflateStream> pContext = _pState->_compress.take();
        size_t                        written{ 0 };
        int32                         result = pContext->prepare( level );
        if ( result == Z_OK )
        {
            result = CompressionCodecInfoInternal::deflateBuffer( pContext->_stream, static_cast<Bytef*>( pDestination ), destinationCapacity, written,
                                                                  static_cast<const Bytef*>( pSource ), sourceSize );
        }
        if ( result != Z_OK )
        {
            SW_LOG_ERROR_ID( "Compression.ZlibDeflateFailed", "zlib deflate failed (code %#, src %# bytes)", result, static_cast<uint64>( sourceSize ) );
            return false;
        }

        _pState->_compress.release( std::move( pContext ) );
        outCompressedSize = written;
        return true;
    }

    bool ZlibCompressionCodec::decompress( const void* pSource,
                                           size_t      sourceSize,
                                           void*       pDestination,
                                           size_t      destinationCapacity,
                                           size_t&     outUncompressedSize )
    {
        outUncompressedSize                = 0;
        const bool bInvalidDecompressInput = pSource == nullptr || pDestination == nullptr || sourceSize == 0;
        if ( bInvalidDecompressInput )
            return false;
        if ( isZlibRepresentableSize( sourceSize ) == false || isZlibRepresentableSize( destinationCapacity ) == false )
        {
            SW_LOG_ERROR_ID( "ZlibCodec.ZlibDecompressionInputExceeds", "zlib decompression input exceeds the uLong limit (src %# / dst %# bytes > %#).",
                             static_cast<uint64>( sourceSize ), static_cast<uint64>( destinationCapacity ),
                             static_cast<uint64>( kZlibMaxSize ) );
            return false;
        }

        unique_ptr<ZlibInflateStream> pContext = _pState->_decompress.take();
        size_t                        written{ 0 };
        int32                         result = pContext->prepare();
        if ( result == Z_OK )
        {
            result = CompressionCodecInfoInternal::inflateBuffer( pContext->_stream, static_cast<Bytef*>( pDestination ), destinationCapacity, written,
                                                                  static_cast<const Bytef*>( pSource ), sourceSize );
        }
        if ( result != Z_OK )
        {
            SW_LOG_ERROR_ID( "Compression.ZlibInflateFailed", "zlib inflate failed (code %#, src %# -> dst %# bytes)",
                             result, static_cast<uint64>( sourceSize ), static_cast<uint64>( destinationCapacity ) );
            return false;
        }

        _pState->_decompress.release( std::move( pContext ) );
        outUncompressedSize = written;
        return true;
    }

    namespace
    {
        constexpr int32 kRLEEmptyBound      = 16;
        constexpr int32 kRLELiteralRunLimit = 128; ///< 리터럴 런 하나가 싣는 바이트 수의 끝 — 그만큼마다 제어 바이트가 하나 든다
        constexpr int32 kRLEBoundSlack      = 64;
        constexpr int32 kRLERunFlag         = 0x80; ///< 제어 바이트의 반복 런 표지
        constexpr int32 kRLERunLengthMask   = 0x7F;

        constexpr size_t kMaxRunLength     = 130;
        constexpr size_t kMaxLiteralLength = 128;
    } // namespace

    CompressionCodecType NullCompressionCodec::getCodecType() const
    {
        return CompressionCodecType::None;
    }

    const utf8* NullCompressionCodec::getCodecName() const
    {
        return "Null";
    }

    size_t NullCompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        return uncompressedSize;
    }

    size_t NullCompressionCodec::decompressBound( size_t compressedSize ) const
    {
        return compressedSize;
    }

    bool NullCompressionCodec::compress( const void* pSource,
                                         size_t      sourceSize,
                                         void*       pDestination,
                                         size_t      destinationCapacity,
                                         size_t&     outCompressedSize,
                                         int32 /*compressionLevel*/ )
    {
        return decompress( pSource, sourceSize, pDestination, destinationCapacity, outCompressedSize ); // 무압축은 양쪽 모두 복사다
    }

    bool NullCompressionCodec::decompress( const void* pSource,
                                           size_t      sourceSize,
                                           void*       pDestination,
                                           size_t      destinationCapacity,
                                           size_t&     outUncompressedSize )
    {
        outUncompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        const bool bInvalidBuffers = pSource == nullptr || pDestination == nullptr || destinationCapacity < sourceSize;
        if ( bInvalidBuffers )
            return false;

        Memory::copy( pDestination, pSource, sourceSize );
        outUncompressedSize = sourceSize;
        return true;
    }

    CompressionCodecType RLECompressionCodec::getCodecType() const
    {
        return CompressionCodecType::RLE;
    }

    const utf8* RLECompressionCodec::getCodecName() const
    {
        return "RLE";
    }

    size_t RLECompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        if ( uncompressedSize == 0 )
            return kRLEEmptyBound;
        return uncompressedSize + ( uncompressedSize / kRLELiteralRunLimit ) + kRLEBoundSlack;
    }

    size_t RLECompressionCodec::decompressBound( size_t compressedSize ) const
    {
        // 가장 많이 불어나는 것은 반복 런이다. 제어 바이트와 값 두 바이트가 kMaxRunLength 바이트가 된다(리터럴은 1 대 1 보다 작다).
        constexpr size_t kRunRecordBytes = 2;
        return scaleBound( compressedSize / kRunRecordBytes, kMaxRunLength );
    }

    bool RLECompressionCodec::compress( const void* pSource,
                                        size_t      sourceSize,
                                        void*       pDestination,
                                        size_t      destinationCapacity,
                                        size_t&     outCompressedSize,
                                        int32 /*compressionLevel*/ )
    {
        outCompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        if ( pSource == nullptr || pDestination == nullptr )
            return false;

        const uint8* const pInput  = static_cast<const uint8*>( pSource );
        uint8* const       pOutput = static_cast<uint8*>( pDestination );

        size_t readPosition  = 0;
        size_t writePosition = 0;

        while ( readPosition < sourceSize )
        {
            // 1) 같은 바이트가 이어지는 런을 찾는다
            size_t runLength = 1;
            while ( true )
            {
                const bool bRunContinues = readPosition + runLength < sourceSize && runLength < kMaxRunLength && pInput[readPosition + runLength] == pInput[readPosition];
                if ( bRunContinues == false )
                    break;
                ++runLength;
            }

            if ( runLength >= 3 )
            {
                // 반복 런 기록: MSB = 1, (count - 3) [0..127]
                if ( writePosition + 2 > destinationCapacity )
                    return false;

                pOutput[writePosition++] = static_cast<uint8>( kRLERunFlag | ( runLength - 3 ) );
                pOutput[writePosition++] = pInput[readPosition];
                readPosition += runLength;
            }
            else
            {
                // 2) 리터럴 런(반복되지 않는 바이트 열)을 찾는다
                size_t literalLength = 0;
                while ( readPosition + literalLength < sourceSize && literalLength < kMaxLiteralLength )
                {
                    // 여기서부터 같은 바이트가 3개 이상 이어지면 리터럴을 끊고 반복 런으로 넘긴다
                    const bool bRepeatRunStarts = readPosition + literalLength + 2 < sourceSize &&
                                                  pInput[readPosition + literalLength] == pInput[readPosition + literalLength + 1] &&
                                                  pInput[readPosition + literalLength] == pInput[readPosition + literalLength + 2];
                    if ( bRepeatRunStarts )
                        break;
                    ++literalLength;
                }

                if ( literalLength == 0 )
                    literalLength = 1;

                // 리터럴 런 기록: MSB = 0, (count - 1) [0..127]
                if ( writePosition + 1 + literalLength > destinationCapacity )
                    return false;

                pOutput[writePosition++] = static_cast<uint8>( literalLength - 1 );
                Memory::copy( &pOutput[writePosition], &pInput[readPosition], literalLength );
                writePosition += literalLength;
                readPosition += literalLength;
            }
        }

        outCompressedSize = writePosition;
        return true;
    }

    bool RLECompressionCodec::decompress( const void* pSource,
                                          size_t      sourceSize,
                                          void*       pDestination,
                                          size_t      destinationCapacity,
                                          size_t&     outUncompressedSize )
    {
        outUncompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        if ( pSource == nullptr || pDestination == nullptr )
            return false;

        const uint8* const pInput  = static_cast<const uint8*>( pSource );
        uint8* const       pOutput = static_cast<uint8*>( pDestination );

        size_t readPosition  = 0;
        size_t writePosition = 0;

        while ( readPosition < sourceSize )
        {
            const uint8 control = pInput[readPosition++];

            if ( ( control & kRLERunFlag ) != 0 )
            {
                // 반복 런
                const size_t runLength = static_cast<size_t>( control & kRLERunLengthMask ) + 3;
                if ( readPosition >= sourceSize )
                    return false;

                const uint8 value = pInput[readPosition++];
                if ( writePosition + runLength > destinationCapacity )
                    return false;

                Memory::set( &pOutput[writePosition], value, runLength );
                writePosition += runLength;
            }
            else
            {
                // 리터럴 런
                const size_t literalLength = static_cast<size_t>( control ) + 1;
                if ( readPosition + literalLength > sourceSize || writePosition + literalLength > destinationCapacity )
                    return false;

                Memory::copy( &pOutput[writePosition], &pInput[readPosition], literalLength );
                readPosition += literalLength;
                writePosition += literalLength;
            }
        }

        outUncompressedSize = writePosition;
        return true;
    }
} // namespace sw
