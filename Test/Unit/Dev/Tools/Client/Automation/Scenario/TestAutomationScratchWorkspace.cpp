// AutomationScratchWorkspaceTest — 시나리오 사본의 정체성: 원본 GUID 글을 사본 GUID 로 바꾸는 규칙, 쓰기 문이 한 번 푼 지킬 폴더로 하는 판정(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"

#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutomationScratchWorkspace )

using namespace sw;

namespace
{
    /** @struct AutomationScratchWorkspaceTestAccess @brief `AutomationScratchWorkspace` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationScratchWorkspaceTestAccess
    {
        static constexpr const utf8* kRebaseIdentities = "rebaseIdentities";

        static string rebaseIdentities( string_view text, const unordered_map<AssetGUID, AssetGUID>& mapGUID ) { return test::ReflectedMethod<string( string_view, const unordered_map<AssetGUID, AssetGUID>& )>::callStatic<AutomationScratchWorkspace>( kRebaseIdentities, text, mapGUID ); }
    };
} // namespace

/** @brief [AutomationScratchWorkspaceTest] `.meta` · 참조 글의 GUID 만 바꾼다 — 사본 밖 에셋의 GUID, 더 긴 낱말 속의 16진, 경로 글은 그대로다 */
SW_TEST_CASE( AutomationScratchWorkspaceTest, OnlyKnownGUIDTextsAreRebased )
{
    const AssetGUID                     original = *AssetGUID::tryParse( "0123456789abcdef0123456789abcdef" );
    const AssetGUID                     copy     = *AssetGUID::tryParse( "fedcba9876543210fedcba9876543210" );
    unordered_map<AssetGUID, AssetGUID> mapGUID;
    mapGUID.emplace( original, copy );
    SW_EXPECT_EQUAL( string( "<AssetMeta _guid=\"fedcba9876543210fedcba9876543210\"/><S _prefab=\"guid:fedcba9876543210fedcba9876543210\" _base=\"guid:fedcba9876543210fedcba9876543210#a\"/>" ),
                     AutomationScratchWorkspaceTestAccess::rebaseIdentities( "<AssetMeta _guid=\"0123456789abcdef0123456789abcdef\"/><S _prefab=\"guid:0123456789abcdef0123456789abcdef\" _base=\"guid:0123456789abcdef0123456789abcdef#a\"/>", mapGUID ) );
    const string_view kept = "<S _a=\"guid:00000000000000000000000000000001\" _b=\"x0123456789abcdef0123456789abcdef\" _c=\"game/x/0123456789abcdef.xml\"/>";
    SW_EXPECT_EQUAL( string( kept ), AutomationScratchWorkspaceTestAccess::rebaseIdentities( kept, mapGUID ) );
    SW_EXPECT_EQUAL( string( "fedcba9876543210fedcba9876543210" ), AutomationScratchWorkspaceTestAccess::rebaseIdentities( "0123456789abcdef0123456789abcdef", mapGUID ) ); // 글의 처음 · 끝
}

/**
 * @brief [AutomationWriteGuardTest] 문을 세울 때 한 번 푼 지킬 폴더로 판정한다 — 추적 폴더 · 콘텐츠 뿌리(그 안의 원본 · 개발 전용 포함)는 막고, 허용 목록 · 뿌리 밖은 연다. 지킬 원본이 없으면 막지 않는다
 * @details 판정(`evaluate`)은 폴더를 다시 풀지 않는다. 쓰기마다 지킬 폴더를 열어 실제 자리를 읽던 것을 문을 세울 때 한 번으로 옮긴 자리다.
 */
SW_TEST_CASE( AutomationWriteGuardTest, ResolvedOnceGuardRefusesTrackedFoldersAndOpensTheRest )
{
    const AbsolutePath project = test::TestRunner::makeScratchPath( "writeguardproject" );
    const AbsolutePath content = project.join( "assets" ); // 콘텐츠 뿌리 자리 — 이름은 뿌리 표와 겹치지 않게 둔다
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( content ).has_value() );
    SW_REQUIRE_TRUE( FileWriteTarget::open( content.join( "common/asset.xml" ) ).has_value() ); // 게이트가 없으면 열린다 — 아래 거절은 지킬 폴더 판정이다
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( project.join( "Config/Editor" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( project.join( "docs" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( project.join( "output" ) ).has_value() );

    const AutomationWriteGuard guard     = AutomationWriteGuard::resolve( project, content );
    const auto                 isAllowed = []( const AutomationWriteGuard& rules, const AbsolutePath& path )
    {
        const expected<FileWriteTarget> target = FileWriteTarget::open( path );
        return target.has_value() && rules.evaluate( *target ).has_value();
    };
    SW_EXPECT_TRUE( isAllowed( guard, project.join( "output/report.txt" ) ) );
    SW_EXPECT_TRUE( isAllowed( guard, project.join( "Config/Editor/layout.json" ) ) );
    SW_EXPECT_FALSE( isAllowed( guard, project.join( "Config/Game/game.json" ) ) );
    SW_EXPECT_FALSE( isAllowed( guard, project.join( "docs/next.md" ) ) );
    SW_EXPECT_FALSE( isAllowed( guard, content.join( "common/asset.xml" ) ) );
    // 원본 · 개발 전용도 같은 콘텐츠 뿌리의 도메인 폴더 안이라 함께 막힌다
    SW_EXPECT_FALSE( isAllowed( guard, content.join( "common/raw/source.xml" ) ) );
    SW_EXPECT_FALSE( isAllowed( guard, content.join( "common/dev/fixture.xml" ) ) );

    // 지킬 원본이 없는 구성(패키지 - 팩만)에는 막을 것이 없다
    const AutomationWriteGuard packGuard = AutomationWriteGuard::resolve( project, project.join( "nocontent" ) );
    SW_EXPECT_TRUE( isAllowed( packGuard, project.join( "docs/next.md" ) ) );
}

SW_TEST_FILE_END()
