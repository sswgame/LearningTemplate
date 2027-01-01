// ShaderIncludeRecordTest — include 규칙이 읽은 헤더와 찾아봤지만 없던 앞자리 후보를 쿠킹 작업의 입력으로 적는다: 그 자리에 같은 이름의 헤더가 생기면 기록이 낡는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestShaderIncludeRecord )

using namespace sw;

namespace
{
    /** @brief 임시 도메인 아래 자기 · engine · common 역할의 `shaders` 폴더와 include 규칙입니다. 헤더 `x.hlsli` 는 common 에만 있다. */
    struct IncludeFixture
    {
        test::ScopedScratchDomain _domain;
        AbsolutePath              _ownShaders;
        AbsolutePath              _engineShaders;
        AbsolutePath              _commonShaders;

        /** @param baseFolder 임시 도메인 아래 세 도메인 폴더를 둘 자리입니다(저장소 경로 흉내). */
        explicit IncludeFixture( string_view baseFolder = {} )
            : _domain{}
            , _ownShaders{ _domain.getFolder().join( baseFolder ).join( "own/shaders" ) }
            , _engineShaders{ _domain.getFolder().join( baseFolder ).join( "engine/shaders" ) }
            , _commonShaders{ _domain.getFolder().join( baseFolder ).join( "common/shaders" ) }
        {
        }

        [[nodiscard]] bool create() const
        {
            return FileUtil::ensureFolderExists( _ownShaders ).has_value() && FileUtil::ensureFolderExists( _engineShaders ).has_value() && FileUtil::ensureFolderExists( _commonShaders ).has_value() &&
                   FileUtil::writeFile( _commonShaders.join( "x.hlsli" ), "float4 x() { return 1; }\n" ).has_value();
        }
        ShaderIncludeResolver makeResolver() const
        {
            return ShaderIncludeResolver{
                vector<ShaderIncludeResolver::RootDomain>{ ShaderIncludeResolver::RootDomain{ "engine", _engineShaders }, ShaderIncludeResolver::RootDomain{ "common", _commonShaders } }
            };
        }
        ShaderCompileInput makeInput() const { return ShaderCompileInput{
            _ownShaders.join( "a.hlsl" ), _ownShaders, vector<DiskPath>{ _ownShaders, _engineShaders, _commonShaders }
 }; }
    };
} // namespace

/**
 * @brief [ShaderIncludeRecordTest] 앞자리 후보 둘의 "없음" 과 연 헤더가 입력이다 — 후보가 생기거나 헤더가 바뀌면 낡고, 후보를 다시 없애면 새것이다
 */
SW_TEST_CASE( ShaderIncludeRecordTest, AbsentCandidateThatAppearsMakesTheRecordStale )
{
    const IncludeFixture fixture;
    SW_REQUIRE_TRUE( fixture.create() );
    const CookJobDesc desc = CookJobDesc::makeShader( 1, "vulkan", 0 );
    CookRecord        record;
    {
        CookJob       job{ desc };
        vector<uint8> bytes;
        SW_REQUIRE_TRUE( fixture.makeResolver().findInclude( fixture.makeInput(), "x.hlsli", bytes ).has_value() );
        SW_EXPECT_EQUAL( size_t( 3 ), job.getInputs().size() );
        record = CookRecord::make( job, 1 );
    }
    SW_EXPECT_TRUE( record.isFresh( desc ) );

    // engine 에 같은 이름이 생겼다 — 다음 컴파일은 그것을 연다(가림). 연 헤더는 그대로다.
    const AbsolutePath engineHeader = fixture._engineShaders.join( "x.hlsli" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( engineHeader, "float4 x() { return 2; }\n" ).has_value() );
    SW_EXPECT_FALSE( record.isFresh( desc ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( engineHeader ).has_value() );
    SW_EXPECT_TRUE( record.isFresh( desc ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._commonShaders.join( "x.hlsli" ), "float4 x() { return 3; }\n" ).has_value() );
    SW_EXPECT_FALSE( record.isFresh( desc ) );
}

/**
 * @brief [ShaderIncludeRecordTest] 묶음의 표(`ShaderIncludeCache`)로 읽어도 작업의 입력(없던 후보 둘 · 연 헤더)은 같고, 파일은 처음 읽은 바이트다
 * @details 변이: 표에서 읽을 때 입력을 적지 않으면 뒤 변형의 기록이 헤더를 잃어 헤더를 고쳐도 낡지 않는다.
 */
SW_TEST_CASE( ShaderIncludeRecordTest, CachedReadsRecordTheSameInputs )
{
    const IncludeFixture fixture;
    SW_REQUIRE_TRUE( fixture.create() );
    const CookJobDesc           desc = CookJobDesc::makeShader( 1, "vulkan", 0 );
    const ShaderIncludeResolver resolver{
        vector<ShaderIncludeResolver::RootDomain>{ ShaderIncludeResolver::RootDomain{ "engine", fixture._engineShaders }, ShaderIncludeResolver::RootDomain{ "common", fixture._commonShaders } },
        sw::make_shared<ShaderIncludeCache>()
    };
    vector<uint8>     firstBytes;
    vector<CookInput> listFirst;
    {
        CookJob job{ desc };
        SW_REQUIRE_TRUE( resolver.findInclude( fixture.makeInput(), "x.hlsli", firstBytes ).has_value() );
        listFirst = job.getInputs();
    }
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._commonShaders.join( "x.hlsli" ), "float4 x() { return 9; }\n" ).has_value() );
    CookJob       job{ desc };
    vector<uint8> secondBytes;
    SW_REQUIRE_TRUE( resolver.findInclude( fixture.makeInput(), "x.hlsli", secondBytes ).has_value() );
    SW_EXPECT_EQUAL( size_t( 3 ), listFirst.size() );
    SW_EXPECT_TRUE( job.getInputs() == listFirst );
    SW_EXPECT_TRUE( firstBytes == secondBytes );
}

/** @brief [ShaderIncludeRecordTest] 자기 폴더의 헤더가 include 루트의 같은 이름을 가리면 문제로 적는다 */
SW_TEST_CASE( ShaderIncludeRecordTest, ShadowedHeaderIsAProblem )
{
    const IncludeFixture fixture;
    SW_REQUIRE_TRUE( fixture.create() );
    vector<string> listProblem;
    SW_EXPECT_TRUE( fixture.makeResolver().validateNoShadowedHeaders( fixture._ownShaders, listProblem ) );
    SW_EXPECT_TRUE( listProblem.empty() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._ownShaders.join( "x.hlsli" ), "float4 x() { return 4; }\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._commonShaders.join( "y.h" ), "#define Y 1\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._ownShaders.join( "y.h" ), "#define Y 2\n" ).has_value() );
    SW_EXPECT_FALSE( fixture.makeResolver().validateNoShadowedHeaders( fixture._ownShaders, listProblem ) );
    SW_EXPECT_EQUAL( size_t( 2 ), listProblem.size() ); // 조각(`.hlsli`) · 선언 헤더(`.h`) 하나씩
}

/**
 * @brief [ShaderIncludeRecordTest] 저장소 경로에 `bin` 폴더가 있어도 가림을 문제로 적는다
 * @details 변이: 절대 경로 글에서 `/bin/` 을 찾아 헤더를 빼면 두 쪽 헤더가 모두 빠져 가림 검사가 통과한다.
 */
SW_TEST_CASE( ShaderIncludeRecordTest, ShadowedHeaderUnderBinFolderIsAProblem )
{
    const IncludeFixture fixture{ "bin/repo" };
    SW_REQUIRE_TRUE( fixture.create() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._ownShaders.join( "x.hlsli" ), "float4 x() { return 4; }\n" ).has_value() );
    vector<string> listProblem;
    SW_EXPECT_FALSE( fixture.makeResolver().validateNoShadowedHeaders( fixture._ownShaders, listProblem ) );
    SW_EXPECT_EQUAL( size_t( 1 ), listProblem.size() );
}

SW_TEST_FILE_END()
