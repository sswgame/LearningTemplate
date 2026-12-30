#include "pch.h"

#include "Editor/Base/Asset/Texture/TextureImporter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/EditorImporterRegistration.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Asset/Texture/TextureBlockEncoder.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/CookCodeDigest.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/EnumNameCache.h"

#if defined( TileShape )
    #undef TileShape
#endif
#if defined( CursorShape )
    #undef CursorShape
#endif
#if defined( PixmapShape )
    #undef PixmapShape
#endif

#include <DirectXTex.h>

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 규칙의 형식을 DXGI 형식으로 바꿉니다. 규칙은 이미 푼 형식(`TextureImportFormat`)을 들므로 실패가 없다 — 모르는 이름은 설정 로드가 거절했다.
         * @details sRGB 짝이 없는 형식(BC4 · BC5 · BC6H · R16G16B16A16_FLOAT · R8)은 @p bSRGB 와 무관하게 UNORM 이며, 원본 바이트를 곡선 없이 그대로 옮긴다.
         *          번호는 이름 표 하나(`TextureImportFormatTable::getDXGIFormat`)에서 온다 — 에셋 규칙과 대조하는 테스트가 같은 표를 읽는다.
         */
        [[nodiscard]] DXGI_FORMAT resolveFormatInternal( TextureImportFormat format, bool bSRGB )
        {
            return static_cast<DXGI_FORMAT>( TextureImportFormatTable::getDXGIFormat( format, bSRGB ) );
        }

        /** @brief RGBA8 이미지 @p rawImage 를 빌려 형식 @p format 으로 읽는 DirectXTex 기본 이미지입니다(행 사이 틈 없음). */
        [[nodiscard]] DirectX::Image makeBaseImageInternal( RawImageData& rawImage, DXGI_FORMAT format )
        {
            DirectX::Image image{};
            image.width      = static_cast<size_t>( rawImage._width );
            image.height     = static_cast<size_t>( rawImage._height );
            image.format     = format;
            image.rowPitch   = static_cast<size_t>( rawImage._width ) * RawImageData::kChannelCount;
            image.slicePitch = image.rowPitch * static_cast<size_t>( rawImage._height );
            image.pixels     = rawImage._bytes.data();
            return image;
        }

        /**
         * @struct BandCompressJob
         * @brief 밉 체인을 BC 형식으로 압축하는 일을 가로 띠로 나눠 작업 시스템에 넘깁니다.
         * @details BC 블록은 4×4 화소마다 독립이므로, 높이가 4 의 배수인 띠로 잘라 따로 압축해 이어 붙이면 통째로 압축한 것과 같은 바이트가 나온다.
         *          `TEX_COMPRESS_DEFAULT` 를 쓸 때만 그렇다. 디더링이나 오차 확산을 켜면 블록 사이가 이어져 이 성질이 깨진다. DirectXTex 의 `TEX_COMPRESS_PARALLEL` 은
         *          OpenMP 로만 동작하고 vcpkg 빌드는 OpenMP 없이(`BC_USE_OPENMP` 꺼짐) 빌드되어 효과가 없으므로 엔진 작업 시스템으로 나눈다.
         *          띠 높이(`kBandRows`)보다 낮은 밉은 띠가 하나뿐이라 나누지 않고, 모든 밉의 띠를 한 목록으로 펼쳐 한 번에 나눈다.
         */
        struct BandCompressJob
        {
            static constexpr uint32 kBandRows = TextureBlockEncoder::kBandRows;

            struct Band
            {
                const DirectX::Image* _pSource{ nullptr };
                const DirectX::Image* _pDestination{ nullptr };
                uint32                _firstRow{ 0 };
                uint32                _rowCount{ 0 };
                HRESULT               _result{ S_OK };
            };

            DXGI_FORMAT                 _format{ DXGI_FORMAT_UNKNOWN };
            DirectX::TEX_COMPRESS_FLAGS _flags{ DirectX::TEX_COMPRESS_DEFAULT };

            /** @brief 띠 하나를 압축해 결과 이미지의 제 블록 행에 놓고, 결과 코드를 그 띠 칸에 씁니다(`parallelFor` 본문 — 띠끼리 블록 행이 겹치지 않는다). */
            void operator()( uint32, Band& band ) const
            {
                const DirectX::Image& source = *band._pSource;
                DirectX::Image        slice  = source;
                slice.height                 = band._rowCount;
                slice.slicePitch             = source.rowPitch * band._rowCount;
                slice.pixels                 = source.pixels + source.rowPitch * band._firstRow;

                DirectX::ScratchImage compressed;
                band._result = DirectX::Compress( slice, _format, _flags, DirectX::TEX_THRESHOLD_DEFAULT, compressed );
                if ( FAILED( band._result ) )
                    return;

                // 폭이 같으므로 블록 행의 바이트 수(rowPitch)가 같다. 띠의 블록 행을 결과의 해당 위치(firstRow / 4)에 그대로 놓는다.
                const DirectX::Image& packed = *compressed.GetImage( 0, 0, 0 );
                if ( packed.rowPitch != band._pDestination->rowPitch )
                {
                    band._result = E_UNEXPECTED;
                    return;
                }
                const size_t blockRowCount = ( static_cast<size_t>( band._rowCount ) + 3 ) / 4;
                Memory::copy( band._pDestination->pixels + band._pDestination->rowPitch * ( band._firstRow / 4 ), packed.pixels, packed.rowPitch * blockRowCount );
            }

            /**
             * @brief @p mipChain(2D 한 장의 밉들)을 @p format 으로 압축해 @p outImage 에 담습니다. 결과는 `DirectX::Compress` 를 통째로 호출한 것과 같은 바이트입니다.
             * @param pTaskManager 띠를 나눠 돌릴 작업 시스템입니다. nullptr 이면(테스트 하니스 · 서비스 연결 전) 현재 스레드가 띠를 차례로 압축합니다.
             *                     워커에서도 불리므로 이 안에서 에디터 서비스를 찾지 않고 부른 쪽이 제출 시점에 찾은 것을 받습니다.
             */
            [[nodiscard]] static HRESULT compress( const DirectX::ScratchImage& mipChain, DXGI_FORMAT format, DirectX::TEX_COMPRESS_FLAGS flags, TaskSubsystem* pTaskManager,
                                                   DirectX::ScratchImage& outImage )
            {
                const DirectX::TexMetadata& metadata           = mipChain.GetMetadata();
                const bool                  bNotPlainTexture2D = metadata.dimension != DirectX::TEX_DIMENSION_TEXTURE2D || metadata.arraySize != 1 || metadata.depth != 1;
                if ( bNotPlainTexture2D )
                {
                    return DirectX::Compress( mipChain.GetImages(), mipChain.GetImageCount(), metadata, format, flags,
                                              DirectX::TEX_THRESHOLD_DEFAULT, outImage );
                }
                HRESULT hr = outImage.Initialize2D( format, metadata.width, metadata.height, 1, metadata.mipLevels );
                if ( FAILED( hr ) )
                    return hr;

                vector<Band> listBand;
                for ( size_t mipLevel = 0; mipLevel < metadata.mipLevels; ++mipLevel )
                {
                    const DirectX::Image* pSource      = mipChain.GetImage( mipLevel, 0, 0 );
                    const DirectX::Image* pDestination = outImage.GetImage( mipLevel, 0, 0 );
                    if ( pSource == nullptr || pDestination == nullptr )
                        return E_POINTER;
                    const uint32 height = static_cast<uint32>( pSource->height );
                    for ( uint32 firstRow = 0; firstRow < height; firstRow += kBandRows )
                    {
                        Band band;
                        band._pSource      = pSource;
                        band._pDestination = pDestination;
                        band._firstRow     = firstRow;
                        band._rowCount     = MathUtil::min( kBandRows, height - firstRow );
                        listBand.push_back( band );
                    }
                }

                const Stopwatch stopwatch;
                BandCompressJob job;
                job._format = format;
                job._flags  = flags;
                // 작업 시스템이 없으면(테스트 하니스, 서비스 연결 전) `parallelFor` 이 현재 스레드에서 띠를 차례로 압축한다. 결과 바이트는 같다.
                const uint32 bandCount = static_cast<uint32>( listBand.size() );
                TaskSubsystem::parallelFor( pTaskManager, span<Band>( listBand ), ParallelSchedule::serialBelow( 2 ), job );
                SW_LOG_INFO_ID( "TextureImporter.CompressedXMipsFormat", "Compressed %#x%# (%# mips, format %#) in %# bands on %# workers: %# ms", static_cast<uint32>( metadata.width ), static_cast<uint32>( metadata.height ),
                                static_cast<uint32>( metadata.mipLevels ), static_cast<uint32>( format ), bandCount,
                                pTaskManager != nullptr ? pTaskManager->getWorkerCount() : 0u,
                                stopwatch.getElapsed().toMilliseconds() );

                for ( const Band& band : listBand )
                {
                    if ( FAILED( band._result ) )
                        return band._result;
                }
                return S_OK;
            }
        };

        /** @brief 임포트 결과(밉까지 끝난 이미지)를 DDS 로 씁니다. 8비트 경로와 HDR 경로가 함께 씁니다. */
        [[nodiscard]] bool saveImportedDDSInternal( const DirectX::ScratchImage& finalImage, const AbsolutePath& sourcePath, const AbsolutePath& outputPath )
        {
            // 엔진 `DDSLoader` 의 옛 머리(DX9 픽셀 형식) 경로는 1 채널 휘도(L8)를 모른다. R8_UNORM 은 DX10 머리로 써서 DXGI 번호(61)를 그대로 싣는다.
            // 다른 형식은 옛 머리 그대로 둔다 — 이미 커밋된 DDS 의 바이트가 바뀌지 않게 한다.
            const DirectX::DDS_FLAGS saveFlags = finalImage.GetMetadata().format == DXGI_FORMAT_R8_UNORM ? DirectX::DDS_FLAGS_FORCE_DX10_EXT : DirectX::DDS_FLAGS_NONE;
            DirectX::Blob            fileBytes;
            const HRESULT            hrSave = DirectX::SaveToDDSMemory( finalImage.GetImages(), finalImage.GetImageCount(), finalImage.GetMetadata(), saveFlags, fileBytes );
            if ( FAILED( hrSave ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.DirectXSaveToDDSMemoryFailedHr", "DirectX::SaveToDDSMemory failed (hr=0x%08x) for %#", static_cast<uint32>( hrSave ),
                                 outputPath.str() );
                return false;
            }

            // 파일은 엔진의 쓰기 입구로만 쓴다 — 쓰기 게이트를 지나고, 임시 파일에 다 쓴 뒤 바꿔 끼워 쓰는 중인 DDS 를 런타임 리로드가 읽지 않는다(DirectXTex 의 파일 쓰기는 제자리에 쓴다).
            const bool bWritten = FileUtil::writeFile( outputPath, { static_cast<const uint8*>( fileBytes.GetConstBufferPointer() ), fileBytes.GetBufferSize() } ).has_value();
            if ( bWritten == false )
            {
                SW_LOG_ERROR_ID( "TextureImporter.ImportedTextureNotWritten", "Could not write the imported texture %#", outputPath.str() );
                return false;
            }

            const DirectX::TexMetadata& metadata        = finalImage.GetMetadata();
            const uint32                mipCount        = static_cast<uint32>( metadata.mipLevels );
            uint64                      outputSizeBytes = 0;
            FileStat                    outputStat{};
            if ( FileUtil::tryGetFileStat( outputPath, outputStat ) )
                outputSizeBytes = outputStat._sizeBytes;
            else
                SW_LOG_WARNING_ID( "TextureImporter.ImportedTextureButCannot", "Imported texture %# but cannot read its size", outputPath.str() );
            uint64   sourceSizeBytes = 0;
            FileStat sourceStat{};
            if ( FileUtil::tryGetFileStat( sourcePath, sourceStat ) ) // 로그 한 줄의 숫자다 - 읽은 원본이라 늘 있다
                sourceSizeBytes = sourceStat._sizeBytes;
            SW_LOG_INFO_ID( "TextureImporter.ImportedTextureFormatMips", "Imported texture: %# -> %# (Format: %#, Mips: %#, %# -> %# bytes)", sourcePath.str(), outputPath.str(),
                            static_cast<uint32>( metadata.format ), mipCount, sourceSizeBytes, outputSizeBytes );
            return true;
        }

        /** @brief 규칙의 압축 플래그입니다 — quick_compress 면 BC7 을 빠른 프로필(모드 6 하나)로 압축한다(블록마다 독립이라 띠 나누기와 같은 바이트다). */
        [[nodiscard]] DirectX::TEX_COMPRESS_FLAGS makeCompressFlagsInternal( const TextureImportRule& rule )
        {
            return rule._bQuickCompress == SW_TRUE ? DirectX::TEX_COMPRESS_BC7_QUICK : DirectX::TEX_COMPRESS_DEFAULT;
        }

        /**
         * @brief 원본 한 장에서 밉 체인을 만들고(규칙의 밉이 꺼져 있으면 한 장 그대로) @p targetFormat 으로 압축하거나 변환해 @p outFinalImage 에 담습니다.
         * @details 8비트 경로와 HDR 경로가 함께 씁니다. WIC 필터는 Windows 에만 있고 결과가 OS 구현에 따라 달라집니다. 임포트된 DDS 를 커밋하고 그 해시를
         *          스탬프에 기록하므로, 어디서 임포트하든 같은 바이트가 나오는 DirectXTex 자체 필터만 씁니다. 실패하면 단계와 HRESULT 를 남기고 false 입니다.
         */
        [[nodiscard]] bool encodeTextureMipsInternal( const DirectX::Image& baseImage, const TextureImportRule& rule, DXGI_FORMAT targetFormat, const AbsolutePath& sourceFile, TaskSubsystem* pTaskManager,
                                                      DirectX::ScratchImage& outFinalImage );

        /** @brief 임포트 · 쿠킹의 필터입니다 — WIC 를 쓰지 않아 어디서나 같은 바이트입니다(`encodeTextureMipsInternal`). */
        constexpr DirectX::TEX_FILTER_FLAGS kMipFilterFlags = DirectX::TEX_FILTER_DEFAULT | DirectX::TEX_FILTER_FORCE_NON_WIC;

        /**
         * @brief 밉마다 알파가 문턱 이상인 칸의 비율을 맨 위 밉과 같게 알파를 키웁니다(Castaño, "Computing Alpha Mipmaps"). 맨 위 밉은 그대로입니다.
         * @details 비율은 칸마다 잰다. 밉마다 (맨 위 비율 × 칸 수) 번째로 큰 알파가 문턱에 닿는 배율을 알파에 곱한다.
         *          DirectXTex `ScaleMipMapsAlphaForCoverage` 는 쌍선형 부분 표본으로 비율을 재고 배율을 10 번만 이분 탐색(상한 4)해, 잡음 알파에서 칸 비율이 0.07 넘게 어긋났다.
         */
        [[nodiscard]] bool preserveMipCoverageInternal( float32 alphaRef, string_view sourcePath, DirectX::ScratchImage& inoutMipChain )
        {
            const auto collectAlpha = []( const DirectX::Image& image, vector<float32>& outListAlpha )
            {
                outListAlpha.clear();
                return DirectX::EvaluateImage( image, [&outListAlpha]( const DirectX::XMVECTOR* pPixels, size_t width, size_t )
                {
                    for ( size_t x = 0; x < width; ++x )
                    {
                        outListAlpha.push_back( DirectX::XMVectorGetW( pPixels[x] ) );
                    }
                } );
            };
            vector<float32> listAlpha;
            HRESULT         hr             = collectAlpha( *inoutMipChain.GetImage( 0, 0, 0 ), listAlpha );
            const int32     coveredCount   = ContainerUtil::countIf( listAlpha, [alphaRef]( const float32 alpha )
            { return alpha >= alphaRef; } );
            const float64   targetCoverage = listAlpha.empty() ? 0.0 : static_cast<float64>( coveredCount ) / static_cast<float64>( listAlpha.size() );
            for ( size_t level = 1; SUCCEEDED( hr ) && level < inoutMipChain.GetMetadata().mipLevels; ++level )
            {
                const DirectX::Image& mip = *inoutMipChain.GetImage( level, 0, 0 );
                hr                        = collectAlpha( mip, listAlpha );
                const size_t wantedCount  = MathUtil::roundToInt<size_t>( targetCoverage * static_cast<float64>( listAlpha.size() ) );
                if ( FAILED( hr ) || wantedCount == 0 )
                    continue;
                std::nth_element( listAlpha.begin(), listAlpha.begin() + static_cast<ptrdiff_t>( wantedCount - 1 ), listAlpha.end(), std::greater<>() );
                const float32 thresholdAlpha = listAlpha[wantedCount - 1];
                if ( thresholdAlpha <= 0.0f )
                    continue;                                   // 알파 0 칸은 배율로 덮지 못한다
                constexpr float32     kRoundingMargin = 1.001f; // 8 비트로 되쓸 때 문턱 바로 아래로 반올림되지 않게 조금 더 키운다
                const float32         scale           = alphaRef / thresholdAlpha * kRoundingMargin;
                DirectX::ScratchImage scaled;
                hr = DirectX::TransformImage( mip, [scale]( DirectX::XMVECTOR* pOut, const DirectX::XMVECTOR* pIn, size_t width, size_t )
                {
                    for ( size_t x = 0; x < width; ++x )
                    {
                        pOut[x] = DirectX::XMVectorSetW( pIn[x], MathUtil::min( DirectX::XMVectorGetW( pIn[x] ) * scale, 1.0f ) );
                    }
                }, scaled );
                if ( SUCCEEDED( hr ) )
                    Memory::copy( mip.pixels, scaled.GetImage( 0, 0, 0 )->pixels, mip.slicePitch );
            }
            if ( FAILED( hr ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.MipCoverageFailed", "Mip coverage scaling failed (hr=0x%08x) for %#", static_cast<uint32>( hr ), sourcePath );
                return false;
            }
            return true;
        }

        /** @brief 채널 팩 · 노멀 분산 거칠기 입력 @p name 의 경로입니다(원본과 같은 폴더). 폴더를 건너는 이름(구분자 · `..`)이면 빈 경로이고 부른 쪽이 오류로 멈춘다. */
        [[nodiscard]] AbsolutePath makeChannelSourcePathInternal( const AbsolutePath& sourcePath, string_view name )
        {
            const bool bLeavesFolder = name.find( '/' ) != string_view::npos || name.find( '\\' ) != string_view::npos || name == ".." || name == ".";
            return bLeavesFolder ? AbsolutePath{} : sourcePath.getParent().join( name );
        }

        /**
         * @brief 노멀 분산 거칠기가 읽을 노멀 맵 경로입니다(규칙의 `_normalRoughnessSource`, 원본과 같은 폴더).
         * @return 칸이 비면 빈 경로이고 거칠기를 고치지 않는다. 폴더를 건너는 이름이면 @p outbMalformed 가 참이다.
         */
        [[nodiscard]] AbsolutePath findNormalRoughnessSourceInternal( const AbsolutePath& sourcePath, const TextureImportRule& rule, bool& outbMalformed )
        {
            outbMalformed = false;
            if ( rule._normalRoughnessSource.empty() )
                return AbsolutePath{};
            const AbsolutePath normalPath = makeChannelSourcePathInternal( sourcePath, rule._normalRoughnessSource );
            outbMalformed                 = normalPath.empty();
            return normalPath;
        }

        /** @brief GGX 거칠기 @p roughness(α = r²)에 노멀 분산 @p variance 를 더한 거칠기입니다. α² ← (B - α²) / (B - 1), B = 2σ²(α² - 1) 이라 [α², 1] 안에 머문다(언리얼 Composite Texture 의 노멀 거칠기와 같은 식). */
        [[nodiscard]] float32 addNormalVarianceInternal( float32 roughness, float32 variance )
        {
            const float32 clamped = MathUtil::saturate( roughness );
            const float32 alpha2  = clamped * clamped * clamped * clamped;
            const float32 b       = 2.0f * variance * ( alpha2 - 1.0f );
            // r = (α²)^(1/4). 산출물을 커밋하므로 `pow` 를 쓰지 않는다 — `sqrt` 는 IEEE 가 결과를 정하지만 `pow` 는 CRT 마다 끝자리가 다르다.
            return MathUtil::sqrt( MathUtil::sqrt( ( b - alpha2 ) / ( b - 1.0f ) ) ); // b ≤ 0 이라 분모는 -1 이하다
        }

        /**
         * @brief 거칠기 밉 체인 @p inoutMipChain 의 밉마다 노멀 맵 @p normalPath 의 분산을 거칠기 채널에 더합니다(Toksvig, 언리얼 Composite Texture 의 노멀 거칠기 자리).
         * @details BC5 노멀 맵은 XY 만 담고 셰이더가 Z 를 다시 만들어(`applyNormalMap`) 평균 노멀이 짧아진 정보가 런타임에 남지 않는다. 그래서 셰이더가 길이로 보정하지 못하고
         *          쿠킹 때 거칠기에 굽는다. 밉 칸마다 그 칸이 덮는 노멀 맵 맨 위 칸들의 단위 노멀 평균 길이 |n| 으로 σ² = (1 - |n|) / |n| 을 잰다.
         *          노멀은 셰이더처럼 XY 에서 Z 를 만들고, 두 맵 크기가 달라도 칸 범위로 맞춘다. 실패하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool applyNormalRoughnessInternal( const AbsolutePath& normalPath, TextureRoughnessChannel channel, const AbsolutePath& sourcePath, DirectX::ScratchImage& inoutMipChain )
        {
            if ( DirectX::IsSRGB( inoutMipChain.GetMetadata().format ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.NormalRoughnessNeedsLinear", "normalRoughnessSource needs a linear roughness texture (sRGB false): %#", sourcePath.str() );
                return false;
            }
            RawImageData normalImage;
            if ( RawImageData::loadImage( normalPath, normalImage ) == false || normalImage.isValid() == false )
            {
                SW_LOG_ERROR_ID( "TextureImporter.NormalRoughnessSourceUnusable", "normalRoughnessSource names %# which is not a readable image next to %#", normalPath.str(), sourcePath.str() );
                return false;
            }
            const size_t      normalWidth  = static_cast<size_t>( normalImage._width );
            const size_t      normalHeight = static_cast<size_t>( normalImage._height );
            vector<float32>   listNormal( normalWidth * normalHeight * 3 );
            const uint8*      pBytes    = normalImage.getPixels();
            constexpr float32 kUnormMax = 255.0f;
            for ( size_t index = 0; index < normalWidth * normalHeight; ++index )
            {
                const float32 x           = static_cast<float32>( pBytes[index * RawImageData::kChannelCount + 0] ) / kUnormMax * 2.0f - 1.0f;
                const float32 y           = static_cast<float32>( pBytes[index * RawImageData::kChannelCount + 1] ) / kUnormMax * 2.0f - 1.0f;
                const float32 z           = MathUtil::sqrt( MathUtil::saturate( 1.0f - x * x - y * y ) ); // 셰이더 `applyNormalMap` 과 같은 Z
                const float32 length      = MathUtil::sqrt( x * x + y * y + z * z );                      // XY 가 단위 원 밖이면 1 을 넘는다
                listNormal[index * 3 + 0] = x / length;
                listNormal[index * 3 + 1] = y / length;
                listNormal[index * 3 + 2] = z / length;
            }

            vector<float32> listVariance;
            HRESULT         hr = S_OK;
            for ( size_t level = 0; SUCCEEDED( hr ) && level < inoutMipChain.GetMetadata().mipLevels; ++level )
            {
                const DirectX::Image& mip = *inoutMipChain.GetImage( level, 0, 0 );
                listVariance.resize( mip.width * mip.height ); // 칸마다 아래에서 덮어쓴다
                for ( size_t row = 0; row < mip.height; ++row )
                {
                    const size_t firstY = row * normalHeight / mip.height;
                    const size_t endY   = MathUtil::max( firstY + 1, ( row + 1 ) * normalHeight / mip.height );
                    for ( size_t column = 0; column < mip.width; ++column )
                    {
                        const size_t firstX = column * normalWidth / mip.width;
                        const size_t endX   = MathUtil::max( firstX + 1, ( column + 1 ) * normalWidth / mip.width );
                        float64      arrSum[3]{};
                        for ( size_t y = firstY; y < endY; ++y )
                        {
                            for ( size_t x = firstX; x < endX; ++x )
                            {
                                const float32* pNormal = &listNormal[( y * normalWidth + x ) * 3];
                                arrSum[0] += pNormal[0];
                                arrSum[1] += pNormal[1];
                                arrSum[2] += pNormal[2];
                            }
                        }
                        const float64     count                = static_cast<float64>( ( endY - firstY ) * ( endX - firstX ) );
                        const float64     length               = MathUtil::min( MathUtil::sqrt( arrSum[0] * arrSum[0] + arrSum[1] * arrSum[1] + arrSum[2] * arrSum[2] ) / count, 1.0 );
                        constexpr float64 kMinLength           = 1e-4; // 서로 지운 노멀(평균 0)은 분산이 끝없다. 거칠기 1 로 간다
                        listVariance[row * mip.width + column] = static_cast<float32>( ( 1.0 - length ) / MathUtil::max( length, kMinLength ) );
                    }
                }
                DirectX::ScratchImage rough;
                hr = DirectX::TransformImage( mip, [&listVariance, &mip, channel]( DirectX::XMVECTOR* pOut, const DirectX::XMVECTOR* pIn, size_t width, size_t row )
                {
                    for ( size_t x = 0; x < width; ++x )
                    {
                        const float32 variance = listVariance[row * mip.width + x];
                        pOut[x]                = DirectX::XMVectorSetY( pIn[x], addNormalVarianceInternal( DirectX::XMVectorGetY( pIn[x] ), variance ) );
                        if ( channel == TextureRoughnessChannel::RGB )
                        {
                            pOut[x] = DirectX::XMVectorSetX( pOut[x], addNormalVarianceInternal( DirectX::XMVectorGetX( pIn[x] ), variance ) );
                            pOut[x] = DirectX::XMVectorSetZ( pOut[x], addNormalVarianceInternal( DirectX::XMVectorGetZ( pIn[x] ), variance ) );
                        }
                    }
                }, rough );
                if ( SUCCEEDED( hr ) )
                    Memory::copy( mip.pixels, rough.GetImage( 0, 0, 0 )->pixels, mip.slicePitch );
            }
            if ( FAILED( hr ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.NormalRoughnessFailed", "Normal roughness failed (hr=0x%08x) for %#", static_cast<uint32>( hr ), sourcePath.str() );
                return false;
            }
            return true;
        }

        /** @brief 원본 한 장의 밉 체인(중간본)을 만듭니다. @p bBlockCompressed 면 맨 위 크기를 4 의 배수로 다시 표본합니다. BC 임포트와 쿠킹 변형이 함께 씁니다. 실패하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool buildMipChainInternal( const DirectX::Image& baseImage, const TextureImportRule& rule, bool bBlockCompressed, const AbsolutePath& sourceFile, DirectX::ScratchImage& outMipChain )
        {
            const string_view sourcePath    = sourceFile.str();
            const bool        bGenerateMips = rule._bGenerateMips == SW_TRUE;

            // BC 압축은 맨 위 크기가 4 의 배수여야 한다 — D3D11 은 아니면 텍스처를 만들지 못한다(1008x981 의 꽃 아틀라스가 DX11 에서만 체크무늬였다. D3D12 · Vulkan · GL 은 받아 준다).
            // 덧대면 UV 가 어긋나므로 4 의 배수로 다시 표본한다(언리얼도 BC 원본은 4 배수를 요구한다). 밉은 그 크기에서 만든다.
            DirectX::ScratchImage alignedImage;
            const DirectX::Image* pBaseImage    = &baseImage;
            const size_t          alignedWidth  = ( baseImage.width + 3 ) & ~static_cast<size_t>( 3 );
            const size_t          alignedHeight = ( baseImage.height + 3 ) & ~static_cast<size_t>( 3 );
            const bool            bSizeAligned  = alignedWidth == baseImage.width && alignedHeight == baseImage.height;
            if ( bBlockCompressed && bSizeAligned == false )
            {
                const HRESULT hrResize = DirectX::Resize( baseImage, alignedWidth, alignedHeight, kMipFilterFlags, alignedImage );
                if ( FAILED( hrResize ) )
                {
                    SW_LOG_ERROR_ID( "TextureImporter.BlockAlignResizeFailed", "DirectX::Resize to %#x%# failed (hr=0x%08x) for %#", static_cast<uint32>( alignedWidth ), static_cast<uint32>( alignedHeight ),
                                     static_cast<uint32>( hrResize ), sourcePath );
                    return false;
                }
                SW_LOG_INFO_ID( "TextureImporter.BlockAlignResized", "%# is %#x%# - resampled to %#x%# for block compression", sourcePath, static_cast<uint32>( baseImage.width ),
                                static_cast<uint32>( baseImage.height ), static_cast<uint32>( alignedWidth ), static_cast<uint32>( alignedHeight ) );
                pBaseImage = alignedImage.GetImage( 0, 0, 0 );
            }

            const HRESULT hr = bGenerateMips ? DirectX::GenerateMipMaps( *pBaseImage, kMipFilterFlags, 0, outMipChain ) : outMipChain.InitializeFromImage( *pBaseImage );
            if ( FAILED( hr ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.FailedHrX", "%# failed (hr=0x%08x) for %#", bGenerateMips ? "DirectX::GenerateMipMaps" : "DirectX::InitializeFromImage",
                                 static_cast<uint32>( hr ), sourcePath );
                return false;
            }
            const bool bPreserveCoverage = bGenerateMips && rule._bPreserveMipCoverage == SW_TRUE;
            if ( bPreserveCoverage && preserveMipCoverageInternal( rule._mipCoverageAlphaRef, sourcePath, outMipChain ) == false )
                return false;
            bool               bMalformed = false;
            const AbsolutePath normalPath = findNormalRoughnessSourceInternal( sourceFile, rule, bMalformed );
            if ( bMalformed )
            {
                SW_LOG_ERROR_ID( "TextureImporter.NormalRoughnessSourceMalformed", "normalRoughnessSource 는 원본과 같은 폴더의 파일 이름이어야 합니다: %#", sourcePath );
                return false;
            }
            return normalPath.empty() || applyNormalRoughnessInternal( normalPath, rule._normalRoughnessChannel, sourceFile, outMipChain );
        }

        [[nodiscard]] bool encodeTextureMipsInternal( const DirectX::Image& baseImage, const TextureImportRule& rule, DXGI_FORMAT targetFormat, const AbsolutePath& sourceFile, TaskSubsystem* pTaskManager,
                                                      DirectX::ScratchImage& outFinalImage )
        {
            const DirectX::TEX_COMPRESS_FLAGS compressFlags = makeCompressFlagsInternal( rule );
            const string_view                 sourcePath    = sourceFile.str();
            DirectX::ScratchImage             mipChain;
            if ( buildMipChainInternal( baseImage, rule, DirectX::IsCompressed( targetFormat ), sourceFile, mipChain ) == false )
                return false;

            HRESULT hr = S_OK;
            if ( DirectX::IsCompressed( targetFormat ) )
            {
                hr = BandCompressJob::compress( mipChain, targetFormat, compressFlags, pTaskManager, outFinalImage );
                if ( FAILED( hr ) )
                {
                    SW_LOG_ERROR_ID( "TextureImporter.DirectXCompressFailedHr", "DirectX::Compress failed (hr=0x%08x) for format %# (%#)", static_cast<uint32>( hr ),
                                     static_cast<uint32>( targetFormat ), sourcePath );
                    return false;
                }
                return true;
            }
            if ( targetFormat == mipChain.GetMetadata().format )
            {
                outFinalImage = std::move( mipChain );
                return true;
            }
            // 1 채널(R8)은 R 채널을 그대로 옮긴다 — DirectXTex 는 따로 말하지 않으면 RGB 를 휘도로 섞는다(마스크 텍스처의 값이 바뀐다).
            const DirectX::TEX_FILTER_FLAGS convertFlags = targetFormat == DXGI_FORMAT_R8_UNORM ? kMipFilterFlags | DirectX::TEX_FILTER_RGB_COPY_RED : kMipFilterFlags;
            hr                                           = DirectX::Convert( mipChain.GetImages(), mipChain.GetImageCount(), mipChain.GetMetadata(), targetFormat, convertFlags, DirectX::TEX_THRESHOLD_DEFAULT,
                                                                             outFinalImage );
            if ( FAILED( hr ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.DirectXConvertFailedHr", "DirectX::Convert failed (hr=0x%08x) for format %# (%#)", static_cast<uint32>( hr ),
                                 static_cast<uint32>( targetFormat ), sourcePath );
                return false;
            }
            return true;
        }

        /**
         * @brief `.hdr`(Radiance RGBE)을 부동소수점으로 읽어 BC6H_UF16 또는 R16G16B16A16_FLOAT 로 임포트합니다.
         * @details 규칙의 포맷이 다른 것(8비트)이면 실패로 알린다. 1 을 넘는 값을 자르지 않기 위해서다. 밉은 선형 값 그대로 섞으며 sRGB 가 아니다.
         */
        [[nodiscard]] bool importHDRTextureInternal( const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule, TaskSubsystem* pTaskManager )
        {
            const DXGI_FORMAT targetFormat = resolveFormatInternal( rule._format, false );
            if ( targetFormat != DXGI_FORMAT_BC6H_UF16 && targetFormat != DXGI_FORMAT_R16G16B16A16_FLOAT )
            {
                SW_LOG_ERROR_ID( "TextureImporter.HDRSourceNeedsFormat", "HDR source needs format bc6h or rgba16f (rule format '%#'): %#", TextureImportFormatTable::getName( rule._format ), sourcePath.str() );
                return false;
            }
            vector<uint8> bytes;
            if ( AssetSourceLocator::readBytes( sourcePath, bytes ) == false )
            {
                SW_LOG_ERROR_ID( "TextureImporter.HDRSourceUnreadable", "Failed to read HDR source: %#", sourcePath.str() );
                return false;
            }
            DirectX::TexMetadata  metadata{};
            DirectX::ScratchImage sourceImage;
            HRESULT               hr = DirectX::LoadFromHDRMemory( bytes.data(), bytes.size(), &metadata, sourceImage );
            if ( FAILED( hr ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.DirectXLoadFromHDRMemoryFailedHr", "DirectX::LoadFromHDRMemory failed (hr=0x%08x) for %#", static_cast<uint32>( hr ),
                                 sourcePath.str() );
                return false;
            }
            DirectX::ScratchImage finalImage;
            if ( encodeTextureMipsInternal( *sourceImage.GetImage( 0, 0, 0 ), rule, targetFormat, sourcePath, pTaskManager, finalImage ) == false )
                return false;
            return saveImportedDDSInternal( finalImage, sourcePath, outputPath );
        }

        /**
         * @struct SwizzleLayout
         * @brief 스위즐 하나가 정하는 두 가지, 바이트를 어떻게 놓는지와 그것을 무슨 이름으로 부르는지입니다.
         * @details 이 둘을 따로 두면 반드시 어긋난다. 섞기 쪽만 아는 스위즐은 바이트는 옮겨지는데 결과물에 "RGBA" 라고
         *          기록되어 색이 깨진다. 스위즐을 추가하려면 이 테이블에 항목 하나만 추가하면 된다.
         */
        struct SwizzleLayout
        {
            /** @brief 결과의 n 번째 바이트를 원본(항상 RGBA)의 몇 번째 바이트에서 가져올지 정합니다. */
            uint8 _arrSourceChannel[4];
            /** @brief 알파를 255 로 덮을지 정합니다(RGB1). */
            uint8 _bForceOpaqueAlpha;
            /** @brief 그렇게 놓인 바이트 배열의 DXGI 이름입니다. */
            DXGI_FORMAT _format;
        };

        const SwizzleLayout& swizzleLayoutInternal( TextureSwizzle swizzle )
        {
            // D3D9 의 `D3DFMT_A8R8G8B8` 은 메모리에서 B, G, R, A 순서이고 DXGI 는 그것을 `B8G8R8A8` 이라 부른다(BGRA 하나로 쓴다).
            static constexpr SwizzleLayout kRGBA{
                { 0, 1, 2, 3 },
                SW_FALSE,
                DXGI_FORMAT_R8G8B8A8_UNORM
            };
            static constexpr SwizzleLayout kBgra{
                { 2, 1, 0, 3 },
                SW_FALSE,
                DXGI_FORMAT_B8G8R8A8_UNORM
            };
            static constexpr SwizzleLayout kRGB1{
                { 0, 1, 2, 3 },
                SW_TRUE,
                DXGI_FORMAT_R8G8B8A8_UNORM
            };

            switch ( swizzle )
            {
                case TextureSwizzle::BGRA:
                    return kBgra;
                case TextureSwizzle::RGB1:
                    return kRGB1;
                case TextureSwizzle::RGBA:
                    return kRGBA;
            }
        }

        /**
         * @struct TextureImporterInternal
         * @brief 원본(`Content/…/raw/textures/`)과 임포트된 DDS(`Content/…/resource/textures/`)를 연결하는 판입니다. 스탬프 절차는 `AssetImportPipeline` 이 합니다.
         */
        struct TextureImporterInternal
        {
            static constexpr int32 kMaxChannelByte = 255;

            /** @brief 스탬프의 헤더 줄입니다. 형식이나 판정이 바뀌면 올립니다. 이전 스탬프는 모두 어긋남이 되어 한 번 다시 임포트합니다. */
            static constexpr string_view kImportDigestHeader = "SWTEXIMPORT 0";
            /** @brief 임포터(인코더) 버전입니다. 같은 원본과 규칙에서 다른 바이트가 나오게 바꿨다면 올립니다. DirectXTex 버전을 올린 것도 그렇습니다. 원본 해시에 섞입니다. */
            static constexpr uint32 kImporterVersion = 0;
            /** @brief 노멀 분산 거칠기 계산의 판입니다. 그 칸을 쓰는 원본만 다시 임포트하도록 `kImporterVersion` 과 따로 둡니다. 컴파일 플래그가 바뀌어 바이트가 달라질 때도 올립니다(스탬프는 코드 지문을 보지 않는다). */
            static constexpr uint32 kNormalRoughnessVersion = 0;
            /** @brief `TextureBlockEncoder` 의 판입니다. 같은 입력에서 다른 바이트가 나오게 바꾸면 올립니다. */
            static constexpr uint64 kVariantEncoderVersion = 0;

            /** @brief 임포트하는 원본 이미지 확장자인지 확인합니다. `.dds`, `import.stamp` 같은 파일은 원본이 아닙니다. */
            static bool isSourceImage( string_view path ) { return AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.isImportSource( TextureImporter::kImportFolder, path ); }

            /** @brief 스위즐이나 그린 채널 반전 같은 채널 조작을 적용합니다. */
            static void applyChannelManipulations( RawImageData& rawImage, const TextureImportRule& rule, size_t totalPixels )
            {
                if ( rawImage._bytes.size() < totalPixels * 4 )
                    return;

                uint8*               pData  = rawImage._bytes.data();
                const SwizzleLayout& layout = swizzleLayoutInternal( rule._swizzle );

                // 그린 반전을 먼저 한다. 입력은 항상 RGBA 이므로 이 시점의 초록 채널 위치는 1번으로 정해져 있다. 섞은 뒤에 뒤집으려면
                // "결과의 1번이 초록" 이라는 가정이 필요한데, 이는 현재 스위즐에서 우연히 맞을 뿐이고 새 스위즐을 추가하는 순간 조용히 틀린다.
                if ( rule._bInvertGreen == SW_TRUE )
                {
                    for ( size_t index = 0; index < totalPixels; ++index )
                    {
                        pData[index * 4 + 1] = static_cast<uint8>( TextureImporterInternal::kMaxChannelByte - pData[index * 4 + 1] );
                    }
                }

                for ( size_t index = 0; index < totalPixels; ++index )
                {
                    uint8* pPixel = pData + index * 4;

                    const uint8 arrSource[4] = { pPixel[0], pPixel[1], pPixel[2], pPixel[3] };
                    for ( size_t channel = 0; channel < 4; ++channel )
                    {
                        pPixel[channel] = arrSource[layout._arrSourceChannel[channel]];
                    }

                    if ( layout._bForceOpaqueAlpha != SW_FALSE )
                        pPixel[3] = TextureImporterInternal::kMaxChannelByte;
                }
            }

            /** @brief BC 본의 원본 해시 @p sourceHash 에 변형 인코더 판과 묶음 @p family 의 형식을 섞은 변형 원본 해시입니다(변형 스탬프 · 아틀라스 스탬프가 같은 섞기를 쓴다). */
            static uint64 mixVariantHash( uint64 sourceHash, const TextureFormatFamily& family )
            {
                // 인코더 판과 그 묶음의 형식이 결과를 정한다 — 표를 고치거나 인코더를 바꾸면 다시 굽는다.
                Hasher hasher;
                hasher.add( sourceHash ).add( TextureImporterInternal::kVariantEncoderVersion );
                for ( const RHIFormat format : { family._color, family._normal, family._mask, family._hdr } )
                {
                    hasher.add( static_cast<uint64>( format ) );
                }
                return hasher.finish();
            }

            /** @brief `makeImportedTexturePath` 의 디스크 경로 판입니다(콘텐츠 루트 @p contentRoot 기준, `Content/<x>/raw/textures/<y>.png` → `Content/<x>/resource/textures/<y>.dds`). */
            static AbsolutePath makeImportedTexturePath( const AbsolutePath& contentRoot, const AbsolutePath& rawTexturePath )
            {
                return AssetImportPipeline::makeImportedPath( contentRoot, rawTexturePath, TextureImporter::kImportFolder, TextureImporter::kImportedExtension );
            }

            /** @brief 임포터 등록 줄의 전체 임포트입니다(`EditorImporterRegistration::_pfnImportAll`). */
            static bool importAll( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                if constexpr ( build::kDebug )
                {
                    if ( mode == WriteMode::Apply )
                        SW_LOG_WARNING_ID( "AssetImportEntry.TextureImportDebugBuild", "Texture import in a Debug build is slow (unoptimized BC7/BC6H compressor, minutes per large texture) - run --import-textures with the Release App" );
                }
                const AbsolutePath  configPath = TextureImporter::makeDefaultImportConfigPath();
                TextureImportConfig config;
                if ( config.loadFromFile( configPath ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetImportEntry.CannotImportTexturesWithout", "Cannot import textures without the import config: %#", configPath.c_str() );
                    return false;
                }
                inoutSummary.append( TextureImporter::importAllTextures( assetPaths.getRootFolderPath(), config, mode ) );
                return true;
            }

            /** @brief 형식 변형 등록 줄의 전체 임포트입니다. 모든 배포 대상의 변형을 한 번에 굽는다 — 팩은 대상마다 같고 실행이 장치에 맞는 변형을 고른다(`TextureFormatFamily::tryResolveCookFamilies`). */
            static bool cookAllVariants( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                const AbsolutePath  configPath = TextureImporter::makeDefaultImportConfigPath();
                TextureImportConfig config;
                if ( config.loadFromFile( configPath ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetImportEntry.CannotCookVariantsWithout", "Cannot cook texture variants without the import config: %#", configPath.c_str() );
                    return false;
                }
                vector<TextureFormatFamily> listFamily;
                if ( TextureFormatFamily::tryResolveEngineCookFamilies( listFamily ) == false )
                    return false; // 까닭은 표를 푸는 쪽이 남겼다
                for ( const TextureFormatFamily& family : listFamily )
                {
                    inoutSummary.append( TextureImporter::cookTextureVariants( assetPaths.getRootFolderPath(), config, family, mode ) );
                }
                return true;
            }

            /** @brief 임포터 등록 줄의 규칙 해석입니다. 텍스처는 서술이 선언한 쓰임이 규칙 이름이다. */
            static EditorImporterRegistration::ResolvedRule resolveRule( string_view assetID, const vector<AssetImportOverride>& listOverride )
            {
                EditorImporterRegistration::ResolvedRule resolved;
                TextureImportConfig                      config;
                if ( config.loadFromFile( TextureImporter::makeDefaultImportConfigPath() ) == false )
                {
                    resolved._error = "The texture import rules cannot be read (see the log).";
                    return resolved;
                }
                const TextureImportRuleMatch match = config.resolveRule( assetID, listOverride );
                if ( match._bMatched )
                    resolved._ruleName = EnumNameCache::getEnumName( match._rule._type );
                resolved._error                           = match._error;
                resolved._rule                            = InstancedStruct{ InstancedStructOps::of<TextureImportRule>() };
                *resolved._rule.find<TextureImportRule>() = match._rule;
                return resolved;
            }
        };

        /**
         * @class TextureSourceImporter
         * @brief 텍스처 원본이 일괄 임포트에 제공하는 함수들입니다. 원본마다 임포트 설정에서 규칙을 고릅니다.
         * @details `importSource` 는 워커에서 불린다. 밴드 압축에 쓸 작업 시스템은 만든 쪽(`importAllTextures`, 호출 스레드)이 찾아 넘기고, 여기서는 에디터 서비스를 찾지 않는다.
         */
        class TextureSourceImporter final : public AssetImportPipeline::ISourceImporter
        {
        public:
            TextureSourceImporter( const TextureImportConfig& config, TaskSubsystem* pTaskManager )
                : _config{ config }
                , _pTaskManager{ pTaskManager }
            {
            }

            string_view  getSourceFolderName() const override { return TextureImporter::kImportFolder; }
            string_view  getDigestHeader() const override { return TextureImporterInternal::kImportDigestHeader; }
            string_view  getImportedLabel() const override { return "DDS"; }
            uint64       findCodeDigest() const override { return CookCodeDigest::find( CookerID::TextureImport ); }
            bool         isSourceFile( string_view path ) const override { return TextureImporterInternal::isSourceImage( path ); }
            AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override { return TextureImporterInternal::makeImportedTexturePath( contentRoot, sourcePath ); }
            uint64       computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const override
            {
                TextureImportRule rule;
                if ( tryGetRule( sourcePath, assetPath, rule ) == false )
                    return 0; // 쓰임을 선언하지 않은 원본은 해시를 만들지 않는다(0 = 읽지 못함). 일괄 임포트가 그 원본을 문제로 알린다
                return TextureImporter::computeSourceHash( sourcePath, rule, outInput._listFile );
            }
            [[nodiscard]] bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
            {
                TextureImportRule rule;
                if ( tryGetRule( sourcePath, assetPath, rule ) == false )
                    return false;
                return TextureImporter::importTexture( sourcePath, importedPath, rule, _pTaskManager );
            }

            TaskSubsystem* getTaskManager() const { return _pTaskManager; }

            /**
             * @brief 원본 @p sourcePath 곁 서술이 선언한 쓰임의 설정에 그 서술의 임포트 예외를 얹어 @p outRule 에 담습니다.
             * @return 서술에 쓰임이 없거나 서술 · 예외를 읽지 못하면 오류를 남기고 false 입니다(서술이 없는 원본도 쓰임이 없어 오류다).
             */
            [[nodiscard]] bool tryGetRule( const AbsolutePath& sourcePath, string_view assetPath, TextureImportRule& outRule ) const
            {
                return AssetImportPathFilter::tryResolveSourceRule( _config, sourcePath, assetPath, outRule );
            }

        private:
            const TextureImportConfig& _config;
            TaskSubsystem* const       _pTaskManager; ///< 밴드 압축을 나눠 돌릴 작업 시스템(빌림). nullptr 이면 호출한 스레드가 차례로 압축한다
        };

        /**
         * @class TextureVariantSourceImporter
         * @brief 형식 묶음 하나의 쿠킹 변형을 일괄 절차(`AssetImportPipeline`)에 태웁니다. 결과는 임포트한 DDS 곁(`a.astc.dds`)이고 스탬프는 묶음마다 따로입니다.
         * @details 원본 쪽(폴더 · 원본 판정 · 규칙 · 원본 해시)은 원본 임포터 `_source` 에 맡기고 결과 쪽만 다르다(상속하면 덮어쓰지 않은 함수가 말없이 원본 판을 탄다).
         */
        class TextureVariantSourceImporter final : public AssetImportPipeline::ISourceImporter
        {
        public:
            TextureVariantSourceImporter( const TextureImportConfig& config, TaskSubsystem* pTaskManager, const TextureFormatFamily& family )
                : _source{ config, pTaskManager }
                , _family{ family }
                , _digestFileName{ makeDigestFileName( family ) }
            {
            }

            static string makeDigestFileName( const TextureFormatFamily& family )
            {
                StringBuilder<constant::buffer::kMax64> nameBuilder;
                nameBuilder.appendFormat( "import%#.stamp", family._suffix );
                return nameBuilder.toString();
            }

            string_view  getSourceFolderName() const override { return _source.getSourceFolderName(); }
            string_view  getDigestHeader() const override { return "SWTEXVARIANT 0"; }
            string_view  getDigestFileName() const override { return _digestFileName; }
            string_view  getImportedLabel() const override { return "variant DDS"; }
            uint64       findCodeDigest() const override { return _source.findCodeDigest(); }
            bool         isSourceFile( string_view path ) const override { return _source.isSourceFile( path ); }
            AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override
            {
                return FileUtil::toDiskPath( TextureFormatFamily::makeVariantPath( TextureImporterInternal::makeImportedTexturePath( contentRoot, sourcePath ).str(), _family._suffix ) );
            }
            uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const override
            {
                const uint64 sourceHash = _source.computeSourceHash( sourcePath, assetPath, outInput );
                return sourceHash == 0 ? 0 : TextureImporterInternal::mixVariantHash( sourceHash, _family );
            }
            [[nodiscard]] bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
            {
                TextureImportRule rule;
                if ( _source.tryGetRule( sourcePath, assetPath, rule ) == false )
                    return false;
                return TextureImporter::cookTextureVariant( sourcePath, importedPath, rule, _family, _source.getTaskManager() );
            }

        private:
            const TextureSourceImporter _source;
            const TextureFormatFamily&  _family;
            const string                _digestFileName;
        };

        /**
         * @brief 원본을 RGBA 로 읽고 규칙의 채널 팩과 색 팽창을 적용합니다. 스위즐 · G 반전은 부른 쪽이 그 뒤에 한다(`applyChannelManipulations`).
         * @details 팩이 먼저다. 팩이 알파를 채우면 팽창은 그 알파를 본다. 실패하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool loadSourceImageInternal( const AbsolutePath& sourcePath, const TextureImportRule& rule, RawImageData& outImage )
        {
            if ( RawImageData::loadImage( sourcePath, outImage ) == false || outImage.isValid() == false )
            {
                SW_LOG_ERROR_ID( "TextureImporter.FailedDecodeSourceImage", "Failed to decode source image: %#", sourcePath.str() );
                return false;
            }
            if ( rule._listChannelSource.size() > static_cast<size_t>( RawImageData::kChannelCount ) )
            {
                SW_LOG_ERROR_ID( "TextureImporter.ChannelSourcesTooMany", "channelSources has %# entries (at most 4: R, G, B, A): %#", rule._listChannelSource.size(), sourcePath.str() );
                return false;
            }
            for ( uint32 channel = 0; channel < static_cast<uint32>( rule._listChannelSource.size() ); ++channel )
            {
                const string& name = rule._listChannelSource[channel];
                if ( name.empty() )
                    continue;
                const AbsolutePath channelPath = makeChannelSourcePathInternal( sourcePath, name );
                RawImageData       channelImage;
                const bool         bChannelCopied = channelPath.empty() == false && RawImageData::loadImage( channelPath, channelImage ) && outImage.copyChannelFrom( channelImage, 0, channel );
                if ( bChannelCopied == false )
                {
                    SW_LOG_ERROR_ID( "TextureImporter.ChannelSourceUnusable", "channelSources[%#] '%#' is not a readable image of the same size next to %#", channel, name, sourcePath.str() );
                    return false;
                }
            }
            if ( rule._bDilateColor == SW_TRUE )
                outImage.dilateTransparentColor();
            return true;
        }

        /** @brief HDR 원본의 변형 규칙입니다(묶음의 HDR 형식으로 비압축). 묶음이 R16G16B16A16_FLOAT 가 아니면(HDR 인코더가 그것뿐이다) 오류를 남기고 false 입니다. */
        [[nodiscard]] bool tryMakeHDRVariantRuleInternal( const TextureImportRule& rule, const TextureFormatFamily& family, const AbsolutePath& sourcePath, TextureImportRule& outRule )
        {
            if ( family.getFormat( TextureFormatUsage::HDR ) != RHIFormat::R16G16B16A16_FLOAT )
            {
                SW_LOG_ERROR_ID( "TextureImporter.VariantHDRFormat", "Texture format family '%#' needs R16G16B16A16_FLOAT for HDR sources (no HDR encoder for the others): %#", family._name, sourcePath.str() );
                return false;
            }
            outRule         = rule;
            outRule._format = TextureImportFormat::R16G16B16A16Float;
            return true;
        }

        /** @brief 묶음 본도 데스크톱 임포트로 굽는 쓰임입니다. Raw 는 어느 장치나 읽고, HDR 은 묶음의 HDR 형식으로 바꿔 굽는다. */
        [[nodiscard]] bool isPassThroughUsageInternal( TextureFormatUsage usage )
        {
            return usage == TextureFormatUsage::Raw || usage == TextureFormatUsage::HDR;
        }

        /** @brief `isPassThroughUsageInternal` 쓰임의 규칙입니다. Raw 는 @p rule 그대로, HDR 은 `tryMakeHDRVariantRuleInternal` 입니다. */
        [[nodiscard]] bool tryMakePassThroughRuleInternal( TextureFormatUsage usage, const TextureImportRule& rule, const TextureFormatFamily& family, const AbsolutePath& sourcePath, TextureImportRule& outRule )
        {
            if ( usage == TextureFormatUsage::HDR )
                return tryMakeHDRVariantRuleInternal( rule, family, sourcePath, outRule );
            outRule = rule;
            return true;
        }
    } // namespace

    bool TextureImporter::cookTextureVariant( const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule, const TextureFormatFamily& family, TaskSubsystem* pTaskManager )
    {
        const TextureFormatUsage usage = TextureImportFormatTable::getUsage( rule._format );
        if ( isPassThroughUsageInternal( usage ) )
        {
            TextureImportRule passRule;
            return tryMakePassThroughRuleInternal( usage, rule, family, sourcePath, passRule ) && importTexture( sourcePath, outputPath, passRule, pTaskManager ); // `.hdr` 는 부동소수점으로 읽는다
        }
        RawImageData rawImage;
        return loadSourceImageInternal( sourcePath, rule, rawImage ) && cookTextureVariantImage( rawImage, sourcePath, outputPath, rule, family, pTaskManager );
    }

    bool TextureImporter::cookTextureVariantImage( const RawImageData& image, const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule,
                                                   const TextureFormatFamily& family, TaskSubsystem* pTaskManager )
    {
        RawImageData             rawImage = image; // 스위즐 · G 반전이 바꾼다 — 부른 쪽은 같은 이미지로 다른 묶음 · BC 본을 굽는다
        const TextureFormatUsage usage    = TextureImportFormatTable::getUsage( rule._format );
        if ( isPassThroughUsageInternal( usage ) )
        {
            TextureImportRule passRule;
            return tryMakePassThroughRuleInternal( usage, rule, family, sourcePath, passRule ) && importTextureImage( rawImage, sourcePath, outputPath, passRule, pTaskManager );
        }
        // 인코더는 RGBA 순서를 읽는다 — 규칙의 BGRA 는 BC 파일의 바이트 배치라 여기서는 뜻이 없다.
        TextureImportRule variantRule = rule;
        if ( variantRule._swizzle == TextureSwizzle::BGRA )
            variantRule._swizzle = TextureSwizzle::RGBA;
        TextureImporterInternal::applyChannelManipulations( rawImage, variantRule, static_cast<size_t>( rawImage._width ) * static_cast<size_t>( rawImage._height ) );

        // 밉 필터가 형식 이름을 보고 선형 공간에서 섞는다(`importTextureImage` 와 같다).
        const DirectX::Image  baseImage = makeBaseImageInternal( rawImage, rule._bSRGB == SW_TRUE ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM );
        DirectX::ScratchImage mipChain;
        if ( buildMipChainInternal( baseImage, rule, true, sourcePath, mipChain ) == false )
            return false;

        const DirectX::TexMetadata& metadata = mipChain.GetMetadata();
        vector<const uint8*>        listMip;
        for ( size_t mip = 0; mip < metadata.mipLevels; ++mip )
        {
            const DirectX::Image* pImage = mipChain.GetImage( mip, 0, 0 );
            if ( pImage == nullptr )
                return false;
            listMip.push_back( pImage->pixels );
        }
        return writeVariantMipChain( listMip, static_cast<uint32>( metadata.width ), static_cast<uint32>( metadata.height ), family, usage, rule._bSRGB == SW_TRUE, sourcePath, outputPath, pTaskManager );
    }

    bool TextureImporter::writeVariantMipChain( const vector<const uint8*>& listMip, const uint32 width, const uint32 height, const TextureFormatFamily& family, const TextureFormatUsage usage,
                                                const bool bSRGB, const AbsolutePath& sourcePath, const AbsolutePath& outputPath, TaskSubsystem* pTaskManager )
    {
        // 묶음은 선형 형식을 적고 색 공간은 텍스처마다 규칙이 정한다. 짝이 없으면 선형으로 대신 굽지 않는다(그림이 BC 본과 달라진다).
        const RHIFormat           familyFormat = family.getFormat( usage );
        const optional<RHIFormat> srgbFormat   = RHIFormatInfo::toSRGB( familyFormat );
        if ( bSRGB && srgbFormat.has_value() == false )
        {
            SW_LOG_ERROR_ID( "TextureImporter.VariantNoSRGBPair", "Texture format family '%#' picks %# which has no sRGB pair, but the rule reads the texture as sRGB: %#", family._name,
                             EnumNameCache::getEnumName( familyFormat ), sourcePath.str() );
            return false;
        }
        const RHIFormat format = bSRGB ? *srgbFormat : familyFormat;
        if ( TextureBlockEncoder::isEncodable( format ) == false )
        {
            SW_LOG_ERROR_ID( "TextureImporter.VariantNoEncoder", "Texture format family '%#' names a format the cooker cannot encode (RHIFormat %#): %#", family._name, static_cast<uint32>( format ), sourcePath.str() );
            return false;
        }
        const optional<uint32> dxgiFormat = DDSFormat::findDXGIFormatOf( format );
        if ( dxgiFormat.has_value() == false )
        {
            SW_LOG_ERROR_ID( "TextureImporter.VariantDDSFormat", "Texture format family '%#' picks %# which has no DDS number: %#", family._name, EnumNameCache::getEnumName( format ), sourcePath.str() );
            return false;
        }
        vector<uint8> payload;
        for ( size_t mip = 0; mip < listMip.size(); ++mip )
        {
            const uint32 mipWidth  = MathUtil::getMipExtent( width, static_cast<uint32>( mip ) );
            const uint32 mipHeight = MathUtil::getMipExtent( height, static_cast<uint32>( mip ) );
            if ( TextureBlockEncoder::encodeMip( format, listMip[mip], mipWidth, mipHeight, payload, pTaskManager ) == false )
                return false;
        }
        return ImageFileWriter::writeDDS( outputPath, payload, width, height, static_cast<uint32>( listMip.size() ), *dxgiFormat );
    }

    uint64 TextureImporter::mixCookFamiliesHash( uint64 hash, const vector<TextureFormatFamily>& listCookFamily )
    {
        for ( const TextureFormatFamily& family : listCookFamily )
        {
            // 접미사도 섞는다 — 결과 파일 이름이라 표에서 접미사만 바꿔도 다시 굽는다.
            hash = Hasher{}.add( TextureImporterInternal::mixVariantHash( hash, family ) ).add( family._suffix, TextCase::Exact ).finish();
        }
        return hash;
    }

    AssetImportSummary TextureImporter::cookTextureVariants( const AbsolutePath& contentRoot, const TextureImportConfig& config, const TextureFormatFamily& family, WriteMode mode )
    {
        TaskSubsystem* const               pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>(); // 선택: 없으면 이 스레드가 직렬로 굽는다(`importAllTextures` 와 같다)
        const TextureVariantSourceImporter importer{ config, pTaskManager, family };
        return AssetImportPipeline::importAll( contentRoot, importer, mode, pTaskManager );
    }

    bool TextureImporter::importTexture( const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule, TaskSubsystem* pTaskManager )
    {
        // `.hdr`(Radiance RGBE)은 1 을 넘는 값을 가진다. 8비트 디코더(stb)를 거치지 않고 부동소수점으로 읽어 HDR 포맷으로만 임포트한다.
        if ( PathUtil::hasExtension( sourcePath.str(), TextureImporter::kHDRSourceExtension ) )
            return importHDRTextureInternal( sourcePath, outputPath, rule, pTaskManager );

        // 1) RawImageData 로 소스 이미지를 디코딩하고 채널 팩 · 색 팽창을 적용한다
        RawImageData rawImage;
        if ( loadSourceImageInternal( sourcePath, rule, rawImage ) == false )
            return false;
        // 선언한 쓰임과 내용이 어긋나면 알린다. 판정이 휴리스틱이라 임포트는 선언대로 한다(`TextureImportRule::isMismatchedContent`).
        // shortcut: 오탐을 끄는 `.meta` 키가 없다, 저장소 원본에서 오탐이 처음 나오면 더한다.
        const ImageContentType content = rawImage.classifyContent();
        if ( rule.isMismatchedContent( content ) )
        {
            SW_LOG_WARNING_ID( "TextureImporter.TypeContentMismatch", ".meta 가 선언한 쓰임 %# 이 원본 내용과 어긋납니다 - 내용은 탄젠트 공간 노멀 맵%#: %#", EnumNameCache::getEnumName( rule._type ),
                               content == ImageContentType::NormalMap ? "입니다" : "이 아닙니다", sourcePath.str() );
        }
        return importTextureImage( rawImage, sourcePath, outputPath, rule, pTaskManager );
    }

    bool TextureImporter::importTextureImage( RawImageData& rawImage, const AbsolutePath& sourcePath, const AbsolutePath& outputPath, const TextureImportRule& rule, TaskSubsystem* pTaskManager )
    {
        const size_t totalPixels = static_cast<size_t>( rawImage._width ) * static_cast<size_t>( rawImage._height );

        TextureImporterInternal::applyChannelManipulations( rawImage, rule, totalPixels );

        const DXGI_FORMAT targetFormat = resolveFormatInternal( rule._format, rule._bSRGB == SW_TRUE );

        // 2) DirectXTex 기본 Image 구성. 형식은 채널 섞기와 같은 테이블에서 가져온다. 둘이 어긋날 여지를 아예 없앤다.
        // 원본 이미지 바이트는 이미 sRGB 로 인코딩되어 있다. 결과가 sRGB 형식이면 바이트에 이름만 sRGB 를 붙인다. UNORM 으로 두면
        // 아래의 변환과 압축이 선형에서 sRGB 로 가는 곡선을 한 번 더 적용한다. 밉 필터도 이 이름을 보고 선형 공간에서 섞는다.
        const DXGI_FORMAT    layoutFormat = swizzleLayoutInternal( rule._swizzle )._format;
        const DirectX::Image baseImage    = makeBaseImageInternal( rawImage, DirectX::IsSRGB( targetFormat ) ? DirectX::MakeSRGB( layoutFormat ) : layoutFormat );

        // 3) 밉맵(켜져 있으면)과 4) 압축 또는 포맷 변환
        DirectX::ScratchImage finalImage;
        if ( encodeTextureMipsInternal( baseImage, rule, targetFormat, sourcePath, pTaskManager, finalImage ) == false )
            return false;

        // 5) DDS 파일로 저장한다
        return saveImportedDDSInternal( finalImage, sourcePath, outputPath );
    }

    void TextureImporter::importChangedSources( AssetSourceBatch& batch )
    {
        // 바뀐 원본만 임포트한다(루트 전체를 훑지 않는다). 스탬프를 기록하는 길은 `importAllTextures` 와 같은 `AssetImportPipeline` 한 곳이라
        // 에디터에서 임포트한 것과 `App --import-textures` 로 임포트한 것이 같은 판정을 받는다. 내용이 그대로이면(저장만 다시 했다) 임포트하지 않는다.
        const vector<AssetSourceBatchEntry> listEntry = batch.collectSourceEntries( []( string_view path )
        {
            if ( PathUtil::hasExtension( path, TextureImporter::kImportedExtension ) )
                return AssetSourcePick::NotSource; // 산출물이다 — 캐시가 다시 읽는다
            // 원본 id(`raw/…` · 작업 도메인 사본 `scratch/raw/…`)만으로 정한다 — 디스크 자리는 일괄 임포트가 `AssetPaths::joinContentPath` 로 푼다.
            if ( makeImportedTexturePath( path ).empty() == false )
                return AssetSourcePick::Source;
            SW_LOG_WARNING_ID( "TextureImporter.SourceImagesMustUnder", "Source images must be under `%#` to be imported: %#", TextureImporter::kImportFolder, path );
            return AssetSourcePick::Refused;
        } );
        // 규칙 파일이 없거나 깨졌으면 기본 규칙으로 임포트하지 않는다(결과가 말없이 바뀐다) — 로드가 오류를 남겼다.
        TextureImportConfig config{};
        if ( listEntry.empty() || config.loadFromFile( makeDefaultImportConfigPath() ) == false )
            return;
        const TextureSourceImporter importer{ config, batch._pTaskManager };
        AssetImportPipeline::importChangedSources( batch, listEntry, importer );
    }

    AssetImportSummary TextureImporter::importAllTextures( const AbsolutePath& contentRoot, const TextureImportConfig& config, WriteMode mode )
    {
        // 작업 시스템은 여기(호출 스레드)서 한 번 찾아 값으로 넘긴다 — 임포트는 워커에서 도는데 워커는 에디터 서비스 범위를 읽지 않는다(`findEditorScope`).
        TaskSubsystem* const        pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>(); // 선택: 없으면 이 스레드가 직렬로 임포트한다(계약)
        const TextureSourceImporter importer{ config, pTaskManager };
        return AssetImportPipeline::importAll( contentRoot, importer, mode, pTaskManager );
    }

    string TextureImporter::resolveTextureAsset( string_view path )
    {
        string imported = string_view( PathUtil::getExtension( path ) ) == TextureImporter::kImportedExtension ? string{} : makeImportedTexturePath( path );
        if ( imported.empty() )
            imported = string( path );
        return imported;
    }

    string TextureImporter::makeImportedTexturePath( string_view rawTexturePath )
    {
        return AssetImportPipeline::makeImportedPath( rawTexturePath, TextureImporter::kImportFolder, TextureImporter::kImportedExtension );
    }

    uint64 TextureImporter::computeSourceHash( const AbsolutePath& sourcePath, const TextureImportRule& rule, vector<AbsolutePath>& outListInput )
    {
        const uint64 contentHash = AssetSourceLocator::computeHash( sourcePath );
        if ( contentHash == 0 )
            return 0;

        string ruleText = makeRuleText( rule );
        Hasher inputHasher;
        inputHasher.add( contentHash );
        for ( size_t channel = 0; channel < rule._listChannelSource.size(); ++channel )
        {
            const string& name = rule._listChannelSource[channel];
            StringBuilder<>::appendFormatTo( ruleText, ";channel%#=%#", channel, name );
            if ( name.empty() )
                continue;
            const AbsolutePath channelPath = makeChannelSourcePathInternal( sourcePath, name );
            if ( channelPath.empty() == false )
                outListInput.push_back( channelPath ); // 입력 기록 — 입력만 바뀌어도 감시 임포트가 이 원본을 다시 대조한다(`AssetImportInputIndex`)
            const uint64 channelHash = channelPath.empty() ? 0 : AssetSourceLocator::computeHash( channelPath );
            if ( channelHash == 0 )
                return 0; // 읽지 못한 입력은 원본을 읽지 못한 것과 같다(어긋남으로 잡히고 임포트가 같은 오류로 멈춘다)
            inputHasher.add( channelHash );
        }
        bool               bMalformed = false;
        const AbsolutePath normalPath = findNormalRoughnessSourceInternal( sourcePath, rule, bMalformed );
        if ( normalPath.empty() == false )
        {
            outListInput.push_back( normalPath ); // 노멀 맵만 바뀌어도 거칠기를 다시 굽는다
            const uint64 normalHash = AssetSourceLocator::computeHash( normalPath );
            if ( normalHash == 0 )
                return 0;
            StringBuilder<>::appendFormatTo( ruleText, ";normalRoughness=%#;roughnessChannel=%#;roughnessVersion=%#", PathUtil::getFileNamePart( normalPath.str() ),
                                             static_cast<uint32>( rule._normalRoughnessChannel ), TextureImporterInternal::kNormalRoughnessVersion );
            inputHasher.add( normalHash );
        }

        return inputHasher.add( string_view( ruleText ), TextCase::Exact ).finish();
    }

    string TextureImporter::makeRuleText( const TextureImportRule& rule )
    {
        // 규칙은 해석한 결과로 섞는다. "bc7" 과 "BC7_UNORM" 처럼 같은 결과를 내는 표기는 같은 해시가 된다.
        const DXGI_FORMAT                         resolvedFormat = resolveFormatInternal( rule._format, rule._bSRGB == SW_TRUE );
        const SwizzleLayout&                      layout         = swizzleLayoutInternal( rule._swizzle );
        StringBuilder<constant::buffer::kMax1024> ruleText;
        ruleText.appendFormat( "importer=%#;format=%#;channel=%#%#%#%#;opaque=%#;mips=%#;srgb=%#;invertGreen=%#",
                               TextureImporterInternal::kImporterVersion,
                               static_cast<uint32>( resolvedFormat ),
                               static_cast<uint32>( layout._arrSourceChannel[0] ), static_cast<uint32>( layout._arrSourceChannel[1] ),
                               static_cast<uint32>( layout._arrSourceChannel[2] ), static_cast<uint32>( layout._arrSourceChannel[3] ),
                               static_cast<uint32>( layout._bForceOpaqueAlpha ), static_cast<uint32>( rule._bGenerateMips ), static_cast<uint32>( rule._bSRGB ),
                               static_cast<uint32>( rule._bInvertGreen ) );
        // 아래 칸들은 끈 값(기본)을 섞지 않는다. 이 칸이 생기기 전의 스탬프가 그대로 맞는다.
        if ( rule._bQuickCompress == SW_TRUE )
            ruleText.append( ";quick=1" );
        if ( rule._bPreserveMipCoverage == SW_TRUE )
            ruleText.appendFormat( ";coverage=%#", rule._mipCoverageAlphaRef );
        if ( rule._bDilateColor == SW_TRUE )
            ruleText.append( ";dilate=1" );
        return ruleText.toString();
    }

    AbsolutePath TextureImporter::makeDefaultImportConfigPath()
    {
        return ProcessRoots::get()._project.join( config::kDirConfigEditor ).join( EditorPaths::kTextureImportConfigFileName );
    }

    SW_EDITOR_REGISTER( EditorImporterRegistration, Texture, { "Texture", 0 }, &TextureImporterInternal::importAll, nullptr, TextureImporter::kImportFolder, &TextureImporter::importChangedSources, &TextureImporterInternal::resolveRule );
    // 원본은 텍스처 임포터의 것이다 — 원본이 바뀌면 그 임포터가 돌고, 변형은 배포 앞에 따로 굽는다.
    SW_EDITOR_REGISTER( EditorImporterRegistration, TextureVariant, { "TextureVariant", 0 }, &TextureImporterInternal::cookAllVariants );
} // namespace sw::editor
