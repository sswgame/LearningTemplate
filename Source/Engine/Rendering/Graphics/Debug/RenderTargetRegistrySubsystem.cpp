#include "pch.h"

#include "Engine/Rendering/Graphics/Debug/RenderTargetRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

namespace sw
{
    namespace
    {
        struct RenderTargetRegistrySubsystemInternal
        {
            static constexpr float32 kUnorm8Max    = 255.0f; ///< 8 비트 정규화 채널의 최댓값
            static constexpr float32 kSignedToUnit = 0.5f;   ///< [-1, 1] 방향을 [0, 1] 색으로 옮기는 배율 · 치우침(n * 0.5 + 0.5)

            /** @brief 8 비트 네 채널입니다. @p RedByte 는 R 이 놓인 바이트(RGBA 0, BGRA 2)입니다. sRGB 짝은 저장된 부호 값 그대로입니다. */
            template <uint32 RedByte>
            static float4 decodeUnorm8x4( const uint8* pTexel )
            {
                return float4{ pTexel[RedByte] / kUnorm8Max, pTexel[1] / kUnorm8Max, pTexel[2 - RedByte] / kUnorm8Max, pTexel[3] / kUnorm8Max };
            }

            static float4 decodeR8( const uint8* pTexel ) { return float4{ pTexel[0] / kUnorm8Max, 0.0f, 0.0f, 1.0f }; }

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
        // default 를 두지 않는다 — RHIFormat 에 열거자가 늘면 -Werror=switch 로 컴파일이 멈춘다.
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
            case RHIFormat::D24_UNORM_S8_UINT:
            case RHIFormat::Unknown:
            case RHIFormat::BC1_UNORM:
            case RHIFormat::BC2_UNORM:
            case RHIFormat::BC3_UNORM:
            case RHIFormat::BC4_UNORM:
            case RHIFormat::BC5_UNORM:
            case RHIFormat::BC7_UNORM:
            case RHIFormat::BC6H_UF16:
            case RHIFormat::ASTC_4x4_UNORM:
            case RHIFormat::ETC2_RGBA8_UNORM:
            case RHIFormat::EAC_R11_UNORM:
            case RHIFormat::EAC_RG11_UNORM:
            case RHIFormat::BC1_UNORM_SRGB:
            case RHIFormat::BC2_UNORM_SRGB:
            case RHIFormat::BC3_UNORM_SRGB:
            case RHIFormat::BC7_UNORM_SRGB:
            case RHIFormat::ASTC_4x4_UNORM_SRGB:
            case RHIFormat::ETC2_RGBA8_UNORM_SRGB:
            case RHIFormat::Count:
                return nullptr;
        }
        return nullptr;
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

    RenderTargetReadback::TexelReader RenderTargetReadback::makeTexelReader( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth )
    {
        const RHIFormat sourceFormat = bDepth ? kRHIDepthReadbackFormat : format;
        TexelReader     reader{};
        reader._pData         = byte.data();
        reader._byteCount     = byte.size();
        reader._pDecode       = isDecodableFormat( format, bDepth ) ? findTexelDecoder( sourceFormat ) : nullptr;
        reader._width         = layout._width;
        reader._height        = layout._height;
        reader._rowBytes      = layout._rowBytes;
        reader._bytesPerPixel = reader._pDecode != nullptr ? RHIFormatInfo::getBytesPerPixel( sourceFormat ) : 0;
        return reader;
    }

    bool RenderTargetReadback::readPixel( const vector<uint8>& byte, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, uint32 x, uint32 y,
                                          float4& outValue )
    {
        return makeTexelReader( byte, layout, format, bDepth ).read( x, y, outValue );
    }

    void RenderTargetRegistrySubsystem::publish( vector<RenderTargetInfo> listTarget )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _listTarget = std::move( listTarget );
        }
        // 잠금을 푼 뒤에 세대를 증가시킨다. 읽는 쪽은 세대를 보고 목록을 다시 가져갈지 정한다.
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::clear()
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _listTarget.clear();
        }
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::snapshot( vector<RenderTargetInfo>& outList ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outList = _listTarget;
    }

    bool RenderTargetRegistrySubsystem::isPublished( RHITextureHandle texture ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return VectorUtil::containsBy<&RenderTargetInfo::_texture>( _listTarget, texture );
    }

    uint32 RenderTargetRegistrySubsystem::requestReadback( RHITextureHandle texture, uint32 mip )
    {
        ScopedLock<mutex> lock{ _readbackMutex };
        ++_lastRequestSerial;
        _pendingReadbackTexture = texture;
        _pendingReadbackMip     = mip;
        _pendingReadbackSerial  = _lastRequestSerial;
        _bReadbackRecorded      = false;
        return _lastRequestSerial;
    }

    void RenderTargetRegistrySubsystem::setExtractedTarget( string_view name )
    {
        ScopedLock<mutex> lock{ _readbackMutex };
        _extractedTarget     = hashed_string( name );
        _extractedFrameCount = kExtractedTargetFrames;
    }

    hashed_string RenderTargetRegistrySubsystem::beginFrame()
    {
        ScopedLock<mutex> lock{ _readbackMutex };
        _bReadbackRecorded = true;
        if ( _extractedFrameCount == 0 )
            return {};
        --_extractedFrameCount;
        return _extractedTarget;
    }

    bool RenderTargetRegistrySubsystem::takeReadbackRequest( RHITextureHandle& outTexture, uint32& outMip, uint32& outSerial )
    {
        ScopedLock<mutex> lock{ _readbackMutex };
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
            ScopedLock<mutex> lock{ _readbackMutex };
            _readback = std::move( readback );
        }
        _readbackSerial.store( serial, std::memory_order_release );
    }

    bool RenderTargetRegistrySubsystem::copyReadback( RenderTargetReadback& outReadback ) const
    {
        ScopedLock<mutex> lock{ _readbackMutex };
        if ( _readback._serial == 0 )
            return false;
        outReadback = _readback;
        return true;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( RenderTargetRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( RenderTargetRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
