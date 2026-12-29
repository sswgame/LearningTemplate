/**
 * @file CompressionCodecInfo.h
 * @brief 엔진이 가진 압축 코덱(무압축 · RLE · LZ4 · Zstd · zlib)과 그 목록을 한곳에 둡니다. 코덱을 더할 때 고치는 곳은 이 헤더와 .cpp 한 쌍이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Compression/ICompressionCodec.h"

namespace sw
{
    /**
     * @struct CompressionCodecInfo
     * @brief 엔진이 가진 코덱의 목록입니다. `CompressionCodecRegistrySubsystem` 의 생성자가 넣습니다.
     * @details Core 는 압축 라이브러리에 의존하지 않으므로(`ReflectionParser` 가 Core 를 링크합니다) LZ4 · Zstd · Zlib 은
     *          Foundation 에 둡니다. 호스트가 따로 붙이지 않으므로, 클래스와 열거값은 있는데 어떤 레지스트리에는 없는 코덱이 생기지 않습니다.
     */
    struct SW_API CompressionCodecInfo
    {
        /** @brief 모든 코덱(무압축 · RLE · LZ4 · Zstd · Zlib)을 하나씩 만듭니다. */
        [[nodiscard]] static vector<shared_ptr<ICompressionCodec>> makeCodecs();
    };

    /**
     * @class NullCompressionCodec
     * @brief 무압축 코덱입니다.
     * @details 데이터를 바꾸지 않고 그대로 복사합니다. 디버깅용이나, 압축을 쓰지 않을 때의 폴백으로 씁니다.
     */
    class SW_API NullCompressionCodec final : public ICompressionCodec
    {
    public:
        CompressionCodecType getCodecType() const override;
        const utf8*          getCodecName() const override;
        size_t               compressBound( size_t uncompressedSize ) const override;
        size_t               decompressBound( size_t compressedSize ) const override;

        bool compress( const void* pSource,
                       size_t      sourceSize,
                       void*       pDestination,
                       size_t      destinationCapacity,
                       size_t&     outCompressedSize,
                       int32       compressionLevel ) override;

        bool decompress( const void* pSource,
                         size_t      sourceSize,
                         void*       pDestination,
                         size_t      destinationCapacity,
                         size_t&     outUncompressedSize ) override;
    };

    /**
     * @class RLECompressionCodec
     * @brief 엔진에 내장된 빠른 RLE(Run-Length Encoding) 코덱입니다.
     * @details 외부 라이브러리 없이 동작하는 가벼운 바이트 단위 RLE 입니다. 제어 바이트의 최상위 비트로 반복 런과 리터럴 런을 구분합니다.
     */
    class SW_API RLECompressionCodec final : public ICompressionCodec
    {
    public:
        CompressionCodecType getCodecType() const override;
        const utf8*          getCodecName() const override;
        size_t               compressBound( size_t uncompressedSize ) const override;
        size_t               decompressBound( size_t compressedSize ) const override;

        bool compress( const void* pSource,
                       size_t      sourceSize,
                       void*       pDestination,
                       size_t      destinationCapacity,
                       size_t&     outCompressedSize,
                       int32       compressionLevel ) override;

        bool decompress( const void* pSource,
                         size_t      sourceSize,
                         void*       pDestination,
                         size_t      destinationCapacity,
                         size_t&     outUncompressedSize ) override;
    };

    /**
     * @class LZ4CompressionCodec
     * @brief LZ4 압축 코덱 (외부 라이브러리 `lz4`)
     * @details 압축률보다 속도가 필요한 자리에 씁니다. 런타임 로드 경로처럼 압축 해제 시간이
     *          곧 로딩 시간인 곳입니다. 압축률은 zlib/zstd 보다 낮습니다.
     * @note `compressionLevel` 을 0 보다 크게 주면 LZ4 HC(고압축) 경로로 갑니다. 압축만 느려지고
     *       해제 속도는 같습니다. 한 번 쿠킹하고 여러 번 읽는 데이터에 쓰기 좋습니다.
     */
    class SW_API LZ4CompressionCodec final : public ICompressionCodec
    {
    public:
        CompressionCodecType getCodecType() const override;
        const utf8*          getCodecName() const override;
        size_t               compressBound( size_t uncompressedSize ) const override;
        size_t               decompressBound( size_t compressedSize ) const override;

        bool compress( const void* pSource,
                       size_t      sourceSize,
                       void*       pDestination,
                       size_t      destinationCapacity,
                       size_t&     outCompressedSize,
                       int32       compressionLevel ) override;

        bool decompress( const void* pSource,
                         size_t      sourceSize,
                         void*       pDestination,
                         size_t      destinationCapacity,
                         size_t&     outUncompressedSize ) override;
    };

    /**
     * @class ZstdCompressionCodec
     * @brief Zstandard 압축 코덱 (외부 라이브러리 `zstd`)
     * @details 압축률과 속도의 균형이 필요한 자리에 씁니다. 배포 팩 · 세이브처럼 한 번 쿠킹하고 여러 번
     *          읽는 데이터에 맞습니다. 같은 압축률이면 zlib 보다 해제가 빠릅니다.
     * @note `compressionLevel` 이 0 이면 zstd 기본 레벨(3)을 씁니다. 음수는 고속 레벨입니다.
     *       압축 · 해제 문맥은 코덱이 호출 사이에 다시 씁니다(동시에 부르는 스레드마다 하나).
     */
    class SW_API ZstdCompressionCodec final : public ICompressionCodec
    {
    public:
        ZstdCompressionCodec();
        ~ZstdCompressionCodec() override;
        ZstdCompressionCodec( const ZstdCompressionCodec& )            = delete;
        ZstdCompressionCodec& operator=( const ZstdCompressionCodec& ) = delete;

        CompressionCodecType getCodecType() const override;
        const utf8*          getCodecName() const override;
        size_t               compressBound( size_t uncompressedSize ) const override;
        size_t               decompressBound( size_t compressedSize ) const override;

        bool compress( const void* pSource,
                       size_t      sourceSize,
                       void*       pDestination,
                       size_t      destinationCapacity,
                       size_t&     outCompressedSize,
                       int32       compressionLevel ) override;

        bool decompress( const void* pSource,
                         size_t      sourceSize,
                         void*       pDestination,
                         size_t      destinationCapacity,
                         size_t&     outUncompressedSize ) override;

    private:
        struct State;
        unique_ptr<State> _pState;
    };

    /**
     * @class ZlibCompressionCodec
     * @brief zlib(Deflate) 압축 코덱 (외부 라이브러리 `zlib`)
     * @details 팩의 기본 코덱입니다(`Config/Engine/PackConfig.json`). 팩 쿠커(`PackCooker`)와 리더가 같은 엔진 코덱을 쓰므로
     *          LZ4/Zstd 로 바꿔도 도구 설치가 필요 없습니다. 리더는 표준 zlib 이라 Deflate 전략에 제약이 없습니다.
     */
    class SW_API ZlibCompressionCodec final : public ICompressionCodec
    {
    public:
        ZlibCompressionCodec();
        ~ZlibCompressionCodec() override;
        ZlibCompressionCodec( const ZlibCompressionCodec& )            = delete;
        ZlibCompressionCodec& operator=( const ZlibCompressionCodec& ) = delete;

        CompressionCodecType getCodecType() const override;
        const utf8*          getCodecName() const override;
        size_t               compressBound( size_t uncompressedSize ) const override;
        size_t               decompressBound( size_t compressedSize ) const override;

        bool compress( const void* pSource,
                       size_t      sourceSize,
                       void*       pDestination,
                       size_t      destinationCapacity,
                       size_t&     outCompressedSize,
                       int32       compressionLevel ) override;

        bool decompress( const void* pSource,
                         size_t      sourceSize,
                         void*       pDestination,
                         size_t      destinationCapacity,
                         size_t&     outUncompressedSize ) override;

    private:
        struct State;
        unique_ptr<State> _pState;
    };
} // namespace sw
