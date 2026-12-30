#include "pch.h"

#include "Editor/Base/Asset/StrandGroomImporter.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/AssetSourceLocator.h"
#include "Editor/Base/Asset/EditorImporterRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/CookCodeDigest.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Rendering/Visual/StrandGroomAsset.h"
#include "Engine/Rendering/Visual/StrandHairShape.h"

#include <Alembic/AbcCoreFactory/All.h>
#include <Alembic/AbcGeom/All.h>
#include <exception>
#include <sstream>

namespace sw::editor
{
    namespace
    {
        struct StrandGroomImporterInternal
        {
            /** @brief 파일에서 모은 곡선입니다(엔진 공간). */
            struct CurveSet
            {
                vector<float3> _listPoint;
                vector<uint32> _listVertexCount; ///< 곡선마다 정점 수
            };

            /**
             * @brief @p parent 아래 곡선을 파일의 차례로 모읍니다. 곡선의 정점 수가 틀리면 이유를 남기고 false 입니다.
             * @details Imath 는 행 벡터라 자식 변환을 왼쪽에 곱한다. 부모를 물려받지 않는 변환(`getInheritsXforms`)은 거기서 다시 시작한다.
             */
            [[nodiscard]] static bool collectCurves( const Alembic::Abc::IObject& parent, const Alembic::Abc::M44d& parentToWorld, string_view sourceLabel, CurveSet& outCurves )
            {
                for ( size_t childIndex = 0; childIndex < parent.getNumChildren(); ++childIndex )
                {
                    const Alembic::Abc::IObject child        = parent.getChild( childIndex );
                    Alembic::Abc::M44d          childToWorld = parentToWorld;
                    if ( Alembic::AbcGeom::IXform::matches( child.getHeader() ) )
                    {
                        const Alembic::AbcGeom::IXform      transform( child, Alembic::Abc::kWrapExisting );
                        const Alembic::AbcGeom::XformSample sample = transform.getSchema().getValue();
                        childToWorld                               = sample.getInheritsXforms() ? sample.getMatrix() * parentToWorld : sample.getMatrix();
                    }
                    else if ( Alembic::AbcGeom::ICurves::matches( child.getHeader() ) )
                    {
                        const Alembic::AbcGeom::ICurves curves( child, Alembic::Abc::kWrapExisting );
                        if ( appendCurves( curves.getSchema().getValue(), childToWorld, sourceLabel, outCurves ) == false )
                            return false;
                    }
                    if ( collectCurves( child, childToWorld, sourceLabel, outCurves ) == false )
                        return false;
                }
                return true;
            }

            [[nodiscard]] static bool appendCurves( const Alembic::AbcGeom::ICurvesSchema::Sample& sample, const Alembic::Abc::M44d& toWorld, string_view sourceLabel, CurveSet& outCurves )
            {
                const Alembic::Abc::P3fArraySamplePtr   pPositions   = sample.getPositions();
                const Alembic::Abc::Int32ArraySamplePtr pVertexCount = sample.getCurvesNumVertices();
                if ( pPositions == nullptr || pVertexCount == nullptr )
                {
                    SW_LOG_ERROR_ID( "StrandGroomImporter.CurveDataMissing", "머리카락 원본 '%#' 의 곡선에 점이나 정점 수가 없다", sourceLabel );
                    return false;
                }
                uint64 vertexSum = 0;
                bool   bCountsOk = true;
                for ( size_t curveIndex = 0; curveIndex < pVertexCount->size(); ++curveIndex )
                {
                    const int32 vertexCount = ( *pVertexCount )[curveIndex];
                    bCountsOk               = bCountsOk && 2 <= vertexCount;
                    vertexSum += static_cast<uint64>( MathUtil::max( vertexCount, 0 ) );
                }
                if ( bCountsOk == false || vertexSum != pPositions->size() )
                {
                    SW_LOG_ERROR_ID( "StrandGroomImporter.CurveCountMismatch", "머리카락 원본 '%#' 의 곡선 정점 수 합 %# 이 점 %# 개와 다르거나 정점이 둘보다 적은 곡선이 있다", sourceLabel, vertexSum,
                                     static_cast<uint64>( pPositions->size() ) );
                    return false;
                }
                for ( size_t curveIndex = 0; curveIndex < pVertexCount->size(); ++curveIndex )
                {
                    outCurves._listVertexCount.push_back( static_cast<uint32>( ( *pVertexCount )[curveIndex] ) );
                }
                for ( size_t pointIndex = 0; pointIndex < pPositions->size(); ++pointIndex )
                {
                    Alembic::Abc::V3d world;
                    toWorld.multVecMatrix( Alembic::Abc::V3d( ( *pPositions )[pointIndex] ), world );
                    outCurves._listPoint.push_back( float3{ static_cast<float32>( -world.x ), static_cast<float32>( world.y ), static_cast<float32>( world.z ) } );
                }
                return true;
            }

            /** @brief 곡선 하나를 호 길이로 고르게 나눈 @p pointCount 점으로 더합니다. 양 끝은 그대로입니다. */
            static void appendResampled( const float3* pPoint, uint32 vertexCount, float32 length, uint32 pointCount, vector<float3>& outListPoint )
            {
                outListPoint.push_back( pPoint[0] );
                uint32  segment       = 0;
                float32 segmentStart  = 0.0f;
                float32 segmentLength = float3::getDistance( pPoint[0], pPoint[1] );
                for ( uint32 pointIndex = 1; pointIndex + 1 < pointCount; ++pointIndex )
                {
                    const float32 target = length * static_cast<float32>( pointIndex ) / static_cast<float32>( pointCount - 1 );
                    while ( segment + 2 < vertexCount && segmentStart + segmentLength < target )
                    {
                        segmentStart += segmentLength;
                        ++segment;
                        segmentLength = float3::getDistance( pPoint[segment], pPoint[segment + 1] );
                    }
                    const float32 ratio = segmentLength > 0.0f ? MathUtil::saturate( ( target - segmentStart ) / segmentLength ) : 0.0f;
                    outListPoint.push_back( float3::lerp( pPoint[segment], pPoint[segment + 1], ratio ) );
                }
                outListPoint.push_back( pPoint[vertexCount - 1] );
            }

            static float32 computeLength( const float3* pPoint, uint32 vertexCount )
            {
                float32 length = 0.0f;
                for ( uint32 vertexIndex = 1; vertexIndex < vertexCount; ++vertexIndex )
                {
                    length += float3::getDistance( pPoint[vertexIndex - 1], pPoint[vertexIndex] );
                }
                return length;
            }
        };

        /**
         * @class StrandGroomSourceImporter
         * @brief 머리카락 원본이 일괄 임포트에 답하는 것들입니다.
         */
        class StrandGroomSourceImporter final : public AssetImportPipeline::ISourceImporter
        {
        private:
            static constexpr string_view kImportDigestHeader = "SWGROOMIMPORT 0";
            /** @brief 임포트 동작을 바꾸면 올립니다. 모든 스탬프가 어긋나 한 번 다시 임포트합니다. */
            static constexpr uint32 kImporterVersion = 0;

        public:
            string_view  getSourceFolderName() const override { return StrandGroomImporter::kImportFolder; }
            string_view  getDigestHeader() const override { return kImportDigestHeader; }
            string_view  getImportedLabel() const override { return "가닥 그룸"; }
            uint64       findCodeDigest() const override { return CookCodeDigest::find( CookerID::GroomImport ); }
            bool         isSourceFile( string_view path ) const override { return AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.isImportSource( StrandGroomImporter::kImportFolder, path ); }
            AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override
            {
                return AssetImportPipeline::makeImportedPath( contentRoot, sourcePath, StrandGroomImporter::kImportFolder, StrandGroomAsset::kExtension );
            }
            uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view /*assetPath*/, AssetImportInputList& /*outInput*/ ) const override
            {
                const uint64 sourceHash = AssetSourceLocator::computeHash( sourcePath );
                if ( sourceHash == 0 )
                    return 0;
                return Hasher{}.add( sourceHash ).add( kImporterVersion ).add( StrandGroomAsset::kVersion ).finish();
            }
            [[nodiscard]] bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view /*assetPath*/ ) const override
            {
                vector<uint8> bytes;
                if ( AssetSourceLocator::readBytes( sourcePath, bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "StrandGroomImporter.SourceReadFailed", "머리카락 원본 '%#' 을 읽지 못했다", sourcePath.str() );
                    return false;
                }
                StrandGroomAsset groom;
                if ( StrandGroomImporter::readGroom( bytes, sourcePath.str(), groom ) == false )
                    return false;
                groom.makeBytes( bytes );
                return FileUtil::writeFile( importedPath, bytes ).has_value();
            }
        };

        /** @brief 임포터 등록 줄의 전체 임포트입니다(`EditorImporterRegistration::_pfnImportAll`). */
        bool appendGroomImport( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary )
        {
            inoutSummary.append( StrandGroomImporter::importAllGrooms( assetPaths, mode ) );
            return true;
        }
    } // namespace

    bool StrandGroomImporter::readGroom( const vector<uint8>& bytes, string_view sourceLabel, StrandGroomAsset& outGroom )
    {
        using Internal = StrandGroomImporterInternal;
        Internal::CurveSet curves;
        // Alembic 은 깨진 파일을 예외로 알린다(기본 정책 kThrowPolicy) — 이 경계에서 오류 값으로 바꾼다.
        // 경로 대신 스트림을 넘긴다: 라이브러리의 파일 열기는 좁은 글자 경로만 받고, 원본 바이트는 저장소(`AssetSourceLocator`)에서 올 수 있다.
        try
        {
            std::istringstream                          stream{ std::string( StringUtil::viewBytes( bytes ) ), std::ios::in | std::ios::binary };
            const std::vector<std::istream*>            listStream{ &stream };
            Alembic::AbcCoreFactory::IFactory           factory;
            Alembic::AbcCoreFactory::IFactory::CoreType coreType = Alembic::AbcCoreFactory::IFactory::kUnknown;
            const Alembic::Abc::IArchive                archive  = factory.getArchive( listStream, coreType );
            if ( Internal::collectCurves( archive.getTop(), Alembic::Abc::M44d(), sourceLabel, curves ) == false )
                return false;
        }
        catch ( const std::exception& exception )
        {
            SW_LOG_ERROR_ID( "StrandGroomImporter.AlembicFailed", "머리카락 원본 '%#' 을 읽다가 Alembic 이 멈췄다: %#", sourceLabel, exception.what() );
            return false;
        }

        const size_t strandCount = curves._listVertexCount.size();
        if ( strandCount == 0 || StrandHairShape::kMaxStrandCount < strandCount )
        {
            SW_LOG_ERROR_ID( "StrandGroomImporter.StrandCount", "머리카락 원본 '%#' 의 곡선이 %# 개다(1 ~ %# 개)", sourceLabel, static_cast<uint64>( strandCount ), StrandHairShape::kMaxStrandCount );
            return false;
        }
        uint32 longestVertexCount = 0;
        for ( const uint32 vertexCount : curves._listVertexCount )
        {
            longestVertexCount = MathUtil::max( longestVertexCount, vertexCount );
        }

        StrandGroomAsset staged;
        staged._pointCount = MathUtil::clamp( longestVertexCount, StrandHairShape::kMinPointCount, StrandHairShape::kMaxPointCount );
        staged._listPoint.reserve( strandCount * staged._pointCount );
        const float3* pPoint = curves._listPoint.data();
        for ( const uint32 vertexCount : curves._listVertexCount )
        {
            const float32 length = Internal::computeLength( pPoint, vertexCount );
            if ( ( length > 0.0f ) == false || MathUtil::isFinite( length ) == false )
            {
                SW_LOG_ERROR_ID( "StrandGroomImporter.StrandLength", "머리카락 원본 '%#' 에 길이가 0 이거나 유한하지 않은 곡선이 있다", sourceLabel );
                return false;
            }
            if ( vertexCount == staged._pointCount )
                staged._listPoint.insert( staged._listPoint.end(), pPoint, pPoint + vertexCount );
            else
                Internal::appendResampled( pPoint, vertexCount, length, staged._pointCount, staged._listPoint );
            pPoint += vertexCount;
        }
        SW_ASSERT( staged.isValid() ); // 개수와 유한함은 위에서 걸렀다
        outGroom = std::move( staged );
        return true;
    }

    AssetImportSummary StrandGroomImporter::importAllGrooms( const AssetPaths& assetPaths, WriteMode mode )
    {
        const StrandGroomSourceImporter importer;
        return AssetImportPipeline::importAll( assetPaths.getRootFolderPath(), importer, mode, editor::EditorSubsystem::findSubsystem<TaskSubsystem>() ); // 선택: 없으면 이 스레드가 직렬로 임포트한다(계약)
    }

    bool StrandGroomImporter::isRawGroomPath( string_view path )
    {
        return AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.isImportSource( kImportFolder, path ) && AssetImportPipeline::isUnderSourceFolder( path, kImportFolder );
    }

    void StrandGroomImporter::importChangedSources( AssetSourceBatch& batch )
    {
        const vector<AssetSourceBatchEntry> listEntry = batch.collectSourceEntries( &isRawGroomPath );
        const StrandGroomSourceImporter     importer;
        AssetImportPipeline::importChangedSources( batch, listEntry, importer );
    }

    // DCC 머리카락은 캐릭터 모델과 함께 내보내므로 모델에 잇는다.
    SW_EDITOR_REGISTER( EditorImporterRegistration, StrandGroom, { "StrandGroom", 30 }, &appendGroomImport, "Model", StrandGroomImporter::kImportFolder, &StrandGroomImporter::importChangedSources );
} // namespace sw::editor
