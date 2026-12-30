#include "pch.h"

#include "Engine/Data/Asset/AssetIdentityProjectRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityScan.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Reference/AssetIdentityScanTestAccess.h"

SW_TEST_FILE_BEGIN( TestAssetIdentityProjectRules )

using namespace sw;

namespace
{
    struct AssetIdentityCasesTestUtil
    {
        /** @brief 사례 파일의 결함 이름(파이썬 `asset_guid.Issue.kind`)입니다. */
        static const utf8* getTypeName( AssetIdentityIssueType type )
        {
            switch ( type )
            {
                case AssetIdentityIssueType::DuplicateGUID:
                    return "duplicate";
                case AssetIdentityIssueType::MissingMeta:
                    return "missing-meta";
                case AssetIdentityIssueType::OrphanMeta:
                    return "orphan-meta";
                case AssetIdentityIssueType::InvalidMeta:
                    return "invalid-meta";
                case AssetIdentityIssueType::InvalidRedirect:
                    return "invalid-redirect";
                case AssetIdentityIssueType::Unreadable:
                    return "unreadable";
            }
            return "";
        }

        /** @brief 결함 하나를 견줄 글(`종류\t에셋 id\t다른 쪽`)로 바꿉니다. */
        static string makeIssueLine( string_view type, string_view assetID, string_view otherAssetID )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "%#\t%#\t%#", type, assetID, otherAssetID );
            return builder.toString();
        }
    };
} // namespace

/**
 * @brief [AssetIdentityProjectRulesTest] 공통 사례 파일(`AssetIdentityCases.json`)의 사례마다 파이썬 판정(`Scripts/Test/assets/test_asset_references.py`)과 같은 결함 · GUID 표를 낸다
 * @details 규칙은 프로젝트 정책(`Config/Dev/AssetIdentity.json`)이다. 두 판정이 갈리면 두 테스트 가운데 하나가 진다 — 사례는 한 파일에만 적는다.
 */
SW_TEST_CASE( AssetIdentityProjectRulesTest, SharedCasesMatchThePythonTool )
{
    SW_EXPECT_LOG( "AssetRedirect.IdentityRowInvalid" ); // 사례 redirect-table-identity-rows 의 틀린 줄
    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    AssetIdentityRules rules;
    SW_REQUIRE_TRUE( AssetIdentityProjectRules::load( projectRoot, rules ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( projectRoot.join( "Test/Unit/Engine/Data/Asset/AssetIdentityCases.json" ) ) );
    const JSONValue listCase = document.getRoot().get( "_listCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue           testCase = listCase.at( caseIndex );
        const string              caseName = testCase.get( "_name" ).asString();
        const JSONValue           files    = testCase.get( "_listFile" );
        vector<AssetIdentityFile> listFile;
        for ( size_t fileIndex = 0; fileIndex < files.size(); ++fileIndex )
        {
            listFile.push_back( AssetIdentityFile{ files.at( fileIndex ).get( "_assetID" ).asString(), files.at( fileIndex ).get( "_text" ).asString() } );
        }

        const AssetIdentityScan scan  = AssetIdentityScanTestAccess::create( listFile, rules );
        const AssetIndex        index = AssetIdentityScanTestAccess::makeIndex( scan );
        vector<string>             listActual;
        for ( const AssetIdentityIssue& issue : scan._listIssue )
        {
            listActual.push_back( AssetIdentityCasesTestUtil::makeIssueLine( AssetIdentityCasesTestUtil::getTypeName( issue._type ), issue._assetID, issue._otherAssetID ) );
        }
        const JSONValue issues = testCase.get( "_listIssue" );
        vector<string>  listExpected;
        for ( size_t issueIndex = 0; issueIndex < issues.size(); ++issueIndex )
        {
            const JSONValue issue = issues.at( issueIndex );
            listExpected.push_back( AssetIdentityCasesTestUtil::makeIssueLine( issue.get( "_type" ).asString(), issue.get( "_assetID" ).asString(), issue.get( "_otherAssetID" ).asString() ) );
        }
        VectorUtil::sort( listActual );
        VectorUtil::sort( listExpected );
        SW_EXPECT_TRUE_MSG( listActual == listExpected, caseName.c_str() );

        const JSONValue map = testCase.get( "_mapGUID" );
        SW_EXPECT_TRUE_MSG( index.getCount() == map.size(), caseName.c_str() );
        for ( const string& guidText : map.getMemberNames() )
        {
            const optional<AssetGUID> guid = AssetGUID::tryParse( guidText );
            SW_REQUIRE_TRUE( guid.has_value() );
            SW_EXPECT_TRUE_MSG( StringUtil::equals( index.findPath( *guid ).value_or( string{} ), map.get( guidText ).asString(), TextCase::IgnoreCase ), caseName.c_str() );
        }
    }
}

/** @brief [AssetIdentityProjectRulesTest] 규칙 파일이 없는 뿌리에서 읽으면 오류를 남기고 지며, 받은 규칙은 그대로다(반쯤 읽은 값 · 기본 규칙으로 바꾸지 않는다) */
SW_TEST_CASE( AssetIdentityProjectRulesTest, MissingFileLeavesTheRulesUntouched )
{
    AssetIdentityRules rules;
    rules._listSkipPattern = { "*.md" };
    SW_EXPECT_LOG( "AssetIdentityRules.ConfigMissing" );
    SW_EXPECT_FALSE( AssetIdentityProjectRules::load( test::TestRunner::makeScratchPath( "NoIdentityRules" ), rules ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), rules._listSkipPattern.size() );
    SW_EXPECT_EQUAL( string( "*.md" ), rules._listSkipPattern[0] );
}

SW_TEST_FILE_END()
