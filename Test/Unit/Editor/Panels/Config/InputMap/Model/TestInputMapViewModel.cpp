#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Panels/Config/InputMap/Model/InputMapViewModel.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Base/EngineConstants.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

#define SW_TEST_INTERNAL // 임시 팩 픽스처(`ScopedScratchPack`)가 엔진 서비스를 직접 쓴다
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"
#include "Unit/Editor/Panels/Config/InputMap/Model/InputMapViewModelTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchPack.h"

SW_TEST_FILE_BEGIN( TestInputMapViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct InputMapViewModelTestUtil
    {
        /** @brief 임시 도메인에 두는 묶음의 게임 설정 자리입니다. 데이터 줄은 제 팩의 에셋만 적을 수 있어(`ContentPackManifest::makeEntryID`) 설정 파일도 임시 도메인에 둔다. */
        static constexpr const utf8* kSourceListRelative = "data/gamesettings.xml";
        /** @brief 묶음 픽스처 dev/engine/input/bundle_test 의 게임 설정과 같은 글입니다(공통 맵, 게임 차이 차례). */
        static constexpr const utf8* kSourceListText = R"(<GameSettings startMap="guid:3fcd0f83c113a08accb7a73b7f3ca1bc" defaultLanguage="ko_kr">)"
                                                       R"(<inputMap path="guid:57301c319cb069c3cce0247d667d4dd5"/><inputMap path="guid:1ab17931478ac0b02affeb3d742fb595"/>)"
                                                       R"(</GameSettings>)";

        /**
         * @brief 임시 팩 @p pack 에 묶음의 게임 설정을 쓰고 그 매니페스트에 적습니다(종류는 파일 이름이다). 못 적으면 false 입니다.
         * @details 게임 설정인지는 팩 매니페스트가 답한다(`InputMapSourceList::isSettingsFile`). 픽스처가 사라지면 선언과 색인 줄도 사라진다.
         */
        static bool declareSourceList( const test::ScopedScratchPack& pack )
        {
            const test::ScopedScratchDomain& domain = pack.getDomain();
            (void)domain.makeDiskFolder( "data" );
            if ( FileUtil::writeFile( domain.makeDiskPath( kSourceListRelative ), kSourceListText ).has_value() == false )
                return false;
            return pack.declareData( { kSourceListRelative } );
        }

        /** @brief 액션 @p pAction 을 만들고 키 @p key 를 잡아 바인딩 하나를 더합니다. */
        static void addKeyBinding( InputMapViewModel& document, const utf8* pAction, Key key, ModifierKey modifierMask = ModifierKey::None )
        {
            document.selectAction( pAction );
            if ( document.getInputMap().getDef().hasAction( hashed_string( pAction ) ) == false )
                SW_REQUIRE_TRUE( document.createAction( pAction, InputActionValueType::Boolean ) );
            // 바인딩이 없는 액션은 새 바인딩의 레이어를 고른다(맵이 정하는 기본 레이어는 없다).
            const hashed_string gameplay( "Gameplay" );
            if ( document.canCreateLayer( gameplay.view() ) )
                SW_REQUIRE_TRUE( document.createLayer( gameplay.view(), 0 ) );
            document.selectNewBindingLayer( gameplay );
            document.beginNewBindingCapture();
            SW_REQUIRE_TRUE( document.finishKeyCapture( key, modifierMask ) );
        }
    };
    using Util = InputMapViewModelTestUtil;

    /** @brief 편집 알림을 세는 창구입니다(문서 패널 대신). */
    struct InputMapViewModelTestRecorder
    {
        uint32               _count{ 0 };
        DocumentEditRecorder _recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view )
        { ++_count; } ) };
    };
} // namespace

/** @brief [InputMapViewModelTest] 경로가 게임 설정 파일이면 묶음을 읽고, 액션마다 그것을 정한 파일을 보인다 */
SW_TEST_CASE( InputMapViewModelTest, GameSettingsPathOpensTheSourceList )
{
    const test::ScopedScratchPack pack;
    const string                  sourceListPath = test::ScopedScratchDomain::makeID( Util::kSourceListRelative ).str();
    SW_EXPECT_FALSE( InputMapViewModel::isSourceListPath( sourceListPath ) ); // 선언하기 전에는 이름이 gamesettings.xml 이어도 맵 파일로 본다
    SW_REQUIRE_TRUE( Util::declareSourceList( pack ) );
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_EXPECT_FALSE( InputMapViewModel::isSourceListPath( "engine/input/actions/default.input.xml" ) );
    SW_EXPECT_TRUE( InputMapViewModel::isSourceListPath( sourceListPath ) );
    // 문서 판정은 입력 맵 종류의 접미사 표(`InputMap::kAssetType`)와 묶음 선언이다 — 종류는 표에 올라 있다.
    SW_EXPECT_TRUE( AssetTypeRegistry::findType( InputMap::kAssetType._name ) != nullptr );
    SW_EXPECT_TRUE( InputMapViewModel::isDocumentPath( "engine/input/Default.INPUT.xml" ) );
    SW_EXPECT_TRUE( InputMapViewModel::isDocumentPath( sourceListPath ) );
    SW_EXPECT_FALSE( InputMapViewModel::isDocumentPath( "engine/input/default.xml" ) );
    SW_REQUIRE_TRUE( document.loadDocument( sourceListPath ) == ReadResult::Read );
    SW_EXPECT_EQUAL( uint32{ 2 }, document.getInputMap().getDef().getSourceCount() ); // 공통 맵 · 게임 차이(기본 맵은 없다)
    SW_EXPECT_EQUAL( string( "dev/engine/input/bundle_test/diff.input.xml" ), document.describeActionSource( hashed_string( "Use" ) ) );
    SW_EXPECT_EQUAL( string( "dev/engine/input/bundle_test/common.input.xml" ), document.describeActionSource( hashed_string( "Move" ) ) );
    SW_EXPECT_TRUE( document.describeActionSource( hashed_string( "Missing" ) ).empty() );
}

// 바뀐 편집만 알린다(미저장 · 되돌리기) — 패널이 후속 처리를 쓰지 않아도 표시가 맞다.
SW_TEST_CASE( InputMapViewModelTest, EditsThatChangeNothingStayClean )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_EXPECT_EQUAL( documentRecorder._count, 0u ); // 알린 편집이 없다
    SW_EXPECT_FALSE( document.createAction( "", InputActionValueType::Boolean ) );
    SW_EXPECT_FALSE( document.setBindingNegate( hashed_string( "Missing" ), 0, true ) );
    SW_EXPECT_FALSE( document.removeBinding( hashed_string( "Missing" ), 0 ) );
    SW_EXPECT_FALSE( document.deleteAction( hashed_string( "Missing" ) ) );
    SW_EXPECT_FALSE( document.setLayerEnabled( hashed_string( "Missing" ), false ) ); // 없는 레이어
    SW_EXPECT_EQUAL( documentRecorder._count, 0u );                                   // 알린 편집이 없다
}

SW_TEST_CASE( InputMapViewModelTest, EditsThatChangeTheMapMarkItDirty )
{
    InputMapViewModelTestRecorder createdRecorder;
    InputMapViewModel             created;
    created.setDocumentEditRecorder( createdRecorder._recorder );
    SW_EXPECT_TRUE( created.createAction( "Jump", InputActionValueType::Boolean ) );
    SW_EXPECT_TRUE( createdRecorder._count > 0u ); // 편집을 알렸다(미저장 · 되돌리기)

    InputMapViewModelTestRecorder resetRecorder;

    InputMapViewModel reset;
    reset.setDocumentEditRecorder( resetRecorder._recorder );
    reset.resetAllBindingsToDefault();
    SW_EXPECT_TRUE( resetRecorder._count > 0u ); // 편집을 알렸다(미저장 · 되돌리기)
}

// 결함: 레이어를 같은 값으로 "바꿔도" 저장하지 않은 표시가 켜졌고, 없는 레이어도 그랬다.
SW_TEST_CASE( InputMapViewModelTest, LayerToggleMarksDirtyOnlyWhenItChanges )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_REQUIRE_TRUE( document.createLayer( "Menu", 3 ) );
    SW_EXPECT_EQUAL( 3, document.getInputMap().getDef().getLayerPriority( hashed_string( "Menu" ) ) );
    SW_EXPECT_FALSE( document.createLayer( "Menu", 4 ) ); // 있는 이름은 우선순위를 덮지 않는다
    SW_EXPECT_FALSE( document.createLayer( "", 0 ) );
    SW_EXPECT_EQUAL( 3, document.getInputMap().getDef().getLayerPriority( hashed_string( "Menu" ) ) );
    SW_EXPECT_FALSE( document.setLayerEnabled( hashed_string( "Menu" ), true ) ); // 이미 켜져 있다
    SW_EXPECT_TRUE( document.setLayerEnabled( hashed_string( "Menu" ), false ) );
    SW_EXPECT_FALSE( document.getInputMap().isLayerEnabled( hashed_string( "Menu" ) ) );
}

// 결함: 있는 이름으로 만들면 아무것도 만들지 않고 "만들었다" 고 입력칸을 비웠고, 저장하지 않은 표시까지 켰다.
SW_TEST_CASE( InputMapViewModelTest, CreatingAnExistingActionIsRefused )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_REQUIRE_TRUE( document.createAction( "Jump", InputActionValueType::Axis1D ) );
    SW_EXPECT_TRUE( document.getSelectedAction() == "Jump" ); // 만들자마자 바인딩을 더할 수 있다
    SW_EXPECT_FALSE( document.canCreateAction( "Jump" ) );
    SW_EXPECT_TRUE( document.canCreateAction( "Run" ) );
    SW_EXPECT_FALSE( document.createAction( "Jump", InputActionValueType::Boolean ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, document.getInputMap().getDef().getActionNames().size() );
}

SW_TEST_CASE( InputMapViewModelTest, DeletingTheSelectedActionClearsTheSelection )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_REQUIRE_TRUE( document.createAction( "Jump", InputActionValueType::Boolean ) );
    SW_REQUIRE_TRUE( document.createAction( "Run", InputActionValueType::Boolean ) );
    SW_REQUIRE_TRUE( document.deleteAction( hashed_string( "Jump" ) ) );
    SW_EXPECT_TRUE( document.getSelectedAction() == "Run" ); // 다른 액션을 지우면 고름은 그대로다
    SW_REQUIRE_TRUE( document.deleteAction( hashed_string( "Run" ) ) );
    SW_EXPECT_TRUE( document.getSelectedAction().empty() );
    SW_EXPECT_TRUE( document.getInputMap().getDef().getActionNames().empty() );
}

// 키 잡기: 바인딩이 없는 액션이면 바뀌지 않고, 잡기는 끝난다.
SW_TEST_CASE( InputMapViewModelTest, KeyCaptureWithoutABindingLeavesTheMapClean )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    document.selectAction( "Missing" );
    document.beginKeyCapture( 0 );
    SW_EXPECT_TRUE( document.isCapturingKey() );
    SW_EXPECT_FALSE( document.finishKeyCapture( Key::A ) );
    SW_EXPECT_FALSE( document.isCapturingKey() );
    SW_EXPECT_EQUAL( documentRecorder._count, 0u );         // 알린 편집이 없다
    SW_EXPECT_FALSE( document.finishKeyCapture( Key::A ) ); // 잡는 중이 아니다
}

// 결함: 만든 액션에 바인딩을 더할 길이 없어, 새 액션은 영영 발화하지 않았다.
SW_TEST_CASE( InputMapViewModelTest, NewBindingGoesToTheLayerOfTheLastBinding )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    document.beginNewBindingCapture();
    SW_EXPECT_FALSE( document.isCapturingKey() ); // 고른 액션이 없다

    // 바인딩이 없는 액션에 레이어를 고르지 않으면 잡기를 시작하지 않는다 — 맵이 채우는 기본 레이어가 없다.
    SW_REQUIRE_TRUE( document.createAction( "Jump", InputActionValueType::Boolean ) );
    document.beginNewBindingCapture();
    SW_EXPECT_FALSE( document.isCapturingKey() );

    Util::addKeyBinding( document, "Jump", Key::A );
    const hashed_string action( "Jump" );
    SW_REQUIRE_EQUAL( uint32{ 1 }, document.getInputMap().getDef().getBindingCount( action ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().findBindingLayer( action, 0 ) == hashed_string( "Gameplay" ) );
    SW_EXPECT_TRUE( documentRecorder._count > 0u ); // 편집을 알렸다(미저장 · 되돌리기)

    SW_REQUIRE_TRUE( document.createLayer( "Menu", 0 ) );
    SW_REQUIRE_TRUE( document.setBindingLayer( action, 0, hashed_string( "Menu" ) ) );
    Util::addKeyBinding( document, "Jump", Key::B, ModifierKey::Ctrl );
    SW_REQUIRE_EQUAL( uint32{ 2 }, document.getInputMap().getDef().getBindingCount( action ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().findBindingLayer( action, 1 ) == hashed_string( "Menu" ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().getBinding( action, 1 )->_type == BindingType::Shortcut );
}

// 결함: 다시 잡기가 수식 키를 볼 수 없어 Ctrl+S 를 Ctrl+D 로 옮기지 못했고, Ctrl 을 누르는 순간 Ctrl 이 키로 잡혔다.
SW_TEST_CASE( InputMapViewModelTest, CaptureTakesTheWholeCombination )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    const hashed_string           action( "Save" );
    const ModifierKey             ctrl = ModifierKey::Ctrl;
    Util::addKeyBinding( document, "Save", Key::S, ctrl );

    document.beginKeyCapture( 0 );
    InputMapViewModel::CaptureFrame ctrlDown{};
    ctrlDown._pressedKey           = Key::LeftControl;
    ctrlDown._bPendingModifierDown = false;
    document.advanceKeyCapture( ctrlDown ); // 수식 키를 누른 프레임에는 끝나지 않는다
    SW_EXPECT_TRUE( document.isCapturingKey() );
    SW_EXPECT_TRUE( document.getPendingCaptureModifier() == Key::LeftControl );

    InputMapViewModel::CaptureFrame chord{};
    chord._chordKey     = Key::D;
    chord._modifierMask = ctrl;
    document.advanceKeyCapture( chord );
    SW_EXPECT_FALSE( document.isCapturingKey() );
    const ActionBinding* pBinding = document.getInputMap().getDef().getBinding( action, 0 );
    SW_REQUIRE_NOT_NULL( pBinding );
    SW_EXPECT_TRUE( pBinding->_type == BindingType::Shortcut );
    SW_EXPECT_TRUE( pBinding->_arrSlot[0] == InputKey::fromKey( Key::D ) );
    SW_EXPECT_TRUE( pBinding->_modifierMask == ctrl );

    // 수식 키 없이 잡으면 단일 키가 된다 — 수식 키가 남으면 Ctrl+D 로 읽힌다.
    document.beginKeyCapture( 0 );
    InputMapViewModel::CaptureFrame single{};
    single._chordKey = Key::F;
    document.advanceKeyCapture( single );
    pBinding = document.getInputMap().getDef().getBinding( action, 0 );
    SW_REQUIRE_NOT_NULL( pBinding );
    SW_EXPECT_TRUE( pBinding->_type == BindingType::SingleSlot );
    SW_EXPECT_TRUE( pBinding->_modifierMask == ModifierKey::None );
}

// 수식 키를 혼자 눌렀다 떼면 그 키 자신이다(달리기의 Shift).
SW_TEST_CASE( InputMapViewModelTest, CaptureTakesAModifierAloneWhenReleased )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    Util::addKeyBinding( document, "Run", Key::A );

    document.beginKeyCapture( 0 );
    InputMapViewModel::CaptureFrame pressed{};
    pressed._pressedKey = Key::LeftShift;
    document.advanceKeyCapture( pressed );
    InputMapViewModel::CaptureFrame held{};
    held._bPendingModifierDown = true;
    document.advanceKeyCapture( held );
    SW_EXPECT_TRUE( document.isCapturingKey() );
    InputMapViewModel::CaptureFrame released{};
    document.advanceKeyCapture( released );
    SW_EXPECT_FALSE( document.isCapturingKey() );
    SW_EXPECT_TRUE( document.getInputMap().getDef().getBinding( hashed_string( "Run" ), 0 )->_arrSlot[0] == InputKey::fromKey( Key::LeftShift ) );
}

SW_TEST_CASE( InputMapViewModelTest, EscapeCancelsTheCapture )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_REQUIRE_TRUE( document.createAction( "Run", InputActionValueType::Boolean ) );
    SW_REQUIRE_TRUE( document.createLayer( "Gameplay", 0 ) );
    document.selectNewBindingLayer( hashed_string( "Gameplay" ) );
    document.beginNewBindingCapture();
    SW_REQUIRE_TRUE( document.isCapturingKey() );
    InputMapViewModel::CaptureFrame escape{};
    escape._chordKey = Key::Escape;
    document.advanceKeyCapture( escape );
    SW_EXPECT_FALSE( document.isCapturingKey() );
    SW_EXPECT_EQUAL( uint32{ 0 }, document.getInputMap().getDef().getBindingCount( hashed_string( "Run" ) ) );
}

// 패드 버튼은 단일 바인딩과 새 바인딩만 받는다. 단축키에 넣으면 파일이 이름 붙이지 못한다.
SW_TEST_CASE( InputMapViewModelTest, SlotCaptureOnlyFitsSingleBindings )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    const hashed_string           action( "Run" );
    const InputKey                button = InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 );
    Util::addKeyBinding( document, "Run", Key::A, ModifierKey::Ctrl );

    document.beginKeyCapture( 0 );
    SW_EXPECT_FALSE( InputMapViewModelTestAccess::finishSlotCapture( document, button ) );
    SW_EXPECT_TRUE( document.isCapturingKey() ); // 받지 않았다 — 키를 기다린다
    document.cancelKeyCapture();

    document.beginNewBindingCapture();
    SW_REQUIRE_TRUE( InputMapViewModelTestAccess::finishSlotCapture( document, button ) );
    SW_REQUIRE_EQUAL( uint32{ 2 }, document.getInputMap().getDef().getBindingCount( action ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().getBinding( action, 1 )->_arrSlot[0] == button );

    document.beginKeyCapture( 1 ); // 단일 바인딩은 버튼을 바꿀 수 있다
    SW_EXPECT_TRUE( InputMapViewModelTestAccess::finishSlotCapture( document, InputKey::fromGamepadButton( GamepadButton::LeftShoulder, 0 ) ) );
}

// 결함: 2D 합성 · 마우스 축의 발화 규칙 · Negate 를 고칠 수 있었지만 파일 형식에 그 칸이 없어 저장 뒤 말없이 사라졌다.
SW_TEST_CASE( InputMapViewModelTest, PropertiesTheFileCannotKeepAreNotEditable )
{
    SW_EXPECT_TRUE( InputMapViewModel::canSaveTriggerProperties( BindingType::SingleSlot ) );
    SW_EXPECT_TRUE( InputMapViewModel::canSaveTriggerProperties( BindingType::Shortcut ) );
    SW_EXPECT_TRUE( InputMapViewModel::canSaveTriggerProperties( BindingType::Chord ) );
    SW_EXPECT_TRUE( InputMapViewModel::canSaveTriggerProperties( BindingType::Axis1DComposite ) );
    SW_EXPECT_FALSE( InputMapViewModel::canSaveTriggerProperties( BindingType::Vector2DComposite ) );
    SW_EXPECT_FALSE( InputMapViewModel::canSaveTriggerProperties( BindingType::GamepadStick2D ) );
    SW_EXPECT_FALSE( InputMapViewModel::canSaveTriggerProperties( BindingType::MouseDelta2D ) );
    SW_EXPECT_FALSE( InputMapViewModel::canSaveTriggerProperties( BindingType::MouseWheel1D ) );
    SW_EXPECT_FALSE( InputMapViewModel::canSaveTriggerProperties( BindingType::VirtualJoystick2D ) );
    SW_EXPECT_FALSE( InputMapViewModel::canSaveTriggerProperties( BindingType::AnyKey ) );
}

// 결함: 편집기에 이름 칸이 없어, 지우고 새로 더한 바인딩은 이름이 비고 그것을 가리키던 설정이 오류를 냈다.
SW_TEST_CASE( InputMapViewModelTest, BindingNameIsSavedAndBrokenNamesAreRefused )
{
    SW_EXPECT_LOG( "InputMapViewModel.BindingNameEmpty" );
    SW_EXPECT_LOG( "InputMapViewModel.BindingNameRepeated" );
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    const hashed_string           action( "Jump" );
    const hashed_string           primary( "Primary" );
    Util::addKeyBinding( document, "Jump", Key::A );
    Util::addKeyBinding( document, "Jump", Key::B );

    const uint32 countBefore = documentRecorder._count;
    SW_EXPECT_TRUE( document.setBindingName( action, 0, "  Primary " ) ); // 앞뒤 공백은 뗀다
    SW_EXPECT_EQUAL( countBefore + 1, documentRecorder._count );
    SW_EXPECT_FALSE( document.setBindingName( action, 0, "Primary" ) ); // 바뀐 것 없음
    SW_EXPECT_FALSE( document.setBindingName( action, 0, " " ) );
    SW_EXPECT_FALSE( document.setBindingName( action, 1, "Primary" ) );
    SW_EXPECT_EQUAL( countBefore + 1, documentRecorder._count );
    SW_EXPECT_TRUE( document.getInputMap().getDef().getBinding( action, 0 )->_name == primary );
    SW_EXPECT_TRUE( document.getInputMap().getDef().getBinding( action, 1 )->_name.empty() );

    // 키를 다시 잡아도 이름은 남고, 저장 글을 다시 읽어도 이름으로 찾는다.
    document.beginKeyCapture( 0 );
    SW_REQUIRE_TRUE( document.finishKeyCapture( Key::C, ModifierKey::Ctrl ) );
    const string saved = document.captureText();
    InputMap     reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( saved, "a.input.xml" ) );
    const optional<uint32> bindIndex = reloaded.getDef().findBindingIndex( action, primary );
    SW_REQUIRE_TRUE( bindIndex.has_value() );
    SW_EXPECT_EQUAL( uint32{ 0 }, *bindIndex );
}

// 파일이 이름을 담지 않는 종류(스틱)는 고치게 두지 않는다 — 저장 뒤 말없이 사라진다.
SW_TEST_CASE( InputMapViewModelTest, BindingNameNeedsAKindTheFileKeeps )
{
    InputMap map;
    map.editDef()->bindGamepadStick2D( hashed_string( "Look" ), GamepadStick::Right, 0.2f, hashed_string( "Gameplay" ) );
    string text;
    SW_REQUIRE_TRUE( map.getDef().saveToString( text ) );
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    SW_REQUIRE_TRUE( document.applyText( text ) );
    SW_EXPECT_FALSE( document.setBindingName( hashed_string( "Look" ), 0, "Primary" ) );
    SW_EXPECT_EQUAL( documentRecorder._count, 0u );
}

// 표기는 수식 키까지 보인다. 슬롯 하나만 보이면 Ctrl+S 가 S 로 읽힌다.
SW_TEST_CASE( InputMapViewModelTest, BindingTextShowsTheModifiers )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    Util::addKeyBinding( document, "Save", Key::S, ModifierKey::Ctrl );
    const string text = document.describeBinding( hashed_string( "Save" ), 0 );
    SW_EXPECT_TRUE( text.find( "Ctrl" ) != string::npos );
    SW_EXPECT_TRUE( document.describeBinding( hashed_string( "Save" ), 7 ).empty() );
}

// 목록이 쓰는 표기 캐시는 바인딩이 바뀌면 다시 만든다.
SW_TEST_CASE( InputMapViewModelTest, CachedGlyphFollowsTheBindingRevision )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    const hashed_string           action( "Jump" );
    Util::addKeyBinding( document, "Jump", Key::A );
    SW_EXPECT_TRUE( document.getOrCreateActionGlyph( action, InputGlyphStyle::KeyboardMouse ).find( "A" ) != string::npos );
    document.beginKeyCapture( 0 );
    SW_REQUIRE_TRUE( document.finishKeyCapture( Key::B ) );
    SW_EXPECT_TRUE( document.getOrCreateActionGlyph( action, InputGlyphStyle::KeyboardMouse ).find( "B" ) != string::npos );
}

// 필터는 이름과 키 표기를 본다.
SW_TEST_CASE( InputMapViewModelTest, FilterLooksAtNameAndKey )
{
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    Util::addKeyBinding( document, "Jump", Key::Space );
    Util::addKeyBinding( document, "Fire", Key::F );

    vector<hashed_string> listAction;
    document.collectVisibleActions( EditorListFilter{ string_view( "" ) }, listAction );
    SW_EXPECT_EQUAL( size_t{ 2 }, listAction.size() );
    document.collectVisibleActions( EditorListFilter{ string_view( "fir" ) }, listAction );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listAction.size() );
    SW_EXPECT_TRUE( listAction[0] == hashed_string( "Fire" ) );
    document.collectVisibleActions( EditorListFilter{ string_view( "space" ) }, listAction );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listAction.size() );
    SW_EXPECT_TRUE( listAction[0] == hashed_string( "Jump" ) );
}

// ---------------------------------------------------------------------- 충돌

// 결함: 탭은 회피, 홀드는 차지처럼 한 키를 발화 규칙으로 나눈 정상 구성이 빨간 충돌로 보였다.
SW_TEST_CASE( InputMapConflictsTest, SameKeyWithDifferentTriggersIsNotAConflict )
{
    InputMap                 map;
    vector<InputMapViewModel::Conflict> listConflict;
    map.editDef()->bind( hashed_string( "Dodge" ), Key::Space, ActionTrigger::Tap, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "Charge" ), Key::Space, ActionTrigger::HoldThreshold, hashed_string( "Gameplay" ) );
    InputMapViewModel::Conflict::collect( map.getDef(), listConflict );
    SW_EXPECT_TRUE( listConflict.empty() );

    map.editDef()->bind( hashed_string( "Jump" ), Key::Space, ActionTrigger::Tap, hashed_string( "Gameplay" ) );
    InputMapViewModel::Conflict::collect( map.getDef(), listConflict );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listConflict.size() );
    SW_EXPECT_TRUE( listConflict[0]._actionA == hashed_string( "Dodge" ) );
    SW_EXPECT_TRUE( listConflict[0]._actionB == hashed_string( "Jump" ) );
}

// 합성 축은 누르는 동안 값을 읽으므로 발화 규칙과 상관없이 겹친다.
SW_TEST_CASE( InputMapConflictsTest, CompositeOverlapsAnySharedKey )
{
    InputMap                 map;
    vector<InputMapViewModel::Conflict> listConflict;
    map.editDef()->bindAxis1DComposite( hashed_string( "Move" ), InputKey::fromKey( Key::A ), InputKey::fromKey( Key::D ), hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "Dash" ), Key::D, ActionTrigger::Tap, hashed_string( "Gameplay" ) );
    InputMapViewModel::Conflict::collect( map.getDef(), listConflict );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listConflict.size() );
    SW_EXPECT_TRUE( listConflict[0]._slot == InputKey::fromKey( Key::D ) );
}

// 조합은 조합 전체가 같아야 겹치고, 레이어가 다르면 겹치지 않는다.
SW_TEST_CASE( InputMapConflictsTest, CombinationsAndLayers )
{
    InputMap                 map;
    vector<InputMapViewModel::Conflict> listConflict;
    const ModifierKey        ctrl = ModifierKey::Ctrl;
    map.editDef()->bindShortcut( hashed_string( "Save" ), Key::S, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "Back" ), Key::S, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bindShortcut( hashed_string( "Other" ), Key::S, ctrl, ActionTrigger::Pressed, hashed_string( "Menu" ) );
    InputMapViewModel::Conflict::collect( map.getDef(), listConflict );
    SW_EXPECT_TRUE( listConflict.empty() );

    map.editDef()->bindShortcut( hashed_string( "SaveAgain" ), Key::S, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    InputMapViewModel::Conflict::collect( map.getDef(), listConflict );
    SW_EXPECT_EQUAL( size_t{ 1 }, listConflict.size() );
}

// 충돌 칸은 고른 액션 쪽에서 본 줄을 받는다.
SW_TEST_CASE( InputMapConflictsTest, ViewIsSeenFromTheAction )
{
    InputMap                 map;
    vector<InputMapViewModel::Conflict> listConflict;
    map.editDef()->bind( hashed_string( "A" ), Key::Z, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "A" ), Key::Space, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "B" ), Key::Space, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "C" ), Key::X, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    InputMapViewModel::Conflict::collect( map.getDef(), listConflict );
    SW_EXPECT_TRUE( InputMapViewModel::Conflict::hasConflict( listConflict, hashed_string( "A" ), 1 ) );
    SW_EXPECT_FALSE( InputMapViewModel::Conflict::hasConflict( listConflict, hashed_string( "A" ), 0 ) );
    SW_EXPECT_FALSE( InputMapViewModel::Conflict::hasConflict( listConflict, hashed_string( "C" ) ) );

    vector<InputMapConflictView> listView;
    InputMapViewModel::Conflict::collectForAction( listConflict, hashed_string( "B" ), listView );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listView.size() );
    SW_EXPECT_TRUE( listView[0]._otherAction == hashed_string( "A" ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, listView[0]._bindIndex );
    SW_EXPECT_EQUAL( uint32{ 1 }, listView[0]._otherBindIndex );
}

// 다시 잡아 겹치면 바꾸되 알린다. 충돌 표는 바인딩 번호가 바뀐 때만 다시 모으므로, 바인딩을 바꾸는 모든 길(액션 지우기 포함)이 번호를 올려야 한다.
SW_TEST_CASE( InputMapConflictsTest, CaptureWarnsWhenItOverlapsAndRefreshFollowsBindingRevision )
{
    SW_EXPECT_LOG( "InputMapViewModel.BindingConflictsSameLayer" );
    InputMapViewModelTestRecorder documentRecorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( documentRecorder._recorder );
    Util::addKeyBinding( document, "Jump", Key::Space );
    Util::addKeyBinding( document, "Fire", Key::F );
    document.beginKeyCapture( 0 );
    SW_EXPECT_TRUE( document.finishKeyCapture( Key::Space ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, document.getConflicts().size() );
    document.refreshConflicts();
    document.refreshConflicts(); // 바뀐 것 없음 — 지난 결과 그대로
    SW_EXPECT_EQUAL( size_t{ 1 }, document.getConflicts().size() );

    SW_EXPECT_TRUE( document.deleteAction( hashed_string( "Fire" ) ) );
    document.refreshConflicts();
    SW_EXPECT_EQUAL( size_t{ 0 }, document.getConflicts().size() );
}

/** @brief [InputMapViewModelTest] 맵 편집은 문서 패널의 창구로 알리고(되돌리기 한 단계), 되돌리기 글을 적용하면 맵과 미저장 표시가 돌아온다(감사 E-13) */
SW_TEST_CASE( InputMapViewModelTest, EditNotifiesAndUndoTextRoundTrips )
{
    InputMapViewModelTestRecorder recorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( recorder._recorder );
    const string_view             path = "engine/input/actions/default.input.xml";
    SW_REQUIRE_TRUE( document.loadDocument( path ) == ReadResult::Read );
    const string before = document.captureText();
    SW_REQUIRE_TRUE( before.empty() == false );

    SW_REQUIRE_TRUE( document.createAction( "UndoProbe", InputActionValueType::Boolean ) );
    SW_EXPECT_EQUAL( recorder._count, 1u );

    SW_REQUIRE_TRUE( document.applyText( before ) );
    SW_EXPECT_FALSE( document.getInputMap().getDef().hasAction( hashed_string( "UndoProbe" ) ) );
    SW_EXPECT_TRUE( document.captureText() == before ); // 저장한 글로 돌아왔다(미저장 판정은 문서 패널이 글로 한다)
}

/** @brief [InputMapViewModelTest] 묶음도 되돌리기 글이 파일마다 몫을 담아 돌아온다 — 되돌린 뒤 액션은 원래 파일로 간다 */
SW_TEST_CASE( InputMapViewModelTest, SourceListUndoTextRoundTrips )
{
    const test::ScopedScratchPack pack;
    SW_REQUIRE_TRUE( Util::declareSourceList( pack ) );
    InputMapViewModelTestRecorder recorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( recorder._recorder );
    const string                  path = test::ScopedScratchDomain::makeID( Util::kSourceListRelative ).str();
    SW_REQUIRE_TRUE( document.loadDocument( path ) == ReadResult::Read );
    const string before = document.captureText();
    SW_REQUIRE_TRUE( before.empty() == false );

    SW_REQUIRE_TRUE( document.deleteAction( hashed_string( "Use" ) ) );
    SW_REQUIRE_TRUE( document.applyText( before ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, document.getInputMap().getDef().getSourceCount() );
    SW_EXPECT_EQUAL( string( "dev/engine/input/bundle_test/diff.input.xml" ), document.describeActionSource( hashed_string( "Use" ) ) );
    SW_EXPECT_TRUE( document.captureText() == before );
}

/** @brief [InputMapViewModelTest] 겹친 바인딩은 알리고 두므로 되돌리기도 겹친 채로 돌려준다(결함: 묶음은 겹침 검사에 져 디스크의 파일로 돌아가 편집을 잃었다) */
SW_TEST_CASE( InputMapViewModelTest, SourceListUndoTextKeepsAConflict )
{
    SW_EXPECT_LOG( "InputMapViewModel.BindingConflictsSameLayer" );
    const test::ScopedScratchPack pack;
    SW_REQUIRE_TRUE( Util::declareSourceList( pack ) );
    InputMapViewModelTestRecorder recorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( recorder._recorder );
    SW_REQUIRE_TRUE( document.loadDocument( test::ScopedScratchDomain::makeID( Util::kSourceListRelative ).str() ) == ReadResult::Read );
    Util::addKeyBinding( document, "UndoFirst", Key::F9 );
    Util::addKeyBinding( document, "UndoSecond", Key::F9 );
    const string conflictText = document.captureText();

    SW_REQUIRE_TRUE( document.deleteAction( hashed_string( "UndoSecond" ) ) );
    SW_REQUIRE_TRUE( document.applyText( conflictText ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().hasAction( hashed_string( "UndoFirst" ) ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().hasAction( hashed_string( "UndoSecond" ) ) );
    SW_EXPECT_EQUAL( conflictText, document.captureText() );
}

// 결함: 묶음을 열 때 목록 파일만 디스크 기준을 떠, 바깥에서 고친 원본을 저장이 말없이 덮었다.
SW_TEST_CASE( InputMapViewModelTest, SourceListSaveRefusesASourceChangedOutside )
{
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    const test::ScopedScratchPack    pack;
    const test::ScopedScratchDomain& domain = pack.getDomain();
    (void)domain.makeDiskFolder( "data" );
    (void)domain.makeDiskFolder( "input" );
    const AbsolutePath commonPath = domain.makeDiskPath( "input/common.input.xml" );
    const AbsolutePath diffPath   = domain.makeDiskPath( "input/diff.input.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( commonPath, R"(<InputMap><action name="Game.Jump" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="Space"/></action></InputMap>)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( diffPath, R"(<InputMap><action name="Game.Fire" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="F"/></action></InputMap>)" ).has_value() );
    const AssetGUID commonGUID = AssetGUID::create();
    const AssetGUID diffGUID   = AssetGUID::create();
    AssetIndex::record( commonGUID, test::ScopedScratchDomain::makeID( "input/common.input.xml" ).str() );
    AssetIndex::record( diffGUID, test::ScopedScratchDomain::makeID( "input/diff.input.xml" ).str() );
    StringBuilder<constant::buffer::kMax512> sourceListText;
    sourceListText.appendFormat( R"(<GameSettings><inputMap path="guid:%#"/><inputMap path="guid:%#"/></GameSettings>)", commonGUID.toString(), diffGUID.toString() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( Util::kSourceListRelative ), sourceListText.view() ).has_value() );
    SW_REQUIRE_TRUE( pack.declareData( { Util::kSourceListRelative } ) );

    InputMapViewModelTestRecorder recorder;
    InputMapViewModel             document;
    document.setDocumentEditRecorder( recorder._recorder );
    AssetWriter                   writer{ AssetWriteBaseline::Captured };
    const string                  path = test::ScopedScratchDomain::makeID( Util::kSourceListRelative ).str();
    SW_REQUIRE_TRUE( document.openDocument( writer, path ) == ReadResult::Read );
    string commonBefore;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( commonPath, commonBefore ).has_value() );

    // 바깥에서 둘째 원본을 고치고, 편집기는 첫 원본을 고친다.
    const string outsideText = R"(<InputMap><action name="Game.Fire" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="G"/></action></InputMap>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( diffPath, outsideText ).has_value() );
    document.selectAction( "Game.Jump" );
    document.beginKeyCapture( 0 );
    SW_REQUIRE_TRUE( document.finishKeyCapture( Key::K ) );

    SW_EXPECT_FALSE( document.saveDocument( writer ) );
    string commonAfter;
    string diffAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( commonPath, commonAfter ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( diffPath, diffAfter ).has_value() );
    SW_EXPECT_EQUAL( commonBefore, commonAfter ); // 거절된 묶음은 앞 파일도 쓰지 않는다
    SW_EXPECT_EQUAL( outsideText, diffAfter );

    SW_EXPECT_TRUE( document.saveDocument( writer ) ); // 알고 다시 저장하면 쓴다
    SW_REQUIRE_TRUE( FileUtil::readTextFile( commonPath, commonAfter ).has_value() );
    SW_EXPECT_TRUE( commonBefore != commonAfter );
}

/** @brief [InputMapViewModelTest] 워커가 읽어 둔 맵으로 문서를 열고(게임 스레드는 파일을 다시 읽지 않는다), 그다음 읽기는 디스크를 다시 읽는다 */
SW_TEST_CASE( InputMapViewModelTest, PreparedReadIsWhatTheDocumentOpens )
{
    const test::EditorScratchDomain domain;
    const string                    documentID = test::EditorScratchDomain::makeID( "prepared.input.xml" );
    const AbsolutePath              path       = domain.makeDiskPath( "prepared.input.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, R"(<InputMap><action name="Game.Jump" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="Space"/></action></InputMap>)" ).has_value() );

    InputMapViewModel          document;
    EditorDocumentPreparedRead prepared;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&document, &documentID, &prepared]()
    { return document.prepareRead( documentID, prepared ); } ) );
    SW_REQUIRE_TRUE( prepared._baseline.has_value() );
    SW_EXPECT_TRUE( prepared._baseline->getHash() != 0 ); // 저장이 견줄 기준은 워커가 읽기 앞에 잰다

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, R"(<InputMap><action name="Game.Fire" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="F"/></action></InputMap>)" ).has_value() );
    SW_REQUIRE_TRUE( document.loadDocument( documentID ) == ReadResult::Read );
    SW_EXPECT_TRUE( document.getInputMap().getDef().hasAction( hashed_string( "Game.Jump" ) ) );
    SW_REQUIRE_TRUE( prepared._text.has_value() );
    SW_EXPECT_EQUAL( document.captureText(), *prepared._text ); // 되돌리기 기준으로 쓰는 글이다

    SW_REQUIRE_TRUE( document.loadDocument( documentID ) == ReadResult::Read );
    SW_EXPECT_FALSE( document.getInputMap().getDef().hasAction( hashed_string( "Game.Jump" ) ) );
    SW_EXPECT_TRUE( document.getInputMap().getDef().hasAction( hashed_string( "Game.Fire" ) ) );
}

/** @brief [InputMapViewModelTest] 깨진 묶음 글(바이트 수가 글보다 길다 · 빈 글)은 나누지 않는다 */
SW_TEST_CASE( InputMapViewModelTest, BrokenSourceListTextIsRejected )
{
    vector<InputMapSourceText> listSource;
    SW_EXPECT_FALSE( InputMapViewModelTestAccess::parseSourceListText( "a.input.xml\n99\n<InputMap/>", listSource ) );
    listSource.clear();
    SW_EXPECT_FALSE( InputMapViewModelTestAccess::parseSourceListText( "", listSource ) );
    listSource.clear();
    SW_REQUIRE_TRUE( InputMapViewModelTestAccess::parseSourceListText( "a.input.xml\n3\nabcb.input.xml\n0\n", listSource ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSource.size() );
    SW_EXPECT_EQUAL( string( "abc" ), listSource[0]._text );
    SW_EXPECT_EQUAL( string( "b.input.xml" ), listSource[1]._assetPath );
}

SW_TEST_FILE_END()
