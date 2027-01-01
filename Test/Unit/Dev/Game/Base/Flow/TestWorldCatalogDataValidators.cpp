// WorldCatalogDataValidatorsTest — 쿠킹의 월드 파일 검사: 맵 씬을 읽어 없는 씬 · 입구 오브젝트 · 전환의 시퀀스와 스트리밍 셀에 든 입구를 오류로 막는다(nogpu, 임시 콘텐츠 도메인).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Dev/Tools/Cook/Interface/CookDataValidator.h"

#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestWorldCatalogDataValidators )

using namespace sw;

namespace
{
    /** @brief 이름 @p name 의 쿠킹 검사입니다. 올라오지 않았으면 nullptr 입니다. */
    const CookDataValidator* findValidator( string_view name )
    {
        for ( const CookDataValidator* const pValidator : CookDataValidator::getEntries().getItems() )
        {
            if ( name == pValidator->_pName )
                return pValidator;
        }
        return nullptr;
    }

    /** @brief 맵 @p pMapFile 과 입구 오브젝트 @p pObject 를 적은 월드 파일을 @p pFile 에 써 검사합니다. 같은 경로는 공유 캐시가 앞 판을 줄 수 있어 케이스마다 다른 이름을 쓴다. */
    bool validateWorld( const CookDataValidator& validator, const test::ScopedScratchDomain& domain, const utf8* pFile, const utf8* pMapFile, const utf8* pObject )
    {
        const string text = StringBuilder<constant::buffer::kMax512>{}.appendFormat( R"(<Worlds><World id="mine" map="%#" entry="SceneSwitch"><Entrance name="gate" object="%#"/></World></Worlds>)",
                                                                                     test::ScopedScratchDomain::makeID( pMapFile ).str(), pObject )
                                .toString();
        const bool   bWritten = FileUtil::writeFile( domain.makeDiskPath( pFile ), text ).has_value();
        SW_EXPECT_TRUE( bWritten );
        return validator._pValidate( test::ScopedScratchDomain::makeID( pFile ).view() );
    }
} // namespace

/** @brief [WorldCatalogDataValidatorsTest] 맵 씬과 입구 오브젝트가 있는 월드는 지나고, 없는 씬 · 없는 입구 오브젝트는 쿠킹 오류다 */
SW_TEST_CASE( WorldCatalogDataValidatorsTest, MissingSceneAndEntranceStopTheCook )
{
    const CookDataValidator* const pValidator = findValidator( "Worlds" );
    SW_REQUIRE_NOT_NULL( pValidator );
    SW_EXPECT_EQUAL( string_view( ".worlds.xml" ), pValidator->_extension );
    const test::ScopedScratchDomain domain;
    const string                    sceneText = test::SceneXMLTestUtil::makeGameObjectsXML( "Mine", { R"(<node id="1" name="Gate"><GameObject _schemaVersion="0" _name="Gate" _bActive="true"/></node>)" } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mine.scene.xml" ), sceneText ).has_value() );

    SW_EXPECT_TRUE( validateWorld( *pValidator, domain, "good.worlds.xml", "mine.scene.xml", "Gate" ) );
    SW_EXPECT_LOG( "WorldDef.ObjectMissing" );
    SW_EXPECT_FALSE( validateWorld( *pValidator, domain, "roof.worlds.xml", "mine.scene.xml", "Roof" ) );
    SW_EXPECT_LOG( "SceneEntryDef.MapMissing" );
    SW_EXPECT_FALSE( validateWorld( *pValidator, domain, "gone.worlds.xml", "gone.scene.xml", "Gate" ) );
}

/**
 * @brief [WorldCatalogDataValidatorsTest] 스트리밍하는 씬의 입구 오브젝트는 셀에 들지 않아야 한다 — 늘 올라 있다고 적은 것만 지난다
 * @details 결함: 나누기 전의 문서만 봐서 셀에 든 입구가 쿠킹을 지났고, 도착했을 때 그 셀이 아직 오르지 않아 플레이어가 입구에 서지 못했다.
 */
SW_TEST_CASE( WorldCatalogDataValidatorsTest, EntranceInAStreamingCellStopsTheCook )
{
    const CookDataValidator* const pValidator = findValidator( "Worlds" );
    SW_REQUIRE_NOT_NULL( pValidator );
    const test::ScopedScratchDomain domain;
    test::SceneSettingsFixture      settings;
    settings._bStreaming                   = true;
    settings._maxCellLoadsPerFrame         = 8;
    settings._addToWorldBudgetMicroseconds = 2000;
    settings._cellSize                     = 10;
    settings._loadingRadius                = 10;
    const auto writeMap                    = [&]( const utf8* pFile, string_view alwaysLoaded )
    {
        const string node = StringBuilder<constant::buffer::kMax512>{}.appendFormat( R"(<node id="1" name="Gate"><GameObject _schemaVersion="0" _name="Gate" _bActive="true" %#><_listComponent><SceneComponent _localID="1" _localPosition="50,0,0" /></_listComponent></GameObject></node>)",
                                                                                     alwaysLoaded )
                                .toString();
        return FileUtil::writeFile( domain.makeDiskPath( pFile ), test::SceneXMLTestUtil::makeGameObjectsXML( "Field", { node }, settings ) ).has_value();
    };
    SW_REQUIRE_TRUE( writeMap( "fieldcell.scene.xml", {} ) );
    SW_REQUIRE_TRUE( writeMap( "fieldkept.scene.xml", R"(_bAlwaysLoaded="true")" ) );

    SW_EXPECT_TRUE( validateWorld( *pValidator, domain, "fieldkept.worlds.xml", "fieldkept.scene.xml", "Gate" ) );
    SW_EXPECT_LOG( "WorldDef.ObjectInStreamingCell" );
    SW_EXPECT_FALSE( validateWorld( *pValidator, domain, "fieldcell.worlds.xml", "fieldcell.scene.xml", "Gate" ) );
}

/** @brief [WorldCatalogDataValidatorsTest] 전환의 시퀀스는 트는 쪽(나가기는 떠나는 월드, 도착은 도착 월드)의 씬에 있어야 한다 */
SW_TEST_CASE( WorldCatalogDataValidatorsTest, MissingTransitionSequenceStopsTheCook )
{
    const CookDataValidator* const pValidator = findValidator( "Worlds" );
    SW_REQUIRE_NOT_NULL( pValidator );
    const test::ScopedScratchDomain domain;
    const auto                      writeMap = [&domain]( const utf8* pFile, const utf8* pObject )
    {
        const string node = StringBuilder<constant::buffer::kMax256>{}.appendFormat( R"(<node id="1" name="%#"><GameObject _schemaVersion="0" _name="%#" _bActive="true"/></node>)", pObject, pObject ).toString();
        return FileUtil::writeFile( domain.makeDiskPath( pFile ), test::SceneXMLTestUtil::makeGameObjectsXML( "Map", { node } ) ).has_value();
    };
    SW_REQUIRE_TRUE( writeMap( "leave.scene.xml", "Door" ) );
    SW_REQUIRE_TRUE( writeMap( "arrive.scene.xml", "View" ) );
    const auto validate = [&]( const utf8* pFile, const utf8* pExit, const utf8* pArrive )
    {
        const string text = StringBuilder<constant::buffer::kMax1024>{}.appendFormat( R"(<Worlds><World id="town" map="%#" entry="SceneSwitch"/><World id="mine" map="%#" entry="SceneSwitch"/><Transition id="down" from="town" to="mine"><Exit sequence="%#"/><Arrive sequence="%#"/></Transition></Worlds>)",
                                                                                       test::ScopedScratchDomain::makeID( "leave.scene.xml" ).str(), test::ScopedScratchDomain::makeID( "arrive.scene.xml" ).str(), pExit, pArrive )
                                .toString();
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFile ), text ).has_value() );
        return pValidator->_pValidate( test::ScopedScratchDomain::makeID( pFile ).view() );
    };
    SW_EXPECT_TRUE( validate( "sequence.worlds.xml", "Door", "View" ) );
    SW_EXPECT_LOG( "WorldDef.ObjectMissing" );
    SW_EXPECT_FALSE( validate( "exitgone.worlds.xml", "View", "View" ) ); // 도착 월드에만 있다
    SW_EXPECT_LOG( "WorldDef.ObjectMissing" );
    SW_EXPECT_FALSE( validate( "arrivegone.worlds.xml", "Door", "Door" ) );
}

SW_TEST_FILE_END()
