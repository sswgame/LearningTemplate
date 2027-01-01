// CameraViewSelectionTest: 겹친 시점 규칙(경기 → 캐릭터 → 곳)을 접어 고를 수 있는 시점과 보일 시점을 정한다(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"
#include "Game/Framework/Runtime/Character/Camera/CameraViewRules.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCameraViewRules )

using namespace sw;

namespace
{
    struct CameraViewRulesTestUtil
    {
        static CatalogKey<CameraPresetDef> makeKey( const utf8* pID ) { return CatalogKey<CameraPresetDef>( hashed_string( pID ) ); }

        /** @brief 프리셋 @p pPreset(빈 글이면 없음)과 허용 목록 @p listID 를 적은 규칙입니다. */
        static CameraViewRules makeRules( const utf8* pPreset, const vector<const utf8*>& listID )
        {
            CameraViewRules rules;
            rules._preset = makeKey( pPreset );
            for ( const utf8* pID : listID )
            {
                rules._listAllowed.push_back( makeKey( pID ) );
            }
            return rules;
        }
    };
} // namespace

/** @brief [CameraViewSelectionTest] 규칙이 없으면 무엇이든 고를 수 있고 고른 것이 그대로 보인다 */
SW_TEST_CASE( CameraViewSelectionTest, NoRulesKeepTheSelection )
{
    CameraViewSelection views;
    views.apply( CameraViewRules{} );
    SW_EXPECT_FALSE( views.isRestricted() );
    SW_EXPECT_TRUE( views.isAllowed( hashed_string( "eye" ) ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "orbit" ), hashed_string( "eye" ) ) == hashed_string( "orbit" ) );
}

/** @brief [CameraViewSelectionTest] 목록은 그 안의 시점만 허용하고, 제한 중에 고른 것 → 평소에 고른 것 → 가리킨 것 → 목록의 첫 것 순으로 보인다 */
SW_TEST_CASE( CameraViewSelectionTest, AllowedListLimitsTheChoice )
{
    using Util = CameraViewRulesTestUtil;
    CameraViewSelection views;
    views.apply( Util::makeRules( "follow", { "eye", "follow", "orbit" } ) );
    SW_EXPECT_TRUE( views.isRestricted() );
    SW_EXPECT_FALSE( views.isFixed() );
    SW_EXPECT_TRUE( views.isAllowed( hashed_string( "orbit" ) ) );
    SW_EXPECT_FALSE( views.isAllowed( hashed_string( "top" ) ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "orbit" ), hashed_string( "eye" ) ) == hashed_string( "eye" ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "orbit" ), hashed_string{} ) == hashed_string( "orbit" ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "top" ), hashed_string{} ) == hashed_string( "follow" ) );

    views.clear();
    SW_EXPECT_FALSE( views.isRestricted() );
    views.apply( Util::makeRules( "", { "eye", "follow" } ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "top" ), hashed_string{} ) == hashed_string( "eye" ) );
}

/** @brief [CameraViewSelectionTest] 바깥(경기) 제한이 이긴다. 안쪽 목록은 겹치는 것만 남기고, 겹치는 것이 없거나 바깥이 막는 프리셋을 가리킨 규칙은 버린다 */
SW_TEST_CASE( CameraViewSelectionTest, OuterLimitWinsOverInnerRules )
{
    using Util = CameraViewRulesTestUtil;
    CameraViewSelection views;
    views.apply( Util::makeRules( "", { "eye", "follow" } ) );
    views.apply( Util::makeRules( "orbit", {} ) ); // 경기가 막은 시점을 가리키는 탈것
    SW_EXPECT_FALSE( views.isFixed() );
    views.apply( Util::makeRules( "", { "orbit", "top" } ) );
    SW_EXPECT_TRUE( views.isAllowed( hashed_string( "eye" ) ) );
    SW_EXPECT_FALSE( views.isAllowed( hashed_string( "orbit" ) ) );

    views.apply( Util::makeRules( "", { "orbit", "follow" } ) );
    SW_EXPECT_FALSE( views.isAllowed( hashed_string( "eye" ) ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "eye" ), hashed_string{} ) == hashed_string( "follow" ) );
}

/** @brief [CameraViewSelectionTest] 목록 없이 프리셋만 가리키면 그 시점으로 고정이고, 더 안쪽의 허용된 규칙이 이긴다 */
SW_TEST_CASE( CameraViewSelectionTest, PresetAloneFixesTheView )
{
    using Util = CameraViewRulesTestUtil;
    CameraViewSelection views;
    views.apply( Util::makeRules( "", { "eye", "follow" } ) );
    views.apply( Util::makeRules( "follow", {} ) );
    SW_EXPECT_TRUE( views.isFixed() );
    SW_EXPECT_FALSE( views.isAllowed( hashed_string( "eye" ) ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "eye" ), hashed_string( "eye" ) ) == hashed_string( "follow" ) );
    views.apply( Util::makeRules( "eye", {} ) );
    SW_EXPECT_TRUE( views.choose( hashed_string( "orbit" ), hashed_string{} ) == hashed_string( "eye" ) );
}

SW_TEST_FILE_END()
