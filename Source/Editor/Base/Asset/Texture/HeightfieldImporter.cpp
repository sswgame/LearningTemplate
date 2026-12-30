#include "pch.h"

#include "Editor/Base/Asset/Texture/HeightfieldImporter.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/EditorImporterRegistration.h"
#include "Editor/Base/Asset/Texture/RawImageData.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/CookCodeDigest.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/World/Environment/Placement/SurfaceLayerWeights.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/LayerWeightsAsset.h"

namespace sw::editor
{
    namespace
    {
        struct HeightfieldImporterInternal
        {
            static constexpr uint32 kHoleThreshold16 = 128u * 257u; ///< 8 비트 기준 128 미만이 구멍이다(16 비트 표본)

            static constexpr string_view kImportDigestHeader = "SWHEIGHTFIELDIMPORT 0";
            static constexpr string_view kHoleSuffix         = "_holes";
            static constexpr string_view kSplatSuffix        = "_splat";
            /// 레이어 4..7 의 곁 파일 접미사(`x_splat.png` 옆의 `x_splat1.png`). 없으면 레이어 4..7 은 0 이다.
            static constexpr string_view kSplatHighSuffix = "_splat1";
            /** @brief 임포트 동작을 바꾸면 올립니다. 모든 스탬프가 어긋나 한 번 다시 임포트합니다. */
            static constexpr uint32 kImporterVersion = 0;
            /** @brief 스플랫 임포트 동작을 바꾸면 올립니다. 스플랫 원본의 스탬프만 어긋납니다. */
            static constexpr uint32 kSplatImporterVersion = 0;

            /** @brief 원본 옆의 구멍 마스크 경로(`x.png` → `x_holes.png`)입니다. */
            static AbsolutePath makeHolePath( const AbsolutePath& sourcePath )
            {
                return sourcePath.removeExtension().appendSuffix( kHoleSuffix ).appendSuffix( HeightfieldImporter::kImageSourceExtension );
            }

            /** @brief 스플랫 원본 옆의 레이어 4..7 파일 경로(`x_splat.png` → `x_splat1.png`)입니다. */
            static AbsolutePath makeHighSplatPath( const AbsolutePath& sourcePath )
            {
                return sourcePath.getParent().join( getSplatBaseName( sourcePath ) ).appendSuffix( kSplatHighSuffix ).appendSuffix( HeightfieldImporter::kImageSourceExtension );
            }

            /** @brief 스플랫 원본 `x_splat.png` 의 이름 `x` 입니다(`isSourceLayerWeights` 인 경로만 받는다). 결과 `x.layerweights` 와 곁 파일 `x_splat1.png` 가 이 이름을 쓴다. */
            static string_view getSplatBaseName( const AbsolutePath& splatSource )
            {
                const string_view stem = PathUtil::removeExtension( PathUtil::getFileNamePart( splatSource.str() ) );
                return stem.substr( 0, stem.size() - kSplatSuffix.size() );
            }

            [[nodiscard]] static bool readRaw16( const vector<uint8>& bytes, string_view sourcePath, HeightfieldAsset& outData )
            {
                const size_t sampleCount          = bytes.size() / 2;
                const uint32 side                 = MathUtil::roundToInt<uint32>( MathUtil::sqrt( static_cast<float64>( sampleCount ) ) );
                const bool   bInvalidSampleLayout = bytes.size() % 2 != 0 || static_cast<size_t>( side ) * side != sampleCount || side < 2;
                if ( bInvalidSampleLayout )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.HeightfieldR16BytesExpected", "Heightfield '%#' (.r16) is %# bytes - expected a square of 16-bit samples", sourcePath, static_cast<uint64>( bytes.size() ) );
                    return false;
                }
                outData._resolution = side;
                outData._listHeight.resize( sampleCount );
                for ( size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex )
                {
                    outData._listHeight[sampleIndex] = static_cast<uint16>( bytes[sampleIndex * 2] | ( bytes[sampleIndex * 2 + 1] << 8 ) );
                }
                return true;
            }

            /** @brief 스플랫 PNG 한 장(RGBA - 채널마다 레이어 하나)을 읽습니다. 디코더는 알파가 없는 원본도 255 로 채워 RGBA 로 펼치므로 원본 채널 수로 가립니다. */
            [[nodiscard]] static bool readSplatImage( const AbsolutePath& path, RawImageData& outImage )
            {
                vector<uint8> bytes;
                if ( AssetSourceLocator::readBytes( path, bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.FailedReadSplatSource", "Failed to read splat source '%#'", path.str() );
                    return false;
                }
                // 스플랫은 레이어 가중치 상한이 더 작다 — 머리로 크기를 먼저 보고 넘으면 디코드하지 않는다(디코드 · 복사가 RGBA 두 벌을 잡는다).
                int32 width  = 0;
                int32 height = 0;
                if ( RawImageData::tryReadImageSize( bytes.data(), bytes.size(), width, height ) == false )
                    return false;
                const bool bWithinLayerWeights = static_cast<uint32>( width ) <= LayerWeightsAsset::kMaxResolution && static_cast<uint32>( height ) <= LayerWeightsAsset::kMaxResolution;
                if ( bWithinLayerWeights == false )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.SplatSourceXMost", "Splat source '%#' is %#x%# - at most %# per side", path.str(), width, height, LayerWeightsAsset::kMaxResolution );
                    return false;
                }
                if ( RawImageData::loadImageFromMemory( bytes.data(), bytes.size(), outImage ) == false )
                    return false;
                if ( outImage._sourceChannelCount != RawImageData::kChannelCount )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.SplatSourceChannelsNot", "Splat source '%#' has %# channels, not RGBA - each channel is one layer weight, so the alpha channel (a layer) is required", path.str(),
                                     outImage._sourceChannelCount );
                    return false;
                }
                return true;
            }

            /** @brief 옆에 둔 구멍 마스크 파일을 읽어 셀 마스크로 씁니다. 없으면 구멍이 없습니다. */
            [[nodiscard]] static bool readHoles( const AbsolutePath& sourcePath, HeightfieldAsset& inoutData )
            {
                const AbsolutePath holePath = makeHolePath( sourcePath );
                if ( FileUtil::exists( holePath ) == false )
                    return true;
                vector<uint8>  bytes;
                vector<uint16> listSample;
                int32          width{ 0 };
                int32          height{ 0 };
                if ( FileUtil::readFile( holePath, bytes ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.HeightfieldHoleMaskCould", "Heightfield hole mask '%#' could not be opened", holePath.c_str() );
                    return false;
                }
                if ( RawImageData::loadGray16FromMemory( bytes.data(), bytes.size(), listSample, width, height ) == false )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.HeightfieldHoleMaskNot", "Heightfield hole mask '%#' is not a readable 16-bit grayscale image", holePath.c_str() );
                    return false;
                }
                const uint32 cells       = inoutData._resolution - 1;
                const bool   bCellSize   = static_cast<uint32>( width ) == cells && static_cast<uint32>( height ) == cells;
                const bool   bSampleSize = static_cast<uint32>( width ) == inoutData._resolution && static_cast<uint32>( height ) == inoutData._resolution;
                if ( bCellSize == false && bSampleSize == false )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.HeightfieldHoleMaskX", "Heightfield hole mask '%#' is %#x%# - expected %#x%# (cells) or %#x%# (samples)", holePath.c_str(), width, height, cells, cells,
                                     inoutData._resolution, inoutData._resolution );
                    return false;
                }
                inoutData._listHoleCell.assign( static_cast<size_t>( cells ) * cells, 0u );
                bool bAnyHole = false;
                for ( uint32 cellZ = 0; cellZ < cells; ++cellZ )
                {
                    for ( uint32 cellX = 0; cellX < cells; ++cellX )
                    {
                        // 16 비트로 읽었다. 8 비트 기준으로 128 미만이 구멍이다.
                        const bool bHole                                                      = listSample[static_cast<size_t>( cellZ ) * static_cast<uint32>( width ) + cellX] < kHoleThreshold16;
                        inoutData._listHoleCell[static_cast<size_t>( cellZ ) * cells + cellX] = bHole ? 1u : 0u;
                        bAnyHole                                                              = bAnyHole || bHole;
                    }
                }
                if ( bAnyHole == false )
                    inoutData._listHoleCell.clear();
                return true;
            }

            /** @brief 원본(+ 곁 구멍 마스크)을 읽어 높이장으로 만듭니다. */
            static bool readHeightfield( const AbsolutePath& sourcePath, HeightfieldAsset& outData )
            {
                using Internal = HeightfieldImporterInternal;
                outData        = HeightfieldAsset{};
                vector<uint8> bytes;
                if ( AssetSourceLocator::readBytes( sourcePath, bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.FailedReadHeightfieldSource", "Failed to read heightfield source '%#'", sourcePath.str() );
                    return false;
                }
                if ( PathUtil::hasExtension( sourcePath.str(), HeightfieldImporter::kRaw16SourceExtension ) )
                {
                    if ( Internal::readRaw16( bytes, sourcePath.str(), outData ) == false )
                        return false;
                }
                else
                {
                    int32 width{ 0 };
                    int32 height{ 0 };
                    if ( RawImageData::loadGray16FromMemory( bytes.data(), bytes.size(), outData._listHeight, width, height ) == false )
                        return false;
                    if ( width != height || width < 2 )
                    {
                        SW_LOG_ERROR_ID( "HeightfieldImporter.HeightfieldXMustSquare", "Heightfield '%#' is %#x%# - it must be square and at least 2x2", sourcePath.str(), width, height );
                        outData = HeightfieldAsset{};
                        return false;
                    }
                    outData._resolution = static_cast<uint32>( width );
                }
                if ( outData._resolution > HeightfieldAsset::kMaxResolution )
                {
                    SW_LOG_ERROR_ID( "HeightfieldImporter.HeightfieldResolutionMost", "Heightfield '%#' has resolution %# - at most %#", sourcePath.str(), outData._resolution, HeightfieldAsset::kMaxResolution );
                    return false;
                }
                return Internal::readHoles( sourcePath, outData );
            }

            /** @brief 원본 하나를 임포트해 @p outputPath 에 씁니다. */
            static bool importHeightfield( const AbsolutePath& sourcePath, const AbsolutePath& outputPath )
            {
                HeightfieldAsset data;
                if ( readHeightfield( sourcePath, data ) == false )
                    return false;
                return data.saveToFile( outputPath );
            }

            /** @brief 콘텐츠 루트 @p contentRoot 기준 원본 경로의 결과 경로입니다(`Content/…/raw/heightfields/x.png` → `Content/…/resource/heightfields/x.heightfield`). */
            static AbsolutePath makeImportedHeightfieldPath( const AbsolutePath& contentRoot, const AbsolutePath& rawPath )
            {
                return AssetImportPipeline::makeImportedPath( contentRoot, rawPath, HeightfieldImporter::kImportFolder, HeightfieldAsset::kExtension );
            }

            /** @brief 원본 파일이면 true 입니다(곁 파일 `_holes` 와 스플랫 원본 `_splat` 은 아닙니다). */
            static bool isSourceHeightfield( string_view path )
            {
                using Internal = HeightfieldImporterInternal;
                if ( AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.isImportSource( HeightfieldImporter::kImportFolder, path ) == false )
                    return false;
                const string stem{ PathUtil::removeExtension( path ) };
                return StringUtil::endsWith( stem, Internal::kHoleSuffix, TextCase::IgnoreCase ) == false && StringUtil::endsWith( stem, Internal::kSplatSuffix, TextCase::IgnoreCase ) == false &&
                       StringUtil::endsWith( stem, Internal::kSplatHighSuffix, TextCase::IgnoreCase ) == false;
            }

            /** @brief 스플랫 원본(`<이름>_splat.png`)이면 true 입니다. */
            static bool isSourceLayerWeights( string_view path )
            {
                using Internal = HeightfieldImporterInternal;
                return PathUtil::hasExtension( path, HeightfieldImporter::kImageSourceExtension ) && StringUtil::endsWith( PathUtil::removeExtension( path ), Internal::kSplatSuffix, TextCase::IgnoreCase );
            }

            /** @brief 스플랫 원본(RGBA PNG)을 읽어 레이어 가중치로 만듭니다. 알파가 없거나 크기가 범위 밖이면 이유를 남기고 false 를 반환합니다. */
            static bool readLayerWeights( const AbsolutePath& sourcePath, LayerWeightsAsset& outData )
            {
                using Internal = HeightfieldImporterInternal;
                outData        = LayerWeightsAsset{};
                // 레이어 0..3 은 `x_splat.png`, 레이어 4..7 은 곁 파일 `x_splat1.png`(없으면 0)다. 둘은 같은 크기여야 한다.
                RawImageData lowImage;
                if ( Internal::readSplatImage( sourcePath, lowImage ) == false )
                    return false;
                RawImageData       highImage;
                const AbsolutePath highPath = Internal::makeHighSplatPath( sourcePath );
                const bool         bHasHigh = FileUtil::exists( highPath );
                if ( bHasHigh )
                {
                    if ( Internal::readSplatImage( highPath, highImage ) == false )
                        return false;
                    if ( highImage._width != lowImage._width || highImage._height != lowImage._height )
                    {
                        SW_LOG_ERROR_ID( "HeightfieldImporter.SplatSourceXBut", "Splat source '%#' is %#x%# but '%#' is %#x%# - both layer groups must have the same size", sourcePath.str(), lowImage._width, lowImage._height,
                                         highPath.c_str(), highImage._width, highImage._height );
                        return false;
                    }
                }
                outData._width          = static_cast<uint32>( lowImage._width );
                outData._height         = static_cast<uint32>( lowImage._height );
                const size_t texelCount = static_cast<size_t>( outData._width ) * outData._height;
                outData._bytes.assign( texelCount * SurfaceLayerWeights::kLayerCount, 0u );
                for ( size_t texel = 0; texel < texelCount; ++texel )
                {
                    Memory::copy( outData._bytes.data() + texel * SurfaceLayerWeights::kLayerCount, lowImage._bytes.data() + texel * 4, 4 );
                    if ( bHasHigh )
                        Memory::copy( outData._bytes.data() + texel * SurfaceLayerWeights::kLayerCount + 4, highImage._bytes.data() + texel * 4, 4 );
                }
                SW_ASSERT( outData.isValid() ); // 크기는 `readSplatImage` 가 1..kMaxResolution 로 거른 이미지의 것이다
                return true;
            }

            /** @brief 스플랫 원본의 결과 경로입니다(`Content/…/raw/heightfields/x_splat.png` → `Content/…/resource/heightfields/x.layerweights`). */
            static AbsolutePath makeImportedLayerWeightsPath( const AbsolutePath& contentRoot, const AbsolutePath& rawPath )
            {
                using Internal = HeightfieldImporterInternal;
                if ( isSourceLayerWeights( rawPath.str() ) == false )
                    return {};
                // `x_splat.png` 의 결과는 높이장과 같은 이름 `x.layerweights` 다. 접미사를 제거하고 같은 경로로 바꾼다.
                return AssetImportPipeline::makeImportedPath( contentRoot, rawPath.getParent().join( Internal::getSplatBaseName( rawPath ) ).appendSuffix( HeightfieldImporter::kImageSourceExtension ), HeightfieldImporter::kImportFolder,
                                                              LayerWeightsAsset::kExtension );
            }
        };

        /**
         * @class HeightfieldSourceImporter
         * @brief 높이장 원본이 일괄 임포트에 답하는 것들입니다.
         */
        class HeightfieldSourceImporter final : public AssetImportPipeline::ISourceImporter
        {
        public:
            string_view getSourceFolderName() const override { return HeightfieldImporter::kImportFolder; }
            string_view getDigestHeader() const override { return HeightfieldImporterInternal::kImportDigestHeader; }
            string_view getImportedLabel() const override { return "지형 에셋"; }
            uint64      findCodeDigest() const override { return CookCodeDigest::find( CookerID::HeightfieldImport ); }
            bool        isSourceFile( string_view path ) const override
            {
                return HeightfieldImporterInternal::isSourceHeightfield( path ) || HeightfieldImporterInternal::isSourceLayerWeights( path );
            }
            AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override
            {
                if ( HeightfieldImporterInternal::isSourceLayerWeights( sourcePath.str() ) )
                    return HeightfieldImporterInternal::makeImportedLayerWeightsPath( contentRoot, sourcePath );
                return HeightfieldImporterInternal::makeImportedHeightfieldPath( contentRoot, sourcePath );
            }
            uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view /*assetPath*/, AssetImportInputList& outInput ) const override
            {
                return HeightfieldImporter::computeSourceHash( sourcePath, outInput._listFile );
            }
            [[nodiscard]] bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view /*assetPath*/ ) const override
            {
                if ( HeightfieldImporterInternal::isSourceLayerWeights( sourcePath.str() ) )
                {
                    LayerWeightsAsset data;
                    if ( HeightfieldImporterInternal::readLayerWeights( sourcePath, data ) == false )
                        return false;
                    return data.saveToFile( importedPath );
                }
                return HeightfieldImporterInternal::importHeightfield( sourcePath, importedPath );
            }
        };

        /** @brief 임포터 등록 줄의 전체 임포트입니다(`EditorImporterRegistration::_pfnImportAll`). */
        bool appendHeightfieldImport( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary )
        {
            inoutSummary.append( HeightfieldImporter::importAllHeightfields( assetPaths.getRootFolderPath(), mode ) );
            return true;
        }
    } // namespace

    bool HeightfieldImporter::isRawHeightfieldPath( string_view path )
    {
        return AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.isImportSource( kImportFolder, path ) && AssetImportPipeline::isUnderSourceFolder( path, kImportFolder );
    }

    void HeightfieldImporter::importChangedSources( AssetSourceBatch& batch )
    {
        // 바뀐 원본만 임포트한다(루트 전체를 훑지 않는다). 스탬프를 적는 길은 명령줄 임포트와 같은 한 곳이다. 구멍 마스크 · 곁 스플랫은 원본의 입력 기록이라
        // 그것만 바뀌면 임포트 잡이 입력 역참조(`AssetImportInputIndex`)로 그 원본을 올린다.
        const vector<AssetSourceBatchEntry> listEntry = batch.collectSourceEntries( &isRawHeightfieldPath );
        const HeightfieldSourceImporter     importer;
        AssetImportPipeline::importChangedSources( batch, listEntry, importer );
    }

    uint64 HeightfieldImporter::computeSourceHash( const AbsolutePath& sourcePath, vector<AbsolutePath>& outListInput )
    {
        using Internal          = HeightfieldImporterInternal;
        const uint64 sourceHash = AssetSourceLocator::computeHash( sourcePath );
        if ( sourceHash == 0 )
            return 0;
        const bool                              bSplat = HeightfieldImporterInternal::isSourceLayerWeights( sourcePath.str() );
        StringBuilder<constant::buffer::kMax64> versionText;
        if ( bSplat )
            versionText.appendFormat( "splat=%#;format=%#", Internal::kSplatImporterVersion, LayerWeightsAsset::kVersion );
        else
            versionText.appendFormat( "importer=%#;format=%#", Internal::kImporterVersion, HeightfieldAsset::kVersion );
        // 옆에 둔 파일(스플랫이면 레이어 4..7 의 `x_splat1.png`, 높이장이면 구멍 마스크)도 원본이다. 그것만 고쳐도 어긋난 것으로 판정해야 한다.
        vector<uint8>      sideBytes;
        const AbsolutePath sidePath = bSplat ? Internal::makeHighSplatPath( sourcePath ) : Internal::makeHolePath( sourcePath );
        outListInput.push_back( sidePath ); // 없어도 자리를 적는다 — 새로 만들어도 다시 임포트한다
        // 곁 파일은 선택이라 없는 것은 정상이다. 있는데 못 읽으면 "없음" 과 같은 해시를 내지 않고 0(읽지 못함)이다 — 텍스처 채널 팩 입력과 같은 규약.
        const bool bSideExists = FileUtil::exists( sidePath );
        if ( bSideExists && FileUtil::readFile( sidePath, sideBytes ).has_value() == false )
            return 0; // 읽기가 이유를 남겼다
        const size_t sideSize = bSideExists ? sideBytes.size() : 0;
        Hasher       hasher{ sourceHash };
        hasher.add( versionText.view(), TextCase::Exact ); // 글은 길이를 앞에 두어 뒤의 곁 파일 바이트와 경계가 섞이지 않는다
        hasher.add( static_cast<uint64>( sideSize ) );
        hasher.add( sideBytes.data(), sideSize );
        return hasher.finish();
    }

    AssetImportSummary HeightfieldImporter::importAllHeightfields( const AbsolutePath& contentRoot, WriteMode mode )
    {
        const HeightfieldSourceImporter importer;
        return AssetImportPipeline::importAll( contentRoot, importer, mode, editor::EditorSubsystem::findSubsystem<TaskSubsystem>() ); // 선택: 없으면 이 스레드가 직렬로 임포트한다(계약)
    }

    SW_EDITOR_REGISTER( EditorImporterRegistration, Heightfield, { "Heightfield", 0 }, &appendHeightfieldImport, nullptr, HeightfieldImporter::kImportFolder, &HeightfieldImporter::importChangedSources );
} // namespace sw::editor
