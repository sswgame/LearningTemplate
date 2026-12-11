// ParkLayoutTest — 공원 배치(`ParkLayout`)를 공유 캐시로 읽는다: 같은 경로는 같은 객체이고, 로더가 같은 팩의 코스터 레이아웃을 공유 캐시에서 받아 쥔다.
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Content/AssetGUID.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/IAssetKindSource.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkTestRules.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

using namespace sw;

namespace
{
    struct ParkLayoutTestUtil
    {
        /** @brief 평지 하나와 코스터 하나의 배치입니다. @p pEntryFee 가 입장료입니다. */
        static string makeLayout( const utf8* pEntryFee )
        {
            StringBuilder<constant::buffer::kMax4096> text;
            text.appendFormat( "<ParkLayout gateX=\"20\" gateZ=\"-40\" startingCash=\"14000\" entryFee=\"%#\">%#"
                               "<FlatRide id=\"cups\" name=\"Spinning Cups\" excitement=\"2\" intensity=\"1\" nausea=\"1\" cycleTimeSeconds=\"40\" capacity=\"16\" price=\"3\" runningCost=\"3\" cost=\"2000\" "
                               "x=\"45\" z=\"0\" entranceX=\"45\" entranceZ=\"-10\" shape=\"Cylinder\" sizeX=\"6\" sizeY=\"2\" sizeZ=\"6\" color=\"1,1,1,1\"/>"
                               "<Coaster layout=\"family\" x=\"90\" z=\"0\" heading=\"0\" color=\"0.3,0.75,0.4,1\" capacity=\"16\" loadTimeSeconds=\"15\" cost=\"4000\"/>"
                               "</ParkLayout>",
                               pEntryFee, kParkRules );
            return string( text.view() );
        }
    };
    using Util = ParkLayoutTestUtil;
} // namespace

/**
 * @brief [ParkLayoutTest] 에디터 미리보기가 배치를 찾는 소유는 열린 씬을 맵으로 적은 미니게임이다 — 그 씬을 맵으로 적은 미니게임이 없거나 팩 밖 씬이면 소유가 없다
 * @details 미니게임 하나만 쓰는 배치(`themepark` 전용 줄)를 에디터가 팩 공용 자리에서만 찾아 공원 배치 창이 비었다(시나리오 themepark_parklayout).
 *          씬이 든 폴더 이름으로 소유를 짐작하지 않는다 — 플레이그라운드의 themepark 미니게임 정의가 적은 맵으로 본다.
 */
SW_TEST_CASE( ParkLayoutTest, OwnerIsTheMinigameWhoseMapIsTheScene )
{
    const optional<AssetGUID> mapGUID = AssetGUID::tryParse( "d23c8112e4cd8e4e73bdbb3575df4281" ); // themepark.minigame.xml 의 map
    SW_REQUIRE_TRUE( mapGUID.has_value() );
    const optional<string> mapID = AssetIndex::resolve( *mapGUID );
    SW_REQUIRE_TRUE( mapID.has_value() );
    SW_EXPECT_EQUAL( string{ "themepark" }, MinigameSubsystem::findMinigameOfMap( "game/hub", *mapID ) );
    SW_EXPECT_TRUE( MinigameSubsystem::findMinigameOfMap( "game/hub", "common/maps/none.scene.xml" ).empty() );
    SW_EXPECT_TRUE( MinigameSubsystem::findMinigameOfMap( "game/hub", "" ).empty() );
}

/**
 * @brief [ParkLayoutTest] 같은 경로는 공유 캐시의 같은 객체이고, 로더가 같은 팩(배치 종류의 접미를 뗀 곳)의 코스터 레이아웃을 공유 캐시의 한 벌로 쥐며, 다시 읽기는 쥔 객체를 바꾸지 않고 다시 받은 쪽이 새 값을 보는지 검증
 * @details 팩은 테스트 도메인(`testproject`)이다 — 같은 팩의 종류 파일은 그 도메인의 매니페스트(`testproject.pack.xml`)가 적은 줄로 찾는다(`GamePackDataUtil::tryMakeSiblingKindPath`).
 *          GUID 는 이 케이스가 색인에 적고 끝에 앞 색인을 되돌린다.
 */
SW_TEST_CASE( ParkLayoutTest, SharedCacheHoldsTheSamePackCoasterLayouts )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "data" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data/coasters.xml" ), kParkCoasters ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data/rides.xml" ), Util::makeLayout( "5" ) ).has_value() );
    const string    layoutID    = test::ScopedScratchDomain::makeID( "data/rides.xml" ).str();
    const string    coasterID   = test::ScopedScratchDomain::makeID( "data/coasters.xml" ).str();
    const AssetGUID layoutGUID  = AssetGUID::create();
    const AssetGUID coasterGUID = AssetGUID::create();
    StringBuilder<constant::buffer::kMax512> manifest;
    manifest.appendFormat( R"(<ContentPack><Data kind="%#" asset="%#"/><Data kind="%#" asset="%#"/></ContentPack>)", ParkLayout::kDataKind, layoutGUID.toString(), CoasterLayoutCatalog::kDataKind,
                           coasterGUID.toString() );
    StringBuilder<constant::buffer::kMax256> manifestName;
    manifestName.appendFormat( "%#.pack.xml", test::ScopedScratchDomain::kDomain );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( manifestName.view() ), manifest.view() ).has_value() );
    const AssetIndex previous = AssetIndex::install( AssetIndex{} );
    AssetIndex::record( layoutGUID, layoutID );
    AssetIndex::record( coasterGUID, coasterID );
    engine::getSubsystem<IAssetKindSource>().invalidate(); // 붙인 쪽이 매니페스트를 새로 썼다 — 종류 표를 다시 짓게 한다

    const shared_ptr<const ParkLayout> pHeld  = SharedAssetCache<ParkLayout>::acquire( layoutID ).snapshot();
    const shared_ptr<const ParkLayout> pAgain = SharedAssetCache<ParkLayout>::acquire( layoutID ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );
    SW_EXPECT_TRUE( pHeld.get() == pAgain.get() );
    SW_EXPECT_EQUAL( 5, pHeld->getEntryFee() );
    SW_EXPECT_EQUAL( size_t{ 2 }, pHeld->getPlacements().size() );
    // 배치가 쥔 코스터 레이아웃은 같은 팩 파일의 공유 캐시 한 벌이다(게임 모드가 경로를 따로 적지 않는다).
    SW_REQUIRE_TRUE( pHeld->getCoasterLayouts() != nullptr );
    SW_EXPECT_TRUE( pHeld->getCoasterLayouts().get() == SharedAssetCache<CoasterLayoutCatalog>::acquire( coasterID ).snapshot().get() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "data/rides.xml" ), Util::makeLayout( "9" ) ).has_value() );
    SW_REQUIRE_TRUE( SharedAssetCache<ParkLayout>::reloadShared( layoutID ) );
    SW_EXPECT_EQUAL( 5, pHeld->getEntryFee() ); // 쥔 객체는 바뀌지 않는다(A-7)
    const shared_ptr<const ParkLayout> pFresh = SharedAssetCache<ParkLayout>::acquire( layoutID ).snapshot();
    SW_REQUIRE_TRUE( pFresh != nullptr );
    SW_EXPECT_EQUAL( 9, pFresh->getEntryFee() ); // 다시 받은 쪽이 새 값을 본다

    // 배치가 멤버로 쥔 코스터 레이아웃(`SharedAssetRef`)은 다시 받지 않아도 다시 읽힌 판을 본다 — 스냅숏은 옛 판 그대로다.
    const shared_ptr<const CoasterLayoutCatalog> pCoasterSnapshot = SharedAssetCache<CoasterLayoutCatalog>::acquire( coasterID ).snapshot();
    SW_REQUIRE_TRUE( SharedAssetCache<CoasterLayoutCatalog>::reloadShared( coasterID ) );
    SW_EXPECT_TRUE( pFresh->getCoasterLayouts().get() == SharedAssetCache<CoasterLayoutCatalog>::acquire( coasterID ).snapshot().get() );
    SW_EXPECT_TRUE( pFresh->getCoasterLayouts().get() != pCoasterSnapshot.get() );
    (void)AssetIndex::install( previous );
}

/** @brief [ParkLayoutTest] 공원 규칙(`<Rules>`) 없는 배치는 읽히지 않는다 — 공원이 C++ 기본값으로 열리지 않는다(감사 K-4). 규칙 줄의 통화가 공원 돈의 통화다 */
SW_TEST_CASE( ParkLayoutTest, LayoutWithoutRulesIsRefused )
{
    SW_EXPECT_LOG( "Xml.RequiredElementMissing" );
    sw::CoasterLayoutCatalog layouts;
    sw::ParkLayout           bare;
    SW_EXPECT_FALSE( bare.loadFromDetachedText( "<ParkLayout gateX=\"0\" gateZ=\"0\" startingCash=\"1000\" entryFee=\"0\"><FlatRide id=\"cups\" name=\"Cups\" excitement=\"2\" intensity=\"1\" nausea=\"1\" cycleTimeSeconds=\"40\" capacity=\"16\" price=\"3\" runningCost=\"3\" cost=\"2000\" x=\"45\" z=\"0\" entranceX=\"45\" entranceZ=\"-10\" shape=\"Cylinder\" sizeX=\"6\" sizeY=\"2\" sizeZ=\"6\" color=\"1,1,1,1\"/></ParkLayout>", layouts, "ParkLayoutTest" ) );
    SW_EXPECT_TRUE( sw::ThemeParkTestRules::make()._currency == sw::hashed_string( "Cash" ) );
}
