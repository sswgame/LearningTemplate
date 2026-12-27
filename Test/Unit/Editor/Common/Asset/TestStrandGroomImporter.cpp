// StrandGroomImporter — 테스트가 메모리에 쓴 Alembic 을 임포트해 변환 · 좌표계 · 다시 나누기 · 거절을 본다(파일 · GPU 없음).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/Asset/StrandGroomImporter.h"

#include "Engine/Rendering/Visual/StrandGroomAsset.h"

#include "Framework/TestCaseRegistration.h"

#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>
#include <sstream>

SW_TEST_FILE_BEGIN( TestStrandGroomImporter )
using namespace sw;
using namespace sw::editor;

namespace
{
    struct StrandGroomImporterTestUtil
    {
        /** @brief (0, 1, 0) 만큼 옮긴 변환 아래에 곡선을 둔 Alembic 바이트입니다. 목록이 비면 변환만 있다. */
        static vector<uint8> makeArchive( const vector<Alembic::Abc::V3f>& listPoint, const vector<int32>& listVertexCount )
        {
            std::ostringstream stream{ std::ios::out | std::ios::binary };
            {
                Alembic::Abc::OArchive       archive( Alembic::AbcCoreOgawa::WriteArchive()( &stream, Alembic::AbcCoreAbstract::MetaData() ), Alembic::Abc::kWrapExisting );
                Alembic::AbcGeom::OXform     transform( archive.getTop(), "head" );
                Alembic::AbcGeom::XformSample transformSample;
                Alembic::Abc::M44d           matrix;
                matrix.setTranslation( Alembic::Abc::V3d( 0.0, 1.0, 0.0 ) );
                transformSample.setMatrix( matrix );
                transform.getSchema().set( transformSample );

                if ( listVertexCount.empty() == false )
                {
                    Alembic::AbcGeom::OCurves                    curves( transform, "hair" );
                    const Alembic::AbcGeom::OCurvesSchema::Sample curveSample( Alembic::Abc::P3fArraySample( listPoint.data(), listPoint.size() ),
                                                                               Alembic::Abc::Int32ArraySample( listVertexCount.data(), listVertexCount.size() ), Alembic::AbcGeom::kLinear );
                    curves.getSchema().set( curveSample );
                }
            } // 아카이브가 사라질 때 머리를 마저 쓴다
            const std::string text = stream.str();
            return vector<uint8>( text.begin(), text.end() );
        }
    };
} // namespace

SW_TEST_CASE( StrandGroomImporterTest, AppliesTransformMirrorsXAndResamples )
{
    // 정점 셋짜리 곡선과, 길이 2 의 정점 둘짜리 곡선(가운데 점이 생긴다).
    const vector<uint8> bytes = StrandGroomImporterTestUtil::makeArchive( { { 1.0f, 0.0f, 2.0f }, { 1.0f, 1.0f, 2.0f }, { 1.0f, 3.0f, 2.0f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 2.0f } }, { 3, 2 } );

    StrandGroomAsset groom;
    SW_REQUIRE_TRUE( StrandGroomImporter::readGroom( bytes, "test", groom ) );
    SW_EXPECT_EQUAL( groom._pointCount, 3u );
    SW_REQUIRE_EQUAL( groom.getStrandCount(), 2u );
    SW_EXPECT_TRUE( groom.isValid() );

    const float3 arrExpected[] = { { -1.0f, 1.0f, 2.0f }, { -1.0f, 2.0f, 2.0f }, { -1.0f, 4.0f, 2.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 1.0f }, { 0.0f, 1.0f, 2.0f } };
    for ( size_t pointIndex = 0; pointIndex < SW_COUNT_OF( arrExpected ); ++pointIndex )
    {
        SW_EXPECT_NEAR( float3::getDistance( groom._listPoint[pointIndex], arrExpected[pointIndex] ), 0.0f, 1e-5f );
    }
}

SW_TEST_CASE( StrandGroomImporterTest, RefusesBrokenSourcesAndKeepsTheOldGroom )
{
    SW_EXPECT_LOG( "StrandGroomImporter.AlembicFailed" );
    SW_EXPECT_LOG( "StrandGroomImporter.StrandCount" );
    SW_EXPECT_LOG( "StrandGroomImporter.StrandLength" );
    SW_EXPECT_LOG( "StrandGroomImporter.CurveCountMismatch" );

    StrandGroomAsset groom;
    groom._pointCount = 2;
    groom._listPoint  = { float3::Zero, float3::Up };

    const vector<uint8> garbage( 64, uint8{ 7 } );
    SW_EXPECT_FALSE( StrandGroomImporter::readGroom( garbage, "garbage", groom ) );
    const vector<uint8> noCurve = StrandGroomImporterTestUtil::makeArchive( {}, {} );
    SW_EXPECT_FALSE( StrandGroomImporter::readGroom( noCurve, "no curve", groom ) );
    const vector<uint8> zeroLength = StrandGroomImporterTestUtil::makeArchive( { { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f } }, { 2 } );
    SW_EXPECT_FALSE( StrandGroomImporter::readGroom( zeroLength, "zero length", groom ) );
    const vector<uint8> countMismatch = StrandGroomImporterTestUtil::makeArchive( { { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } }, { 3 } );
    SW_EXPECT_FALSE( StrandGroomImporter::readGroom( countMismatch, "count mismatch", groom ) );
    SW_EXPECT_EQUAL( groom._listPoint.size(), size_t{ 2 } );
}

SW_TEST_FILE_END()
