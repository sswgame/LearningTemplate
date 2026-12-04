#pragma once
#include "Foundation/Compression/ICompressionCodec.h"

namespace sw
{
    /**
     * @class NullCompressionCodec
     * @brief 무압축 코덱입니다.
     * @details 데이터를 바꾸지 않고 그대로 복사합니다. 디버깅용이나, 압축을 쓰지 않을 때의 폴백으로 씁니다.
     */
    class SW_API NullCompressionCodec final : public ICompressionCodec
    {
    public:
        NullCompressionCodec()                                             = default;
        ~NullCompressionCodec() override                                   = default;
        NullCompressionCodec( const NullCompressionCodec& )                = default;
        NullCompressionCodec& operator=( const NullCompressionCodec& )     = default;
        NullCompressionCodec( NullCompressionCodec&& ) noexcept            = default;
        NullCompressionCodec& operator=( NullCompressionCodec&& ) noexcept = default;

        CompressionCodecKind getCodecType() const override;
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
} // namespace sw

namespace sw
{
    /**
     * @class RLECompressionCodec
     * @brief 엔진에 내장된 빠른 RLE(Run-Length Encoding) 코덱입니다.
     * @details 외부 라이브러리 없이 동작하는 가벼운 바이트 단위 RLE 입니다. 제어 바이트의 최상위 비트로 반복 런과 리터럴 런을 구분합니다.
     */
    class SW_API RLECompressionCodec final : public ICompressionCodec
    {
    public:
        RLECompressionCodec()                                            = default;
        ~RLECompressionCodec() override                                  = default;
        RLECompressionCodec( const RLECompressionCodec& )                = default;
        RLECompressionCodec& operator=( const RLECompressionCodec& )     = default;
        RLECompressionCodec( RLECompressionCodec&& ) noexcept            = default;
        RLECompressionCodec& operator=( RLECompressionCodec&& ) noexcept = default;

        CompressionCodecKind getCodecType() const override;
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
} // namespace sw
