#include "pch.h"

#include "Engine/Graphics/Texture/Texture2D.h"

#include "Core/Memory/Memory.h"

#include "Engine/Asset/AssetLoadProfiler.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Image/DDSFormat.h"
#include "Engine/Asset/Image/DDSLoader.h"
#include "Engine/Asset/Image/TextureMipLayout.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHITextureMipLayout.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Graphics/Texture/TextureFormatFamily.h"

#include <algorithm>
#include <iterator>

namespace sw
{
    namespace
    {
        struct Texture2DInternal
        {
            /** @brief 텍스처 캐시가 장치에 맞춰 고른 형식 변형 접미사입니다. 엔진 서비스가 없는 도구 · 테스트는 빈 글(원본 그대로)입니다. */
            static string findFormatVariantSuffix()
            {
                if ( engine::areEngineSubsystemsBound() == false )
                    return {};
                const AssetManager* const pAssets = engine::findSubsystem<AssetManager>();
                return pAssets != nullptr ? pAssets->getAssetCache<TextureCache>().getFormatVariantSuffix() : string{};
            }

            /** @brief DDS 머리의 DXGI 번호 하나가 읽히는 RHIFormat 입니다. */
            struct DDSFormatRow
            {
                uint32    _dxgiFormat;
                RHIFormat _format;
            };

            /**
             * @brief DDSLoader 가 쓰는 DXGI 번호(DirectX 헤더 없이 상수로 둔다)를 번호 오름차순으로 적은 표입니다. 여기 없는 번호는 Unknown 이다.
             * @details 번호가 드문 정수라 열거 색인 표 대신 정렬 쌍 배열을 이진 탐색한다. 정렬 · 중복은 아래 static_assert 가 본다.
             */
            static constexpr DDSFormatRow kArrDDSFormatRow[] = {
                {                              2, RHIFormat::R32G32B32A32_FLOAT}, // DXGI_FORMAT_R32G32B32A32_FLOAT
                {                              6,    RHIFormat::R32G32B32_FLOAT}, // DXGI_FORMAT_R32G32B32_FLOAT
                {                             10, RHIFormat::R16G16B16A16_FLOAT}, // DXGI_FORMAT_R16G16B16A16_FLOAT
                {                             16,       RHIFormat::R32G32_FLOAT}, // DXGI_FORMAT_R32G32_FLOAT
                {                             28,     RHIFormat::R8G8B8A8_UNORM}, // DXGI_FORMAT_R8G8B8A8_UNORM
                {                             29,     RHIFormat::R8G8B8A8_UNORM}, // DXGI_FORMAT_R8G8B8A8_UNORM_SRGB. sRGB 디코드는 아직 없다: 선형으로 샘플링한다
                {                             41,          RHIFormat::R32_FLOAT}, // DXGI_FORMAT_R32_FLOAT
                {                             61,           RHIFormat::R8_UNORM}, // DXGI_FORMAT_R8_UNORM. 1 채널 마스크(DX10 머리 DDS) — 임포트 규칙 `format: R8_UNORM` 이 낸다
                {                             71,          RHIFormat::BC1_UNORM}, // DXGI_FORMAT_BC1_UNORM
                {                             72,          RHIFormat::BC1_UNORM}, // DXGI_FORMAT_BC1_UNORM_SRGB
                {                             74,          RHIFormat::BC2_UNORM}, // DXGI_FORMAT_BC2_UNORM
                {                             75,          RHIFormat::BC2_UNORM}, // DXGI_FORMAT_BC2_UNORM_SRGB
                {                             77,          RHIFormat::BC3_UNORM}, // DXGI_FORMAT_BC3_UNORM
                {                             78,          RHIFormat::BC3_UNORM}, // DXGI_FORMAT_BC3_UNORM_SRGB
                {                             80,          RHIFormat::BC4_UNORM}, // DXGI_FORMAT_BC4_UNORM
                {                             83,          RHIFormat::BC5_UNORM}, // DXGI_FORMAT_BC5_UNORM
                {                             87,     RHIFormat::B8G8R8A8_UNORM}, // DXGI_FORMAT_B8G8R8A8_UNORM
                {                             88,     RHIFormat::B8G8R8A8_UNORM}, // DXGI_FORMAT_B8G8R8X8_UNORM. X 채널을 알파로 읽는다(불투명 텍스처라면 255)
                {                             91,     RHIFormat::B8G8R8A8_UNORM}, // DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
                {                             95,          RHIFormat::BC6H_UF16}, // DXGI_FORMAT_BC6H_UF16
                {                             98,          RHIFormat::BC7_UNORM}, // DXGI_FORMAT_BC7_UNORM
                {                             99,          RHIFormat::BC7_UNORM}, // DXGI_FORMAT_BC7_UNORM_SRGB
                {   DDSFormat::kDXGIASTC4x4Unorm,     RHIFormat::ASTC_4x4_UNORM}, // 쿠킹한 형식 변형(`TextureFormatFamily`)
                {DDSFormat::kEngineDXGIETC2RGBA8,   RHIFormat::ETC2_RGBA8_UNORM},
                {   DDSFormat::kEngineDXGIEACR11,      RHIFormat::EAC_R11_UNORM},
                {  DDSFormat::kEngineDXGIEACRG11,     RHIFormat::EAC_RG11_UNORM},
            };

            static constexpr bool isDDSFormatTableSorted()
            {
                for ( size_t index = 1; index < SW_COUNT_OF( kArrDDSFormatRow ); ++index )
                {
                    if ( kArrDDSFormatRow[index - 1]._dxgiFormat >= kArrDDSFormatRow[index]._dxgiFormat )
                        return false;
                }
                return true;
            }
        };
        static_assert( Texture2DInternal::isDDSFormatTableSorted(), "kArrDDSFormatRow needs DXGI numbers in ascending order without duplicates" );
    } // namespace

    SW_ASSET_TYPE( Texture, Texture2D::kAssetType );

    Texture2D::Texture2D()
        : _pDevice{ nullptr }
        , _path{}
        , _handle{ 0 }
        , _srv{ kInvalidDescriptorIndex }
        , _width{ 0 }
        , _height{ 0 }
        , _mipCount{ 0 }
        , _streamedMipCount{ 0 }
        , _format{ RHIFormat::Unknown }
        , _bRenderTarget{ SW_FALSE }
    {
    }

    Texture2D::~Texture2D()
    {
        if ( getHandle() != 0 )
            SW_LOG_WARNING_ID( "Texture.DestroyedWhileLive", "Texture2D '%#' destroyed with a live GPU texture — call releaseRHI first.", _path.c_str() );
    }

    RHIFormat Texture2D::toRHIFormatFromDXGI( uint32 dxgiFormat )
    {
        const Texture2DInternal::DDSFormatRow* const pBegin = std::begin( Texture2DInternal::kArrDDSFormatRow );
        const Texture2DInternal::DDSFormatRow* const pEnd   = std::end( Texture2DInternal::kArrDDSFormatRow );
        const Texture2DInternal::DDSFormatRow* const pRow   = std::lower_bound( pBegin, pEnd, dxgiFormat, []( const Texture2DInternal::DDSFormatRow& row, uint32 key )
          { return row._dxgiFormat < key; } );
        return ( pRow != pEnd && pRow->_dxgiFormat == dxgiFormat ) ? pRow->_format : RHIFormat::Unknown;
    }

    bool Texture2D::expandToFourChannels( const DDSImageData& image, DDSImageData& outImage )
    {
        constexpr uint32 kSourceTexelBytes = 12;
        constexpr uint32 kTargetTexelBytes = 16;
        constexpr uint32 kDXGIR32G32B32A32 = 2;
        if ( toRHIFormatFromDXGI( image._dxgiFormat ) != RHIFormat::R32G32B32_FLOAT || image._bytes.size() % kSourceTexelBytes != 0 )
            return false;
        const size_t      texelCount = image._bytes.size() / kSourceTexelBytes;
        constexpr float32 kOne       = 1.0f;
        DDSImageData      expanded   = image;
        expanded._dxgiFormat         = kDXGIR32G32B32A32;
        expanded._bytes.resize( texelCount * kTargetTexelBytes );
        for ( size_t texel = 0; texel < texelCount; ++texel )
        {
            Memory::copy( expanded._bytes.data() + texel * kTargetTexelBytes, image._bytes.data() + texel * kSourceTexelBytes, kSourceTexelBytes );
            Memory::copy( expanded._bytes.data() + texel * kTargetTexelBytes + kSourceTexelBytes, &kOne, sizeof( kOne ) );
        }
        outImage = std::move( expanded );
        return true;
    }

    const DDSImageData& Texture2D::selectDeviceImage( const IRHIDevice& device, const DDSImageData& image, DDSImageData& outExpanded )
    {
        const bool bNeedsExpansion = toRHIFormatFromDXGI( image._dxgiFormat ) == RHIFormat::R32G32B32_FLOAT && device.supportsTextureFormat( RHIFormat::R32G32B32_FLOAT ) == false;
        return bNeedsExpansion && expandToFourChannels( image, outExpanded ) ? outExpanded : image;
    }

    Texture2DMipDrop Texture2D::computeMipDrop( RHIFormat format, uint32 width, uint32 height, uint32 mipCount, int32 requestedDrop )
    {
        Texture2DMipDrop         drop{};
        const RHIFormatBlockInfo block = RHIFormatUtil::getBlockInfo( format );
        while ( static_cast<int32>( drop._mipCount ) < requestedDrop && drop._mipCount + 1 < mipCount )
        {
            const uint32 nextWidth     = width >> ( drop._mipCount + 1 );
            const uint32 nextHeight    = height >> ( drop._mipCount + 1 );
            const bool   bLargeEnough  = nextWidth >= kMinMipDropExtent && nextHeight >= kMinMipDropExtent;
            const bool   bBlockAligned = nextWidth % block._blockWidth == 0 && nextHeight % block._blockHeight == 0;
            if ( bLargeEnough == false || bBlockAligned == false )
                break;
            RHITextureMipSpan span{};
            if ( computeRHITextureMipLayout( format, width, height, drop._mipCount, span ) == false )
                break;
            drop._skippedBytes += span._sizeBytes;
            ++drop._mipCount;
        }
        return drop;
    }

    bool Texture2D::loadFromAsset( IRHIDevice* pDevice, const AssetID& assetID, int32 qualityMipDrop )
    {
        const string_view relativePath = assetID.view();
        if ( pDevice == nullptr || relativePath.empty() )
            return false;
        DDSImageData image;
        if ( readImage( assetID, image ) == false )
            return false;
        return loadFromImage( pDevice, relativePath, image, TextureResidency::Full, qualityMipDrop );
    }

    bool Texture2D::readImage( const AssetID& assetID, DDSImageData& outImage )
    {
        const string_view relativePath = assetID.view();
        AssetLoadScope    loadScope( "Texture", relativePath );
        if ( DDSLoader::loadFromAsset( AssetID{ findReadPath( assetID ) }, outImage ) == false || outImage.isValid() == false )
        {
            SW_LOG_ERROR_ID( "Texture.LoadFailed", "Texture2D: failed to load '%#'", relativePath );
            return false;
        }
        if ( toRHIFormatFromDXGI( outImage._dxgiFormat ) == RHIFormat::Unknown )
        {
            SW_LOG_ERROR_ID( "Texture.UnsupportedFormat", "Texture2D: '%#' uses DXGI format %# which RHIFormat does not cover yet", relativePath, outImage._dxgiFormat );
            return false;
        }
        if ( outImage._depth > 1 || outImage._layerCount > 1 )
        {
            SW_LOG_ERROR_ID( "Texture.NotTwoDimensional", "Texture2D: '%#' is a volume/array/cube texture (depth=%#, layers=%#) — only 2D is supported", relativePath,
                             outImage._depth, outImage._layerCount );
            return false;
        }
        loadScope.setBytes( outImage._bytes.size() );
        loadScope.setSucceeded();
        return true;
    }

    string Texture2D::findReadPath( const AssetID& assetID )
    {
        // 이 장치가 고른 형식 변형이 쿠킹돼 있으면 그것을 읽는다. 접미사가 비면(BC — 데스크톱) 파일을 묻지도 않아 지금까지와 같은 길이다. 변형이 없는 파일(원본 없는 손 DDS)은 그대로 읽고, 장치가 못 쓰는 형식이면 `createTexture2D` 가 오류로 멈춘다.
        const string_view relativePath = assetID.view();
        const string      formatSuffix = Texture2DInternal::findFormatVariantSuffix();
        const string      variantPath  = formatSuffix.empty() ? string{} : TextureFormatFamily::makeVariantPath( relativePath, formatSuffix );
        const bool        bReadVariant = variantPath.empty() == false && AssetIO::hasAsset( AssetID{ variantPath } );
        return bReadVariant ? variantPath : string{ relativePath };
    }

    TextureMipLayout Texture2D::makeMipLayout( const DDSImageData& image )
    {
        TextureMipLayout layout;
        layout._dxgiFormat     = image._dxgiFormat;
        const RHIFormat format = toRHIFormatFromDXGI( image._dxgiFormat );
        uint64          offset = image._dataOffset;
        const uint32    count  = image._mipCount > 0 ? image._mipCount : 1;
        for ( uint32 mip = 0; mip < count; ++mip )
        {
            RHITextureMipSpan span{};
            if ( computeRHITextureMipLayout( format, image._width, image._height, mip, span ) == false )
                break; // `readImage` 가 형식을 걸렀다 — 여기서 멈추면 밉 수가 줄어 올리기가 범위를 거절한다
            TextureMipLayout::MipRange range;
            range._offset = offset;
            range._size   = span._sizeBytes;
            range._width  = span._width;
            range._height = span._height;
            offset += span._sizeBytes;
            layout._listMip.push_back( range );
        }
        return layout;
    }

    uint32 Texture2D::computeUpgradeFirstMip( const TextureMipLayout& layout, int32 qualityMipDrop )
    {
        if ( layout._listMip.empty() )
            return 0;
        const TextureMipLayout::MipRange& top = layout._listMip.front();
        return computeMipDrop( toRHIFormatFromDXGI( layout._dxgiFormat ), top._width, top._height, static_cast<uint32>( layout._listMip.size() ), qualityMipDrop )._mipCount;
    }

    uint32 Texture2D::computeResidentFirstMip( const TextureMipLayout& layout )
    {
        if ( layout._listMip.empty() )
            return 0;
        const TextureMipLayout::MipRange& top   = layout._listMip.front();
        const uint32                      count = static_cast<uint32>( layout._listMip.size() );
        return computeMipDrop( toRHIFormatFromDXGI( layout._dxgiFormat ), top._width, top._height, count, static_cast<int32>( count ) )._mipCount;
    }

    Texture2DUploadStep Texture2D::beginUploadTail( IRHIDevice* pDevice, string_view relativePath, const TextureMipLayout& layout, uint32 firstMip, vector<uint8>& tailBytes,
                                                    int32 qualityMipDrop, bool bBlocking )
    {
        if ( pDevice == nullptr || relativePath.empty() || firstMip >= layout._listMip.size() )
            return Texture2DUploadStep::Failed;
        const uint32 mipCount = static_cast<uint32>( layout._listMip.size() ) - firstMip;
        uint64       rangeOffset{ 0 };
        uint64       rangeSize{ 0 };
        layout.getRange( firstMip, mipCount, rangeOffset, rangeSize );
        if ( tailBytes.size() != rangeSize )
        {
            SW_LOG_ERROR_ID( "Texture.MipRangeSizeMismatch", "Texture2D: the mip range of '%#' is %# bytes but %# were read", relativePath, rangeSize, tailBytes.size() );
            return Texture2DUploadStep::Failed;
        }
        if ( getHandle() != 0 )
            releaseRHIKeepingSRV( pDevice ); // 다시 올려도 지키던 번호(예약 · 크기 변경)는 그대로 — 새 텍스처가 그 번호를 다시 묶는다
        // 읽은 꼬리를 밉 firstMip 이 맨 위인 이미지로 본다 — 바이트는 옮겨 쓰고 끝나면 돌려준다(복사하지 않는다).
        DDSImageData tailImage;
        tailImage._width      = layout._listMip[firstMip]._width;
        tailImage._height     = layout._listMip[firstMip]._height;
        tailImage._mipCount   = mipCount;
        tailImage._dxgiFormat = layout._dxgiFormat;
        tailImage._bytes.swap( tailBytes );
        DDSImageData              expandedImage;
        const DDSImageData&       image  = selectDeviceImage( *pDevice, tailImage, expandedImage );
        const RHIFormat           format = toRHIFormatFromDXGI( image._dxgiFormat );
        RHITextureDesc            desc{};
        RHITextureHandle          handle = 0;
        RHITransferTicket         ticket{};
        const Texture2DUploadStep step = format != RHIFormat::Unknown ? createAndSubmitMips( *pDevice, relativePath, image, format, Texture2DMipDrop{}, bBlocking, desc, handle, ticket )
                                                                      : Texture2DUploadStep::Failed;
        tailImage._bytes.swap( tailBytes );
        if ( step != Texture2DUploadStep::Submitted )
            return step;
        // `_pDevice` 는 제출한 뒤에만 적는다(`beginUploadFromImage` 와 같은 이유). SRV 는 `finishUpload` 가 완료를 본 뒤에 등록한다.
        const uint32 qualityFirstMip = computeUpgradeFirstMip( layout, qualityMipDrop );
        _handle.store( handle, std::memory_order_release );
        _srv.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket     = ticket;
        _pDevice          = pDevice;
        _path             = string{ relativePath };
        _width            = desc._width;
        _height           = desc._height;
        _mipCount         = desc._mipLevels;
        _streamedMipCount = firstMip > qualityFirstMip ? firstMip - qualityFirstMip : 0u;
        _qualityMipDrop   = qualityMipDrop;
        _format           = format;
        return Texture2DUploadStep::Submitted;
    }

    bool Texture2D::loadFromImage( IRHIDevice* pDevice, string_view relativePath, const DDSImageData& image, TextureResidency residency, int32 qualityMipDrop )
    {
        // 블로킹 헬퍼: 제출 → 대기 → 끝내기. 비동기 로드는 같은 두 단계를 프레임에 나눠 한다(`TextureLoadOperation`).
        if ( beginUploadFromImage( pDevice, relativePath, image, residency, qualityMipDrop, true ) != Texture2DUploadStep::Submitted )
            return false;
        return finishUpload( pDevice, true ) == Texture2DUploadStatus::Ready;
    }

    Texture2DUploadStep Texture2D::beginUploadFromImage( IRHIDevice* pDevice, string_view relativePath, const DDSImageData& sourceImage, TextureResidency residency, int32 qualityMipDrop,
                                                         bool bBlocking )
    {
        if ( pDevice == nullptr || relativePath.empty() )
            return Texture2DUploadStep::Failed;
        if ( getHandle() != 0 )
            releaseRHIKeepingSRV( pDevice ); // 다시 올려도 지키던 번호(예약 · 크기 변경)는 그대로 — 새 텍스처가 그 번호를 다시 묶는다
        DDSImageData        expandedImage;
        const DDSImageData& image = selectDeviceImage( *pDevice, sourceImage, expandedImage );

        const RHIFormat format = toRHIFormatFromDXGI( image._dxgiFormat );
        SW_ASSERT( format != RHIFormat::Unknown ); // `readImage` 가 거른다
        // 텍스처 품질(@p qualityMipDrop, 기동 때 뜬 사본). DDS 페이로드는 밉 0 부터 이어지므로 버린 밉의 바이트를 건너뛰고 남은 밉 사슬을 업로드한다.
        // 스트리밍 기반(`StreamingBase`)은 같은 규칙으로 버릴 수 있는 만큼 버린다 — 품질이 버리는 밉보다 늘 많거나 같다(같은 식에 더 큰 요청).
        const uint32           fileMipCount = image._mipCount > 0 ? image._mipCount : 1;
        const Texture2DMipDrop qualityDrop  = computeMipDrop( format, image._width, image._height, fileMipCount, qualityMipDrop );
        const Texture2DMipDrop residentDrop =
            residency == TextureResidency::StreamingBase ? computeMipDrop( format, image._width, image._height, fileMipCount, static_cast<int32>( fileMipCount ) ) : qualityDrop;
        // 텍스처를 만들고 업로드를 제출한다 — 끝남 확인과 bindless 등록은 `finishUpload` 의 몫이다(전송 계약 1 · 8).
        RHITextureDesc            desc{};
        RHITextureHandle          handle = 0;
        RHITransferTicket         ticket{};
        const Texture2DUploadStep step = createAndSubmitMips( *pDevice, relativePath, image, format, residentDrop, bBlocking, desc, handle, ticket );
        if ( step != Texture2DUploadStep::Submitted )
            return step;

        // `_pDevice` 는 제출한 뒤에만 적는다. 먼저 적으면 실패하고 돌아간 뒤에도 "이 디바이스에 올라가 있다" 는
        // 표시가 남는다. `isRHIValid` 는 핸들과 SRV 를 보지만 `releaseRHI` 는 이 값으로 남의 디바이스 통보인지를 가른다.
        // 가진 것이 없는데 주인만 적혀 있는 상태를 애초에 만들지 않는다. SRV 는 `finishUpload` 가 완료를 본 뒤에 등록한다.
        _handle.store( handle, std::memory_order_release );
        _srv.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket     = ticket;
        _pDevice          = pDevice;
        _path             = string{ relativePath };
        _width            = desc._width;
        _height           = desc._height;
        _mipCount         = desc._mipLevels;
        _streamedMipCount = residentDrop._mipCount - qualityDrop._mipCount;
        _qualityMipDrop   = qualityMipDrop;
        _format           = format;
        return Texture2DUploadStep::Submitted;
    }

    Texture2DUploadStep Texture2D::submitCreatedTexture( IRHIDevice& device, RHITextureHandle handle, const RHITextureUploadDesc& upload, bool bBlocking, string_view label,
                                                         RHITransferTicket& outTicket )
    {
        IRHIResourceFactory& factory = *device.getResourceFactory();
        RHITransferSubmit    submit{};
        if ( bBlocking )
        {
            const bool bCompleted = RHITransferUtil::submitWhileBusy( [&]()
            { return factory.submitTextureUpload( handle, upload ); }, submit );
            if ( bCompleted == false )
            {
                device.releaseHandle( handle );
                return Texture2DUploadStep::Failed;
            }
        }
        else
        {
            submit = factory.submitTextureUpload( handle, upload );
        }
        if ( submit._result == RHISubmitResult::Busy )
        {
            // 다음 프레임에 텍스처부터 다시 만든다 — 만든 것을 쥔 채 기다리면 `Busy` 인 동안 GPU 메모리만 잡는다.
            device.releaseHandle( handle );
            return Texture2DUploadStep::Busy;
        }
        if ( submit.isAccepted() == false )
        {
            SW_LOG_ERROR_ID( "Texture.UploadRejected", "Texture2D: submitTextureUpload was rejected for '%#'", label );
            device.releaseHandle( handle );
            return Texture2DUploadStep::Failed;
        }
        outTicket = submit._ticket;
        return Texture2DUploadStep::Submitted;
    }

    Texture2DUploadStatus Texture2D::finishUpload( IRHIDevice* pDevice, bool bBlocking )
    {
        const bool bNothingInFlight = pDevice == nullptr || _pDevice != pDevice || _uploadTicket.isValid() == false || getHandle() == 0;
        if ( bNothingInFlight )
        {
            // 장치 교체가 `clearRHI` · `releaseRHI` 로 지웠거나 다른 디바이스의 텍스처다 — 새 디바이스에서는 `initRHI` 가 밉 전부를 다시 올린다.
            SW_LOG_ERROR_ID( "Texture.NoUploadInFlight", "Texture2D: '%#' has no upload in flight on this device", _path.c_str() );
            _uploadTicket               = RHITransferTicket{};
            const bool bOwnsLiveTexture = pDevice != nullptr && _pDevice == pDevice && getHandle() != 0;
            if ( bOwnsLiveTexture )
                releaseRHIKeepingSRV( pDevice );
            return Texture2DUploadStatus::Failed;
        }
        IRHIResourceFactory* pResource = pDevice->getResourceFactory();
        RHITransferStatus    status    = RHITransferStatus::Pending;
        if ( bBlocking )
            status = RHITransferUtil::waitForTransfer( *pResource, _uploadTicket ) ? RHITransferStatus::Complete : RHITransferStatus::Failed;
        else
            status = pResource->pollTransfer( _uploadTicket );
        if ( status == RHITransferStatus::Pending )
            return Texture2DUploadStatus::Pending;
        if ( status == RHITransferStatus::Failed )
        {
            SW_LOG_ERROR_ID( "Texture.UploadIncomplete", "Texture2D: the upload of '%#' did not complete", _path.c_str() );
            releaseRHIKeepingSRV( pDevice );
            return Texture2DUploadStatus::Failed;
        }
        // 지키던 번호가 있으면(로드를 시작할 때 예약 · 크기 변경 · 핫 리로드) 새 텍스처로 다시 묶는다 — 번호가 그대로라 머티리얼을 다시 묶지 않는다(R-6). 없으면 새로 등록한다.
        // 예약한 번호는 렌더 스레드가 살린 뒤에야 다시 묶을 수 있다 — 업로드를 끝내는 이 자리가 먼저 살린다(대개 프레임 시작이 이미 살렸다).
        const RHITextureSRVIndex keptSRV = getKeptSRV();
        RHITextureSRVIndex       srv{ kInvalidDescriptorIndex };
        if ( keptSRV != kInvalidDescriptorIndex )
        {
            pDevice->activateReservedBindlessTextures();
            if ( pResource->rebindBindlessTexture( keptSRV, getHandle() ) )
                srv = keptSRV;
        }
        else
            srv = pResource->registerBindlessTexture( getHandle() );
        if ( srv == kInvalidDescriptorIndex )
        {
            SW_LOG_ERROR_ID( "Texture.BindlessRegisterFailed", "Texture2D: registerBindlessTexture failed for '%#'", _path.c_str() );
            releaseRHIKeepingSRV( pDevice ); // 지키던 번호는 남긴다 — 부르는 쪽이 누락 체커로 다시 묶는다(그 번호를 쥔 머티리얼이 빈 번호를 그리지 않게)
            return Texture2DUploadStatus::Failed;
        }
        // 산 번호를 먼저 적고 지키던 번호를 지운다 — `getStableSRV` 가 그 사이에 빈 번호를 보지 않게.
        _srv.store( srv, std::memory_order_release );
        if ( keptSRV != kInvalidDescriptorIndex )
            _keptSRV.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket       = RHITransferTicket{};
        _bRestoreCPUTexture = SW_FALSE;
        _residencySerial.fetch_add( 1, std::memory_order_release );
        SW_LOG_INFO_ID( "Texture2D.Texture2DReadyMipsTop", "Texture2D '%#' ready: %#×%#, %# mips (%# top mips streamed later), format %#, srv %#", _path.c_str(), _width, _height, _mipCount, _streamedMipCount,
                        static_cast<uint32>( _format ), srv.getValue() );
        return Texture2DUploadStatus::Ready;
    }

    Texture2DUploadStep Texture2D::beginUploadMips( IRHIDevice* pDevice, const TextureMipLayout& layout, uint32 firstMip, vector<uint8>& mipBytes, int32 qualityMipDrop, bool bBlocking )
    {
        // 다른 디바이스의 텍스처(백엔드 교체 뒤 아직 다시 업로드하지 않은 것)는 그 디바이스로 다시 만들 때 밉 전부가 올라간다(`initRHI`).
        const bool bReplaceable = pDevice != nullptr && _pDevice == pDevice && isRHIValid() && _upgrade._ticket.isValid() == false;
        if ( bReplaceable == false || firstMip >= layout._listMip.size() || _mipCount > layout._listMip.size() )
            return Texture2DUploadStep::Failed;
        const uint32 residentFirstMip = static_cast<uint32>( layout._listMip.size() ) - _mipCount;
        if ( firstMip == residentFirstMip )
            return Texture2DUploadStep::Failed; // 이미 그 밉부터 있다 — 바꿀 것이 없다
        const uint32 mipCount = static_cast<uint32>( layout._listMip.size() ) - firstMip;
        uint64       rangeOffset{ 0 };
        uint64       rangeSize{ 0 };
        layout.getRange( firstMip, mipCount, rangeOffset, rangeSize );
        if ( mipBytes.size() != rangeSize )
        {
            SW_LOG_ERROR_ID( "Texture.MipRangeSizeMismatch", "Texture2D: the mip range of '%#' is %# bytes but %# were read", _path.c_str(), rangeSize, mipBytes.size() );
            return Texture2DUploadStep::Failed;
        }
        // 읽은 구간을 밉 firstMip 이 맨 위인 이미지로 본다 — 바이트는 옮겨 쓰고 끝나면 돌려준다(복사하지 않는다).
        DDSImageData mipImage;
        mipImage._width      = layout._listMip[firstMip]._width;
        mipImage._height     = layout._listMip[firstMip]._height;
        mipImage._mipCount   = mipCount;
        mipImage._dxgiFormat = layout._dxgiFormat;
        mipImage._bytes.swap( mipBytes );
        DDSImageData              expandedImage;
        const DDSImageData&       image  = selectDeviceImage( *pDevice, mipImage, expandedImage );
        const RHIFormat           format = toRHIFormatFromDXGI( image._dxgiFormat );
        PendingUpgrade            upgrade{};
        RHITextureDesc            desc{};
        const Texture2DUploadStep step = format == _format ? createAndSubmitMips( *pDevice, _path, image, format, Texture2DMipDrop{}, bBlocking, desc, upgrade._handle, upgrade._ticket )
                                                           : Texture2DUploadStep::Failed; // 같은 파일이다 — 다르면 다른 형식 변형을 읽었다
        mipImage._bytes.swap( mipBytes );
        if ( step != Texture2DUploadStep::Submitted )
            return step;
        upgrade._width    = desc._width;
        upgrade._height   = desc._height;
        upgrade._mipCount = desc._mipLevels;
        // 품질이 버리는 밉보다 위는 늘 없다 — 그보다 아래에서 시작하면(내리기) 그만큼이 다시 올릴 위쪽 밉이다.
        const uint32 qualityFirstMip = computeUpgradeFirstMip( layout, qualityMipDrop );
        upgrade._streamedMipCount    = firstMip > qualityFirstMip ? firstMip - qualityFirstMip : 0u;
        _upgrade                     = upgrade;
        return Texture2DUploadStep::Submitted;
    }

    Texture2DUploadStatus Texture2D::finishUpgradeResidency( IRHIDevice* pDevice, bool bBlocking, Texture2DRetiredResource& outRetired )
    {
        const bool bNothingInFlight = pDevice == nullptr || _pDevice != pDevice || _upgrade._ticket.isValid() == false;
        if ( bNothingInFlight )
        {
            // 장치 교체가 지웠다(`releaseRHI` · `clearRHI`) — 새 디바이스에서는 `initRHI` 가 밉 전부를 다시 올린다. 새 텍스처는 그 디바이스와 함께 갔거나 해제 큐가 지웠다.
            _upgrade = PendingUpgrade{};
            return Texture2DUploadStatus::Failed;
        }
        IRHIResourceFactory* pResource = pDevice->getResourceFactory();
        RHITransferStatus    status    = RHITransferStatus::Pending;
        if ( bBlocking )
            status = RHITransferUtil::waitForTransfer( *pResource, _upgrade._ticket ) ? RHITransferStatus::Complete : RHITransferStatus::Failed;
        else
            status = pResource->pollTransfer( _upgrade._ticket );
        if ( status == RHITransferStatus::Pending )
            return Texture2DUploadStatus::Pending;
        const PendingUpgrade upgrade = _upgrade;
        _upgrade                     = PendingUpgrade{};
        if ( status == RHITransferStatus::Failed )
        {
            // 아래쪽 밉 그대로 남는다. 새 텍스처는 쓰지 않으므로 지운다(전송 중 파괴는 백엔드가 미룬다 — 계약 6).
            SW_LOG_ERROR_ID( "Texture.UploadIncomplete", "Texture2D: the top-mip upload of '%#' did not complete", _path.c_str() );
            pDevice->releaseHandle( upgrade._handle );
            return Texture2DUploadStatus::Failed;
        }
        // 같은 번호가 새 텍스처를 가리키게 한다 — 그 번호를 쥔 머티리얼은 다시 묶지 않는다(R-6, 언리얼 `RHIUpdateTextureReference`). 못 하면 아래쪽 밉 그대로 둔다.
        if ( pResource->rebindBindlessTexture( getSRV(), upgrade._handle ) == false )
        {
            SW_LOG_ERROR_ID( "Texture.BindlessRebindFailed", "Texture2D: rebindBindlessTexture failed for '%#' - it keeps its lower mips", _path.c_str() );
            pDevice->releaseHandle( upgrade._handle );
            return Texture2DUploadStatus::Failed;
        }
        outRetired._handle = _handle.exchange( upgrade._handle, std::memory_order_acq_rel );
        outRetired._srv    = kInvalidDescriptorIndex; // 번호는 그대로 산다 — 옛 텍스처만 해제 줄로 간다
        _width             = upgrade._width;
        _height            = upgrade._height;
        _mipCount          = upgrade._mipCount;
        _streamedMipCount  = upgrade._streamedMipCount;
        return Texture2DUploadStatus::Ready;
    }

    Texture2DUploadStep Texture2D::createAndSubmitMips( IRHIDevice& device, string_view relativePath, const DDSImageData& image, RHIFormat format, const Texture2DMipDrop& drop,
                                                        bool bBlocking, RHITextureDesc& outDesc, RHITextureHandle& outHandle, RHITransferTicket& outTicket )
    {
        const uint32 fileMipCount = image._mipCount > 0 ? image._mipCount : 1;
        if ( drop._skippedBytes >= image._bytes.size() )
        {
            SW_LOG_ERROR_ID( "Texture.PayloadShort", "Texture2D: '%#' payload (%# bytes) is shorter than its mip chain (%# mips)", relativePath, image._bytes.size(), fileMipCount );
            return Texture2DUploadStep::Failed;
        }
        outDesc                        = RHITextureDesc{};
        outDesc._width                 = image._width >> drop._mipCount;
        outDesc._height                = image._height >> drop._mipCount;
        outDesc._mipLevels             = fileMipCount - drop._mipCount;
        outDesc._format                = format;
        outDesc._bIsShaderResource     = SW_TRUE;
        IRHIResourceFactory* pResource = device.getResourceFactory();
        outHandle                      = pResource->createTexture2D( RHIResourceCreateKey{}, outDesc );
        if ( outHandle == 0 )
        {
            SW_LOG_ERROR_ID( "Texture.CreateFailed", "Texture2D: createTexture2D failed for '%#' (%#×%#, %# mips)", relativePath, outDesc._width, outDesc._height, outDesc._mipLevels );
            return Texture2DUploadStep::Failed;
        }

        // DDS 페이로드는 밉 0 부터 행 빈틈없이 이어진 배치다. submitTextureUpload 의 규약과 같다.
        RHITextureUploadDesc upload{};
        upload._pData                  = image.getPixels() + drop._skippedBytes;
        upload._sizeBytes              = static_cast<uint32>( image._bytes.size() - drop._skippedBytes );
        upload._mipLevels              = outDesc._mipLevels;
        const Texture2DUploadStep step = submitCreatedTexture( device, outHandle, upload, bBlocking, relativePath, outTicket );
        if ( step != Texture2DUploadStep::Submitted )
            outHandle = 0; // `submitCreatedTexture` 가 지웠다
        return step;
    }

    bool Texture2D::createRenderTarget( IRHIDevice* pDevice, string_view name, uint32 width, uint32 height, RHIFormat format )
    {
        // 블로킹 헬퍼: 제출 → 대기 → 끝내기(`loadFromImage` 와 같다). 비동기 로드는 같은 두 단계를 프레임에 나눠 한다(`TextureLoadOperation`).
        if ( beginRenderTarget( pDevice, name, width, height, format, true ) != Texture2DUploadStep::Submitted )
            return false;
        return finishUpload( pDevice, true ) == Texture2DUploadStatus::Ready;
    }

    Texture2DUploadStep Texture2D::beginRenderTarget( IRHIDevice* pDevice, string_view name, uint32 width, uint32 height, RHIFormat format, bool bBlocking )
    {
        const bool bInvalidRenderTargetArguments = pDevice == nullptr || name.empty() || width == 0 || height == 0;
        if ( bInvalidRenderTargetArguments )
            return Texture2DUploadStep::Failed;
        if ( getHandle() != 0 )
            releaseRHIKeepingSRV( pDevice ); // 다시 올려도 지키던 번호(예약 · 크기 변경)는 그대로 — 새 텍스처가 그 번호를 다시 묶는다

        RHITextureDesc desc{};
        desc._width                      = width;
        desc._height                     = height;
        desc._mipLevels                  = 1;
        desc._format                     = format;
        desc._bIsRenderTarget            = SW_TRUE;
        desc._bIsShaderResource          = SW_TRUE;
        IRHIResourceFactory*   pResource = pDevice->getResourceFactory();
        const RHITextureHandle handle    = pResource->createTexture2D( RHIResourceCreateKey{}, desc );
        if ( handle == 0 )
        {
            SW_LOG_ERROR_ID( "Texture.CreateFailed", "Texture2D: createTexture2D failed for render target '%#' (%#×%#)", name, width, height );
            return Texture2DUploadStep::Failed;
        }
        // 그려지기 전에 샘플링될 수 있다(그 타깃을 그릴 패킷보다 먼저 줄 선 프레임 · 에디터 그리기). 0 으로 채워 셰이더 읽기 상태로 둔다 — Vulkan 은 UNDEFINED 레이아웃
        // 샘플링이 검증 Error 다. 렌더 텍스처를 쓰는 모든 쪽(카메라 · 에디터 뷰)이 이 한 곳의 보호를 받는다(예전에는 에디터가 제 타깃만 따로 채웠다).
        const vector<uint8>  listZero( static_cast<size_t>( width ) * height * RHIFormatUtil::getBytesPerPixel( format ), 0u );
        RHITextureUploadDesc upload{};
        upload._pData     = listZero.data();
        upload._sizeBytes = static_cast<uint32>( listZero.size() );
        upload._mipLevels = 1;
        RHITransferTicket         ticket{};
        const Texture2DUploadStep step = submitCreatedTexture( *pDevice, handle, upload, bBlocking, name, ticket );
        if ( step != Texture2DUploadStep::Submitted )
            return step; // `submitCreatedTexture` 가 텍스처를 지웠다

        // `_pDevice` 는 제출한 뒤에만 적는다(`beginUploadFromImage` 와 같은 이유). SRV 는 `finishUpload` 가 완료를 본 뒤에 등록한다.
        _handle.store( handle, std::memory_order_release );
        _srv.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket     = ticket;
        _pDevice          = pDevice;
        _path             = string{ name };
        _width            = width;
        _height           = height;
        _mipCount         = 1;
        _streamedMipCount = 0;
        _format           = format;
        _bRenderTarget    = SW_TRUE;
        return Texture2DUploadStep::Submitted;
    }

    bool Texture2D::initRHI( IRHIDevice* pDevice )
    {
        // 워커가 미리 읽어 둔 것(`prepareRHI`)은 어느 길로 돌아가든 여기서 놓는다.
        const unique_ptr<DDSImageData> pPrepared      = std::move( _pPreparedImage );
        const bool                     bPrepareFailed = _bPrepareFailed == SW_TRUE;
        _bPrepareFailed                               = SW_FALSE;
        // 머티리얼이 먼저 살아나며 이 텍스처를 이미 올려 놓았을 수 있다. 두 번 올리면 그대로 새는 것이다.
        if ( isRHIValid() )
            return true;
        if ( pDevice == nullptr || _path.empty() )
            return true;
        // 렌더 타깃은 파일이 없다 — 같은 크기 · 포맷으로 다시 만든다(그림은 다음에 그 뷰를 그릴 때 채워진다).
        if ( _bRenderTarget == SW_TRUE )
            return createRenderTarget( pDevice, _path, _width, _height, _format );
        // CPU 텍스처는 장치가 내려갈 때 올라가 있던 것만 되살린다 — 머티리얼 밖에서 핸들로 쥔 쪽(표면 변형 · 번짐 굽기)은 다시 빌리지 않는다.
        // 올라가 있지 않던 것은 다시 빌릴 때 캐시가 올린다(헤더 — 참조 0 이면 GPU 자원이 없다).
        if ( hasCPUBytes() )
            return _bRestoreCPUTexture == SW_FALSE || loadFromCPUBytes( pDevice );
        // 워커가 미리 읽어 두었으면(`prepareRHI`) 그것을 올린다 - 디스크 읽기는 이 스레드에 남지 않는다.
        if ( bPrepareFailed )
            return false; // 읽지 못한 까닭은 준비 때 남겼다
        if ( pPrepared != nullptr )
            return loadFromImage( pDevice, _path, *pPrepared, TextureResidency::Full, _qualityMipDrop );
        return loadFromAsset( pDevice, AssetID{ _path }, _qualityMipDrop ); // 장치를 다시 세운다 — 처음 올릴 때의 품질 그대로(품질 변수는 읽지 않는다)
    }

    void Texture2D::prepareRHI()
    {
        // `initRHI` 가 파일을 다시 읽을 텍스처만 - 이미 올라갔거나(머티리얼이 먼저 살렸다), 렌더 타깃 · CPU 텍스처는 읽을 파일이 없다.
        if ( isRHIValid() || _path.empty() || _bRenderTarget == SW_TRUE || hasCPUBytes() )
            return;
        auto pImage = make_unique<DDSImageData>();
        if ( readImage( AssetID{ _path }, *pImage ) )
            _pPreparedImage = std::move( pImage );
        else
            _bPrepareFailed = SW_TRUE;
    }

    void Texture2D::setCPUBytes( string_view name, uint32 width, uint32 height, vector<uint8> rgbaBytes )
    {
        SW_ASSERT( getHandle() == 0 );
        _path     = string{ name };
        _width    = width;
        _height   = height;
        _mipCount = 1;
        _format   = RHIFormat::R8G8B8A8_UNORM;
        _cpuBytes = std::move( rgbaBytes );
    }

    bool Texture2D::loadFromCPUBytes( IRHIDevice* pDevice )
    {
        if ( isRHIValid() )
            return true;
        // 블로킹 헬퍼: 제출 → 대기 → 끝내기(`loadFromImage` 와 같다).
        if ( beginUploadFromCPUBytes( pDevice, true ) != Texture2DUploadStep::Submitted )
            return false;
        return finishUpload( pDevice, true ) == Texture2DUploadStatus::Ready;
    }

    Texture2DUploadStep Texture2D::beginUploadFromCPUBytes( IRHIDevice* pDevice, bool bBlocking )
    {
        if ( pDevice == nullptr || hasCPUBytes() == false )
            return Texture2DUploadStep::Failed;
        if ( getHandle() != 0 )
            releaseRHIKeepingSRV( pDevice ); // 다시 올려도 지키던 번호(예약 · 크기 변경)는 그대로 — 새 텍스처가 그 번호를 다시 묶는다
        RHITextureDesc desc{};
        desc._width                      = _width;
        desc._height                     = _height;
        desc._mipLevels                  = 1;
        desc._format                     = _format;
        desc._bIsShaderResource          = SW_TRUE;
        IRHIResourceFactory*   pResource = pDevice->getResourceFactory();
        const RHITextureHandle handle    = pResource->createTexture2D( RHIResourceCreateKey{}, desc );
        if ( handle == 0 )
        {
            SW_LOG_ERROR_ID( "Texture.CreateFailed", "Texture2D: createTexture2D failed for CPU texture '%#' (%#×%#)", _path.c_str(), _width, _height );
            return Texture2DUploadStep::Failed;
        }
        RHITextureUploadDesc upload{};
        upload._pData     = _cpuBytes.data();
        upload._sizeBytes = static_cast<uint32>( _cpuBytes.size() );
        upload._mipLevels = 1;
        RHITransferTicket         ticket{};
        const Texture2DUploadStep step = submitCreatedTexture( *pDevice, handle, upload, bBlocking, _path, ticket );
        if ( step != Texture2DUploadStep::Submitted )
            return step;
        _handle.store( handle, std::memory_order_release );
        _srv.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket = ticket;
        _pDevice      = pDevice;
        return Texture2DUploadStep::Submitted;
    }

    RHISubmitResult Texture2D::writeCPUBytes( IRHIDevice* pDevice, const RHITextureRegionUploadDesc& desc )
    {
        const size_t rowBytes     = static_cast<size_t>( desc._width ) * 4;
        const bool   bInsideX     = desc._x + desc._width <= _width;
        const bool   bInsideY     = desc._y + desc._height <= _height;
        const bool   bEnoughBytes = desc._pData != nullptr && desc._sizeBytes >= rowBytes * desc._height;
        const bool   bValidRegion = bInsideX && bInsideY && bEnoughBytes && desc._mip == 0;
        if ( hasCPUBytes() == false || bValidRegion == false )
            return RHISubmitResult::Rejected;
        const uint8* pSource = static_cast<const uint8*>( desc._pData );
        for ( uint32 row = 0; row < desc._height; ++row )
        {
            const size_t target = ( static_cast<size_t>( desc._y + row ) * _width + desc._x ) * 4;
            Memory::copy( _cpuBytes.data() + target, pSource + row * rowBytes, rowBytes );
        }
        // GPU 에 없으면 원본만 고친다 — 다음에 올릴 때(`loadFromCPUBytes`) 이 내용이 올라간다.
        // 올리는 중(제출했고 아직 등록 전)인 텍스처도 구간을 낸다 — 같은 텍스처의 전송은 낸 순서대로 실행되므로(계약 3c) 처음 업로드 뒤에 이 구간이 덮인다.
        const bool bResidentOnDevice = pDevice != nullptr && ( isRHIValid() || hasUploadInFlight() ) && _pDevice == pDevice;
        if ( bResidentOnDevice == false )
            return RHISubmitResult::Accepted;
        // 등록된 텍스처의 구간 갱신이라 완료를 기다리지 않는다 — 같은 텍스처의 전송은 낸 순서대로, 뒤에 낼 프레임 커맨드보다 먼저 실행된다(전송 계약 3).
        // 전송 중 파괴는 백엔드가 해제를 미룬다(계약 6). 다시 칠하면 원본이 이미 고쳐져 있으므로 `Busy` 의 재시도는 같은 호출을 다시 하면 된다.
        const RHITransferSubmit submit = pDevice->getResourceFactory()->submitTextureRegionUpload( getHandle(), desc );
        return submit._result;
    }

    void Texture2D::releaseRHIKeepingSRV( IRHIDevice* pDevice )
    {
        const RHITextureSRVIndex kept = takeKeptSRV();
        releaseRHI( pDevice );
        _keptSRV.store( kept, std::memory_order_release );
    }

    void Texture2D::detachRHIKeepingSRV( IRHIDevice* pDevice, Texture2DRetiredResource& outRetired )
    {
        // 위쪽 밉을 올리는 중이던 새 텍스처는 버린다(핫 리로드가 밉 전부를 다시 읽는다) — `releaseRHI` 와 같다.
        if ( _upgrade._handle != 0 && pDevice != nullptr )
            pDevice->releaseHandle( _upgrade._handle );
        _upgrade           = PendingUpgrade{};
        outRetired._handle = _handle.exchange( 0, std::memory_order_acq_rel );
        outRetired._srv    = kInvalidDescriptorIndex;
        // 지키는 번호를 먼저 적고 산 번호를 지운다 — `getStableSRV` 가 그 사이에 빈 번호를 보지 않게. 산 번호가 없으면(앞서 실패해 이미 지키는 중) 지키던 번호를 그대로 둔다.
        if ( getSRV() != kInvalidDescriptorIndex )
        {
            _pKeptSRVDevice.store( pDevice, std::memory_order_release );
            _keptSRV.store( getSRV(), std::memory_order_release );
            _srv.store( kInvalidDescriptorIndex, std::memory_order_release );
        }
        _uploadTicket     = RHITransferTicket{};
        _pDevice          = nullptr;
        _streamedMipCount = 0;
    }

    void Texture2D::releaseUnused( IRHIDevice* pDevice )
    {
        releaseRHI( pDevice );
        _bRestoreCPUTexture = SW_FALSE; // 장치가 내려간 것이 아니라 아무도 쓰지 않는다
    }

    void Texture2D::clearRHI( IRHIDevice* pDevice )
    {
        // 지키던 번호는 그 번호를 낸 디바이스와 함께 간다 — 다시 만드는 중이면(`_pDevice` 가 비었다) 아래 검사에 걸리지 않으므로 먼저 본다.
        if ( _pKeptSRVDevice.load( std::memory_order_acquire ) == pDevice )
            _keptSRV.store( kInvalidDescriptorIndex, std::memory_order_release );
        if ( _pDevice != pDevice )
            return;
        // 디바이스가 이미 없다. 텍스처는 그와 함께 갔다. 새 디바이스에 다시 업로드할 때는 밉 전부가 올라간다(`initRHI`).
        _bRestoreCPUTexture = _bRestoreCPUTexture != SW_FALSE || ( hasCPUBytes() && isRHIValid() ) ? SW_TRUE : SW_FALSE;
        _handle             = 0;
        _srv                = kInvalidDescriptorIndex;
        _keptSRV.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket     = RHITransferTicket{};
        _upgrade          = PendingUpgrade{};
        _pDevice          = nullptr;
        _streamedMipCount = 0;
    }

    void Texture2D::releaseRHI( IRHIDevice* pDevice )
    {
        // 지키던 번호는 그 번호를 낸 디바이스에 돌려준다 — 예약만 했거나 다시 만드는 중이면 `_pDevice` 가 비어 있으므로 아래 남의 디바이스 검사보다 먼저 본다.
        if ( pDevice != nullptr && _pKeptSRVDevice.load( std::memory_order_acquire ) == pDevice )
        {
            const RHITextureSRVIndex kept = takeKeptSRV();
            if ( kept != kInvalidDescriptorIndex )
                pDevice->releaseBindlessIndex( kept ); // 올리다 실패했거나 아직 올라오지 않은 텍스처가 지키던 번호(로드 중 텍스처 · 누락 체커를 가리킨다)
        }
        // 남의 디바이스가 죽는 통보라면 내 것이 아니다.
        const bool bForeignDeviceWarned = pDevice != nullptr && _pDevice != nullptr && _pDevice != pDevice;
        if ( bForeignDeviceWarned )
            return;

        if ( pDevice != nullptr )
        {
            // 마지막 소유가 게임 스레드에서 놓일 수 있다(머티리얼과 함께) — 렌더 스레드가 병렬 기록 중이면 핸들 반환을 그 프레임 뒤로 미룬다.
            if ( getSRV() != kInvalidDescriptorIndex )
                pDevice->releaseBindlessIndex( getSRV() );
            if ( getHandle() != 0 )
                pDevice->releaseHandle( getHandle() );
            // 위쪽 밉을 올리는 중이던 새 텍스처도 내린다(등록 전이라 SRV 는 없다).
            if ( _upgrade._handle != 0 )
                pDevice->releaseHandle( _upgrade._handle );
        }
        _bRestoreCPUTexture = _bRestoreCPUTexture != SW_FALSE || ( hasCPUBytes() && isRHIValid() ) ? SW_TRUE : SW_FALSE;
        _handle             = 0;
        _srv                = kInvalidDescriptorIndex;
        _keptSRV.store( kInvalidDescriptorIndex, std::memory_order_release );
        _uploadTicket     = RHITransferTicket{};
        _upgrade          = PendingUpgrade{};
        _pDevice          = nullptr;
        _streamedMipCount = 0;
        // 렌더 타깃 · CPU 텍스처는 크기 · 포맷이 곧 정의다 — 다시 만들 때 쓴다.
        if ( _bRenderTarget == SW_TRUE || hasCPUBytes() )
            return;
        _width    = 0;
        _height   = 0;
        _mipCount = 0;
        _format   = RHIFormat::Unknown;
    }
} // namespace sw
