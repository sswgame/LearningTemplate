// IESProfileTest — IES 광도 파일(IESNA LM-63) 읽기, 수평각 대칭 접기, 구운 표의 배치를 본다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Graphics/Lighting/IESProfile.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestIESProfile )

using namespace sw;

namespace
{
    /** @struct IESProfileTestAccess @brief `IESProfile` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct IESProfileTestAccess
    {
        static constexpr const utf8* kParse = "parse";
        static constexpr const utf8* kFindMaxCandela = "findMaxCandela";
        static constexpr const utf8* kSampleCandela = "sampleCandela";
        static constexpr const utf8* kBakeTable = "bakeTable";

        static expected<IESProfile> parse( string_view text ) { return test::ReflectedMethod<expected<IESProfile>( string_view )>::callStatic<IESProfile>( kParse, text ); }
        static float32              findMaxCandela( const IESProfile& self ) { return test::ReflectedMethod<float32()>::call( self, kFindMaxCandela ); }
        static float32              sampleCandela( const IESProfile& self, float32 verticalDegrees, float32 horizontalDegrees ) { return test::ReflectedMethod<float32( float32, float32 )>::call( self, kSampleCandela, verticalDegrees, horizontalDegrees ); }
        static void                 bakeTable( const IESProfile& self, vector<float32>& outListValue ) { test::ReflectedMethod<void( vector<float32>& )>::call( self, kBakeTable, outListValue ); }
    };

    /// @brief 사분면 대칭(수평 0° · 90°) 기구 — 수직 0° · 45° · 90°, 배율 2. 머리 줄 · 키워드 · 쉼표 구분을 함께 본다(LM-63-2002 꼴).
    constexpr string_view kQuadrantProfile = "IESNA:LM-63-2002\r\n"
                                             "[TEST] unit\r\n"
                                             "[MANUFAC] none\r\n"
                                             "TILT=NONE\r\n"
                                             "1 1000 2 3 2 1 2 0.1 0.1 0\r\n"
                                             "1.0 1 50\r\n"
                                             "0 45 90\r\n"
                                             "0, 90\r\n"
                                             "100 50 0\r\n"
                                             "100 25 0\r\n";
} // namespace

/** @brief [IESProfileTest] 머리 · 키워드를 건너뛰고 각 · 광도(칸델라 배율 곱)를 읽는다 */
SW_TEST_CASE( IESProfileTest, ParsesTypeCQuadrantProfile )
{
    const expected<IESProfile> profile = IESProfileTestAccess::parse( kQuadrantProfile );
    SW_REQUIRE_TRUE( profile.has_value() );
    SW_REQUIRE_EQUAL( size_t( 3 ), profile->_listVerticalAngle.size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), profile->_listHorizontalAngle.size() );
    SW_REQUIRE_EQUAL( size_t( 6 ), profile->_listCandela.size() );
    SW_EXPECT_NEAR( 200.0f, IESProfileTestAccess::findMaxCandela( *profile ), 0.0f );
    SW_EXPECT_NEAR( 100.0f, profile->_listCandela[1], 0.0f );
    SW_EXPECT_NEAR( 50.0f, profile->_listCandela[4], 0.0f ); // 수평 90° 줄의 수직 45°
}

/** @brief [IESProfileTest] 수평각은 마지막 각이 정한 대칭으로 접히고, 두 각 모두 선형 보간한다. 표 밖 수직각은 0 이다 */
SW_TEST_CASE( IESProfileTest, SamplingFoldsSymmetryAndInterpolates )
{
    const expected<IESProfile> profile = IESProfileTestAccess::parse( kQuadrantProfile );
    SW_REQUIRE_TRUE( profile.has_value() );
    SW_EXPECT_NEAR( 100.0f, IESProfileTestAccess::sampleCandela( *profile, 45.0f, 0.0f ), 1e-4f );
    SW_EXPECT_NEAR( 50.0f, IESProfileTestAccess::sampleCandela( *profile, 45.0f, 90.0f ), 1e-4f );
    SW_EXPECT_NEAR( 75.0f, IESProfileTestAccess::sampleCandela( *profile, 45.0f, 45.0f ), 1e-4f );
    // 사분면 대칭: 180° 는 0° 와, 270° 는 90° 와, 315° 는 45° 와 같다.
    SW_EXPECT_NEAR( IESProfileTestAccess::sampleCandela( *profile, 45.0f, 0.0f ), IESProfileTestAccess::sampleCandela( *profile, 45.0f, 180.0f ), 1e-4f );
    SW_EXPECT_NEAR( IESProfileTestAccess::sampleCandela( *profile, 45.0f, 90.0f ), IESProfileTestAccess::sampleCandela( *profile, 45.0f, 270.0f ), 1e-4f );
    SW_EXPECT_NEAR( IESProfileTestAccess::sampleCandela( *profile, 45.0f, 45.0f ), IESProfileTestAccess::sampleCandela( *profile, 45.0f, 315.0f ), 1e-4f );
    SW_EXPECT_NEAR( 150.0f, IESProfileTestAccess::sampleCandela( *profile, 22.5f, 0.0f ), 1e-4f ); // 수직 0° 200 과 45° 100 사이
    SW_EXPECT_NEAR( 0.0f, IESProfileTestAccess::sampleCandela( *profile, 120.0f, 0.0f ), 0.0f );   // 아래 반구만 잰 기구
}

/** @brief [IESProfileTest] 구운 표는 수직 × 수평 고정 크기이고 가장 큰 광도로 나눠 0 ~ 1 이다(수평 줄 차례) */
SW_TEST_CASE( IESProfileTest, BakedTableIsNormalizedRowsOfVerticalSamples )
{
    const expected<IESProfile> profile = IESProfileTestAccess::parse( kQuadrantProfile );
    SW_REQUIRE_TRUE( profile.has_value() );
    vector<float32> listValue;
    IESProfileTestAccess::bakeTable( *profile, listValue );
    SW_REQUIRE_EQUAL( static_cast<size_t>( IESProfile::kBakedVerticalCount ) * IESProfile::kBakedHorizontalCount, listValue.size() );
    SW_EXPECT_NEAR( 1.0f, listValue[0], 1e-6f );                                  // 수평 0° · 수직 0° — 가장 밝다
    SW_EXPECT_NEAR( 0.0f, listValue[IESProfile::kBakedVerticalCount - 1], 0.0f ); // 수직 180°
    for ( const float32 value : listValue )
    {
        SW_EXPECT_TRUE( 0.0f <= value && value <= 1.0f );
    }
    // 읽기가 같은 표를 미리 굽는다 — 프로브 버퍼는 float4 하나에 수직 칸 넷을 담는다(LightProbeElementBuilder::appendLightProfile).
    SW_REQUIRE_EQUAL( static_cast<size_t>( IESProfile::kBakedFloat4Count ) * 4u, profile->_listBakedValue.size() );
    SW_EXPECT_TRUE( profile->_listBakedValue == listValue );
    SW_EXPECT_EQUAL( shaderslot::kLightProfileVerticalCount, IESProfile::kBakedVerticalCount );
}

/** @brief [IESProfileTest] 90° ~ 270° 만 잰 좌우 대칭은 90° · 270° 평면에 비춰 읽는다(0° 는 180°, 30° 는 150°, 330° 는 210°). 절대 광도계(램프 광속 -1)도 받는다 */
SW_TEST_CASE( IESProfileTest, BilateralNinetyToTwoSeventyFolds )
{
    const expected<IESProfile> profile = IESProfileTestAccess::parse( "IESNA:LM-63-2019\nTILT=NONE\n1 -1 1 2 3 1 2 0 0 0\n1 1 10\n0 90\n90 180 270\n100 0\n80 0\n60 0\n" );
    SW_REQUIRE_TRUE( profile.has_value() );
    SW_EXPECT_NEAR( 80.0f, IESProfileTestAccess::sampleCandela( *profile, 0.0f, 0.0f ), 1e-4f );
    SW_EXPECT_NEAR( IESProfileTestAccess::sampleCandela( *profile, 0.0f, 150.0f ), IESProfileTestAccess::sampleCandela( *profile, 0.0f, 30.0f ), 1e-4f );
    SW_EXPECT_NEAR( IESProfileTestAccess::sampleCandela( *profile, 0.0f, 210.0f ), IESProfileTestAccess::sampleCandela( *profile, 0.0f, 330.0f ), 1e-4f );
    SW_EXPECT_NEAR( 100.0f, IESProfileTestAccess::sampleCandela( *profile, 0.0f, 90.0f ), 1e-4f );
}

/** @brief [IESProfileTest] TILT 파일 참조 · Type C 가 아닌 광도계 · 모자란 광도 · 내림차순 각은 실패한다. TILT=INCLUDE 의 기울기 표는 건너뛴다 */
SW_TEST_CASE( IESProfileTest, RejectsUnsupportedOrBrokenFiles )
{
    SW_EXPECT_FALSE( IESProfileTestAccess::parse( "IESNA:LM-63-2002\nTILT=lamp.tlt\n1 1000 1 1 1 1 2 0 0 0\n1 1 50\n0\n0\n100\n" ).has_value() );
    SW_EXPECT_FALSE( IESProfileTestAccess::parse( "TILT=NONE\n1 1000 1 1 1 2 2 0 0 0\n1 1 50\n0\n0\n100\n" ).has_value() );       // Type B
    SW_EXPECT_FALSE( IESProfileTestAccess::parse( "TILT=NONE\n1 1000 1 2 1 1 2 0 0 0\n1 1 50\n0 90\n0\n100\n" ).has_value() );    // 광도 하나 모자람
    SW_EXPECT_FALSE( IESProfileTestAccess::parse( "TILT=NONE\n1 1000 1 2 1 1 2 0 0 0\n1 1 50\n90 0\n0\n100 50\n" ).has_value() ); // 내림차순
    SW_EXPECT_FALSE( IESProfileTestAccess::parse( "no tilt line\n" ).has_value() );

    const expected<IESProfile> tilted = IESProfileTestAccess::parse( "TILT=INCLUDE\n1\n2\n0 90\n1 0.5\n1 1000 1 2 1 1 2 0 0 0\n1 1 50\n0 90\n0\n100 40\n" );
    SW_REQUIRE_TRUE( tilted.has_value() );
    SW_EXPECT_NEAR( 40.0f, IESProfileTestAccess::sampleCandela( *tilted, 90.0f, 123.0f ), 1e-4f ); // 수평각 하나 — 축 대칭
}

SW_TEST_FILE_END()
