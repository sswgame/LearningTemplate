#include "pch.h"

#define SW_TEST_INTERNAL // 형식 왕복 도우미(`FormatRoundTripTestUtil`)가 엔진 서비스(`TypeRegistry`)를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"

namespace sw
{
    /** @brief 이 테스트가 쓰는 가짜 종류의 설정입니다. 값 형식 셋(글 · 수 · 배열)이 원문을 거쳐 그대로 오는지 본다. */
    REFLECT()
    struct ProviderFileTestSettings
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        int32 _retry{ 0 };
        PROPERTY( Name = "scopes" )
        vector<string> _listScope{};
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestOnlineProviderFile )

// OnlineProviderFileTest — 키트 제공자 설정 파일(`{ "providers": [ … ] }`) 읽기: 파일 없음 = 제공자 없음, 신뢰 PEM 만 정함 거절,
// 항목을 적은 순서대로 읽기, 못 읽는 파일 · JSON 아님 · 배열 없음 · 객체 아닌 항목 · 항목 읽기 실패 거절. 케이스 폴더에 작은 파일을 쓴다(nogpu).

namespace
{
    struct FakeProviderConfig
    {
        sw::string                   _type;
        sw::ProviderFileTestSettings _settings;
    };

    sw::expected<void> readFakeEntry( const sw::OnlineProviderEntry& entry, FakeProviderConfig& outConfig )
    {
        const sw::PropertyReadResult<sw::ProviderFileTestSettings> read = entry.readSettings<sw::ProviderFileTestSettings>( "fake provider" );
        if ( read._bValid == false )
            return sw::unexpected( sw::Error{ sw::Error::Type::InvalidArgument, "entry needs a 'name' string" } );
        outConfig._type     = entry._type;
        outConfig._settings = read._value;
        return {};
    }

    /** @brief 실패의 문장과 대상을 이은 글입니다(성공이면 빈 글). */
    sw::string describe( const sw::expected<void>& result )
    {
        if ( result.has_value() )
            return sw::string{};
        sw::StringBuilder<sw::constant::buffer::kMax512> text;
        text.appendFormat( "%#", result.error() );
        return text.toString();
    }

    /** @brief 케이스 폴더에 @p text 를 담은 파일을 쓰고 그 절대 경로를 돌려줍니다. */
    sw::optional<sw::AbsolutePath> writeScratch( sw::string_view fileName, sw::string_view text )
    {
        const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( fileName );
        SW_EXPECT_TRUE( sw::FileUtil::writeFile( path, text ).has_value() );
        return path;
    }

    sw::expected<void> readProviders( const sw::optional<sw::AbsolutePath>& providersFile, const sw::optional<sw::AbsolutePath>& trustFile,
                                      sw::vector<FakeProviderConfig>& outList )
    {
        return sw::OnlineProviderFile::read<FakeProviderConfig>( providersFile, trustFile, "pushProvidersFile", "pushTrustFile", &readFakeEntry, outList );
    }
} // namespace

/**
 * @brief [OnlineProviderFileTest] 두 파일을 모두 정하지 않으면 제공자 없음으로 통과하고 앞서 담긴 목록은 비운다. 신뢰 글도 빈 글이다
 */
SW_TEST_CASE( OnlineProviderFileTest, NoFilesMeansNoProviders )
{
    sw::vector<FakeProviderConfig> listConfig( 2 );
    SW_REQUIRE_TRUE( readProviders( sw::nullopt, sw::nullopt, listConfig ) );
    SW_EXPECT_TRUE( listConfig.empty() );
    SW_EXPECT_TRUE( sw::OnlineProviderFile::getTrustText( sw::nullopt ).empty() );
}

/**
 * @brief [OnlineProviderFileTest] 신뢰 PEM 만 정하고 제공자 파일을 정하지 않으면 두 옵션 이름을 적은 오류로 거절한다
 */
SW_TEST_CASE( OnlineProviderFileTest, TrustWithoutProvidersIsRejected )
{
    const sw::optional<sw::AbsolutePath> trustFile = writeScratch( "trust.pem", "pem" );
    SW_REQUIRE_TRUE( trustFile.has_value() );
    sw::vector<FakeProviderConfig> listConfig;
    const sw::expected<void>       result = readProviders( sw::nullopt, trustFile, listConfig );
    SW_REQUIRE_FALSE( result.has_value() );
    SW_EXPECT_TRUE( result.error().detail() == "pushTrustFile without pushProvidersFile" );
    SW_EXPECT_TRUE( listConfig.empty() );
}

/**
 * @brief [OnlineProviderFileTest] 항목을 적은 순서대로 읽고, 신뢰 글은 정한 PEM 경로 그대로다
 */
SW_TEST_CASE( OnlineProviderFileTest, ReadsEveryEntryInOrder )
{
    const sw::optional<sw::AbsolutePath> providersFile = writeScratch( "providers.json", R"({ "providers": [ { "type": "k", "name": "apns", "retry": 3, "scopes": [ "a", "b" ] }, { "name": "fcm" } ] })" );
    const sw::optional<sw::AbsolutePath> trustFile     = writeScratch( "trust.pem", "pem" );
    SW_REQUIRE_TRUE( providersFile.has_value() );
    SW_REQUIRE_TRUE( trustFile.has_value() );
    sw::vector<FakeProviderConfig> listConfig;
    SW_REQUIRE_TRUE( readProviders( providersFile, trustFile, listConfig ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listConfig.size() );
    SW_EXPECT_EQUAL( sw::string( "k" ), listConfig[0]._type );
    SW_EXPECT_EQUAL( sw::string( "apns" ), listConfig[0]._settings._name );
    SW_EXPECT_EQUAL( 3, listConfig[0]._settings._retry );
    SW_REQUIRE_EQUAL( size_t( 2 ), listConfig[0]._settings._listScope.size() );
    SW_EXPECT_EQUAL( sw::string( "b" ), listConfig[0]._settings._listScope[1] );
    SW_EXPECT_TRUE( listConfig[1]._type.empty() );
    SW_EXPECT_EQUAL( sw::string( "fcm" ), listConfig[1]._settings._name );
    SW_EXPECT_EQUAL( trustFile->str(), sw::string( sw::OnlineProviderFile::getTrustText( trustFile ) ) );

    // 빈 배열은 제공자 없음이다
    const sw::optional<sw::AbsolutePath> emptyFile = writeScratch( "empty.json", R"({ "providers": [] })" );
    SW_REQUIRE_TRUE( emptyFile.has_value() );
    SW_REQUIRE_TRUE( readProviders( emptyFile, sw::nullopt, listConfig ) );
    SW_EXPECT_TRUE( listConfig.empty() );
}

/**
 * @brief [OnlineProviderFileTest] JSON 아님 · `providers` 배열 없음 · 객체 아닌 항목 · 모르는 뿌리 키는 제공자 옵션 이름을 적은 오류이고, 항목 읽기의 오류는 그대로 올라온다
 */
SW_TEST_CASE( OnlineProviderFileTest, RejectsMalformedFiles )
{
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_LOG( "JSONFields.ExpectedObject" );
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    struct Case
    {
        const utf8* _pFileName;
        const utf8* _pText;
        const utf8* _pErrorPart;
    };
    const Case arrCase[] = {
        {   "notjson.json",                                "{ providers", "'providers' array of objects"},
        {   "noarray.json",                     R"({ "providers": {} })", "'providers' array of objects"},
        { "notobject.json", R"({ "providers": [ { "name": "a" }, 3 ] })", "'providers' array of objects"},
        {"unknownkey.json",          R"({ "providers": [], "typo": 1 })", "'providers' array of objects"},
        {    "noname.json",    R"({ "providers": [ { "type": "x" } ] })", "entry needs a 'name' string"},
        { "textretry.json", R"({ "providers": [ { "name": "a", "retry": "x" } ] })", "entry needs a 'name' string"},
    };
    for ( const Case& testCase : arrCase )
    {
        const sw::optional<sw::AbsolutePath> providersFile = writeScratch( testCase._pFileName, testCase._pText );
        SW_REQUIRE_TRUE( providersFile.has_value() );
        sw::vector<FakeProviderConfig> listConfig;
        const sw::string               error = describe( readProviders( providersFile, sw::nullopt, listConfig ) );
        SW_EXPECT_FALSE( error.empty() );
        SW_EXPECT_TRUE_MSG( error.find( testCase._pErrorPart ) != sw::string::npos, testCase._pFileName );
    }
}

/**
 * @brief [OnlineProviderFileTest] 정한 제공자 파일이 없으면 옵션 이름과 경로를 적은 오류로 거절한다(파일 읽기가 `File.NotFound` 를 남긴다)
 */
SW_TEST_CASE( OnlineProviderFileTest, MissingProvidersFileIsRejected )
{
    SW_EXPECT_LOG( "File.NotFound" );

    const sw::optional<sw::AbsolutePath> providersFile = sw::AbsolutePath::tryMake( sw::test::TestRunner::makeScratchPath( "absent.json" ).str() );
    SW_REQUIRE_TRUE( providersFile.has_value() );
    sw::vector<FakeProviderConfig> listConfig;
    const sw::string               error = describe( readProviders( providersFile, sw::nullopt, listConfig ) );
    SW_EXPECT_TRUE( error.find( "cannot read the providers file: pushProvidersFile" ) != sw::string::npos );
}

/**
 * @brief [OnlineProviderFileTest] 개발 제공자 종류(`validateTypeOnly`)는 `type` 하나뿐인 항목만 받는다. 다른 키(설정으로 흘려 넣는 값)가 있으면 종류 이름을 적은 오류다
 */
SW_TEST_CASE( OnlineProviderFileTest, TypeOnlyEntryRejectsExtraKeys )
{
    const auto [typeOnly, bTypeOnlyRead] = sw::JSONFields::readText<sw::OnlineProviderEntry>( R"({ "type": "fake" })", "entry" );
    SW_REQUIRE_TRUE( bTypeOnlyRead );
    SW_EXPECT_TRUE( sw::OnlineProviderFile::validateTypeOnly( typeOnly ).has_value() );

    const auto [withExtra, bWithExtraRead] = sw::JSONFields::readText<sw::OnlineProviderEntry>( R"({ "type": "fake", "secret": null })", "entry" );
    SW_REQUIRE_TRUE( bWithExtraRead );
    const sw::string error = describe( sw::OnlineProviderFile::validateTypeOnly( withExtra ) );
    SW_EXPECT_TRUE( error.find( "takes no keys besides 'type'" ) != sw::string::npos );
    SW_EXPECT_TRUE( error.find( "fake" ) != sw::string::npos );
}

/** @brief [OnlineProviderFileTest] 제공자 파일의 종류별 키(글 · 수 · 배열 · 객체 · null)는 원문을 거쳐 읽고 쓰고 다시 읽어도 같다 */
SW_TEST_CASE( OnlineProviderFileTest, ProvidersSurviveRewrite )
{
    sw::FormatRoundTripTestUtil::expectJSONSurvivesRewrite( "sw::OnlineProviderFileContent", R"({ "providers": [ { "type": "k", "name": "apns", "retry": 3, "scopes": [ "a", "b" ], "options": { "sandbox": true }, "none": null } ] })" );
}

SW_TEST_FILE_END()

#include "TestOnlineProviderFile.cpp.gen.inl"
