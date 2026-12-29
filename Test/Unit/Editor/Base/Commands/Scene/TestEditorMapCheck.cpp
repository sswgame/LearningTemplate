// EditorMapCheckTest — 맵 검사 등록점: 등록된 검사의 결과가 검사 id 출처로 표에 남고, 다시 돌리면 그 검사의 결과만 바뀌며, 오브젝트 결과와 섞이지 않는다. 검사할 목록은 팩 전체에서 모은다.
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Editor/Base/Commands/Scene/EditorMapCheck.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorMapCheck )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorMapCheckTestAccess @brief `EditorMapCheck` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorMapCheckTestAccess
    {
        static constexpr const utf8* kCollectPackAssets = "collectPackAssets";
        static constexpr const utf8* kMakeSourceID = "makeSourceID";

        static vector<string> collectPackAssets( const vector<string>& listPackRoot ) { return test::ReflectedMethod<vector<string>( const vector<string>& )>::callStatic<EditorMapCheck>( kCollectPackAssets, listPackRoot ); }
        static uint64         makeSourceID( string_view registrationID ) { return test::ReflectedMethod<uint64( string_view )>::callStatic<EditorMapCheck>( kMakeSourceID, registrationID ); }
    };

    struct EditorMapCheckTestInternal
    {
        static constexpr const utf8* kCheckID = "zztest.mapcheck";

        static inline uint32 s_issueCount = 0;

        static void collectTestIssues( const GameObjectManager& /*manager*/, EditorMapCheckRegistration::Report& outReport )
        {
            for ( uint32 index = 0; index < s_issueCount; ++index )
            {
                outReport.add( LogLevel::Warning, "zztest/data.xml", "test issue" );
            }
        }

        static uint32 countIssues( GameObjectManager& manager )
        {
            vector<ValidationIssue> listIssue;
            manager.getSubsystem<SceneValidationIssuesSubsystem>().collectIssues( listIssue );
            uint32 count = 0;
            for ( const ValidationIssue& issue : listIssue )
            {
                count += issue._sourceID == EditorMapCheckTestAccess::makeSourceID( kCheckID ) ? 1u : 0u;
            }
            return count;
        }
    };
} // namespace

SW_TEST_CASE( EditorMapCheckTest, RegisteredCheckReplacesOnlyItsIssues )
{
    using Internal = EditorMapCheckTestInternal;
    GameObjectManager           manager;
    const EditorMapCheckRegistration registration{ { Internal::kCheckID, 1000000 }, &Internal::collectTestIssues };
    const Subscription subscription = NamedEntryRegistry<EditorMapCheckRegistration>::subscribeEntry( &registration );
    SW_REQUIRE_TRUE( subscription.isActive() );

    Internal::s_issueCount = 2;
    SW_EXPECT_TRUE( EditorMapCheck::runAll( manager ) >= 2u ); // 다른 등록된 검사의 결과가 함께 있을 수 있다
    SW_EXPECT_EQUAL( 2u, Internal::countIssues( manager ) );
    Internal::s_issueCount = 1;
    (void)EditorMapCheck::runAll( manager );
    SW_EXPECT_EQUAL( 1u, Internal::countIssues( manager ) );
    Internal::s_issueCount = 0;
    (void)EditorMapCheck::runAll( manager );
    SW_EXPECT_EQUAL( 0u, Internal::countIssues( manager ) );
}

SW_TEST_CASE( EditorMapCheckTest, CheckSourceIsNotAnObject )
{
    SW_EXPECT_TRUE( EditorMapCheck::isCheckSource( EditorMapCheckTestAccess::makeSourceID( "catalog.files" ) ) );
    SW_EXPECT_FALSE( EditorMapCheck::isCheckSource( 17u ) );
    SW_EXPECT_TRUE( EditorMapCheckTestAccess::makeSourceID( "catalog.files" ) != EditorMapCheckTestAccess::makeSourceID( "housing.partPrefabs" ) );
}

// 데이터 폴더 밖의 카탈로그(입력 · 애니메이션 폴더)도 모이고, 시나리오가 일부러 깨 둔 자동화 폴더의 파일은 빠진다.
SW_TEST_CASE( EditorMapCheckTest, PackAssetsComeFromEveryFolderButAutomation )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "input" );
    (void)domain.makeDiskFolder( "data" );
    (void)domain.makeDiskFolder( "automation" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "input/a.haptic.xml" ), "<HapticEffect/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data/b.xml" ), "<Data/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "automation/broken.shops.xml" ), "<ShopCatalog>" ).has_value() );

    const vector<string> listAsset = EditorMapCheckTestAccess::collectPackAssets( { test::ScopedScratchDomain::kDomain } );
    SW_EXPECT_EQUAL( size_t( 2 ), listAsset.size() );
    SW_EXPECT_TRUE( VectorUtil::contains( listAsset, string_view{ "testproject/input/a.haptic.xml" } ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listAsset, string_view{ "testproject/data/b.xml" } ) );
}

SW_TEST_FILE_END()
