// CustomizationScreenTest — 게임 안 꾸미기 화면이 위젯 조작을 외형 컴포넌트에 바로 입히고, 취소하면 열 때의 선택으로, 적용하면 고른 선택으로 남는다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/RotatorWidget.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Client/Appearance/CustomizationScreen.h"
#include "Game/Framework/Client/Appearance/WardrobeComponent.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCustomizationScreen )

using namespace sw;

namespace
{
    /** @struct CustomizationScreenTestAccess @brief `CustomizationScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CustomizationScreenTestAccess
    {
        static constexpr const utf8* kBind = "bind";

        static bool bind( CustomizationScreen& self, WardrobeComponent& wardrobe, GameObjectHandle user ) { return test::ReflectedMethod<bool( WardrobeComponent&, GameObjectHandle )>::call( self, kBind, wardrobe, user ); }
    };

    /** @struct RotatorWidgetTestAccess @brief `RotatorWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RotatorWidgetTestAccess
    {
        static constexpr const utf8* kStepSelection = "stepSelection";

        static bool stepSelection( RotatorWidget& self, int32 step ) { return test::ReflectedMethod<bool( int32 )>::call( self, kStepSelection, step ); }
    };

    struct CustomizationScreenTestUtil
    {
        static void load( AppearanceDatabase& database, const ItemCatalog& catalog )
        {
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)", "test" ) );
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<CustomizationSchemaCatalog>
                <Schema id="Human">
                  <Slider name="Height" min="0" max="2" default="1"/>
                  <Color name="Dye" default="1 0 0 1"/>
                  <Choice name="Style" default="Short"><Option name="Short"/><Option name="Long"/></Choice>
                  <Choice name="Voice" default="Default"><Option name="Default"/><Option name="Deep" voiceSound="Voice.Deep"/></Choice>
                </Schema>
            </CustomizationSchemaCatalog>)",
                                                                   "test" ) );
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<SkinLayerCatalog>
                <SkinLayer id="rose" category="Tattoo" mask="rose.dds" placeable="true"/>
            </SkinLayerCatalog>)",
                                                                   "test" ) );
            SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( R"(<CharacterAppearanceCatalog>
                <CharacterAppearance id="Base" schema="Human" bodyType="Male" bodyShape="Average"/>
            </CharacterAppearanceCatalog>)",
                                                                   "test" ) );
            SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( database, catalog ) );
        }

        static string encodeSelection( const CharacterAppearanceComponent& appearance, const AppearanceDatabase& database )
        {
            AppearanceSelection selection;
            appearance.captureSelection( selection );
            return AppearanceSelection::encode( selection, database );
        }

        static unique_ptr<Widget> makeDocument()
        {
            unique_ptr<BoxPanel> root = make_unique<BoxPanel>();
            unique_ptr<BoxPanel> rows = make_unique<BoxPanel>();
            rows->setName( hashed_string( CustomizationScreen::kRowsName ) );
            (void)root->addChild( std::move( rows ) );
            return root;
        }
    };
} // namespace

/** @brief [CustomizationScreenTest] 줄마다 스키마 매개변수 하나(자유색은 채널 셋)이고, 취소는 열 때의 선택으로 되돌리고 적용은 고른 선택을 남긴다 */
SW_TEST_CASE( CustomizationScreenTest, CancelRestoresAndApplyKeeps )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" ); // 몸 부품이 없는 차림이다(값만 본다)
    SW_EXPECT_LOG( "Wardrobe.NoInteractable" );                  // 화면을 손으로 연다
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 손으로 여니 문서 칸이 비었다
    constexpr float32  kStep = 1.0f / 60.0f;
    ItemCatalog        catalog;
    AppearanceDatabase database;
    CustomizationScreenTestUtil::load( database, catalog );

    SaveBlockList            saveBlockList;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &saveBlockList ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/wardrobe.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const             pUser       = manager.createGameObject( hashed_string( "User" ) );
    SkeletalMeshComponent* const  pUnit       = pUser->addComponent<SkeletalMeshComponent>();
    CharacterAppearanceComponent* pAppearance = pUser->addComponent<CharacterAppearanceComponent>();
    WardrobeComponent* const      pWardrobe   = manager.createGameObject( hashed_string( "Wardrobe" ) )->addComponent<WardrobeComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pAppearance != nullptr && pWardrobe != nullptr );
    pAppearance->setPreset( hashed_string( "Base" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ kStep } );
    const string before = CustomizationScreenTestUtil::encodeSelection( *pAppearance, database );

    CustomizationScreen screen{ UIScreenDef{}, CustomizationScreenTestUtil::makeDocument() };
    SW_REQUIRE_TRUE( CustomizationScreenTestAccess::bind( screen, *pWardrobe, pUser->getHandle() ) );
    SW_EXPECT_TRUE( saveBlockList.isBlocked() ); // 미리보기 값이 세이브에 실리지 않는다
    SliderWidget*  pHeight = screen.getTree().findWidget<SliderWidget>( hashed_string( "Height" ) );
    SliderWidget*  pRed    = screen.getTree().findWidget<SliderWidget>( hashed_string( "Dye.r" ) );
    RotatorWidget* pStyle  = screen.getTree().findWidget<RotatorWidget>( hashed_string( "Style" ) );
    SW_REQUIRE_TRUE( pHeight != nullptr && pRed != nullptr && pStyle != nullptr );
    SW_EXPECT_NEAR( 1.0f, pHeight->getValue(), 0.01f );
    SW_EXPECT_NEAR( 1.0f, pRed->getValue(), 0.01f );

    pHeight->setValueFromUser( 2.0f );
    pRed->setValueFromUser( 0.0f );
    SW_EXPECT_TRUE( RotatorWidgetTestAccess::stepSelection( *pStyle, 1 ) );
    AppearanceSelection edited;
    pAppearance->captureSelection( edited );
    SW_REQUIRE_TRUE( edited._customization.findValue( hashed_string( "Height" ) ) != nullptr );
    SW_REQUIRE_TRUE( edited._customization.findValue( hashed_string( "Dye" ) ) != nullptr );
    SW_REQUIRE_TRUE( edited._customization.findValue( hashed_string( "Style" ) ) != nullptr );
    SW_EXPECT_NEAR( 2.0f, edited._customization.findValue( hashed_string( "Height" ) )->_number._x, 0.01f );
    SW_EXPECT_NEAR( 0.0f, edited._customization.findValue( hashed_string( "Dye" ) )->_number._x, 0.01f );
    SW_EXPECT_TRUE( edited._customization.findValue( hashed_string( "Style" ) )->_option == hashed_string( "Long" ) );

    // 피부 층: 켜면 배치 줄이 살아나고, 슬라이더가 위치를 옮긴다
    RotatorWidget* pMark  = screen.getTree().findWidget<RotatorWidget>( hashed_string( "Mark.rose" ) );
    SliderWidget*  pMarkU = screen.getTree().findWidget<SliderWidget>( hashed_string( "Mark.rose.u" ) );
    SW_REQUIRE_TRUE( pMark != nullptr && pMarkU != nullptr );
    SW_EXPECT_FALSE( pMarkU->isEnabled() );
    SW_EXPECT_TRUE( RotatorWidgetTestAccess::stepSelection( *pMark, 1 ) );
    SW_EXPECT_TRUE( pMarkU->isEnabled() );
    pMarkU->setValueFromUser( 0.75f );
    pAppearance->captureSelection( edited );
    SW_REQUIRE_EQUAL( edited._listSkinLayer.size(), size_t{ 1 } );
    SW_EXPECT_NEAR( 0.75f, edited._listSkinLayer[0]._offset._x, 0.001f );

    // 취소 — 열 때의 선택
    SW_EXPECT_TRUE( screen.onBack() );
    manager.update( GameSeconds{ kStep } );
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
    SW_EXPECT_TRUE( CustomizationScreenTestUtil::encodeSelection( *pAppearance, database ) == before );

    // 적용 — 고른 선택이 남는다(닫힌 화면은 다시 닫히지 않아 새 화면이다)
    CustomizationScreen applied{ UIScreenDef{}, CustomizationScreenTestUtil::makeDocument() };
    SW_REQUIRE_TRUE( CustomizationScreenTestAccess::bind( applied, *pWardrobe, pUser->getHandle() ) );
    pStyle = applied.getTree().findWidget<RotatorWidget>( hashed_string( "Style" ) );
    SW_REQUIRE_NOT_NULL( pStyle );
    SW_EXPECT_TRUE( RotatorWidgetTestAccess::stepSelection( *pStyle, 1 ) );
    // 문서의 명령 글은 화면의 명령 함수(`FUNCTION() void 이름()`) 이름이다 — 그런 함수가 없는 글은 처리하지 않는다
    SW_EXPECT_FALSE( applied.onCommand( hashed_string( "NoSuchCommand" ), *pStyle ) );
    SW_EXPECT_TRUE( applied.onCommand( hashed_string( "Apply" ), *pStyle ) );
    manager.update( GameSeconds{ kStep } );
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
    pAppearance->captureSelection( edited );
    SW_REQUIRE_TRUE( edited._customization.findValue( hashed_string( "Style" ) ) != nullptr );
    SW_EXPECT_TRUE( edited._customization.findValue( hashed_string( "Style" ) )->_option == hashed_string( "Long" ) );
    // 목소리: 기본 항목은 타자음이 없고, `voiceSound` 항목을 고르면 그 이벤트다
    SW_EXPECT_TRUE( pAppearance->findVoiceSound().empty() );
    SW_EXPECT_TRUE( pAppearance->applyOptionValue( hashed_string( "Voice" ), hashed_string( "Deep" ) ) );
    SW_EXPECT_TRUE( pAppearance->findVoiceSound() == hashed_string( "Voice.Deep" ) );
    manager.endPlay();
}

/** @brief [CustomizationScreenTest] 화면이 열린 채 옷장이 사라지면 화면이 닫히며 열 때의 선택으로 되돌리고 세이브 막기를 푼다 */
SW_TEST_CASE( CustomizationScreenTest, WardrobeEndRevertsPreview )
{
    SW_EXPECT_LOG( "CharacterAppearance.AppearanceNoBodyPart" );
    SW_EXPECT_LOG( "Wardrobe.NoInteractable" );
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" );
    constexpr float32  kStep = 1.0f / 60.0f;
    ItemCatalog        catalog;
    AppearanceDatabase database;
    CustomizationScreenTestUtil::load( database, catalog );

    SaveBlockList            saveBlockList;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &database ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &saveBlockList ) );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/wardrobe.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const             pUser       = manager.createGameObject( hashed_string( "User" ) );
    SkeletalMeshComponent* const  pUnit       = pUser->addComponent<SkeletalMeshComponent>();
    CharacterAppearanceComponent* pAppearance = pUser->addComponent<CharacterAppearanceComponent>();
    GameObject* const             pCloset     = manager.createGameObject( hashed_string( "Wardrobe" ) );
    WardrobeComponent* const      pWardrobe   = pCloset->addComponent<WardrobeComponent>();
    SW_REQUIRE_TRUE( pUnit != nullptr && pAppearance != nullptr && pWardrobe != nullptr );
    pAppearance->setPreset( hashed_string( "Base" ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ kStep } );
    const string before = CustomizationScreenTestUtil::encodeSelection( *pAppearance, database );

    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        unique_ptr<CustomizationScreen> screen = make_unique<CustomizationScreen>( UIScreenDef{}, CustomizationScreenTestUtil::makeDocument() );
        SW_REQUIRE_TRUE( CustomizationScreenTestAccess::bind( *screen, *pWardrobe, pUser->getHandle() ) );
        SliderWidget* const pHeight = screen->getTree().findWidget<SliderWidget>( hashed_string( "Height" ) );
        SW_REQUIRE_NOT_NULL( pHeight );
        const UIScreenHandle handle = uiSystem.pushScreen( std::move( screen ) );
        // 상호작용 없이 옷장이 연 것처럼 화면을 쥐여 준다
        test::ReflectedFieldRead::edit<UIOwnedScreen>( *pWardrobe, "_screen" ) = UIOwnedScreen( uiSystem, handle );
        pHeight->setValueFromUser( 2.0f );
        SW_EXPECT_TRUE( saveBlockList.isBlocked() );

        manager.destroyGameObject( pCloset );
        manager.update( GameSeconds{ kStep } );
        SW_EXPECT_FALSE( saveBlockList.isBlocked() );
        SW_EXPECT_TRUE( CustomizationScreenTestUtil::encodeSelection( *pAppearance, database ) == before );
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
    manager.endPlay();
}

SW_TEST_FILE_END()
