// CookCodeDigestTest — 쿠킹 키에 들어가는 코드 지문은 빌드가 산출한 표에서 온다(nogpu).
#include "pch.h"

#include "Engine/Data/Content/CookCodeDigest.h"
#include "Engine/Data/Content/CookJob.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCookCodeDigest )

using namespace sw;

/**
 * @brief [CookCodeDigestTest] 모든 쿠커가 이름과 입력 목록의 지문을 갖고, 이름은 서로 다르다. 지문을 나눠 쓰는 쿠커(팩 고르기 · 게임 규칙 → 팩)만 지문이 같다
 * @details 변이: 열거자를 더하고 이름 표나 `Config/Build/CookCodeInputs.json` 에 올리지 않으면 이름이 비거나 지문이 0 이라 진다.
 */
SW_TEST_CASE( CookCodeDigestTest, EveryCookerHasItsOwnDigest )
{
    vector<string_view> listSeenName;
    vector<uint64> listSeenDigest;
    for ( uint32 index = 0; index < static_cast<uint32>( CookerID::Count ); ++index )
    {
        const CookerID    cooker = static_cast<CookerID>( index );
        const utf8* const pName  = CookCodeDigest::getName( cooker );
        const uint64      digest = CookCodeDigest::find( cooker );
        SW_EXPECT_TRUE_MSG( string_view( pName ).empty() == false, "an unnamed cooker id" );
        SW_EXPECT_TRUE_MSG( digest != 0, pName );
        for ( const string_view seen : listSeenName )
        {
            SW_EXPECT_TRUE_MSG( seen != string_view( pName ), pName );
        }
        listSeenName.push_back( pName );
        const bool bSharedDigest = cooker == CookerID::PackDependency || cooker == CookerID::PackGameRules;
        if ( bSharedDigest )
            continue;
        for ( const uint64 seen : listSeenDigest )
        {
            SW_EXPECT_TRUE_MSG( seen != digest, pName );
        }
        listSeenDigest.push_back( digest );
    }
    SW_EXPECT_EQUAL( CookCodeDigest::find( CookerID::Pack ), CookCodeDigest::find( CookerID::PackDependency ) );
    SW_EXPECT_EQUAL( CookCodeDigest::find( CookerID::Pack ), CookCodeDigest::find( CookerID::PackGameRules ) );
}

/** @brief [CookCodeDigestTest] 작업 값은 쿠커의 이름과 지문을 함께 싣고, 셰이더 작업은 받은 도구 지문을 싣는다 */
SW_TEST_CASE( CookCodeDigestTest, JobDescCarriesTheCookerDigest )
{
    const CookJobDesc scene = CookJobDesc::make( CookerID::Scene, 7 );
    SW_EXPECT_TRUE( scene.getCooker() == CookerID::Scene );
    SW_EXPECT_EQUAL( CookCodeDigest::find( CookerID::Scene ), scene.getCodeDigest() );
    SW_EXPECT_EQUAL( string( "Any" ), scene._target );
    SW_EXPECT_EQUAL( uint64( 7 ), scene._settingsHash );

    const CookJobDesc shader = CookJobDesc::makeShader( 42, "vulkan", 3 );
    SW_EXPECT_TRUE( shader.getCooker() == CookerID::Shader );
    SW_EXPECT_EQUAL( uint64( 42 ), shader.getCodeDigest() );
    SW_EXPECT_TRUE( CookJob::makeKeyDescription( scene, {} ).find( "cooker=Scene\n" ) != string::npos );
}

/**
 * @brief [CookCodeDigestTest] 셰이더 도구 버전은 vcpkg 설치 기록에서 온 `directx-dxc <판>; dawn <판>` 이다
 * @details 예전에는 DXC 판만 실어 Tint(dawn) 를 올려도 WGSL 셰이더 DDC · 쿠킹본이 낡지 않았다.
 */
SW_TEST_CASE( CookCodeDigestTest, ShaderCompilerVersionComesFromTheInstallRecord )
{
    const string version = CookCodeDigest::getShaderCompilerVersion();
    SW_EXPECT_TRUE( version.find( "directx-dxc " ) == 0 );
    const size_t dawnAt = version.find( "; dawn " );
    SW_REQUIRE_TRUE( dawnAt != string::npos );
    SW_EXPECT_TRUE( dawnAt > string_view( "directx-dxc " ).size() );
    SW_EXPECT_TRUE( version.size() > dawnAt + string_view( "; dawn " ).size() );
}

SW_TEST_FILE_END()
