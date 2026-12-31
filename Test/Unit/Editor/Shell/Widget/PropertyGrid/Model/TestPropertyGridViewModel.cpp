#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Cook/DataCatalogKeyTable.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridCatalogKeyJob.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridComponentChoice.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridFavorites.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"

SW_TEST_FILE_BEGIN( TestPropertyGridViewModel )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 이름이 @p pName 인 깊이 0 프로퍼티 행(화면 밖 행 포함)입니다. 없으면 nullptr 입니다. */
    const sw::editor::PropertyValueRow* findPropertyValueRow( const sw::editor::PropertyGridViewState& state, const utf8* pName )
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
    sw::CameraComponent* pCamera = pObject->addComponent<sw::CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget target{};
    target._pInstance = pCamera;
    target._pType     = pCamera->getTypeInfo();
    SW_REQUIRE_TRUE( model.beginTarget( target ) );
    SW_EXPECT_TRUE( model.getType() == pCamera->getTypeInfo() );
    SW_EXPECT_FALSE( model.isMultiEdit() );

    sw::editor::PropertyGridFavorites favorites{ sw::editor::PropertyGridFavorites::kPropertyFileName };
    model.setFavorites( &favorites );
    sw::editor::PropertyGridGatherParams params{};
    params._window._bSkipOffscreen = SW_FALSE;
    sw::editor::PropertyGridViewState state;
    model.gather( params, state );
    const sw::editor::PropertyValueRow* pRow = findPropertyValueRow( state, "_priority" );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_bFavoriteTarget == SW_FALSE );
    sw::MutableObjectAddress instance{ nullptr };
    const sw::PropertyInfo*  pProp = nullptr;
    SW_REQUIRE_TRUE( model.tryGetRowValue( pRow->_rowID, instance, pProp ) );
    SW_EXPECT_TRUE( instance.get() == static_cast<void*>( pCamera ) );

    // 씬 밖 대상은 고를 씬이 없다 — 활성 씬으로 넓히지 않는다.
    sw::editor::PropertyGridHandleState handleState{};
    const auto                          described = model.describeComponentHandle( pCamera->getTypeInfo()->_fullyQualifiedName, pCamera->getHandle(), handleState );
    SW_REQUIRE_TRUE( described.has_value() == false );
    SW_EXPECT_EQUAL( sw::string( "(no scene: cannot pick a component)" ), described.error() );

    model.endTarget();
    SW_EXPECT_TRUE( model.getType() == nullptr );
}

/**
 * @brief [PropertyGridViewModelTest] 인스턴스나 타입이 빈 씬 밖 대상, 찾을 수 없는 씬 대상은 묶이지 않는다 — 매달린 포인터 대신 그리지 않는다
 */
SW_TEST_CASE( PropertyGridViewModelTest, MissingTargetDoesNotBind )
{
    sw::editor::PropertyGridViewModel    model;
    sw::editor::EditorPropertyGridTarget empty{};
    SW_EXPECT_FALSE( model.beginTarget( empty ) );
    SW_EXPECT_TRUE( model.getType() == nullptr );

    // 어떤 씬에도 없는 id — 미리보기 범위는 겨눈 미리보기가 없으면 씬이 없다.
    const sw::editor::EditorPropertyGridTarget gone = sw::editor::EditorPropertyGridTarget::makeSceneTarget( sw::editor::EditorPropertyGridScope::FocusedPreview, 0xFFFFFFFF0ull, 0 );
    SW_EXPECT_FALSE( model.beginTarget( gone ) );
    SW_EXPECT_TRUE( model.getType() == nullptr );
    SW_EXPECT_TRUE( sw::editor::PropertyGridViewModel::findGameObject( sw::editor::EditorPropertyGridScope::None, 1 ) == nullptr );
}

/**
 * @brief [PropertyGridViewModelTest] 값 행은 멤버 값의 사본을 들고, 명령은 행 번호로 쓴다 — 숫자는 허용 범위(`Max`)로 잘리고 대상에 한 번 알린다
 */
SW_TEST_CASE( PropertyGridViewModelTest, RowsCarryValueCopiesAndCommandsWriteByRowID )
{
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
    const sw::editor::PropertyValueRow* pRow = findPropertyValueRow( state, "_renderTextureWidth" );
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
    pRow = findPropertyValueRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_EQUAL( 8192u, *pRow->_value.getPointer<uint32>() );

    // 체크박스 사본을 고쳐 돌려준다.
    const sw::editor::PropertyValueRow* pShadows = findPropertyValueRow( state, "_bShadows" );
    SW_REQUIRE_NOT_NULL( pShadows );
    SW_REQUIRE_NOT_NULL( pShadows->_value.getPointer<bool>() );
    SW_EXPECT_TRUE( *pShadows->_value.getPointer<bool>() );
    model.setRowValue( pShadows->_rowID, sw::TaskValue{ false } );
    SW_EXPECT_EQUAL( 2u, editCount );
    SW_EXPECT_FALSE( output._bShadows );
    model.gather( params, state );
    pShadows = findPropertyValueRow( state, "_bShadows" );
    SW_REQUIRE_NOT_NULL( pShadows );
    SW_EXPECT_FALSE( *pShadows->_value.getPointer<bool>() );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 주인이 쓰기를 감싸면(`_applyEdit`) 그리드는 그 안에서 쓴다 — 주인은 쓰기 앞의 값을 보고, 주인이 쓰지 않으면 값도 알림도 없다
 */
SW_TEST_CASE( PropertyGridViewModelTest, OwnerWrapsTheWriteAndSeesTheValueBefore )
{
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
    const sw::editor::PropertyValueRow* pRow = findPropertyValueRow( state, "_renderTextureWidth" );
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
    const sw::editor::PropertyValueRow* pRow = findPropertyValueRow( state, "_renderTextureWidth" );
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
    const sw::editor::PropertyValueRow* pWidth   = findPropertyValueRow( state, "_renderTextureWidth" );
    const sw::editor::PropertyValueRow* pShadows = findPropertyValueRow( state, "_bShadows" );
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
    pWidth = findPropertyValueRow( state, "_renderTextureWidth" );
    SW_REQUIRE_NOT_NULL( pWidth );
    SW_EXPECT_TRUE( model.formatPropertyText( pWidth->_rowID ) == "512" );
    model.endTarget();
}

/**
 * @brief [PropertyGridViewModelTest] 열거형 행은 선택지를 싣지 않고, 콤보를 열 때 모으는 선택지는 선언 순서의 값이다
 */
SW_TEST_CASE( PropertyGridViewModelTest, EnumChoicesAreCollectedOnDemandInDeclarationOrder )
{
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
    const sw::editor::PropertyValueRow* pRow = findPropertyValueRow( state, "_target" );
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
    sw::SignificanceSourceComponent* pSource = pObject->addComponent<sw::SignificanceSourceComponent>();
    SW_REQUIRE_NOT_NULL( pSource );
    const sw::TypeInfo* pSourceType = pSource->getTypeInfo();
    SW_REQUIRE_NOT_NULL( pSourceType );
    const sw::ComponentHandle handle = pSource->getHandle();

    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *pSourceType, sw::ComponentHandle{} ) == State::Empty );
    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *pSourceType, handle ) == State::Valid );
    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *sw::CameraComponent::StaticType(), handle ) == State::WrongType );
    const sw::ComponentHandle gone = sw::ComponentHandle::makeOwned( handle.objectID(), handle.getComponentID() + 1000 );
    SW_EXPECT_TRUE( Choice::computeHandleState( manager, *pSourceType, gone ) == State::Missing );
}

/**
 * @brief [PropertyGridViewModelTest] 다중 선택에서 구조체 필드 · 벡터 축 하나를 고치면 나머지 대상은 그 값 자리만 바뀌고, 편집 하나가 되돌리기 한 단계다.
 *        결함이면 첫 대상의 깊이 0 프로퍼티 전체(벡터는 값 전체)가 나머지를 덮는다
 */
SW_TEST_CASE( PropertyGridViewModelTest, MultiEditWritesOnlyTheEditedValueSpot )
{
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "PropertyGridMultiEdit", []( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem& selection, sw::CommandStack& stack )
    {
        sw::editor::EditorFocusUtil::setFocusedSelection( &selection ); // 선택이 사라지면 메인으로 돌아간다

        sw::GameObject* pFirstObject = manager.createGameObject( sw::hashed_string( "First" ) );
        sw::GameObject* pOtherObject = manager.createGameObject( sw::hashed_string( "Other" ) );
        SW_REQUIRE_NOT_NULL( pFirstObject );
        SW_REQUIRE_NOT_NULL( pOtherObject );
        sw::CameraComponent* pFirst = pFirstObject->addComponent<sw::CameraComponent>();
        sw::CameraComponent* pOther = pOtherObject->addComponent<sw::CameraComponent>();
        SW_REQUIRE_NOT_NULL( pFirst );
        SW_REQUIRE_NOT_NULL( pOther );
        sw::CameraRenderOutput output  = pOther->getRenderOutput();
        output._renderTextureHeight    = 512;
        output._bShadows               = false;
        output._screenRect._y          = 0.25f;
        pOther->setRenderOutput( output );

        sw::editor::EditorPropertyGridTarget target =
            sw::editor::EditorPropertyGridTarget::makeSceneTarget( sw::editor::EditorPropertyGridScope::FocusedPreview, pFirstObject->getObjectID(), pFirst->getComponentID() );
        target._collectEditTargets = SW_DELEGATE_LAMBDA( sw::Delegate<void( sw::vector<sw::Component*>& )>, [pFirst, pOther]( sw::vector<sw::Component*>& outList )
        {
            outList.push_back( pFirst );
            outList.push_back( pOther );
        } );

        sw::editor::PropertyGridViewModel model;
        SW_REQUIRE_TRUE( model.beginTarget( target ) );
        sw::editor::PropertyGridGatherParams params{};
        params._window._bSkipOffscreen = SW_FALSE;
        sw::editor::PropertyGridViewState state;
        model.gather( params, state );
        const sw::editor::PropertyValueRow* pOutputRow = findPropertyValueRow( state, "_renderOutput" );
        SW_REQUIRE_NOT_NULL( pOutputRow );
        model.setRowExpanded( pOutputRow->_rowID, true );

        const auto findFieldRow = [&state]( const utf8* pName ) -> const sw::editor::PropertyValueRow*
        {
            const sw::hashed_string name( pName );
            for ( uint32 index = 0; index < state._rowCount; ++index )
            {
                if ( state._listRow[index]._depth > 0 && state._listRow[index]._propName == name )
                    return &state._listRow[index];
            }
            return nullptr;
        };
        sw::editor::EditorCommandSubsystem& command = sw::editor::EditorSubsystem::getInEditorScope<sw::editor::EditorCommandSubsystem>();

        model.gather( params, state );
        const sw::editor::PropertyValueRow* pWidthRow = findFieldRow( "_renderTextureWidth" );
        SW_REQUIRE_NOT_NULL( pWidthRow );
        model.setRowNumber( pWidthRow->_rowID, 1024.0 );
        model.endFrame();
        command.runRequestedSceneCommands();

        model.gather( params, state );
        const sw::editor::PropertyValueRow* pRectRow = findFieldRow( "_screenRect" );
        SW_REQUIRE_NOT_NULL( pRectRow );
        SW_REQUIRE_NOT_NULL( pRectRow->_value.getPointer<sw::float4>() );
        sw::float4 rect = *pRectRow->_value.getPointer<sw::float4>();
        rect._x         = 0.5f;
        model.setRowValue( pRectRow->_rowID, sw::TaskValue{ rect } );
        model.endFrame();
        command.runRequestedSceneCommands();

        SW_EXPECT_EQUAL( 1024u, pFirst->getRenderOutput()._renderTextureWidth );
        SW_EXPECT_EQUAL( 1024u, pOther->getRenderOutput()._renderTextureWidth );
        SW_EXPECT_EQUAL( 512u, pOther->getRenderOutput()._renderTextureHeight );
        SW_EXPECT_FALSE( pOther->getRenderOutput()._bShadows );
        SW_EXPECT_NEAR( 0.5f, pOther->getRenderOutput()._screenRect._x, 1.0e-5f );
        SW_EXPECT_NEAR( 0.25f, pOther->getRenderOutput()._screenRect._y, 1.0e-5f );

        SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() ); // 편집 하나가 선택 전체의 한 단계
        SW_REQUIRE_TRUE( stack.undo() );
        SW_REQUIRE_TRUE( stack.undo() );
        SW_EXPECT_EQUAL( 256u, pFirst->getRenderOutput()._renderTextureWidth );
        SW_EXPECT_EQUAL( 256u, pOther->getRenderOutput()._renderTextureWidth );
        SW_EXPECT_EQUAL( 512u, pOther->getRenderOutput()._renderTextureHeight );
        SW_EXPECT_NEAR( 0.0f, pOther->getRenderOutput()._screenRect._x, 1.0e-5f );
        model.endTarget();
    } );
}

/**
 * @brief [PropertyGridViewModelTest] 개발 구성 칸(`PROPERTY( NoSave )` · `PROPERTY( CustomSave )` 단독)은 접힌 "Dev State" 머리 아래에 읽기 전용 글로 나온다
 * @details 접혀 있으면 값을 걷지 않고, 바뀐 것만 보기에는 없다. 변이: 개발 구성 칸을 모으지 않으면 손으로 싣는 값이 인스펙터에서 사라진다.
 */
SW_TEST_CASE( PropertyGridViewModelTest, DevStateShowsPropertiesOutsideTheMergedList )
{
    test::EditorTestWorkspace::runWithPreviewSelection( "PropertyGridDevState", []( GameObjectManager& manager, EditorSelectionSubsystem& selection, CommandStack& )
    {
        EditorFocusUtil::setFocusedSelection( &selection );
        GameObject* const pObject = manager.createGameObject( hashed_string( "Viewer" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        CameraComponent* const pCamera = pObject->addComponent<CameraComponent>();
        SW_REQUIRE_NOT_NULL( pCamera );
        PropertyGridViewModel model;
        SW_REQUIRE_TRUE( model.beginTarget( EditorPropertyGridTarget::makeSceneTarget( EditorPropertyGridScope::FocusedPreview, pObject->getObjectID(), pCamera->getComponentID() ) ) );

        PropertyGridGatherParams params{};
        params._window._bSkipOffscreen = SW_FALSE;
        PropertyGridViewState state;
        model.gather( params, state );
        SW_EXPECT_TRUE( findPropertyValueRow( state, "_cutSequence" ) == nullptr ); // 처음에는 접혀 있다

        params._openAllRequest = OpenAllRequest::ExpandAll;
        model.gather( params, state );
        const PropertyValueRow* const pRow = findPropertyValueRow( state, "_cutSequence" );
        SW_REQUIRE_NOT_NULL( pRow );
        SW_EXPECT_TRUE( pRow->_type == PropertyRowType::Unreadable );
        SW_EXPECT_TRUE( pRow->_bReadOnly == SW_TRUE );
        SW_EXPECT_EQUAL( string( "0" ), pRow->_valueText );

        params._bModifiedOnly = SW_TRUE;
        model.gather( params, state );
        SW_EXPECT_TRUE( findPropertyValueRow( state, "_cutSequence" ) == nullptr );
        model.endTarget();
    } );
}

// 결함: 카탈로그 키 콤보가 그리는 중에 데이터 XML 을 모두 읽었다 — 읽기는 워커 본문이고 게임 스레드는 결과만 꺼낸다.
SW_TEST_CASE( PropertyGridViewModelTest, CatalogKeysAreReadByTheWorkerJob )
{
    const DataCatalogKeyTarget* pTarget = DataCatalogKeyTable::makeBuilt().findKeyTarget( "ItemDef" );
    SW_REQUIRE_NOT_NULL( pTarget );
    PropertyGridCatalogKeyJob job;
    job.start<&PropertyGridCatalogKeyInput::collect>( "TestCatalogKeys", PropertyGridCatalogKeyInput{ EditorAssetScanInput::capture(), AssetPaths::getScratchFolderPath(), pTarget } );
    vector<string> listID;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&job, &listID]()
    { return job.take( listID ) == AsyncLoadState::Ready; } ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listID, string{ "salvage_scrap" } ) );
}

SW_TEST_FILE_END()
