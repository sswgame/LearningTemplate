#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridComponentChoice.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/TagComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPropertyGridViewModel )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct PropertyGridViewModelTestAccess @brief `PropertyGridViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PropertyGridViewModelTestAccess
    {
        static constexpr const utf8* kInstanceField = "_pInstance";
        static constexpr const utf8* kIsTargetInstance = "isTargetInstance";
        static constexpr const utf8* kFindEditOwnerManager = "findEditOwnerManager";

        static void*                    getInstance( const PropertyGridViewModel& self ) { return test::ReflectedFieldRead::readReference<void*>( self, kInstanceField ); }
        static bool                     isTargetInstance( const PropertyGridViewModel& self, const void* pInstance ) { return test::ReflectedMethod<bool( const void* )>::call( self, kIsTargetInstance, pInstance ); }
        static const GameObjectManager* findEditOwnerManager( const PropertyGridViewModel& self ) { return test::ReflectedMethod<const GameObjectManager*()>::call( self, kFindEditOwnerManager ); }
    };
} // namespace

// PropertyGridViewModelTest — 프로퍼티 그리드 대상이 값(범위 · 오브젝트 id · 컴포넌트 id)이라 그리는 사이 사라진 대상은 묶이지 않고, 씬 밖 대상은 주소 그대로 묶인다.
// 값 행은 사본을 들고 명령은 행 번호로 쓰며, 화면 밖 행은 높이만 낸다.

/**
 * @brief [PropertyGridViewModelTest] 씬 밖 대상은 인스턴스 · 타입 그대로 묶이고, 대상 자신(즐겨찾기 키의 주인)은 씬 대상만이다
 */
SW_TEST_CASE( PropertyGridViewModelTest, FreeTargetBindsItsInstanceAndIsNotAFavoriteOwner )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Owner" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::TagComponent* pTag = pObject->addComponent<sw::TagComponent>();
    SW_REQUIRE_NOT_NULL( pTag );

    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = pTag;
    target._pType     = pTag->getTypeInfo();
    SW_REQUIRE_TRUE( model.beginTarget( target ) );
    SW_EXPECT_TRUE( PropertyGridViewModelTestAccess::getInstance( model ) == static_cast<void*>( pTag ) );
    SW_EXPECT_TRUE( model.getType() == pTag->getTypeInfo() );
    SW_EXPECT_FALSE( PropertyGridViewModelTestAccess::isTargetInstance( model, pTag ) );
    SW_EXPECT_FALSE( model.isMultiEdit() );
    SW_EXPECT_TRUE( PropertyGridViewModelTestAccess::findEditOwnerManager( model ) == nullptr );
    model.endTarget();
    SW_EXPECT_TRUE( PropertyGridViewModelTestAccess::getInstance( model ) == nullptr );
}

/**
 * @brief [PropertyGridViewModelTest] 인스턴스나 타입이 빈 씬 밖 대상, 찾을 수 없는 씬 대상은 묶이지 않는다 — 매달린 포인터 대신 그리지 않는다
 */
SW_TEST_CASE( PropertyGridViewModelTest, MissingTargetDoesNotBind )
{
    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget empty{};
    SW_EXPECT_FALSE( model.beginTarget( empty ) );
    SW_EXPECT_TRUE( PropertyGridViewModelTestAccess::getInstance( model ) == nullptr );

    // 어떤 씬에도 없는 id — 미리보기 범위는 겨눈 미리보기가 없으면 씬이 없다.
    const sw::editor::EditorPropertyGridTarget gone = sw::editor::EditorPropertyGridTarget::makeSceneTarget( sw::editor::EditorPropertyGridScope::FocusedPreview, 0xFFFFFFFF0ull, 0 );
    SW_EXPECT_FALSE( model.beginTarget( gone ) );
    SW_EXPECT_TRUE( PropertyGridViewModelTestAccess::getInstance( model ) == nullptr );
    SW_EXPECT_TRUE( sw::editor::PropertyGridViewModel::findGameObject( sw::editor::EditorPropertyGridScope::None, 1 ) == nullptr );
}

namespace
{
    struct PropertyGridViewModelTestInternal
    {
        /** @brief 이름이 @p pName 인 깊이 0 프로퍼티 행(화면 밖 행 포함)입니다. 없으면 nullptr 입니다. */
        static const sw::editor::PropertyValueRow* findRow( const sw::editor::PropertyGridViewState& state, const utf8* pName )
        {
            const sw::hashed_string name( pName );
            for ( uint32 index = 0; index < state._rowCount; ++index )
            {
                const sw::editor::PropertyValueRow& row = state._listRow[index];
                const bool                          bTopValueRow = row._depth == 0 && row._type != sw::editor::PropertyRowType::Category;
                if ( bTopValueRow && row._propName == name )
                    return &row;
            }
            return nullptr;
        }
    };
} // namespace

/**
 * @brief [PropertyGridViewModelTest] 값 행은 멤버 값의 사본을 들고, 명령은 행 번호로 쓴다 — 숫자는 허용 범위(`Max`)로 잘리고 대상에 한 번 알린다
 */
SW_TEST_CASE( PropertyGridViewModelTest, RowsCarryValueCopiesAndCommandsWriteByRowID )
{
    using Internal = PropertyGridViewModelTestInternal;
    sw::CameraRenderOutput output{}; // 씬 밖 대상(환경설정 · 문서와 같은 길)

    uint32                               editCount = 0;
    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = &output;
    target._pType     = sw::TypeRegistryTestAccess::findType<sw::CameraRenderOutput>( sw::editor::PropertyGridViewModel::getTypeRegistry() );
    SW_REQUIRE_NOT_NULL( target._pType );
    target._onEdited = SW_DELEGATE_LAMBDA( sw::Delegate<void( const sw::PropertyInfo& )>, [&editCount]( const sw::PropertyInfo& )
    { ++editCount; } );
    SW_REQUIRE_TRUE( model.beginTarget( target ) );

    sw::editor::PropertyGridGatherParams params{};
    params._window._bSkipOffscreen = SW_FALSE;
    sw::editor::PropertyGridViewState state;
    model.gather( params, state );
    const sw::editor::PropertyValueRow* pRow = Internal::findRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_type == sw::editor::PropertyRowType::Builtin );
    SW_EXPECT_TRUE( pRow->_widget == sw::editor::PropertyGridValueWidget::Number );
    SW_REQUIRE_NOT_NULL( pRow->_value.getPointer<uint32>() );
    SW_EXPECT_EQUAL( 256u, *pRow->_value.getPointer<uint32>() );

    // `Max = 8192` — 직접 친 값이 범위 밖이면 모델이 자른다.
    model.setRowNumber( pRow->_rowID, 100000.0 );
    SW_EXPECT_EQUAL( 1u, editCount );
    SW_EXPECT_EQUAL( 8192u, output._renderTextureWidth );
    model.gather( params, state );
    pRow = Internal::findRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_EQUAL( 8192u, *pRow->_value.getPointer<uint32>() );

    // 체크박스 사본을 고쳐 돌려준다.
    const sw::editor::PropertyValueRow* pShadows = Internal::findRow( state, "_bShadows" );
    SW_REQUIRE_NOT_NULL( pShadows );
    SW_REQUIRE_NOT_NULL( pShadows->_value.getPointer<bool>() );
    SW_EXPECT_TRUE( *pShadows->_value.getPointer<bool>() );
    model.setRowValue( pShadows->_rowID, sw::TaskValue{ false } );
    SW_EXPECT_EQUAL( 2u, editCount );
    SW_EXPECT_FALSE( output._bShadows );
    model.gather( params, state );
    pShadows = Internal::findRow( state, "_bShadows" );
    SW_REQUIRE_NOT_NULL( pShadows );
    SW_EXPECT_FALSE( *pShadows->_value.getPointer<bool>() );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 주인이 쓰기를 감싸면(`_applyEdit`) 그리드는 그 안에서 쓴다 — 주인은 쓰기 앞의 값을 보고, 주인이 쓰지 않으면 값도 알림도 없다
 */
SW_TEST_CASE( PropertyGridViewModelTest, OwnerWrapsTheWriteAndSeesTheValueBefore )
{
    using Internal = PropertyGridViewModelTestInternal;
    sw::CameraRenderOutput output{};

    uint32                               editCount   = 0;
    uint32                               widthBefore = 0;
    bool                                 bAllow      = true;
    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = &output;
    target._pType     = sw::TypeRegistryTestAccess::findType<sw::CameraRenderOutput>( sw::editor::PropertyGridViewModel::getTypeRegistry() );
    SW_REQUIRE_NOT_NULL( target._pType );
    target._onEdited  = SW_DELEGATE_LAMBDA( sw::Delegate<void( const sw::PropertyInfo& )>, [&editCount]( const sw::PropertyInfo& )
     { ++editCount; } );
    target._applyEdit = SW_DELEGATE_LAMBDA( sw::editor::EditorPropertyGridTarget::ApplyEditDelegate,
                                            [&output, &widthBefore, &bAllow]( const sw::PropertyInfo&, const sw::Delegate<bool()>& apply )
    {
        widthBefore = output._renderTextureWidth; // 언리얼 PreEditChange 자리 — 아직 쓰지 않았다
        return bAllow && apply();
    } );
    SW_REQUIRE_TRUE( model.beginTarget( target ) );

    sw::editor::PropertyGridGatherParams params{};
    params._window._bSkipOffscreen = SW_FALSE;
    sw::editor::PropertyGridViewState state;
    model.gather( params, state );
    const sw::editor::PropertyValueRow* pRow = Internal::findRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pRow );
    model.setRowNumber( pRow->_rowID, 512.0 );
    SW_EXPECT_EQUAL( 256u, widthBefore );
    SW_EXPECT_EQUAL( 512u, output._renderTextureWidth );
    SW_EXPECT_EQUAL( 1u, editCount );

    bAllow = false; // 주인이 거절했다
    model.setRowNumber( pRow->_rowID, 1024.0 );
    SW_EXPECT_EQUAL( 512u, output._renderTextureWidth );
    SW_EXPECT_EQUAL( 1u, editCount );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 보이는 영역 밖의 행은 값을 채우지 않고 높이만 낸다 — 그 행 번호로 부른 명령은 아무것도 쓰지 않는다
 */
SW_TEST_CASE( PropertyGridViewModelTest, OffscreenRowsCarryHeightOnly )
{
    using Internal = PropertyGridViewModelTestInternal;
    sw::CameraRenderOutput output{}; // 씬 밖 대상(환경설정 · 문서와 같은 길)

    uint32                               editCount = 0;
    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = &output;
    target._pType     = sw::TypeRegistryTestAccess::findType<sw::CameraRenderOutput>( sw::editor::PropertyGridViewModel::getTypeRegistry() );
    SW_REQUIRE_NOT_NULL( target._pType );
    target._onEdited = SW_DELEGATE_LAMBDA( sw::Delegate<void( const sw::PropertyInfo& )>, [&editCount]( const sw::PropertyInfo& )
    { ++editCount; } );
    SW_REQUIRE_TRUE( model.beginTarget( target ) );

    // 그리드는 0 에서 시작하고 보이는 영역은 한참 아래다 — 어떤 행도 닿지 않는다.
    sw::editor::PropertyGridGatherParams params{};
    params._window._originY      = 0.0f;
    params._window._clipMinY     = 100000.0f;
    params._window._clipMaxY     = 100100.0f;
    params._window._rowHeight    = 20.0f;
    params._window._headerHeight = 20.0f;
    sw::editor::PropertyGridViewState state;
    model.gather( params, state );
    SW_EXPECT_EQUAL( 0u, state._filledCount );
    const sw::editor::PropertyValueRow* pRow = Internal::findRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_type == sw::editor::PropertyRowType::Skipped );
    SW_EXPECT_NEAR( 20.0f, pRow->_height, 0.001f );
    SW_EXPECT_FALSE( pRow->_value.hasValue() );

    model.setRowNumber( pRow->_rowID, 1.0 );
    SW_EXPECT_EQUAL( 0u, editCount );
    SW_EXPECT_EQUAL( 256u, output._renderTextureWidth );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 붙여넣기 형식 검사 — 그 칸 타입으로 읽히는 글만 붙일 수 있고(R13), 읽히지 않는 글을 붙이면 값 · 알림이 그대로다
 */
SW_TEST_CASE( PropertyGridViewModelTest, PasteTextIsCheckedAgainstTheFieldType )
{
    using Internal = PropertyGridViewModelTestInternal;
    sw::CameraRenderOutput output{};

    uint32                               editCount = 0;
    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = &output;
    target._pType     = sw::TypeRegistryTestAccess::findType<sw::CameraRenderOutput>( sw::editor::PropertyGridViewModel::getTypeRegistry() );
    SW_REQUIRE_NOT_NULL( target._pType );
    target._onEdited = SW_DELEGATE_LAMBDA( sw::Delegate<void( const sw::PropertyInfo& )>, [&editCount]( const sw::PropertyInfo& )
    { ++editCount; } );
    SW_REQUIRE_TRUE( model.beginTarget( target ) );

    sw::editor::PropertyGridGatherParams params{};
    params._window._bSkipOffscreen = SW_FALSE;
    sw::editor::PropertyGridViewState state;
    model.gather( params, state );
    const sw::editor::PropertyValueRow* pWidth   = Internal::findRow( state, "_renderTextureWidth" );
    const sw::editor::PropertyValueRow* pShadows = Internal::findRow( state, "_bShadows" );
    SW_REQUIRE_NOT_NULL( pWidth );
    SW_REQUIRE_NOT_NULL( pShadows );

    // 수 칸: 수 글만, 빈 글은 붙이지 않는다.
    SW_EXPECT_TRUE( model.canPasteText( pWidth->_rowID, "512" ) );
    SW_EXPECT_FALSE( model.canPasteText( pWidth->_rowID, "abc" ) );
    SW_EXPECT_FALSE( model.canPasteText( pWidth->_rowID, "" ) );
    // 체크 칸: true · false 만.
    SW_EXPECT_TRUE( model.canPasteText( pShadows->_rowID, "false" ) );
    SW_EXPECT_FALSE( model.canPasteText( pShadows->_rowID, "maybe" ) );
    // 검사는 값을 바꾸지 않는다.
    SW_EXPECT_EQUAL( 256u, output._renderTextureWidth );
    SW_EXPECT_EQUAL( 0u, editCount );

    // 검사를 지나지 않은 글을 적용 길에 넣어도 값 · 알림은 그대로다(적용이 한 번 더 거른다).
    SW_EXPECT_LOG( "EditorPropertyGrid.CouldNotApplied" );
    model.setPropertyText( pWidth->_rowID, "abc", "Paste Value" );
    SW_EXPECT_EQUAL( 256u, output._renderTextureWidth );
    SW_EXPECT_EQUAL( 0u, editCount );

    // 읽히는 글은 한 번 쓰고 한 번 알린다(Copy → Paste 한 길).
    model.setPropertyText( pWidth->_rowID, "512", "Paste Value" );
    SW_EXPECT_EQUAL( 512u, output._renderTextureWidth );
    SW_EXPECT_EQUAL( 1u, editCount );
    model.gather( params, state );
    pWidth = Internal::findRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pWidth );
    SW_EXPECT_TRUE( model.formatPropertyText( pWidth->_rowID ) == "512" );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 열거형 행은 선택지를 싣지 않고, 콤보를 열 때 모으는 선택지는 선언 순서의 값이다
 */
SW_TEST_CASE( PropertyGridViewModelTest, EnumChoicesAreCollectedOnDemandInDeclarationOrder )
{
    using Internal = PropertyGridViewModelTestInternal;
    sw::CameraRenderOutput output{};

    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = &output;
    target._pType     = sw::TypeRegistryTestAccess::findType<sw::CameraRenderOutput>( sw::editor::PropertyGridViewModel::getTypeRegistry() );
    SW_REQUIRE_NOT_NULL( target._pType );
    SW_REQUIRE_TRUE( model.beginTarget( target ) );

    sw::editor::PropertyGridGatherParams params{};
    params._window._bSkipOffscreen = SW_FALSE;
    sw::editor::PropertyGridViewState state;
    model.gather( params, state );
    const sw::editor::PropertyValueRow* pRow = Internal::findRow( state, "_target" );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_type == sw::editor::PropertyRowType::Enum );

    sw::vector<sw::editor::PropertyEnumChoice> listChoice;
    model.collectEnumChoices( pRow->_typeName, listChoice );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listChoice.size() );
    SW_EXPECT_TRUE( listChoice[0]._value == static_cast<int64>( sw::CameraOutputTarget::MainView ) );
    SW_EXPECT_TRUE( listChoice[1]._value == static_cast<int64>( sw::CameraOutputTarget::ScreenRect ) );
    SW_EXPECT_TRUE( listChoice[2]._value == static_cast<int64>( sw::CameraOutputTarget::RenderTexture ) );

    model.collectEnumChoices( sw::hashed_string( "NoSuchEnum" ), listChoice );
    SW_EXPECT_TRUE( listChoice.empty() );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 이름 콤보의 목록 — 표에 없는 지금 값은 맨 끝에 한 번 남고, 표의 값 · 빈 값은 더하지 않으며, 모르는 출처는 false 와 빈 목록이다
 */
SW_TEST_CASE( PropertyGridViewModelTest, NameChoicesKeepTheUnlistedCurrentValue )
{
    using Model = sw::editor::PropertyGridViewModel;
    const sw::hashed_string source( "CollisionProfile" );

    sw::vector<sw::hashed_string> listName;
    SW_REQUIRE_TRUE( Model::collectNameChoices( source, sw::hashed_string{}, listName ) );
    const size_t tableCount = listName.size();
    SW_REQUIRE_TRUE( tableCount > 0 );

    const sw::hashed_string listed = listName.front();
    SW_REQUIRE_TRUE( Model::collectNameChoices( source, listed, listName ) );
    SW_EXPECT_EQUAL( tableCount, listName.size() );

    const sw::hashed_string removed( "RemovedProfile" );
    SW_REQUIRE_TRUE( Model::collectNameChoices( source, removed, listName ) );
    SW_REQUIRE_EQUAL( tableCount + 1, listName.size() );
    SW_EXPECT_TRUE( listName.back() == removed );

    SW_EXPECT_LOG( "Reflection.UnknownNameSource" ); // 출처마다 한 번만 남으므로 다른 테스트와 겹치지 않는 이름을 쓴다
    SW_EXPECT_FALSE( Model::collectNameChoices( sw::hashed_string( "NoSuchGridNameSource" ), removed, listName ) );
    SW_EXPECT_TRUE( listName.empty() );
}

/**
 * @brief [PropertyGridViewModelTest] 핸들 콤보의 경고 색을 정하는 상태 — 무효는 Empty, 사라진 대상은 Missing, 타입이 다르면 WrongType 이다
 */
SW_TEST_CASE( PropertyGridViewModelTest, HandleStateSelectsTheComboWarning )
{
    using Choice = sw::editor::PropertyGridComponentChoice;
    using State  = sw::editor::PropertyGridHandleState;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Owner" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::TagComponent* pTag = pObject->addComponent<sw::TagComponent>();
    SW_REQUIRE_NOT_NULL( pTag );
    const sw::TypeInfo* pTagType = pTag->getTypeInfo();
    SW_REQUIRE_NOT_NULL( pTagType );
    const sw::ComponentHandle handle = pTag->getHandle();

    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *pTagType, sw::ComponentHandle{} ) == State::Empty );
    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *pTagType, handle ) == State::Valid );
    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *sw::CameraComponent::StaticType(), handle ) == State::WrongType );
    const sw::ComponentHandle gone = sw::ComponentHandle::makeOwned( handle.objectID(), handle.getComponentID() + 1000 );
    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *pTagType, gone ) == State::Missing );
}

SW_TEST_FILE_END()
