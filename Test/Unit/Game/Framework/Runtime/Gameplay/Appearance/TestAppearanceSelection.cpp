// AppearanceSelectionTest — 외형 선택: 담기 · 부분 선택 · 펼치기(지워진 값 · 잠긴 아이템의 되돌림), 프리셋으로 바꾸기, 비트 코덱과 공유 코드(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/Diagnostics/CacheStats.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelectionTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestAppearanceSelection )

using namespace sw;

namespace
{
    struct AppearanceSelectionTest
    {
        static constexpr const utf8* kHeightSlider = R"(<Slider name="Height" min="0" max="2" default="1" category="Body"/>)";

        ItemCatalog        _catalog;
        AppearanceDatabase _database;
        ExpandedAppearance _current;

        AppearanceSelectionTest()
            : _catalog{}
            , _database{}
            , _current{}
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( R"(<ItemCatalog>
                <Item id="iron_helm" category="Armor" slot="Head" maxStack="1" weight="1" visual="helm_visual"/>
                <Item id="gold_helm" category="Armor" slot="Head" maxStack="1" weight="1" visual="gold_visual"/>
            </ItemCatalog>)",
                                                            "test" ) );
            loadInto( _database, kHeightSlider );
            SW_REQUIRE_TRUE( expandBase( _current ) );
        }

        /** @brief 콘텐츠 판 하나를 읽습니다. 판마다 다른 것은 키 슬라이더(`Height`) 줄뿐이다(범위 · 기본값이 바뀐 뒤 판). */
        void loadInto( AppearanceDatabase& database, const utf8* pHeightSlider ) const
        {
            loadSection( database, R"(<SlotCatalog><Slot name="Head"/><Slot name="Torso"/></SlotCatalog>)" );
            loadSection( database, R"(<ItemVisualCatalog>
                <ItemVisual id="body_visual"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material"/></ItemVisual>
                <ItemVisual id="helm_visual" customization="Metal"><Part name="Shell" type="SocketPrefab" prefab="helm.prefab" socket="Head"/><State name="Up"/><State name="Down"/></ItemVisual>
                <ItemVisual id="gold_visual" customization="Metal"><Part name="Shell" type="SocketPrefab" prefab="gold.prefab" socket="Head" breakMode="Detach"/></ItemVisual>
            </ItemVisualCatalog>)" );
            StringBuilder<constant::buffer::kMax1024> schemaXML;
            schemaXML.appendFormat( R"(<CustomizationSchemaCatalog>
                <Schema id="Metal"><Slider name="Wear" min="0" max="1" default="0"/></Schema>
                <Schema id="Human">
                  %#
                  <Color name="Dye" default="1 0 0 1" category="Hair"/>
                  <Choice name="Style" default="Short" category="Hair"><Option name="Short"/><Option name="Long"/></Choice>
                </Schema>
            </CustomizationSchemaCatalog>)",
                                    pHeightSlider );
            loadSection( database, schemaXML.toString() );
            loadSection( database, R"(<CharacterAppearanceCatalog>
                <CharacterAppearance id="Base" schema="Human" bodyType="Male" bodyShape="Average" body="body_visual">
                  <Equip slot="Head" item="iron_helm"/>
                </CharacterAppearance>
                <CharacterAppearance id="Other" schema="Human" bodyType="Female" bodyShape="Slim" body="body_visual"/>
            </CharacterAppearanceCatalog>)" );
            SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( database, _catalog ) );
        }

        static void loadSection( AppearanceDatabase& database, const string& xml ) { SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( xml.c_str(), "test" ) ); }

        [[nodiscard]] bool expandBase( ExpandedAppearance& outSpec ) const
        {
            return _database.getPresets().expand( hashed_string( "Base" ), 1, _database.getSlotCatalog(), _database.getSets(), _database.getSchemas(), outSpec );
        }

        /** @brief 지금 모습을 담은 전체 선택입니다. */
        AppearanceSelection capture() const
        {
            AppearanceSelection selection;
            AppearanceSelection::captureSelection( _current, selection );
            return selection;
        }

        static AppearanceSlotRequest makeSlot( const utf8* pSlot, const utf8* pItem )
        {
            AppearanceSlotRequest request;
            request._slot   = hashed_string( pSlot );
            request._itemID = hashed_string( pItem );
            return request;
        }
    };
} // namespace

/** @brief [AppearanceSelectionTest] 공유 코드가 32 비트 해시로 싣는 외형 id 둘의 해시가 겹치면 데이터 로드가 막는다 — 막지 않으면 다른 외형으로 읽힌다 */
SW_TEST_CASE( AppearanceSelectionTest, VisualIDHashClashIsALoadError )
{
    const hashed_string first( "visual_1062789" );
    const hashed_string second( "visual_1279192" );
    SW_REQUIRE_EQUAL( CustomizationSchemaDef::toSavedHash( first ), CustomizationSchemaDef::toSavedHash( second ) );
    SW_EXPECT_LOG( "Appearance.IDHashClash" );
    ItemCatalog        catalog;
    AppearanceDatabase database;
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)", "test" ) );
    SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<ItemVisualCatalog>
        <ItemVisual id="visual_1062789"><Part name="Shell" type="SocketPrefab" prefab="a.prefab" socket="Head"/></ItemVisual>
        <ItemVisual id="visual_1279192"><Part name="Shell" type="SocketPrefab" prefab="b.prefab" socket="Head"/></ItemVisual>
    </ItemVisualCatalog>)",
                                                           "test" ) );
    SW_EXPECT_FALSE( AppearanceDatabaseTestAccess::finishLoad( database, catalog ) );
    (void)database.getLoadIssues().report();
}

/**
 * @brief [AppearanceSelectionTest] 폴더 읽기는 없어도 되는 파일이 없을 때만 건너뛴다. 필수 파일이 없거나, 있는 선택 파일이 깨졌으면 `Appearance.DataUnreadable` 이다
 * @details 판정은 문서의 "없음" 여부(`XMLDocument::isLastErrorNotFound`)다. 있는데 바이트를 못 읽은 파일은 이 케이스로 만들 수 없어 `DataDocumentUtil::loadAsset` 이 `AssetIO::hasAsset` 으로 가르는 쪽을 믿는다.
 */
SW_TEST_CASE( AppearanceSelectionTest, FolderLoadSkipsOnlyMissingOptionalFiles )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "appearance" );
    const string folder = test::ScopedScratchDomain::makeID( "appearance" ).str();
    ItemCatalog  catalog;

    AppearanceDatabase missingRequired;
    SW_EXPECT_FALSE( missingRequired.loadFromFolder( folder, catalog ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, ValidationContextTestAccess::countWithLogID( missingRequired.getLoadIssues(), "Appearance.DataUnreadable" ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/appearance.slots.xml" ), string_view( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)" ) ).has_value() );
    AppearanceDatabase onlyRequired;
    SW_EXPECT_TRUE( onlyRequired.loadFromFolder( folder, catalog ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, ValidationContextTestAccess::countWithLogID( onlyRequired.getLoadIssues(), "Appearance.DataUnreadable" ) );

    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/appearance.equipmentsets.xml" ), string_view( "<EquipmentSetCatalog><Set" ) ).has_value() );
    AppearanceDatabase brokenOptional;
    SW_EXPECT_FALSE( brokenOptional.loadFromFolder( folder, catalog ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, ValidationContextTestAccess::countWithLogID( brokenOptional.getLoadIssues(), "Appearance.DataUnreadable" ) );
}

/**
 * @brief [AppearanceSelectionTest] 쥐어 두는 폴더 읽기(`loadFromRetainedFolder`)는 파일이 그대로면 다시 읽지 않고 읽어 둔 것을 베끼며, 파일이 바뀌면 새로 읽는다
 * @details 게임 인스턴스가 다시 설 때마다 외형 폴더를 다시 읽던 자리다. "다시 읽지 않았다" 는 공유 캐시의 실패(miss) 수로 본다.
 *          음성 대조: 늘 읽으면 둘째 읽기에서 실패 수가 오르고, 읽어 둔 것을 베끼지 않고 내주면 앞 데이터를 비운 뒤의 둘째가 빈 슬롯 표를 받는다.
 */
SW_TEST_CASE( AppearanceSelectionTest, RetainedFolderIsCopiedUntilAFileChanges )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "appearance" );
    const string       folder    = test::ScopedScratchDomain::makeID( "appearance" ).str();
    const AbsolutePath slotsPath = domain.makeDiskPath( "appearance/appearance.slots.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( slotsPath, string_view( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)" ) ).has_value() );
    ItemCatalog                     catalog;
    const CacheStatsCounters* const pStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( SharedAssetCache<AppearanceFolderRead>::kAssetTypeName ) );
    SW_REQUIRE_TRUE( pStats != nullptr );

    AppearanceDatabase first;
    SW_REQUIRE_TRUE( first.loadFromRetainedFolder( folder, catalog ) );
    SW_EXPECT_TRUE( first.getSlotCatalog().hasSlot( hashed_string( "Head" ) ) );
    const uint64 missCount = pStats->getMissCount();

    // 앞 인스턴스가 제 데이터를 고쳐도(프리셋 올리기 · 다시 읽기) 다음 인스턴스는 읽은 그대로를 받는다.
    first.clear();
    AppearanceDatabase second;
    SW_REQUIRE_TRUE( second.loadFromRetainedFolder( folder, catalog ) );
    SW_EXPECT_EQUAL( missCount, pStats->getMissCount() );
    SW_EXPECT_TRUE( second.getSlotCatalog().hasSlot( hashed_string( "Head" ) ) );
    SW_EXPECT_FALSE( second.getSlotCatalog().hasSlot( hashed_string( "Torso" ) ) );

    // 파일이 바뀌면 새로 읽는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( slotsPath, string_view( R"(<SlotCatalog><Slot name="Head"/><Slot name="Torso"/></SlotCatalog>)" ) ).has_value() );
    AppearanceDatabase third;
    SW_REQUIRE_TRUE( third.loadFromRetainedFolder( folder, catalog ) );
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    SW_EXPECT_TRUE( third.getSlotCatalog().hasSlot( hashed_string( "Torso" ) ) );
}

/**
 * @brief [AppearanceSelectionTest] 게임이 쓰는 폴더 읽기는 부품의 체형 축 · 소켓 표와 변형의 스켈레톤도 읽어 쥔다 — 첫 조립이 게임 스레드에서 읽지 않는다
 * @details 캐시의 쥐기를 놓은 뒤(`dropRetention` — 태그 · 층 바뀜이 부른다)에도, 읽을 때 남이 먼저 쥐고 있던 값(스켈레톤)도 데이터가 사는 동안 남아야 한다.
 *          음성 대조: 읽어 두지 않거나 캐시의 쥐기에만 맡기면 아래 `load` 가 캐시에 없어 실패(miss) 수가 오른다.
 */
SW_TEST_CASE( AppearanceSelectionTest, RetainedFolderLoadHoldsPartTables )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "appearance" );
    const string folder     = test::ScopedScratchDomain::makeID( "appearance" ).str();
    const string shapesID   = test::ScopedScratchDomain::makeID( "appearance/body.bodyshape.xml" ).str();
    const string socketsID  = test::ScopedScratchDomain::makeID( "appearance/body.sockets.xml" ).str();
    const string skeletonID = test::ScopedScratchDomain::makeID( "appearance/body.skeleton.xml" ).str();

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/body.bodyshape.xml" ), string_view( R"(<BodyShapeSet><Axis name="Leg.Length" min="-1" max="1" default="0"><Positive><Bone name="leg" scale="1 1.1 1"/></Positive></Axis></BodyShapeSet>)" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/body.sockets.xml" ), string_view( R"(<SocketSet><Socket name="Grip" translation="0 0 0" type="Attach"/></SocketSet>)" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/body.skeleton.xml" ), string_view( R"(<Skeleton><_listBone><SkeletonBone _name="root" _parentIndex="-1"><_referencePose _translation="0,0,0" _rotation="0,0,0,1" _scale="1,1,1" /></SkeletonBone></_listBone><_listAttachment /></Skeleton>)" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/appearance.slots.xml" ), string_view( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)" ) ).has_value() );
    StringBuilder<constant::buffer::kMax1024> visualsXML;
    visualsXML.appendFormat( R"(<ItemVisualCatalog><ItemVisual id="body_visual"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material" bodyShapes="%#" sockets="%#"><Variant name="Slim" skeleton="%#"/></Part></ItemVisual></ItemVisualCatalog>)",
                             shapesID, socketsID, skeletonID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/appearance.itemvisuals.xml" ), string_view( visualsXML.toString() ) ).has_value() );

    ItemCatalog        catalog;
    AppearanceDatabase database;
    {
        const SharedAssetRef<Skeleton> heldByOther = SharedAssetCache<Skeleton>::load( skeletonID );
        SW_REQUIRE_TRUE( heldByOther != nullptr );
        SW_REQUIRE_TRUE( database.loadFromRetainedFolder( folder, catalog ) );
    }
    for ( AssetCacheBase* const pCache : engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().getAllAssetCache() )
    {
        pCache->dropRetention();
    }

    const CacheStatsCounters* const pShapeStats  = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( SharedAssetCache<BodyShapeSet>::kAssetTypeName ) );
    const CacheStatsCounters* const pSocketStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( SharedAssetCache<SocketSet>::kAssetTypeName ) );
    const CacheStatsCounters* const pSkeletonStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( SharedAssetCache<Skeleton>::kAssetTypeName ) );
    SW_REQUIRE_TRUE( pShapeStats != nullptr && pSocketStats != nullptr );
    SW_REQUIRE_TRUE( pSkeletonStats != nullptr );
    const uint64 shapeMissCount    = pShapeStats->getMissCount();
    const uint64 socketMissCount   = pSocketStats->getMissCount();
    const uint64 skeletonMissCount = pSkeletonStats->getMissCount();
    SW_EXPECT_TRUE( SharedAssetCache<BodyShapeSet>::load( shapesID ) != nullptr );
    SW_EXPECT_TRUE( SharedAssetCache<SocketSet>::load( socketsID ) != nullptr );
    SW_EXPECT_TRUE( SharedAssetCache<Skeleton>::load( skeletonID ) != nullptr );
    SW_EXPECT_EQUAL( shapeMissCount, pShapeStats->getMissCount() );
    SW_EXPECT_EQUAL( socketMissCount, pSocketStats->getMissCount() );
    SW_EXPECT_EQUAL( skeletonMissCount, pSkeletonStats->getMissCount() );
}

/**
 * @brief [AppearanceSelectionTest] 게임 인스턴스가 다시 서도 몸 부품의 피팅 표를 다시 읽지 않는다
 * @details 피팅 표는 폴더 읽기의 검사(`collectBodyRegions`)가 읽는다. 음성 대조: 검사 앞에서 쥐지 않으면 읽은 값이 바로 놓여 둘째 읽기에서 실패(miss) 수가 오른다.
 */
SW_TEST_CASE( AppearanceSelectionTest, RetainedFolderLoadKeepsFitTablesForTheNextInstance )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "appearance" );
    const string folder   = test::ScopedScratchDomain::makeID( "appearance" ).str();
    const string tablesID = test::ScopedScratchDomain::makeID( "appearance/body.fit.xml" ).str();

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/body.fit.xml" ), string_view( R"(<FitTables><Region name="arm" bones="root" minWeight="0.5"/></FitTables>)" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/appearance.slots.xml" ), string_view( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)" ) ).has_value() );
    StringBuilder<constant::buffer::kMax1024> visualsXML;
    visualsXML.appendFormat( R"(<ItemVisualCatalog><ItemVisual id="body_visual"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material" fitTables="%#" fit="body.partfit.xml"/></ItemVisual></ItemVisualCatalog>)",
                             tablesID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "appearance/appearance.itemvisuals.xml" ), string_view( visualsXML.toString() ) ).has_value() );

    ItemCatalog catalog;
    {
        AppearanceDatabase first; // 블록을 벗어나며 지워진다 — 앞 인스턴스의 끝
        SW_REQUIRE_TRUE( first.loadFromRetainedFolder( folder, catalog ) );
    }
    const CacheStatsCounters* const pStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( SharedAssetCache<FitTables>::kAssetTypeName ) );
    SW_REQUIRE_TRUE( pStats != nullptr );
    const uint64 missCount = pStats->getMissCount();

    AppearanceDatabase second;
    SW_REQUIRE_TRUE( second.loadFromRetainedFolder( folder, catalog ) );
    SW_EXPECT_EQUAL( missCount, pStats->getMissCount() );
}

/** @brief [AppearanceSelectionTest] 담기는 모습을 그대로 옮기고, 그것을 펼치면 보고할 것이 없다 */
SW_TEST_CASE_F( AppearanceSelectionTest, CaptureThenApplyIsClean )
{
    _current._customization.setNumber( hashed_string( "Height" ), 1.5f );
    const AppearanceSelection selection = capture();
    SW_EXPECT_FALSE( AppearanceSelectionTestAccess::isPartial( selection ) );
    SW_EXPECT_TRUE( selection._basePresetID == hashed_string( "Base" ) );
    SW_EXPECT_TRUE( selection._bodyType == hashed_string( "Male" ) );

    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, selection, ExpandedAppearance{}, applied, report );
    SW_EXPECT_TRUE( report.isClean() );
    SW_EXPECT_TRUE( applied._bodyType == hashed_string( "Male" ) );
    SW_REQUIRE_TRUE( applied.findSlot( hashed_string( "Head" ) ) != nullptr );
    SW_EXPECT_TRUE( applied.findSlot( hashed_string( "Head" ) )->_itemID == hashed_string( "iron_helm" ) );
}

/** @brief [AppearanceSelectionTest] 부분 선택은 그 카테고리의 값만 지금 모습에 덮고 몸 종류와 슬롯은 건드리지 않는다 */
SW_TEST_CASE_F( AppearanceSelectionTest, PartialTouchesOnlyItsCategory )
{
    _current._customization.setNumber( hashed_string( "Height" ), 1.5f );
    _current._customization.setOption( hashed_string( "Style" ), hashed_string( "Long" ) );

    AppearanceSelection partial;
    AppearanceSelection::makePartial( capture(), _database, { hashed_string( "Hair" ) }, partial );
    SW_EXPECT_TRUE( AppearanceSelectionTestAccess::isPartial( partial ) );
    SW_EXPECT_TRUE( partial.includesCategory( hashed_string( "Hair" ) ) );
    SW_EXPECT_FALSE( partial.includesCategory( hashed_string( "Body" ) ) );
    SW_EXPECT_EQUAL( size_t( 1 ), partial._customization.getValues().size() );
    SW_EXPECT_TRUE( partial._listSlot.empty() );
    SW_EXPECT_TRUE( partial._bodyType.empty() );

    ExpandedAppearance target;
    SW_REQUIRE_TRUE( _database.getPresets().expand( hashed_string( "Other" ), 1, _database.getSlotCatalog(), _database.getSets(), _database.getSchemas(), target ) );
    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, partial, target, applied, report );
    SW_EXPECT_TRUE( report.isClean() );
    SW_EXPECT_TRUE( applied._bodyType == hashed_string( "Female" ) ); // 받는 쪽의 몸 그대로다
    SW_REQUIRE_TRUE( applied._customization.findValue( hashed_string( "Style" ) ) != nullptr );
    SW_EXPECT_TRUE( applied._customization.findValue( hashed_string( "Style" ) )->_option == hashed_string( "Long" ) );
}

/** @brief [AppearanceSelectionTest] 장비 카테고리를 담은 부분 선택만 슬롯을 나른다 */
SW_TEST_CASE_F( AppearanceSelectionTest, LoadoutCategoryCarriesSlots )
{
    AppearanceSelection partial;
    AppearanceSelection::makePartial( capture(), _database, { hashed_string( AppearanceSelection::kLoadoutCategory ) }, partial );
    SW_EXPECT_EQUAL( capture()._listSlot.size(), partial._listSlot.size() );
    SW_EXPECT_TRUE( partial._customization.isEmpty() );
}

/** @brief [AppearanceSelectionTest] 지워진 매개변수 · 항목은 버리고 보고한다. 있는 값은 그대로 들어간다 */
SW_TEST_CASE_F( AppearanceSelectionTest, DroppedValuesAreReported )
{
    SW_EXPECT_LOG( "AppearanceSelection.AppearanceValueNoLonger" );
    AppearanceSelection selection = capture();
    selection._customization.setNumber( hashed_string( "Gone" ), 1.0f );
    selection._customization.setOption( hashed_string( "Style" ), hashed_string( "GoneStyle" ) );
    selection._customization.setNumber( hashed_string( "Height" ), 0.5f );

    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, selection, _current, applied, report );
    SW_EXPECT_EQUAL( size_t( 2 ), report._listDroppedParameter.size() );
    SW_EXPECT_TRUE( applied._customization.findValue( hashed_string( "Gone" ) ) == nullptr );
    SW_REQUIRE_TRUE( applied._customization.findValue( hashed_string( "Height" ) ) != nullptr );
    SW_EXPECT_NEAR( 0.5f, applied._customization.findValue( hashed_string( "Height" ) )->_number._x, 1.0e-5f );
}

/** @brief [AppearanceSelectionTest] 기준 프리셋이 지워졌으면 보고하고 지금 모습 위에 덮는다 */
SW_TEST_CASE_F( AppearanceSelectionTest, UnknownBasePresetKeepsCurrent )
{
    SW_EXPECT_LOG( "AppearanceSelection.AppearanceBasePresetNo" );
    AppearanceSelection selection = capture();
    selection._basePresetID       = hashed_string( "Gone" );
    selection._bodyType           = hashed_string{};
    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, selection, _current, applied, report );
    SW_EXPECT_EQUAL( SW_TRUE, report._bUnknownBasePreset );
    SW_EXPECT_FALSE( report.isClean() );
    SW_EXPECT_TRUE( applied._bodyType == _current._bodyType );
}

/** @brief [AppearanceSelectionTest] 지워진 아이템은 슬롯을 기준 프리셋의 것으로 통째로 되돌린다 - 형상 변경 · 상태 · 꾸미기가 남으면 지워진 아이템의 외형이 그대로 보인다 */
SW_TEST_CASE_F( AppearanceSelectionTest, MissingItemRevertsTheWholeSlot )
{
    SW_EXPECT_LOG( "AppearanceSelection.AppearanceSlotUsing" );
    AppearanceSelection selection = capture();
    selection._listSlot.clear();
    AppearanceSlotRequest removed = makeSlot( "Head", "removed_helm" );
    removed._visibleVisual        = hashed_string( "gold_visual" );
    removed._state                = hashed_string( "Up" );
    removed._damage               = 0.5f;
    removed._bSuppressed          = SW_TRUE;
    removed._customization.setNumber( hashed_string( "Wear" ), 0.5f );
    removed._listDetachedPart.push_back( hashed_string( "Shell" ) );
    selection._listSlot.push_back( removed );

    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, selection, _current, applied, report );

    SW_REQUIRE_EQUAL( size_t( 1 ), report._listSlotFallback.size() );
    SW_EXPECT_TRUE( report._listSlotFallback[0]._fallbackItem == hashed_string( "iron_helm" ) );

    const AppearanceSlotRequest* pSlot = applied.findSlot( hashed_string( "Head" ) );
    SW_REQUIRE_TRUE( pSlot != nullptr );
    SW_EXPECT_TRUE( pSlot->_itemID == hashed_string( "iron_helm" ) );
    SW_EXPECT_TRUE( pSlot->_visibleVisual.empty() );
    SW_EXPECT_TRUE( pSlot->_state.empty() );
    SW_EXPECT_NEAR( 0.0f, pSlot->_damage, 1.0e-5f );
    SW_EXPECT_EQUAL( SW_FALSE, pSlot->_bSuppressed );
    SW_EXPECT_TRUE( pSlot->_customization.isEmpty() );
    SW_EXPECT_TRUE( pSlot->_listDetachedPart.empty() );
}

/** @brief [AppearanceSelectionTest] 지워진 아이템 · 슬롯 · 보이는 외형은 저마다의 이유로 보고한다. 형상 변경만 지워졌으면 아이템은 남는다 */
SW_TEST_CASE_F( AppearanceSelectionTest, SlotFallbackReasons )
{
    SW_EXPECT_LOG( "AppearanceSelection.AppearanceSlotUsing" );
    AppearanceSelection selection = capture();
    selection._listSlot.clear();
    selection._listSlot.push_back( makeSlot( "Head", "gone_item" ) );
    selection._listSlot.push_back( makeSlot( "Tail", "iron_helm" ) );
    AppearanceSlotRequest goneVisual = makeSlot( "Torso", "iron_helm" );
    goneVisual._visibleVisual        = hashed_string( "gone_visual" );
    selection._listSlot.push_back( goneVisual );

    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, selection, _current, applied, report );
    SW_REQUIRE_EQUAL( size_t( 3 ), report._listSlotFallback.size() );
    SW_EXPECT_TRUE( report._listSlotFallback[0]._reason == AppearanceFallbackReason::MissingItem );
    SW_EXPECT_TRUE( report._listSlotFallback[1]._reason == AppearanceFallbackReason::UnknownSlot );
    SW_EXPECT_TRUE( report._listSlotFallback[2]._reason == AppearanceFallbackReason::MissingVisual );
    SW_EXPECT_TRUE( applied.findSlot( hashed_string( "Head" ) )->_itemID == hashed_string( "iron_helm" ) );
    SW_EXPECT_TRUE( applied.findSlot( hashed_string( "Torso" ) )->_itemID == hashed_string( "iron_helm" ) );
    SW_EXPECT_TRUE( applied.findSlot( hashed_string( "Torso" ) )->_visibleVisual.empty() );
}

/** @brief [AppearanceSelectionTest] 아이템 인스턴스 값은 보이는 외형의 스키마로 거른다 */
SW_TEST_CASE_F( AppearanceSelectionTest, ItemValuesAreFilteredBySchema )
{
    SW_EXPECT_LOG( "AppearanceSelection.AppearanceValueNoLonger" );
    AppearanceSelection selection = capture();
    selection._listSlot.clear();
    AppearanceSlotRequest request = makeSlot( "Head", "iron_helm" );
    request._customization.setNumber( hashed_string( "Wear" ), 0.25f );
    request._customization.setNumber( hashed_string( "Gone" ), 0.25f );
    selection._listSlot.push_back( request );

    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    AppearanceSelection::applySelection( _database, selection, _current, applied, report );
    SW_EXPECT_EQUAL( size_t( 1 ), report._listDroppedParameter.size() );
    const CustomizationValueSet& values = applied.findSlot( hashed_string( "Head" ) )->_customization;
    SW_EXPECT_TRUE( values.findValue( hashed_string( "Wear" ) ) != nullptr );
    SW_EXPECT_TRUE( values.findValue( hashed_string( "Gone" ) ) == nullptr );
}

/** @brief [AppearanceSelectionTest] 프리셋으로 바꾸기: 값의 종류를 스키마로 가르고 빈 슬롯은 비움이 된다. 담지 못하는 것은 조용히 버리지 않고 거절한다 */
SW_TEST_CASE_F( AppearanceSelectionTest, MakePresetDefRefusesWhatItCannotCarry )
{
    AppearanceSelection selection = capture();
    selection._customization.setNumber( hashed_string( "Height" ), 1.5f );
    selection._customization.setOption( hashed_string( "Style" ), hashed_string( "Long" ) );
    selection._listSlot.clear();
    selection._listSlot.push_back( makeSlot( "Head", "iron_helm" ) );
    selection._listSlot.push_back( makeSlot( "Torso", "" ) );

    CharacterAppearanceDef def;
    SW_REQUIRE_TRUE( AppearanceSelection::makePresetDef( _database, selection, hashed_string( "Mine" ), def ) );
    SW_EXPECT_TRUE( def._parent == hashed_string( "Base" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), def._listSlot.size() );
    SW_EXPECT_EQUAL( SW_FALSE, def._listSlot[0]._bClear );
    SW_EXPECT_EQUAL( SW_TRUE, def._listSlot[1]._bClear );
    SW_EXPECT_EQUAL( selection._customization.getValues().size(), def._listValue.size() );

    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, selection, hashed_string{}, def ) );

    AppearanceSelection partial;
    AppearanceSelection::makePartial( selection, _database, { hashed_string( "Hair" ) }, partial );
    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, partial, hashed_string( "Mine" ), def ) );

    AppearanceSelection unknownValue = selection;
    unknownValue._customization.setNumber( hashed_string( "Gone" ), 1.0f );
    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, unknownValue, hashed_string( "Mine" ), def ) );

    AppearanceSelection detached = selection;
    detached._listSlot[0]._listDetachedPart.push_back( hashed_string( "Shell" ) );
    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, detached, hashed_string( "Mine" ), def ) );

    AppearanceSelection instanceValue = selection;
    instanceValue._listSlot[0]._customization.setNumber( hashed_string( "Wear" ), 0.5f );
    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, instanceValue, hashed_string( "Mine" ), def ) );

    AppearanceSelection suppressed       = selection;
    suppressed._listSlot[0]._bSuppressed = SW_TRUE;
    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, suppressed, hashed_string( "Mine" ), def ) );

    AppearanceSelection hidden           = selection;
    hidden._listSlot[0]._bHiddenByPlayer = SW_TRUE; // 조용히 버리면 내보낸 프리셋에서 숨긴 투구가 다시 보인다
    SW_EXPECT_FALSE( AppearanceSelection::makePresetDef( _database, hidden, hashed_string( "Mine" ), def ) );
}

/** @brief [AppearanceSelectionTest] 비트 코덱: 값 · 슬롯이 되돌아오고, 받는 쪽이 모르는 이름은 임시 이름이 되어 펼칠 때 지워진 것으로 보고된다 */
SW_TEST_CASE_F( AppearanceSelectionTest, CodecRoundTripsAndKeepsUnknownNames )
{
    AppearanceSelection selection = capture();
    selection._seed               = 77;
    selection._customization.setNumber( hashed_string( "Height" ), 2.0f );
    selection._customization.setColor( hashed_string( "Dye" ), float4{ 0.0f, 1.0f, 0.0f, 1.0f } );
    selection._customization.setOption( hashed_string( "Style" ), hashed_string( "Long" ) );
    selection._customization.setNumber( hashed_string( "NotInSchema" ), 1.0f ); // 스키마에 없으면 싣지 않는다
    selection._listSlot.clear();
    AppearanceSlotRequest slot = makeSlot( "Head", "iron_helm" );
    slot._state                = hashed_string( "Down" );
    slot._damage               = 1.0f;
    slot._bSuppressed          = SW_TRUE;
    slot._customization.setNumber( hashed_string( "Wear" ), 1.0f );
    selection._listSlot.push_back( slot );
    selection._listSlot.push_back( makeSlot( "Tail", "gone_item" ) );

    BitWriter writer;
    AppearanceSelectionTestAccess::writeSelection( writer, selection, _database );
    const vector<uint8> bytes = writer.releaseBytes();

    BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    AppearanceSelection decoded;
    SW_REQUIRE_TRUE( AppearanceSelectionTestAccess::readSelection( reader, _database, decoded ) );
    SW_EXPECT_EQUAL( uint32( 77 ), decoded._seed );
    SW_EXPECT_TRUE( decoded._basePresetID == hashed_string( "Base" ) );
    SW_EXPECT_TRUE( decoded._schema == hashed_string( "Human" ) );
    SW_EXPECT_TRUE( decoded._bodyType == hashed_string( "Male" ) );
    SW_EXPECT_EQUAL( size_t( 3 ), decoded._customization.getValues().size() );
    SW_REQUIRE_TRUE( decoded._customization.findValue( hashed_string( "Height" ) ) != nullptr );
    SW_EXPECT_NEAR( 2.0f, decoded._customization.findValue( hashed_string( "Height" ) )->_number._x, 1.0e-3f );
    SW_REQUIRE_TRUE( decoded._customization.findValue( hashed_string( "Dye" ) ) != nullptr );
    SW_EXPECT_NEAR( 1.0f, decoded._customization.findValue( hashed_string( "Dye" ) )->_number._y, 1.0e-3f );
    SW_REQUIRE_TRUE( decoded._customization.findValue( hashed_string( "Style" ) ) != nullptr );
    SW_EXPECT_TRUE( decoded._customization.findValue( hashed_string( "Style" ) )->_option == hashed_string( "Long" ) );

    SW_REQUIRE_EQUAL( size_t( 2 ), decoded._listSlot.size() );
    SW_EXPECT_TRUE( decoded._listSlot[0]._itemID == hashed_string( "iron_helm" ) );
    SW_EXPECT_TRUE( decoded._listSlot[0]._state == hashed_string( "Down" ) );
    SW_EXPECT_NEAR( 1.0f, decoded._listSlot[0]._damage, 1.0e-3f );
    SW_EXPECT_EQUAL( SW_TRUE, decoded._listSlot[0]._bSuppressed );
    SW_EXPECT_TRUE( decoded._listSlot[0]._customization.findValue( hashed_string( "Wear" ) ) != nullptr );
    // 이 빌드가 모르는 이름은 임시 이름(`#해시`)이다
    SW_EXPECT_TRUE( decoded._listSlot[1]._slot.c_str()[0] == '#' );
    SW_EXPECT_TRUE( decoded._listSlot[1]._itemID.c_str()[0] == '#' );
    // 임시 이름은 원래 해시로 다시 써진다 — 읽고 다시 저장해도 잠시 없던 콘텐츠가 돌아오면 찾는다
    BitWriter again;
    AppearanceSelectionTestAccess::writeSelection( again, decoded, _database );
    SW_EXPECT_TRUE( again.releaseBytes() == bytes );
}

/** @brief [AppearanceSelectionTest] 잘린 비트와 비정상 개수는 거절한다 */
SW_TEST_CASE_F( AppearanceSelectionTest, CodecRejectsBadInput )
{
    BitWriter writer;
    AppearanceSelectionTestAccess::writeSelection( writer, capture(), _database );
    const vector<uint8> bytes = writer.releaseBytes();
    AppearanceSelection decoded;
    for ( const size_t cut : { size_t( 1 ), bytes.size() / 2, bytes.size() - 1 } )
    {
        BitReader reader( bytes.data(), static_cast<int32>( cut ) );
        SW_EXPECT_FALSE( AppearanceSelectionTestAccess::readSelection( reader, _database, decoded ) );
    }

    BitWriter huge;
    huge.writeUint32( 0 );      // 기준 프리셋
    huge.writeVarUint( 0u );    // 시드
    huge.writeUint32( 0 );      // 스키마
    huge.writeUint32( 0 );      // 몸 종류
    huge.writeUint32( 0 );      // 체형
    huge.writeUint32( 0 );      // 얼굴
    huge.writeVarUint( 1025u ); // 카테고리 수 - 상한을 넘는다
    const vector<uint8> hugeBytes = huge.releaseBytes();
    BitReader           hugeReader( hugeBytes.data(), static_cast<int32>( hugeBytes.size() ) );
    SW_EXPECT_FALSE( AppearanceSelectionTestAccess::readSelection( hugeReader, _database, decoded ) );
}

/** @brief [AppearanceSelectionTest] 공유 코드: 되돌아오고 앞뒤 공백은 무시한다. 망가진 글자 · 체크섬 · 빈 글은 이유와 함께 거절한다 */
SW_TEST_CASE_F( AppearanceSelectionTest, ShareCodeRoundTripAndRejects )
{
    AppearanceSelection selection = capture();
    selection._customization.setOption( hashed_string( "Style" ), hashed_string( "Long" ) );
    const string code = AppearanceSelection::encode( selection, _database );
    SW_REQUIRE_FALSE( code.empty() );

    AppearanceSelection                      decoded;
    StringBuilder<constant::buffer::kMax512> padded;
    padded.appendFormat( "  %#\n", code );
    SW_REQUIRE_TRUE( AppearanceSelection::decode( padded.view(), _database, decoded ) );
    SW_EXPECT_TRUE( decoded._basePresetID == hashed_string( "Base" ) );
    SW_EXPECT_EQUAL( code, AppearanceSelection::encode( decoded, _database ) );

    const auto getReasonOf = []( const expected<void>& result )
    { return result.has_value() ? string{} : string( result.error().message() ); };
    SW_EXPECT_EQUAL( string( "not a share code" ), getReasonOf( AppearanceSelection::decode( "", _database, decoded ) ) );
    SW_EXPECT_EQUAL( string( "not a share code" ), getReasonOf( AppearanceSelection::decode( "***", _database, decoded ) ) );

    string tampered               = code;
    tampered[tampered.size() / 2] = tampered[tampered.size() / 2] == 'A' ? 'B' : 'A';
    SW_EXPECT_EQUAL( string( "checksum mismatch" ), getReasonOf( AppearanceSelection::decode( tampered, _database, decoded ) ) );
}

/** @brief [AppearanceSelectionTest] 공유 코드의 슬라이더는 실제 값이다 — 뒤 판이 범위를 넓혀도 같은 키로 읽고, 범위를 좁히면 끝에 붙이고 보고한다 */
SW_TEST_CASE_F( AppearanceSelectionTest, ShareCodeSliderSurvivesARangeChange )
{
    AppearanceSelection selection = capture();
    selection._customization.setNumber( hashed_string( "Height" ), 1.5f );
    const string code = AppearanceSelection::encode( selection, _database );

    AppearanceDatabase wider;
    loadInto( wider, R"(<Slider name="Height" min="0" max="4" default="1" category="Body"/>)" );
    AppearanceSelection decoded;
    SW_REQUIRE_TRUE( AppearanceSelection::decode( code, wider, decoded ) );
    SW_REQUIRE_TRUE( decoded._customization.findValue( hashed_string( "Height" ) ) != nullptr );
    SW_EXPECT_NEAR( 1.5f, decoded._customization.findValue( hashed_string( "Height" ) )->_number._x, 1.0e-6f ); // 판 1 은 범위의 비율로 읽어 3.0 이 됐다

    AppearanceDatabase narrower;
    loadInto( narrower, R"(<Slider name="Height" min="0" max="1" default="0.5" category="Body"/>)" );
    SW_REQUIRE_TRUE( AppearanceSelection::decode( code, narrower, decoded ) );
    ExpandedAppearance        applied;
    AppearanceSelectionReport report;
    SW_EXPECT_LOG( "AppearanceSelection.AppearanceValueOutOfRange" );
    AppearanceSelection::applySelection( narrower, decoded, ExpandedAppearance{}, applied, report );
    SW_REQUIRE_EQUAL( size_t( 1 ), report._listClampedParameter.size() );
    SW_EXPECT_TRUE( report._listClampedParameter[0] == hashed_string( "Height" ) );
    SW_EXPECT_FALSE( report.isClean() );
    SW_REQUIRE_TRUE( applied._customization.findValue( hashed_string( "Height" ) ) != nullptr );
    SW_EXPECT_NEAR( 1.0f, applied._customization.findValue( hashed_string( "Height" ) )->_number._x, 1.0e-6f );
}

/** @brief [AppearanceSelectionTest] 정하지 않은 값도 저장할 때의 기본값으로 적는다 — 뒤 판이 기본값을 바꿔도 저장된 캐릭터는 그대로다 */
SW_TEST_CASE_F( AppearanceSelectionTest, ShareCodeKeepsTheLookWhenADefaultChanges )
{
    AppearanceSelection selection = capture();
    selection._customization.clear(); // 플레이어가 아무것도 건드리지 않았다
    const string code = AppearanceSelection::encode( selection, _database );

    AppearanceDatabase newerDefault;
    loadInto( newerDefault, R"(<Slider name="Height" min="0" max="2" default="1.5" category="Body"/>)" );
    AppearanceSelection decoded;
    SW_REQUIRE_TRUE( AppearanceSelection::decode( code, newerDefault, decoded ) );
    SW_EXPECT_EQUAL( size_t( 3 ), decoded._customization.getValues().size() );
    SW_REQUIRE_TRUE( decoded._customization.findValue( hashed_string( "Height" ) ) != nullptr );
    SW_EXPECT_NEAR( 1.0f, decoded._customization.findValue( hashed_string( "Height" ) )->_number._x, 1.0e-6f );
    SW_REQUIRE_TRUE( decoded._customization.findValue( hashed_string( "Style" ) ) != nullptr );
    SW_EXPECT_TRUE( decoded._customization.findValue( hashed_string( "Style" ) )->_option == hashed_string( "Short" ) );

    // 부분 선택은 담은 카테고리의 매개변수만 적는다
    AppearanceSelection hairOnly;
    AppearanceSelection::makePartial( selection, _database, { hashed_string( "Hair" ) }, hairOnly );
    SW_REQUIRE_TRUE( AppearanceSelection::decode( AppearanceSelection::encode( hairOnly, _database ), _database, decoded ) );
    SW_EXPECT_EQUAL( size_t( 2 ), decoded._customization.getValues().size() );
    SW_EXPECT_TRUE( decoded._customization.findValue( hashed_string( "Height" ) ) == nullptr );
}

/** @brief [AppearanceSelectionTest] 아직 조립하지 않은 외형은 담을 선택이 없어 꾸미기 값을 바꾸지 않고 false 로 답한다(`exec` 명령도 실패다) */
SW_TEST_CASE( AppearanceSelectionTest, ValueBeforeDressingIsRefused )
{
    SW_EXPECT_LOG( "CharacterAppearance.NotDressed" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Undressed" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CharacterAppearanceComponent* pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pAppearance );
    SW_EXPECT_FALSE( pAppearance->applySliderValue( "Height", 1.0f ) );
}

SW_TEST_FILE_END()
