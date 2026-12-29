#include "pch.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

namespace sw
{
    namespace
    {
        struct RenderTargetRegistrySubsystemInternal
        {
            static constexpr float32 kSignedToUnit = 0.5f; ///< [-1, 1] 방향을 [0, 1] 색으로 옮기는 배율 · 치우침(n * 0.5 + 0.5)

            /** @brief 8 비트 네 채널입니다. @p RedByte 는 R 이 놓인 바이트(RGBA 0, BGRA 2)입니다. sRGB 짝은 저장된 부호 값 그대로입니다. */
            template <uint32 RedByte>
            static float4 decodeUnorm8x4( const uint8* pTexel )
            {
                return float4{ unorm8::fromRaw( pTexel[RedByte] ).toFloat(), unorm8::fromRaw( pTexel[1] ).toFloat(), unorm8::fromRaw( pTexel[2 - RedByte] ).toFloat(), unorm8::fromRaw( pTexel[3] ).toFloat() };
            }

            static float4 decodeR8( const uint8* pTexel ) { return float4{ unorm8::fromRaw( pTexel[0] ).toFloat(), 0.0f, 0.0f, 1.0f }; }

            template <uint32 ChannelCount>
            static float4 decodeFloat32( const uint8* pTexel )
            {
                float32 arrValue[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
                Memory::copy( arrValue, pTexel, ChannelCount * sizeof( float32 ) );
                return float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
            }

            template <uint32 ChannelCount>
            static float4 decodeFloat16( const uint8* pTexel )
            {
                uint16 arrHalf[ChannelCount]{};
                Memory::copy( arrHalf, pTexel, sizeof( arrHalf ) );
                float32 arrValue[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
                for ( uint32 channel = 0; channel < ChannelCount; ++channel )
                {
                    arrValue[channel] = half::fromBits( arrHalf[channel] ).toFloat();
                }
                return float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
            }

            /** @brief R 이 낮은 자리입니다(DXGI R10G10B10A2 · Vulkan A2B10G10R10_PACK32 가 같은 배치). */
            static float4 decodeRGB10A2( const uint8* pTexel )
            {
                uint32 packed{ 0 };
                Memory::copy( &packed, pTexel, sizeof( packed ) );
                return RGB10A2::fromPacked( packed ).toFloat4();
            }

            /** @brief G버퍼 법선(옥타헤드럴 좌표)입니다. 방향으로 풀어 `n * 0.5 + 0.5` 색으로 냅니다. */
            static float4 decodeOctahedral( const uint8* pTexel )
            {
                int16 arrCoordinate[2]{};
                Memory::copy( arrCoordinate, pTexel, sizeof( arrCoordinate ) );
                const float3 direction = OctahedralNormal{ snorm16::fromRaw( arrCoordinate[0] ), snorm16::fromRaw( arrCoordinate[1] ) }.toNormal();
                return float4{ direction._x * kSignedToUnit + kSignedToUnit, direction._y * kSignedToUnit + kSignedToUnit,
                               direction._z * kSignedToUnit + kSignedToUnit, 1.0f };
            }
        };
    } // namespace

    RenderTargetReadback::TexelDecoder RenderTargetReadback::findTexelDecoder( RHIFormat format )
    {
        using Internal = RenderTargetRegistrySubsystemInternal;
        // 푸는 형식만 적는다. 깊이 배치가 아닌 D24 · Unknown · 블록 압축은 풀지 않는다. 첨부가 되는 색 형식에 디코더가 빠지면 단위 테스트가 진다(`RenderableColorFormatsDecode`).
        switch ( format )
        {
            case RHIFormat::R8G8B8A8_UNORM:
            case RHIFormat::R8G8B8A8_UNORM_SRGB:
                return &Internal::decodeUnorm8x4<0>;
            case RHIFormat::B8G8R8A8_UNORM:
            case RHIFormat::B8G8R8A8_UNORM_SRGB:
                return &Internal::decodeUnorm8x4<2>;
            case RHIFormat::R8_UNORM:
                return &Internal::decodeR8;
            case RHIFormat::R32_FLOAT:
                return &Internal::decodeFloat32<1>;
            case RHIFormat::R32G32_FLOAT:
                return &Internal::decodeFloat32<2>;
            case RHIFormat::R32G32B32_FLOAT:
                return &Internal::decodeFloat32<3>;
            case RHIFormat::R32G32B32A32_FLOAT:
                return &Internal::decodeFloat32<4>;
            case RHIFormat::R16G16_FLOAT:
                return &Internal::decodeFloat16<2>;
            case RHIFormat::R16G16B16A16_FLOAT:
                return &Internal::decodeFloat16<4>;
            case RHIFormat::R10G10B10A2_UNORM:
                return &Internal::decodeRGB10A2;
            case RHIFormat::R16G16_SNORM:
                return &Internal::decodeOctahedral;
            default:
                return nullptr;
        }
    }

    bool RenderTargetReadback::isDecodableFormat( RHIFormat format, bool bDepth )
    {
        // 깊이는 bDepth 로 온다 — 깊이 배치가 아닌 D24 바이트는 풀지 않는다.
        return bDepth || findTexelDecoder( format ) != nullptr;
    }

    uint32 RenderTargetReadback::getChannelCount( RHIFormat format, bool bDepth )
    {
        if ( bDepth )
            return 1;
        if ( isDecodableFormat( format, false ) == false )
            return 0; // 깊이 배치가 아닌 D24 · Unknown · 블록 압축은 풀지 않는다
        // 옥타헤드럴 법선(두 채널)을 방향 색(xyz * 0.5 + 0.5)으로 풀어 보이므로 보이는 채널은 RGB 셋이다(`readPixel`).
        return format == RHIFormat::R16G16_SNORM ? 3 : RHIFormatInfo::getChannelCount( format );
    }

    RenderTargetReadback::TexelReader RenderTargetReadback::makeTexelReader( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth )
    {
        const RHIFormat sourceFormat = bDepth ? kRHIDepthReadbackFormat : format;
        TexelReader     reader{};
        reader._pData         = bytes.data();
        reader._byteCount     = bytes.size();
        reader._pDecode       = isDecodableFormat( format, bDepth ) ? findTexelDecoder( sourceFormat ) : nullptr;
        reader._width         = layout._width;
        reader._height        = layout._height;
        reader._rowBytes      = layout._rowBytes;
        reader._bytesPerPixel = reader._pDecode != nullptr ? RHIFormatInfo::getBytesPerPixel( sourceFormat ) : 0;
        return reader;
    }

    bool RenderTargetReadback::readPixel( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, uint32 x, uint32 y,
                                          float4& outValue )
    {
        return makeTexelReader( bytes, layout, format, bDepth ).read( x, y, outValue );
    }

    void RenderTargetRegistrySubsystem::publish( vector<RenderTargetInfo> listTarget )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listTarget = std::move( listTarget );
        }
        // 잠금을 푼 뒤에 세대를 증가시킨다. 읽는 쪽은 세대를 보고 목록을 다시 가져갈지 정한다.
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::clear()
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listTarget.clear();
        }
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::snapshot( vector<RenderTargetInfo>& outList ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outList = _listTarget;
    }

    bool RenderTargetRegistrySubsystem::isPublished( RHITextureHandle texture ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return VectorUtil::containsBy<&RenderTargetInfo::_texture>( _listTarget, texture );
    }

    uint32 RenderTargetRegistrySubsystem::requestReadback( RHITextureHandle texture, uint32 mip )
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        ++_lastRequestSerial;
        _pendingReadbackTexture = texture;
        _pendingReadbackMip     = mip;
        _pendingReadbackSerial  = _lastRequestSerial;
        _bReadbackRecorded      = false;
        return _lastRequestSerial;
    }

    void RenderTargetRegistrySubsystem::setExtractedTarget( string_view name )
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        _extractedTarget     = hashed_string( name );
        _extractedFrameCount = kExtractedTargetFrames;
    }

    hashed_string RenderTargetRegistrySubsystem::beginFrame()
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        _bReadbackRecorded = true;
        if ( _extractedFrameCount == 0 )
            return {};
        --_extractedFrameCount;
        return _extractedTarget;
    }

    bool RenderTargetRegistrySubsystem::takeReadbackRequest( RHITextureHandle& outTexture, uint32& outMip, uint32& outSerial )
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        if ( _pendingReadbackSerial == 0 || _bReadbackRecorded == false )
            return false;
        outTexture              = _pendingReadbackTexture;
        outMip                  = _pendingReadbackMip;
        outSerial               = _pendingReadbackSerial;
        _pendingReadbackTexture = nullptr;
        _pendingReadbackSerial  = 0;
        return true;
    }

    void RenderTargetRegistrySubsystem::publishReadback( RenderTargetReadback readback )
    {
        const uint32 serial = readback._serial;
        {
            scoped_lock<mutex> lock{ _readbackMutex };
            _readback = std::move( readback );
        }
        _readbackSerial.store( serial, std::memory_order_release );
    }

    bool RenderTargetRegistrySubsystem::copyReadback( RenderTargetReadback& outReadback ) const
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        if ( _readback._serial == 0 )
            return false;
        outReadback = _readback;
        return true;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( RenderTargetRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( RenderTargetRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
