// MinigameTest — 미니게임 데이터 읽기 · 참조 검사(모르는 게임 기능 · 겹친 이름 · 겹친 입구 자리 · 빠진 맵, 모르는 속성 · 원소), 칸 스택(쌓기 · 교체 · 빈 스택 나가기 · 깊이 한도 ·
// 저장 막기 · 장치 밖 씬 이동 비우기), 결과 통로(값 목록 · 디렉터 계약 ③ · 매치 점수 빼기), 넷 세션의 씬 전환 거절(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SubLevelSnapshot.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigamePortalSpawnerComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Content/ScopedScratchPack.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMinigame )

using namespace sw;

namespace
{
    /** @struct MinigamePortalSpawnerComponentTestAccess @brief `MinigamePortalSpawnerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MinigamePortalSpawnerComponentTestAccess
    {
        static constexpr const utf8* kComputeSlotPosition = "computeSlotPosition";

        static float3 computeSlotPosition( const MinigamePortalSpawnerComponent& self, int32 slot ) { return test::ReflectedMethod<float3( int32 )>::call( self, kComputeSlotPosition, slot ); }
    };

    /** @struct MinigameSubsystemTestAccess @brief `MinigameSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MinigameSubsystemTestAccess
    {
        static constexpr const utf8* kValidateEntry = "validateEntry";

        static bool validateEntry( const MinigameDef& definition, bool bNetSessionActive ) { return test::ReflectedMethod<bool( const MinigameDef&, bool )>::callStatic<MinigameSubsystem>( kValidateEntry, definition, bNetSessionActive ); }
    };

    bool activateTestFeature( ScopedGameFeature& scope )
    {
        (void)scope;
        return true;
    }

    /** @brief 한 판 임시 상태(번 돈)를 쥐고 결과로만 내보내는 미니게임 디렉터입니다 — 디렉터 계약 ③ 의 시험 대역. */
    class MinigameDirectorTestComponent final : public MatchGameModeComponent
    {
    public:
        int64 _roundMoney{ 0 }; ///< 한 판 임시 지갑 — 바탕 판에 쓰지 않는다

        explicit MinigameDirectorTestComponent( sw::GameObject& owner )
            : MatchGameModeComponent( owner, Duration::zero() ) // 결과를 보이지 않고 바로 끝낸다
        {
        }

        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override { outListValue.push_back( MinigameResultValue{ hashed_string( "gold" ), _roundMoney } ); }
        void finishMatchForTest() { finishMatch( MatchResult::Win ); }

    protected:
        void serializeGameState( StateIO& io ) override { (void)io; }
        bool startGame() override { return true; }
        void updateMatch( GameSeconds frameTime ) override { (void)frameTime; }
    };

    constexpr string_view kValidXML = R"(<Minigame name="arcade" map="testproject/minigame/arcade.scene.xml" entry="SceneSwitch" features="TestFeature"
        inputMap="testproject/input/arcade.input.xml" inputContexts="arcade,menu" ui="testproject/minigame/hud.ui.xml" uiTheme="pixel"/>)";

    /** @brief 정의 줄 @p linesXML 을 목록 파일(`<Minigames>`)의 글로 감쌉니다. */
    string makeCatalogText( string_view linesXML )
    {
        StringBuilder<constant::buffer::kMax1024> text;
        text.append( "<Minigames>" ).append( linesXML ).append( "</Minigames>" );
        return text.toString();
    }

    /** @brief 정의 한 줄을 목록 파일의 읽기로 읽습니다. */
    bool loadMinigame( string_view lineXML, MinigameDef& outDefinition )
    {
        MinigameCatalog catalog;
        if ( catalog.loadFromDetachedText( makeCatalogText( lineXML ), "test.minigames.xml" ) == false )
            return false;
        outDefinition = catalog.getMinigames().front();
        return true;
    }

    /** @brief 이름 · 들어가는 방식만 있는 정의입니다(스택은 맵 · 기능을 보지 않는다). */
    MinigameDef makeMinigame( string_view name, SceneEntryMode entry )
    {
        MinigameDef definition;
        definition._name  = hashed_string( name );
        definition._entry = entry;
        return definition;
    }

    /** @brief 찍은 씬을 쥔 씬 전환 칸의 돌아올 자리입니다. @p bSaveSnapshot 이면 세이브에 실을 봉투도 찍었다. */
    MinigameReturnPoint makeSuspendedScene( string_view scenePath, bool bSaveSnapshot )
    {
        SuspendedScene suspended;
        suspended._scenePath = string( scenePath );
        suspended._snapshot  = { 1, 2, 3 };
        if ( bSaveSnapshot )
            suspended._saveSnapshot = { 4, 5 };
        return MinigameReturnPoint{ std::move( suspended ) };
    }

    /** @brief 저장을 막는 정의의 씬 전환 칸을 쌓습니다(`MinigameSubsystem::enter` 의 쌓기). */
    void pushBlockingFrame( MinigameStack& stack, SaveBlockList& saveBlockList, string_view name, string_view scenePath )
    {
        MinigameDef definition   = makeMinigame( name, SceneEntryMode::SceneSwitch );
        definition._bSaveAllowed = false;
        stack.push( MinigameFrame{ std::move( definition ), makeSuspendedScene( scenePath, false ) }, saveBlockList );
    }
} // namespace

/** @brief [MinigameTest] 정의 한 줄의 속성을 읽는다 — 목록은 쉼표로 가른다 */
SW_TEST_CASE( MinigameTest, ReadsDefinition )
{
    MinigameDef definition;
    SW_REQUIRE_TRUE( loadMinigame( kValidXML, definition ) );
    SW_EXPECT_EQUAL( string( "arcade" ), string( definition._name.view() ) );
    SW_EXPECT_EQUAL( string( "testproject/minigame/arcade.scene.xml" ), definition._map.get() );
    SW_EXPECT_TRUE( definition._entry == SceneEntryMode::SceneSwitch );
    SW_REQUIRE_TRUE( definition._listFeature.size() == 1 );
    SW_EXPECT_TRUE( definition._listFeature[0] == hashed_string( "TestFeature" ) );
    SW_EXPECT_EQUAL( string( "testproject/input/arcade.input.xml" ), definition._inputMap.get() );
    SW_REQUIRE_TRUE( definition._listInputContext.size() == 2 );
    SW_EXPECT_TRUE( definition._listInputContext[1] == hashed_string( "menu" ) );
    SW_REQUIRE_TRUE( definition._listUI.size() == 1 );
    SW_EXPECT_TRUE( definition._uiTheme == hashed_string( "pixel" ) );
}

/** @brief [MinigameTest] 미니게임은 씬 하나를 켜고 끈다 — 월드 표(`*.worlds.xml`)만 여는 방식(스트리밍 씬 · 데이터 레이어)을 적으면 읽기 오류다 */
SW_TEST_CASE( MinigameTest, WorldOnlyEntryModesAreReadErrors )
{
    for ( const utf8* const pEntry : { "Streaming", "DataLayer" } )
    {
        SW_EXPECT_LOG( "MinigameCatalog.EntryNotAllowed" );
        const string line = StringBuilder<constant::buffer::kMax256>{}.appendFormat( R"(<Minigame name="arcade" map="testproject/minigame/arcade.scene.xml" entry="%#"/>)", pEntry ).toString();
        MinigameDef  definition;
        SW_EXPECT_FALSE( loadMinigame( line, definition ) );
    }
}

/**
 * @brief [MinigameTest] 정의 목록은 공유 캐시의 한 벌이다 — 같은 경로를 다시 받으면 같은 객체이고(허브 입구 · 맵 주인 찾기가 활성화마다 XML 을 다시 읽지 않는다), 다시 읽기는 새 판을 준다
 * @details 음성 대조: 캐시 없이 파일을 바로 읽던 때는 부를 때마다 새 사본이라 두 포인터가 달랐다(hub_portals 에서 활성화마다 모든 정의를 다시 읽었다).
 */
SW_TEST_CASE( MinigameTest, CatalogIsOneSharedCopy )
{
    constexpr const utf8*            kFile = "definitions/arcade.minigames.xml";
    const test::ScopedScratchPack    pack;
    const test::ScopedScratchDomain& domain = pack.getDomain();
    (void)domain.makeDiskFolder( "definitions" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( kFile ), makeCatalogText( kValidXML ) ).has_value() );
    SW_REQUIRE_TRUE( pack.declareData( { kFile } ) );
    const string catalogID = test::ScopedScratchDomain::makeID( kFile ).str();

    const shared_ptr<const MinigameCatalog> pHeld  = SharedAssetCache<MinigameCatalog>::load( catalogID ).snapshot();
    const shared_ptr<const MinigameCatalog> pAgain = SharedAssetCache<MinigameCatalog>::load( catalogID ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );
    SW_EXPECT_TRUE( pHeld.get() == pAgain.get() );
    const MinigameDef* const pHeldDefinition = pHeld->findMinigame( hashed_string( "arcade" ) );
    SW_REQUIRE_NOT_NULL( pHeldDefinition );
    SW_EXPECT_FALSE( pHeldDefinition->hasPortal() );
    SW_EXPECT_NULL( pHeld->findMinigame( hashed_string( "pinball" ) ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( kFile ), makeCatalogText( R"(<Minigame name="arcade" map="a/a.scene.xml" entry="SceneSwitch" portalSlot="2"/>)" ) ).has_value() );
    SW_REQUIRE_TRUE( SharedAssetCache<MinigameCatalog>::reloadShared( catalogID ) );
    const shared_ptr<const MinigameCatalog> pFresh = SharedAssetCache<MinigameCatalog>::load( catalogID ).snapshot();
    SW_REQUIRE_TRUE( pFresh != nullptr );
    const MinigameDef* const pFreshDefinition = pFresh->findMinigame( hashed_string( "arcade" ) );
    SW_REQUIRE_NOT_NULL( pFreshDefinition );
    SW_EXPECT_EQUAL( 2, pFreshDefinition->_portalSlot );
    SW_EXPECT_FALSE( pHeldDefinition->hasPortal() ); // 쥔 판은 바뀌지 않는다
}

/**
 * @brief [MinigameTest] 정의가 적은 입력 맵은 게임 설정의 줄 뒤에 정의 차례로 붙고, 여럿이 적은 맵은 한 번만 든다 — 설정 파일에는 미니게임의 맵을 적지 않는다
 * @details 쿠킹 · 입력 맵 패널이 받는 목록(`InputMapSourceList::collectAssets`)과 게임이 설 때의 이어 붙이기(`appendRegistered`)를 함께 본다. 음성 대조: 등록 줄이 없으면 설정 줄 하나만 남는다.
 */
SW_TEST_CASE( MinigameTest, InputMapsFollowTheSettingsLines )
{
    constexpr const utf8*            kSettingsFile = "definitions/arcade.gamesettings.xml";
    constexpr const utf8*            kMinigameFile = "definitions/arcade.minigames.xml";
    const test::ScopedScratchPack    pack;
    const test::ScopedScratchDomain& domain = pack.getDomain();
    (void)domain.makeDiskFolder( "definitions" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( kSettingsFile ), R"(<GameSettings><inputMap path="testproject/input/common.input.xml"/></GameSettings>)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( kMinigameFile ), makeCatalogText( R"(<Minigame name="a" map="a/a.scene.xml" entry="SceneSwitch" inputMap="testproject/input/shared.input.xml"/>
        <Minigame name="b" map="a/b.scene.xml" entry="SceneSwitch"/>
        <Minigame name="c" map="a/c.scene.xml" entry="SceneSwitch" inputMap="testproject/input/shared.input.xml"/>
        <Minigame name="d" map="a/d.scene.xml" entry="SceneSwitch" inputMap="testproject/input/own.input.xml"/>)" ) )
                         .has_value() );
    SW_REQUIRE_TRUE( pack.declareData( { kSettingsFile, kMinigameFile } ) );

    const vector<AssetID> listExpected{ AssetID{ "testproject/input/common.input.xml" }, AssetID{ "testproject/input/shared.input.xml" }, AssetID{ "testproject/input/own.input.xml" } };
    vector<AssetID>       listAsset;
    SW_REQUIRE_TRUE( InputMapSourceList::collectAssets( test::ScopedScratchDomain::makeID( kSettingsFile ), listAsset ) );
    SW_EXPECT_TRUE( listAsset == listExpected );

    vector<AssetID> listGameStart{ listExpected.front() };
    SW_REQUIRE_TRUE( InputMapSourceList::appendRegistered( test::ScopedScratchDomain::kDomain, listGameStart ) );
    SW_EXPECT_TRUE( listGameStart == listExpected );
}

/** @brief [MinigameTest] 한 파일에 겹친 이름은 읽기 오류다 — 파일째 거절하고 앞 내용을 그대로 둔다 */
SW_TEST_CASE( MinigameTest, RepeatedNameIsReadError )
{
    MinigameCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( makeCatalogText( kValidXML ), "test.minigames.xml" ) );
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_LOG( "XMLCatalog.DuplicateID" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( makeCatalogText( R"(<Minigame name="a" map="a/a.scene.xml" entry="SceneSwitch"/><Minigame name="a" map="a/b.scene.xml" entry="SceneSwitch"/>)" ), "test.minigames.xml" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, catalog.getMinigames().size() );
    SW_EXPECT_NOT_NULL( catalog.findMinigame( hashed_string( "arcade" ) ) );
}

/** @brief [MinigameTest] 한 파일에 겹친 허브 입구 자리는 읽기 오류다. 자리를 적지 않은 정의는 여럿이어도 된다 */
SW_TEST_CASE( MinigameTest, RepeatedPortalSlotIsReadError )
{
    MinigameCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( makeCatalogText( R"(<Minigame name="a" map="a/a.scene.xml" entry="SceneSwitch"/><Minigame name="b" map="a/b.scene.xml" entry="SceneSwitch"/>)" ), "test.minigames.xml" ) );
    SW_EXPECT_LOG( "XMLCatalog.DuplicateID" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( makeCatalogText( R"(<Minigame name="a" map="a/a.scene.xml" entry="SceneSwitch" portalSlot="3"/><Minigame name="b" map="a/b.scene.xml" entry="SceneSwitch" portalSlot="3"/>)" ), "test.minigames.xml" ) );
}

/** @brief [MinigameTest] 게임이 함께 싣는 두 팩의 목록은 이름도 허브 입구 자리도 겹치지 않아야 한다. 자리를 적지 않은 정의끼리는 겹침이 아니다 */
SW_TEST_CASE( MinigameTest, TwoPacksMayNotShareANameOrAPortalSlot )
{
    MinigameCatalog first;
    MinigameCatalog other;
    MinigameCatalog sameName;
    MinigameCatalog sameSlot;
    SW_REQUIRE_TRUE( first.loadFromDetachedText( makeCatalogText( R"(<Minigame name="a" map="a/a.scene.xml" entry="SceneSwitch" portalSlot="3"/><Minigame name="b" map="a/b.scene.xml" entry="SceneSwitch"/>)" ), "a.minigames.xml" ) );
    SW_REQUIRE_TRUE( other.loadFromDetachedText( makeCatalogText( R"(<Minigame name="c" map="a/c.scene.xml" entry="SceneSwitch"/><Minigame name="d" map="a/d.scene.xml" entry="SceneSwitch" portalSlot="4"/>)" ), "b.minigames.xml" ) );
    SW_REQUIRE_TRUE( sameName.loadFromDetachedText( makeCatalogText( R"(<Minigame name="b" map="a/c.scene.xml" entry="SceneSwitch"/>)" ), "b.minigames.xml" ) );
    SW_REQUIRE_TRUE( sameSlot.loadFromDetachedText( makeCatalogText( R"(<Minigame name="c" map="a/c.scene.xml" entry="SceneSwitch" portalSlot="3"/>)" ), "b.minigames.xml" ) );
    SW_EXPECT_TRUE( other.validateDistinctFrom( first ).has_value() );
    SW_EXPECT_TRUE( sameName.validateDistinctFrom( first ).error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_TRUE( sameSlot.validateDistinctFrom( first ).error().type() == Error::Type::AlreadyExists );
}

/** @brief [MinigameTest] 허브 입구: portalSlot 을 적은 정의만 입구를 가지고, 자리 순으로 든다 */
SW_TEST_CASE( MinigameTest, PortalSlotsAreOrdered )
{
    MinigameDef plain;
    SW_REQUIRE_TRUE( loadMinigame( kValidXML, plain ) );
    SW_EXPECT_FALSE( plain.hasPortal() );
    MinigameDef second;
    MinigameDef first;
    SW_REQUIRE_TRUE( loadMinigame( R"(<Minigame name="b" map="a/b.scene.xml" entry="SceneSwitch" portalSlot="9"/>)", second ) );
    SW_REQUIRE_TRUE( loadMinigame( R"(<Minigame name="a" map="a/a.scene.xml" entry="SceneSwitch" portalSlot="0"/>)", first ) );
    SW_EXPECT_TRUE( second.hasPortal() );
    vector<MinigameDef> listPortal;
    MinigameDef::insertPortal( listPortal, second );
    MinigameDef::insertPortal( listPortal, first );
    SW_REQUIRE_TRUE( listPortal.size() == 2 );
    SW_EXPECT_TRUE( listPortal[0]._name == hashed_string( "a" ) );

    // 자리: 열(기본 8)을 넘으면 다음 줄(Z)이다.
    GameObject                           spawnerOwner;
    const MinigamePortalSpawnerComponent spawner{ spawnerOwner };
    const float3                         firstPosition  = MinigamePortalSpawnerComponentTestAccess::computeSlotPosition( spawner, listPortal[0]._portalSlot );
    const float3                         secondPosition = MinigamePortalSpawnerComponentTestAccess::computeSlotPosition( spawner, listPortal[1]._portalSlot );
    SW_EXPECT_EQUAL( 0.0f, firstPosition._x );
    SW_EXPECT_EQUAL( 7.0f, secondPosition._x );
    SW_EXPECT_EQUAL( 7.0f, secondPosition._z );
}

/** @brief [MinigameTest] 필수 칸(map)이 빠진 파일은 읽지 않는다 */
SW_TEST_CASE( MinigameTest, MissingMapIsReadError )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    MinigameDef definition;
    SW_EXPECT_FALSE( loadMinigame( R"(<Minigame name="x" entry="SceneSwitch"/>)", definition ) );
}

/** @brief [MinigameTest] 모르는 속성(옛 이름 kits 포함) · 원소(지운 `<GameMode>` 포함)는 읽기 오류다(오타 · 옛 데이터가 조용히 빠지지 않는다) */
SW_TEST_CASE( MinigameTest, UnknownNamesAreReadErrors )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    MinigameDef definition;
    SW_EXPECT_FALSE( loadMinigame( R"(<Minigame name="x" map="a/b.scene.xml" entry="SceneSwitch" kits="Typo"/>)", definition ) );
    SW_EXPECT_FALSE( loadMinigame( R"(<Minigame name="x" map="a/b.scene.xml" entry="SceneSwitch"><GameMode type="A"/></Minigame>)", definition ) );
}

/** @brief [MinigameTest] 검사: 등록된 기능 · 있는 맵 · 있는 UI 면 통과하고, 모르는 기능 · 겹친 기능 · 빠진 맵은 진다 */
SW_TEST_CASE( MinigameTest, ValidatesFeaturesAndMap )
{
    const test::ScopedScratchDomain domain;
    for ( const utf8* pFile : { "minigame/arcade.scene.xml", "minigame/hud.ui.xml" } )
    {
        const AbsolutePath path = domain.makeDiskPath( pFile );
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<Scene/>" ).has_value() );
    }
    GameFeatureSubsystem                            features;
    static const GameFeatureSubsystem::Registration s_testFeature{ "TestFeature", &activateTestFeature };
    const Subscription                              testFeature = features.subscribeEntry( &s_testFeature );
    SW_REQUIRE_TRUE( testFeature.isActive() );

    MinigameDef definition;
    SW_REQUIRE_TRUE( loadMinigame( kValidXML, definition ) );
    SW_EXPECT_TRUE( definition.validate( features, "arcade.minigames.xml" ) );

    SW_EXPECT_LOG( "MinigameDef.UnknownFeature" );
    SW_EXPECT_LOG( "MinigameDef.DuplicateName" );
    SW_EXPECT_LOG( "SceneEntryDef.MapMissing" );
    MinigameDef broken;
    SW_REQUIRE_TRUE( loadMinigame( R"(<Minigame name="x" map="testproject/minigame/none.scene.xml" entry="SceneSwitch" features="TestFeature,testfeature,NoSuchFeature"/>)", broken ) );
    SW_EXPECT_FALSE( broken.validate( features, "x.minigames.xml" ) );
}

/** @brief [MinigameTest] 가상 커서 레이어와 그 스틱을 묶은 레이어를 함께 켜는 정의는 거절하고, 커서 레이어만 켜는 정의는 받는다 */
SW_TEST_CASE( MinigameTest, RefusesCursorLayerBesideTheLayerThatBindsItsStick )
{
    InputMap inputMap;
    SW_REQUIRE_TRUE( inputMap.loadFromDetachedText( R"(<InputMap>
  <layers><layer name="Movement" enabled="1"/><layer name="Command" enabled="0" virtualCursor="Left"/></layers>
  <action name="Walk" layer="Movement"><stick stick="Left" deadzone="0.15"/></action>
  <action name="Command.Select" layer="Command" trigger="Pressed"><bind source="Mouse" code="Left"/></action>
</InputMap>)",
                                                    "MinigameTest" ) );
    MinigameDef definition;
    definition._listInputContext = { hashed_string( "Command" ) };
    SW_EXPECT_TRUE( definition.validateInputLayers( inputMap, "x.minigames.xml" ) );
    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_LOG( "MinigameDef.InputContextsConflict" );
    definition._listInputContext.push_back( hashed_string( "Movement" ) );
    SW_EXPECT_FALSE( definition.validateInputLayers( inputMap, "x.minigames.xml" ) );
}

/** @brief [MinigameTest] 쌓기: 맨 위가 켜진 미니게임이고 그 아래가 덮인 미니게임이다. 꺼내면 위부터 나오고, 빈 스택에서 꺼내기는 거절된다 */
SW_TEST_CASE( MinigameTest, StackPushesAndPopsFromTheTop )
{
    SaveBlockList saveBlockList;
    MinigameStack stack;
    MinigameFrame popped;
    SW_EXPECT_TRUE( stack.isEmpty() );
    SW_EXPECT_FALSE( stack.pop( popped ) ); // 빈 스택 나가기 — 나갈 칸이 없다
    SW_EXPECT_NULL( stack.findTop() );

    stack.push( MinigameFrame{ makeMinigame( "board", SceneEntryMode::SceneSwitch ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, saveBlockList );
    stack.push( MinigameFrame{ makeMinigame( "cardtable", SceneEntryMode::SubLevel ), MinigameReturnPoint{ MinigameSubLevelReturn{ "game/maps/test/board.scene.xml", hashed_string( "cardtable" ) } } }, saveBlockList );
    SW_EXPECT_EQUAL( 2u, stack.getDepth() );
    SW_REQUIRE_NOT_NULL( stack.findTop() );
    SW_EXPECT_TRUE( stack.findTop()->_definition._name == hashed_string( "cardtable" ) );
    SW_REQUIRE_NOT_NULL( stack.findCovered() );
    SW_EXPECT_TRUE( stack.findCovered()->_definition._name == hashed_string( "board" ) ); // 나올 때 다시 켤 정의

    SW_REQUIRE_TRUE( stack.pop( popped ) );
    SW_EXPECT_TRUE( popped._definition._name == hashed_string( "cardtable" ) );
    const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &popped._returnPoint );
    SW_REQUIRE_NOT_NULL( pSubLevel );
    SW_EXPECT_TRUE( pSubLevel->_subLevelName == hashed_string( "cardtable" ) );
    SW_REQUIRE_TRUE( stack.pop( popped ) );
    SW_EXPECT_TRUE( std::holds_alternative<MinigameEntranceReturn>( popped._returnPoint ) ); // 돌아올 씬 없이 들어간 칸 — 입구 씬으로 나간다
    SW_EXPECT_TRUE( stack.isEmpty() );
}

/** @brief [MinigameTest] 매치형 칸(matchMode · matchBoard · matchScore)은 한 벌이고 씬 전환이어야 한다 — 하나만 적은 정의는 진다 */
SW_TEST_CASE( MinigameTest, MatchSettingsComeTogether )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              path = domain.makeDiskPath( "minigame/arena.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<Scene/>" ).has_value() );
    const GameFeatureSubsystem features;

    MinigameDef match;
    SW_REQUIRE_TRUE( loadMinigame( R"(<Minigame name="match" map="testproject/minigame/arena.scene.xml" entry="SceneSwitch" saveAllowed="false" matchMode="solo" matchBoard="kills" matchScore="kills"/>)", match ) );
    SW_EXPECT_TRUE( match.isMatch() );
    SW_EXPECT_TRUE( match.validate( features, "match.minigames.xml" ) );

    SW_EXPECT_LOG( "MinigameDef.MatchIncomplete" );
    MinigameDef partial;
    SW_REQUIRE_TRUE( loadMinigame( R"(<Minigame name="match" map="testproject/minigame/arena.scene.xml" entry="SceneSwitch" saveAllowed="false" matchMode="solo"/>)", partial ) );
    SW_EXPECT_FALSE( partial.validate( features, "match.minigames.xml" ) );
}

/** @brief [MinigameTest] 매치 칸의 점수 값은 바탕 판 보상 목록에서 빠진다(점수는 매치 서버가 낸다) — 배정 없이 선 칸은 값 목록을 그대로 둔다 */
SW_TEST_CASE( MinigameTest, MatchScoreLeavesTheRewardValues )
{
    MinigameFrame frame{ makeMinigame( "match", SceneEntryMode::SceneSwitch ), MinigameReturnPoint{ MinigameEntranceReturn{} } };
    frame._definition._matchMode  = "solo";
    frame._definition._matchBoard = "kills";
    frame._definition._matchScore = hashed_string( "kills" );

    vector<MinigameResultValue> listValue{
        MinigameResultValue{hashed_string( "kills" ), 7},
        MinigameResultValue{ hashed_string( "gold" ), 2}
    };
    frame.removeMatchScore( listValue ); // 배정 없이 선 칸(서버가 첫 판으로 띄운 것)
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listValue.size() ) );

    frame._matchID = 41;
    frame.removeMatchScore( listValue );
    SW_REQUIRE_TRUE( listValue.size() == 1 );
    SW_EXPECT_TRUE( listValue[0]._name == hashed_string( "gold" ) );

    SaveBlockList saveBlockList;
    MinigameStack stack;
    SW_EXPECT_EQUAL( uint64{ 0 }, stack.findMatchID() );
    stack.push( std::move( frame ), saveBlockList );
    SW_EXPECT_EQUAL( uint64{ 41 }, stack.findMatchID() );
}

/** @brief [MinigameTest] 깊이 한도: 한도까지만 쌓을 수 있고, 한도가 없으면(0 — 설정 빠짐) 하나도 쌓지 않는다(기본값으로 메우지 않는다) */
SW_TEST_CASE( MinigameTest, StackDepthLimitIsEnforced )
{
    SaveBlockList saveBlockList;
    MinigameStack stack;
    SW_EXPECT_FALSE( stack.canPush( 0 ) );
    SW_EXPECT_TRUE( stack.canPush( 2 ) );
    stack.push( MinigameFrame{ makeMinigame( "a", SceneEntryMode::SceneSwitch ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, saveBlockList );
    SW_EXPECT_TRUE( stack.canPush( 2 ) );
    stack.push( MinigameFrame{ makeMinigame( "b", SceneEntryMode::SceneSwitch ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, saveBlockList );
    SW_EXPECT_FALSE( stack.canPush( 2 ) );
}

/** @brief [MinigameTest] 교체(마리오 파티식): 맨 위 칸의 미니게임만 바뀌고 돌아올 자리(찍은 씬 · 저장 막기)는 그대로다 */
SW_TEST_CASE( MinigameTest, SwitchKeepsTheReturnPoint )
{
    SaveBlockList saveBlockList;
    MinigameStack stack;
    pushBlockingFrame( stack, saveBlockList, "round1", "game/maps/test/board.scene.xml" );
    MinigameFrame* const pTop = stack.findTop();
    SW_REQUIRE_NOT_NULL( pTop );
    pTop->_definition = makeMinigame( "round2", SceneEntryMode::SceneSwitch ); // MinigameSubsystem::switchTo 가 하는 바꿈
    pTop->updateSaveBlock( saveBlockList );
    SW_EXPECT_EQUAL( 1u, stack.getDepth() );
    SW_EXPECT_TRUE( saveBlockList.isBlocked() ); // 새 정의는 저장을 허락하지만 들어올 때 세이브에 실을 봉투를 찍지 않았다
    const SuspendedScene* const pSuspended = std::get_if<SuspendedScene>( &stack.findTop()->_returnPoint );
    SW_REQUIRE_NOT_NULL( pSuspended );
    SW_EXPECT_EQUAL( string( "game/maps/test/board.scene.xml" ), pSuspended->_scenePath );
    SW_EXPECT_TRUE( stack.findTop()->_definition._name == hashed_string( "round2" ) );
}

/** @brief [MinigameTest] 저장 막기: 저장을 막는 정의의 칸이 있는 동안만 막히고, 그 칸을 꺼내 돌아올 자리를 다 쓰면(복원 끝) 풀린다. 허락하는 정의의 칸은 막지 않는다 */
SW_TEST_CASE( MinigameTest, SaveLockIsHeldWhileABlockingFrameExists )
{
    SaveBlockList saveBlockList;
    MinigameStack stack;
    stack.push( MinigameFrame{ makeMinigame( "cardtable", SceneEntryMode::SubLevel ), MinigameReturnPoint{ MinigameSubLevelReturn{ "game/maps/test/town.scene.xml", hashed_string( "cardtable" ) } } }, saveBlockList );
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
    stack.push( MinigameFrame{ makeMinigame( "farm", SceneEntryMode::SceneSwitch ), makeSuspendedScene( "game/maps/test/town.scene.xml", true ) }, saveBlockList );
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
    pushBlockingFrame( stack, saveBlockList, "arcade", "game/maps/test/farm.scene.xml" );
    SW_EXPECT_TRUE( saveBlockList.isBlocked() );
    SW_REQUIRE_NOT_NULL( saveBlockList.findBlockReason() );
    SW_EXPECT_TRUE( *saveBlockList.findBlockReason() == hashed_string( MinigameFrame::kSaveBlockReason ) );
    {
        MinigameFrame leaving;
        SW_REQUIRE_TRUE( stack.pop( leaving ) );
        SW_EXPECT_TRUE( saveBlockList.isBlocked() ); // 나가는 동안(돌아갈 씬을 기다리는 동안) 꺼낸 칸이 막기를 쥔다
    }
    SW_EXPECT_FALSE( saveBlockList.isBlocked() ); // 복원이 끝나 돌아올 자리를 버렸다
}

/** @brief [MinigameTest] 장치 밖 씬 이동(세이브 불러오기 · 타이틀로)은 칸을 모두 비우고 저장 막기를 푼다 */
SW_TEST_CASE( MinigameTest, OutsideTravelClearsTheStack )
{
    SaveBlockList saveBlockList;
    MinigameStack stack;
    pushBlockingFrame( stack, saveBlockList, "arcade", "game/maps/test/town.scene.xml" );
    pushBlockingFrame( stack, saveBlockList, "pinball", "game/maps/test/arcade.scene.xml" );
    SW_EXPECT_TRUE( saveBlockList.isBlocked() );
    stack.clear(); // MinigameSubsystem::clearForOutsideTravel 가 하는 비우기
    SW_EXPECT_TRUE( stack.isEmpty() );
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
}

/** @brief [MinigameTest] 세이브: 칸마다 미니게임 이름 · 돌아올 자리가 왕복하고(찍은 씬은 세이브 봉투만), 같은 미니게임 안인지 견주며, 깨진 바이트는 읽지 않는다 */
SW_TEST_CASE( MinigameTest, SaveStateRoundTripsTheFrames )
{
    SaveBlockList saveBlockList;
    MinigameStack stack;
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( stack.writeSaveState( bytes ) );
    SW_EXPECT_TRUE( bytes.empty() ); // 미니게임 밖의 세이브
    stack.push( MinigameFrame{ makeMinigame( "farm", SceneEntryMode::SceneSwitch ), makeSuspendedScene( "game/maps/test/town.scene.xml", true ) }, saveBlockList );
    stack.push( MinigameFrame{ makeMinigame( "cardtable", SceneEntryMode::SubLevel ), MinigameReturnPoint{ MinigameSubLevelReturn{ "game/maps/test/farm.scene.xml", hashed_string( "cardtable" ) } } }, saveBlockList );
    stack.push( MinigameFrame{ makeMinigame( "pond", SceneEntryMode::SceneSwitch ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, saveBlockList );
    stack.pushResult( "game/maps/test/town.scene.xml", MinigameResult{ hashed_string( "fishing" ), hashed_string( "win" ), { MinigameResultValue{ hashed_string( MinigameResultValue::kMoneyName ), 30, hashed_string( "season" ) } } } );
    SW_REQUIRE_TRUE( stack.writeSaveState( bytes ) );

    MinigameStack::SavedState         state;
    const vector<MinigameSavedFrame>& listFrame = state._listFrame;
    SW_REQUIRE_TRUE( MinigameStack::readSaveState( bytes, state ) );
    // 넘기지 못한 결과는 진행이다 — 받을 씬 · 값까지 세이브에 실린다.
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listResult.size() );
    SW_EXPECT_EQUAL( string( "game/maps/test/town.scene.xml" ), state._listResult[0]._scenePath );
    SW_EXPECT_TRUE( state._listResult[0]._result._minigame == hashed_string( "fishing" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listResult[0]._result._listValue.size() );
    SW_EXPECT_TRUE( state._listResult[0]._result._listValue[0]._amount == 30 );
    SW_EXPECT_TRUE( state._listResult[0]._result._listValue[0]._claimKey == hashed_string( "season" ) ); // 빠지면 쌓인 합을 통째로 다시 준다
    stack.clearResults();
    vector<uint8> noResult;
    SW_REQUIRE_TRUE( stack.writeSaveState( noResult ) ); // 칸 셋 + 결과 수 0
    SW_REQUIRE_TRUE( listFrame.size() == 3 );
    SW_EXPECT_TRUE( listFrame[0]._minigame == hashed_string( "farm" ) );
    const SuspendedScene* const pSuspended = std::get_if<SuspendedScene>( &listFrame[0]._returnPoint );
    SW_REQUIRE_NOT_NULL( pSuspended );
    SW_EXPECT_EQUAL( string( "game/maps/test/town.scene.xml" ), pSuspended->_scenePath );
    SW_EXPECT_TRUE( pSuspended->_snapshot.empty() ); // 스냅숏 목적의 봉투는 다른 실행에서 쓰지 않는다
    SW_EXPECT_TRUE( ( pSuspended->_saveSnapshot == vector<uint8>{ 4, 5 } ) );
    const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &listFrame[1]._returnPoint );
    SW_REQUIRE_NOT_NULL( pSubLevel );
    SW_EXPECT_TRUE( pSubLevel->_subLevelName == hashed_string( "cardtable" ) );
    SW_EXPECT_TRUE( std::holds_alternative<MinigameEntranceReturn>( listFrame[2]._returnPoint ) );

    // 같은 미니게임 안이면 씬을 다시 열지 않고 돌아올 자리만 바꾼다. 칸이 다르면 같은 미니게임이 아니다.
    SW_EXPECT_TRUE( stack.matches( listFrame ) );
    stack.applyReturnPoints( listFrame, saveBlockList );
    const SuspendedScene* const pApplied = std::get_if<SuspendedScene>( &stack.findCovered()->_returnPoint );
    SW_EXPECT_NULL( pApplied ); // 맨 위 바로 아래는 하위 레벨 칸이다
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
    MinigameFrame popped;
    SW_REQUIRE_TRUE( stack.pop( popped ) );
    SW_EXPECT_FALSE( stack.matches( listFrame ) );
    SW_EXPECT_FALSE( MinigameStack{}.matches( listFrame ) );
    SW_EXPECT_TRUE( MinigameStack{}.matches( vector<MinigameSavedFrame>{} ) );

    // 잘린 바이트 · 모르는 갈래는 읽지 않고 받은 목록도 그대로다.
    SW_EXPECT_LOG( "MinigameStack.SaveStateNotRead" );
    vector<uint8> truncated = bytes;
    truncated.pop_back();
    SW_EXPECT_FALSE( MinigameStack::readSaveState( truncated, state ) );
    vector<uint8> unknownType                              = noResult;
    unknownType[unknownType.size() - sizeof( uint32 ) - 1] = 0xFFu; // 마지막 칸(입구)의 갈래 번호 — 뒤는 결과 수뿐이다
    SW_EXPECT_FALSE( MinigameStack::readSaveState( unknownType, state ) );
    SW_EXPECT_TRUE( listFrame.size() == 3 );
}

/** @brief [MinigameTest] 결과 통로: 꺼낸 칸의 이름이 결과의 미니게임이 되고, 결과는 받는 쪽(onFinished)이 구독하는 동안만 닿는다 */
SW_TEST_CASE( MinigameTest, ResultReachesSubscribers )
{
    MinigameSubsystem::FinishedDelegate finished;
    vector<MinigameResult>              listReceived;
    Subscription                        subscription = finished.add( SW_DELEGATE_LAMBDA( Delegate<void( const MinigameResult& )>, [&listReceived]( const MinigameResult& result )
    { listReceived.push_back( result ); } ) );
    SaveBlockList                       saveBlockList;
    MinigameStack                       stack;
    stack.push( MinigameFrame{ makeMinigame( "fishing", SceneEntryMode::SceneSwitch ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, saveBlockList );
    MinigameFrame popped;
    SW_REQUIRE_TRUE( stack.pop( popped ) );
    finished.broadcast( MinigameResult{ popped._definition._name, hashed_string( "win" ), {} } );
    SW_REQUIRE_TRUE( listReceived.size() == 1 );
    SW_EXPECT_TRUE( listReceived[0]._minigame == hashed_string( "fishing" ) );
    SW_EXPECT_TRUE( listReceived[0]._resultName == hashed_string( "win" ) );
    subscription.reset();
    finished.broadcast( MinigameResult{ hashed_string( "fishing" ), hashed_string( "lose" ), {} } );
    SW_EXPECT_TRUE( listReceived.size() == 1 );
}

/** @brief [MinigameTest] 넘기지 못한 결과는 칸을 비워도(바깥 이동) 남고, 받을 씬에서 건 순서로 한 번만 꺼내지며, 진행이 갈리면 버린다 */
SW_TEST_CASE( MinigameTest, PendingResultWaitsForItsScene )
{
    const string  town( "game/maps/test/town.scene.xml" );
    MinigameStack stack;
    stack.pushResult( town, MinigameResult{ hashed_string( "fishing" ), hashed_string( "win" ), {} } );
    stack.pushResult( town, MinigameResult{ hashed_string( "kart" ), hashed_string( "lose" ), {} } );
    stack.clear(); // MinigameSubsystem::clearForOutsideTravel 가 하는 비우기
    SW_EXPECT_TRUE( stack.takeResults( string( "game/maps/test/arcade.scene.xml" ) ).empty() );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getResultCount() );
    const vector<MinigameResult> listTaken = stack.takeResults( town );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listTaken.size() );
    SW_EXPECT_TRUE( listTaken[0]._minigame == hashed_string( "fishing" ) );
    SW_EXPECT_TRUE( listTaken[1]._minigame == hashed_string( "kart" ) );
    SW_EXPECT_TRUE( stack.takeResults( town ).empty() ); // 한 번만
    stack.pushResult( town, MinigameResult{ hashed_string( "fishing" ), hashed_string( "win" ), {} } );
    stack.clearResults(); // 세이브를 되살렸다 · 게임이 끝났다
    SW_EXPECT_TRUE( stack.takeResults( town ).empty() );
}

/** @brief [MinigameTest] 결과 값 목록: 디렉터가 쥔 한 판 임시 상태가 결과의 값으로만 실려 받는 쪽에 닿는다(디렉터 계약 ③) */
SW_TEST_CASE( MinigameTest, ResultCarriesDirectorOwnedValues )
{
    GameObject                    directorOwner;
    MinigameDirectorTestComponent director{ directorOwner };
    director._roundMoney = 120;
    vector<MinigameResultValue> listValue;
    director.collectMinigameResult( listValue );
    MinigameSubsystem::FinishedDelegate finished;
    vector<MinigameResult>              listReceived;
    Subscription                        subscription = finished.add( SW_DELEGATE_LAMBDA( Delegate<void( const MinigameResult& )>, [&listReceived]( const MinigameResult& result )
    { listReceived.push_back( result ); } ) );
    finished.broadcast( MinigameResult{ hashed_string( "fishing" ), hashed_string( "win" ), std::move( listValue ) } );
    SW_REQUIRE_TRUE( listReceived.size() == 1 );
    SW_REQUIRE_TRUE( listReceived[0]._listValue.size() == 1 );
    SW_EXPECT_TRUE( listReceived[0]._listValue[0]._name == hashed_string( "gold" ) );
    SW_EXPECT_TRUE( listReceived[0]._listValue[0]._amount == 120 );
}

/** @brief [MinigameTest] 번 돈은 공통 값 이름으로 나가고 손해 · 본전은 나가지 않는다 — 통화 보상은 0 보다 커야 한다 */
SW_TEST_CASE( MinigameTest, MoneyResultSkipsLoss )
{
    vector<MinigameResultValue> listValue;
    MinigameResultValue::addMoney( listValue, -30 );
    MinigameResultValue::addMoney( listValue, 0 );
    SW_EXPECT_TRUE( listValue.empty() );
    MinigameResultValue::addMoney( listValue, 45 );
    SW_REQUIRE_TRUE( listValue.size() == 1 );
    SW_EXPECT_TRUE( listValue[0]._name == hashed_string( MinigameResultValue::kMoneyName ) );
    SW_EXPECT_TRUE( listValue[0]._amount == 45 );
}

/** @brief [MinigameTest] 디렉터 계약 ③: 켜진 미니게임이 없는 판(허브 · 미니게임 흐름 없음)에서 끝내기는 오류로 거절된다(조용히 무시하지 않는다) */
SW_TEST_CASE( MinigameTest, FinishWithoutActiveMinigameIsRefused )
{
    GameObject                    directorOwner;
    MinigameDirectorTestComponent director{ directorOwner };
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    director.finishMatchForTest();
    SW_EXPECT_TRUE( director.isMatchEnded() );
}

/** @brief [MinigameTest] 하위 레벨 미니게임이 위에 있으면 바탕 씬의 디렉터는 그 미니게임의 것이 아니고, 씬 전환이면 활성 씬의 디렉터가 모두 그 미니게임의 것이다 */
SW_TEST_CASE( MinigameTest, BaseGameObjectIsOutsideTheSubLevelMinigame )
{
    Scene             scene{ "Hub" };
    const GameObject* pDirector = scene.getObjectManager()->createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_EXPECT_TRUE( MinigameSubsystem::isInMinigame( MinigameReturnPoint{ MinigameEntranceReturn{} }, *pDirector ) );
    SW_EXPECT_FALSE( MinigameSubsystem::isInMinigame( MinigameReturnPoint{
                                                          MinigameSubLevelReturn{ string( "game/maps/test/hub.scene.xml" ), hashed_string( "cardtable" ) }
    },
                                                      *pDirector ) );
}

/** @brief [MinigameTest] 넷 세션이 열린 인스턴스에서 씬 전환 진입은 오류로 거절되고(폴백 없음), 하위 레벨 진입과 혼자 하는 게임의 씬 전환은 받는다 */
SW_TEST_CASE( MinigameTest, SceneSwitchIsRefusedInANetSession )
{
    SW_EXPECT_LOG( "MinigameSubsystem.SceneSwitchInNetSession" );
    SW_EXPECT_FALSE( MinigameSubsystemTestAccess::validateEntry( makeMinigame( "arcade", SceneEntryMode::SceneSwitch ), true ) );
    SW_EXPECT_TRUE( MinigameSubsystemTestAccess::validateEntry( makeMinigame( "cardtable", SceneEntryMode::SubLevel ), true ) );
    SW_EXPECT_TRUE( MinigameSubsystemTestAccess::validateEntry( makeMinigame( "arcade", SceneEntryMode::SceneSwitch ), false ) );
}

/** @brief [MinigameTest] 하위 레벨을 얹는 자리는 절대 자리다 — 원점을 옮긴 월드에서도 입구 사물의 절대 자리에 선다(하위 레벨 서비스가 지금 원점을 뺀다) */
SW_TEST_CASE( MinigameTest, AnchorPlacementIsAbsolute )
{
    Scene       scene{ "Hub" };
    GameObject* pAnchor = scene.getObjectManager()->createGameObject( hashed_string( "Arcade" ) );
    SW_REQUIRE_NOT_NULL( pAnchor );
    pAnchor->addComponent<SceneComponent>()->setWorldPosition( float3{ 1010.0f, 2.0f, 520.0f } );
    SW_REQUIRE_TRUE( scene.shiftWorldOrigin( double3{ 1000.0, 0.0, 500.0 } ) );
    SW_EXPECT_EQUAL( 10.0f, pAnchor->getPrimarySceneComponent()->getWorldPosition()._x );
    const optional<SubLevelPlacement> placement = MinigameSubsystem::makeAnchorPlacement( *pAnchor );
    SW_REQUIRE_TRUE( placement.has_value() );
    SW_EXPECT_EQUAL( 1010.0f, placement->_position._x );
    SW_EXPECT_EQUAL( 2.0f, placement->_position._y );
    SW_EXPECT_EQUAL( 520.0f, placement->_position._z );
}

/** @brief [MinigameTest] 게임의 미니게임 정의 파일은 팩 매니페스트가 모두 선언한다 — 줄이 없으면 진입 · 허브 입구 · 시나리오가 돌려야 "선언되지 않았다" 로 진다 */
SW_TEST_CASE( MinigameTest, EveryGameDefinitionFileIsDeclaredInThePack )
{
    const AbsolutePath&                               contentRoot = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
    const expected<shared_ptr<const ContentPackList>> packs       = ContentPackList::loadCached( "game" );
    SW_REQUIRE_TRUE( packs.has_value() );
    const expected<vector<string>> listAssetID = ( *packs )->resolveTypeInEveryPack( MinigameCatalog::kDataType );
    SW_REQUIRE_TRUE( listAssetID.has_value() );
    vector<AbsolutePath> listDeclared;
    for ( const string& assetID : *listAssetID )
    {
        listDeclared.push_back( AssetPaths::joinContentPath( contentRoot, assetID ) );
        // 런타임이 읽는 길로 읽는다 — 깨진 XML · 모르는 속성 · 겹친 이름과 입구 자리도 여기서 진다
        const SharedAssetRef<MinigameCatalog> pCatalog = SharedAssetCache<MinigameCatalog>::load( assetID );
        SW_EXPECT_EQUAL( string(), pCatalog != nullptr ? string() : assetID );
    }
    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( AssetPaths::joinContentPath( contentRoot, "game" ), ".minigames.xml", listFile, ScanDepth::Recursive ) );
    SW_REQUIRE_TRUE( listFile.empty() == false ); // 하나도 못 모으면 아래 검사가 빈 채로 지나간다
    for ( const AbsolutePath& file : listFile )
    {
        if ( VectorUtil::contains( listDeclared, file ) == false )
            SW_EXPECT_EQUAL( string(), string( file.str() ) ); // 선언이 빠진 파일이 실패 글에 보인다
    }
}

SW_TEST_FILE_END()
