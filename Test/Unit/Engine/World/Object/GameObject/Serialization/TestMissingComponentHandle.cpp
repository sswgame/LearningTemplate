// ObjectStateSerializerTest — 모르는 타입(MissingComponent)을 가리키는 컴포넌트 핸들이 로드 · 저장 왕복에서 사라지지 않는다(nogpu).
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/MissingComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/Serialization/HandleTargetTestComponent.h"

SW_TEST_FILE_BEGIN( TestMissingComponentHandle )

using namespace sw;

namespace
{
    /** @brief 대상과 그것을 가리키는 핸들을 가진 오브젝트를 만듭니다. */
    GameObject* createHolderObject( GameObjectManager& manager )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "Holder" ) );
        if ( pObject == nullptr )
            return nullptr;
        HandleTargetTestComponent* pTarget = pObject->addComponent<HandleTargetTestComponent>();
        HandleHolderTestComponent* pHolder = pObject->addComponent<HandleHolderTestComponent>();
        if ( pTarget == nullptr || pHolder == nullptr )
            return nullptr;
        pHolder->_target = TComponentHandle<HandleTargetTestComponent>{ pTarget };
        return pObject;
    }

    /** @brief 바이너리의 다형 원소 이름(`[길이][이름]`)만 같은 길이의 다른 이름으로 바꿉니다. 본문 안의 같은 글은 건드리지 않는다. */
    void replaceElementName( vector<uint8>& inoutBytes, string_view from, string_view to )
    {
        vector<uint8> pattern;
        ByteOrderCodec::appendUint32( pattern, static_cast<uint32>( from.size() ) );
        pattern.insert( pattern.end(), reinterpret_cast<const uint8*>( from.data() ), reinterpret_cast<const uint8*>( from.data() ) + from.size() );
        for ( size_t offset = 0; offset + pattern.size() <= inoutBytes.size(); ++offset )
        {
            if ( Memory::compare( inoutBytes.data() + offset, pattern.data(), pattern.size() ) != 0 )
                continue;
            Memory::copy( inoutBytes.data() + offset + sizeof( uint32 ), to.data(), to.size() );
        }
    }
} // namespace

/**
 * @brief [ObjectStateSerializerTest] XML: 저장 → 대상 타입 없이 로드 → 다시 저장해도 핸들 글이 그대로이고, 타입이 돌아오면 다시 그 컴포넌트를 찾는다
 * @details 예전에는 키로 대상을 찾지 못하면 핸들을 비워(`ComponentHandle{}`) 다음 저장이 `0:0` 을 적었다 — 모듈이 안 뜬 채 에디터가 저장하면 참조가 사라졌다.
 */
SW_TEST_CASE( ObjectStateSerializerTest, HandleToMissingComponentSurvivesSaveRoundTrip )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.ComponentUnknownTypeKept" );
    SW_EXPECT_LOG( "Object.HandleKeptForMissingComponent" );
    GameObjectManager manager;
    GameObject*       pObject = createHolderObject( manager );
    SW_REQUIRE_NOT_NULL( pObject );

    ObjectSaveParams fileParams{ SerializePurpose::Authoring };
    fileParams._bOmitExternalParent   = SW_TRUE; // 파일 형태(`{저장 id, 키}`)로 적는다
    const expected<string> savedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( savedState.has_value() );
    const string                             saved = *savedState;
    StringBuilder<constant::buffer::kMax128> keyBuilder;
    keyBuilder.appendFormat( "0:%#", ComponentStableKey::makeKey( pObject->getComponent<HandleTargetTestComponent>() ) );
    const string key = keyBuilder.toString();
    SW_REQUIRE_TRUE( saved.find( key ) != string::npos );

    // 대상 타입을 모르는 것으로 만든다(모듈이 안 뜬 것과 같다) — 원소 태그 이름만 바꾸고 핸들 글은 그대로 둔다.
    const string                             typeName = HandleTargetTestComponent::StaticType()->_name.c_str();
    StringBuilder<constant::buffer::kMax128> typeOpen;
    typeOpen.appendFormat( "<%#", typeName );
    StringBuilder<constant::buffer::kMax128> typeClose;
    typeClose.appendFormat( "</%#>", typeName );
    StringBuilder<constant::buffer::kMax128> goneOpen;
    goneOpen.appendFormat( "<%#Gone", typeName );
    StringBuilder<constant::buffer::kMax128> goneClose;
    goneClose.appendFormat( "</%#Gone>", typeName );
    const string gone = StringUtil::replace( StringUtil::replace( saved, typeOpen.view(), goneOpen.view() ), typeClose.view(), goneClose.view() );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, gone, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    SW_REQUIRE_NOT_NULL( pObject->getComponent<MissingComponent>() );
    HandleHolderTestComponent* pHolder = pObject->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    SW_EXPECT_TRUE( pHolder->_target.isValid() );                   // 비우지 않았다
    SW_EXPECT_NULL( manager.resolveComponent( pHolder->_target ) ); // 다만 찾으면 아무것도 아니다(다른 타입을 가리키지 않는다)

    const expected<string> resavedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( resavedState.has_value() );
    const string resaved = *resavedState;
    SW_EXPECT_TRUE( resaved.find( key ) != string::npos );
    SW_EXPECT_TRUE( resaved.find( goneOpen.c_str() ) != string::npos );

    // 타입이 돌아오면 다시 저장한 글이 원래 컴포넌트를 찾는다.
    const string restored = StringUtil::replace( StringUtil::replace( resaved, goneOpen.view(), typeOpen.view() ), goneClose.view(), typeClose.view() );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, restored, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    pHolder = pObject->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    const HandleTargetTestComponent* pTarget = manager.resolveComponent( pHolder->_target );
    SW_EXPECT_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget == pObject->getComponent<HandleTargetTestComponent>() );
}

/**
 * @brief [ObjectStateSerializerTest] 바이너리(세이브): 같은 왕복에서 핸들의 키 해시가 그대로이고, 타입이 돌아오면 다시 그 컴포넌트를 찾는다
 */
SW_TEST_CASE( ObjectStateSerializerTest, HandleToMissingComponentSurvivesBinarySaveRoundTrip )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.ComponentUnknownTypeKept" );
    SW_EXPECT_LOG( "Object.HandleKeptForMissingComponent" );
    GameObjectManager manager;
    GameObject*       pObject = createHolderObject( manager );
    SW_REQUIRE_NOT_NULL( pObject );

    const ObjectSaveParams saveParams{ SerializePurpose::SaveGame }; // 세이브는 늘 파일 형태다
    vector<uint8>          saved;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pObject, saved, saveParams ) );

    // 같은 길이의 다른 이름으로 바꿔 대상 타입을 모르게 한다.
    const string typeName = HandleTargetTestComponent::StaticType()->_name.c_str();
    string       goneName = typeName;
    goneName[0]           = 'X';
    replaceElementName( saved, typeName, goneName );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, saved.data(), saved.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) != 0 );
    SW_REQUIRE_NOT_NULL( pObject->getComponent<MissingComponent>() );
    HandleHolderTestComponent* pHolder = pObject->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    SW_EXPECT_TRUE( pHolder->_target.isValid() );
    SW_EXPECT_NULL( manager.resolveComponent( pHolder->_target ) );

    vector<uint8> resaved;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pObject, resaved, saveParams ) );
    replaceElementName( resaved, goneName, typeName );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, resaved.data(), resaved.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) != 0 );
    pHolder = pObject->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    const HandleTargetTestComponent* pTarget = manager.resolveComponent( pHolder->_target );
    SW_EXPECT_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget == pObject->getComponent<HandleTargetTestComponent>() );
}

/**
 * @brief [ObjectStateSerializerTest] 파일에 적힌 핸들은 대상의 고정 지역 id(`_localID`)를 따른다 — 같은 이름의 형제를 앞에 끼워도 같은 컴포넌트를 찾는다(감사 A-2)
 * @details 예전 키 `이름#n` 은 순번이라, 앞에 같은 타입을 끼우면 쌓인 세이브 · 씬의 핸들이 경고 없이 끼운 컴포넌트로 갔다.
 */
SW_TEST_CASE( ObjectStateSerializerTest, SavedHandleSurvivesSiblingInsertion )
{
    GameObjectManager manager;
    GameObject*       pObject = createHolderObject( manager );
    SW_REQUIRE_NOT_NULL( pObject );
    ObjectSaveParams fileParams{ SerializePurpose::Authoring };
    fileParams._bOmitExternalParent   = SW_TRUE;
    const expected<string> savedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( savedState.has_value() );
    const string saved = *savedState;

    // 같은 타입의 컴포넌트를 맨 앞에 끼운다(디자이너가 나중에 더했다 — 지역 id 는 아직 없다).
    const string                             typeName = HandleTargetTestComponent::StaticType()->_name.c_str();
    StringBuilder<constant::buffer::kMax128> typeOpen;
    typeOpen.appendFormat( "<%#", typeName );
    const size_t first = saved.find( typeOpen.c_str() );
    SW_REQUIRE_TRUE( first != string::npos );
    StringBuilder<constant::buffer::kMax128> emptyElement;
    emptyElement.appendFormat( "<%#/>", typeName );
    string inserted = saved;
    inserted.insert( first, emptyElement.c_str(), emptyElement.size() );

    GameObject* pLoaded = manager.createGameObject( hashed_string( "Loaded" ) );
    SW_REQUIRE_NOT_NULL( pLoaded );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pLoaded, inserted, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    vector<HandleTargetTestComponent*> listTarget;
    for ( Component* pComp : pLoaded->getComponents() )
    {
        if ( pComp != nullptr && pComp->getTypeInfo() == HandleTargetTestComponent::StaticType() )
            listTarget.push_back( static_cast<HandleTargetTestComponent*>( pComp ) );
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listTarget.size() );
    const HandleHolderTestComponent* pHolder = pLoaded->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    SW_EXPECT_TRUE( manager.resolveComponent( pHolder->_target ) == listTarget[1] ); // 끼운 것이 아니라 원래 대상
    SW_EXPECT_TRUE( ComponentStableKey::getLocalID( listTarget[0] ) != ComponentStableKey::getLocalID( listTarget[1] ) );
}

/**
 * @brief [ObjectStateSerializerTest] 대상의 지역 id(`_localID`)가 파일에서 바뀌어도 핸들은 지워지지 않고, id 를 되돌리면 다시 그 컴포넌트를 찾는다
 * @details 예전에는 대상 오브젝트에 모르는 타입의 자리가 없으면 핸들을 비워 다음 저장이 `0:0` 을 적었다 — 손 · 병합으로 id 하나가 바뀐 파일을 한 번 저장하면
 *          id 를 되돌려도 참조가 돌아오지 않았다.
 */
SW_TEST_CASE( ObjectStateSerializerTest, HandleSurvivesAChangedTargetLocalID )
{
    SW_EXPECT_LOG( "Object.HandleTargetGone" );
    GameObjectManager manager;
    GameObject*       pObject = createHolderObject( manager );
    SW_REQUIRE_NOT_NULL( pObject );
    ObjectSaveParams fileParams{ SerializePurpose::Authoring };
    fileParams._bOmitExternalParent   = SW_TRUE;
    const expected<string> savedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( savedState.has_value() );

    // 대상의 id 만 다른 값으로 바꾼다(핸들 글은 옛 키 그대로다).
    const uint64 targetID  = pObject->getComponent<HandleTargetTestComponent>()->getStoredLocalID();
    const uint64 changedID = targetID + 1;
    SW_REQUIRE_TRUE( targetID != 0 );
    SW_REQUIRE_TRUE( changedID != 0 && changedID != pObject->getComponent<HandleHolderTestComponent>()->getStoredLocalID() );
    StringBuilder<constant::buffer::kMax128> savedAttribute;
    savedAttribute.appendFormat( "_localID=\"%#\"", targetID );
    StringBuilder<constant::buffer::kMax128> changedAttribute;
    changedAttribute.appendFormat( "_localID=\"%#\"", changedID );
    SW_REQUIRE_TRUE( savedState->find( savedAttribute.c_str() ) != string::npos );
    const string changed = StringUtil::replace( *savedState, savedAttribute.view(), changedAttribute.view() );

    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, changed, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    HandleHolderTestComponent* pHolder = pObject->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    SW_EXPECT_TRUE( pHolder->_target.isValid() );                   // 비우지 않았다
    SW_EXPECT_NULL( manager.resolveComponent( pHolder->_target ) ); // 다만 찾으면 아무것도 아니다(id 가 바뀐 컴포넌트를 대신 가리키지 않는다)

    const expected<string> resavedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( resavedState.has_value() );
    // 저장이 참조를 지우지 않고, 키 해시의 숫자가 아니라 읽은 키 글(`#<16진>`) 그대로 적는다.
    StringBuilder<constant::buffer::kMax128> keptHandle;
    keptHandle.appendFormat( "_target=\"0:%#\"", ComponentStableKey::formatKey( targetID ) );
    SW_EXPECT_TRUE( resavedState->find( keptHandle.c_str() ) != string::npos );

    // id 를 되돌리면 다시 저장한 글의 핸들이 원래 컴포넌트를 찾는다.
    const string restored = StringUtil::replace( *resavedState, changedAttribute.view(), savedAttribute.view() );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, restored, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    pHolder = pObject->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pHolder );
    const HandleTargetTestComponent* pTarget = manager.resolveComponent( pHolder->_target );
    SW_EXPECT_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget == pObject->getComponent<HandleTargetTestComponent>() );
}

/**
 * @brief [ObjectStateSerializerTest] 한 오브젝트의 컴포넌트 둘에 같은 지역 id(`_localID`)가 적힌 상태는 읽지 않는다
 * @details 예전에는 조용히 읽혔고 키(`#<16진>`)로 찾으면 앞의 것만 나왔다 — 컴포넌트 줄을 복사해 붙이거나 병합이 겹친 파일에서 부착 · 덮어쓰기 · 핸들이 뒤의 것을 가리키지 못했다.
 */
SW_TEST_CASE( ObjectStateSerializerTest, DuplicateComponentLocalIDIsRefused )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.DuplicateComponentLocalID" );
    SW_EXPECT_LOG( "ObjectStateSerializer.StateSourceNotRead" ); // 파일에서 온 상태라 파일 이름도 적는다
    GameObjectManager manager;
    GameObject*       pObject = createHolderObject( manager );
    SW_REQUIRE_NOT_NULL( pObject );
    ObjectSaveParams fileParams{ SerializePurpose::Authoring };
    fileParams._bOmitExternalParent   = SW_TRUE;
    const expected<string> savedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( savedState.has_value() );

    // 대상 컴포넌트의 원소(값이 속성뿐이라 `<… />` 한 토막이다)를 id 째 한 번 더 넣는다.
    const string                             typeName = HandleTargetTestComponent::StaticType()->_name.c_str();
    StringBuilder<constant::buffer::kMax128> typeOpen;
    typeOpen.appendFormat( "<%# ", typeName );
    const size_t first = savedState->find( typeOpen.c_str() );
    SW_REQUIRE_TRUE( first != string::npos );
    const size_t last = savedState->find( "/>", first );
    SW_REQUIRE_TRUE( last != string::npos );
    const string_view element = string_view( *savedState ).substr( first, last + 2 - first );
    SW_REQUIRE_TRUE( element.find( "_localID=" ) != string_view::npos );
    string duplicated = *savedState;
    duplicated.insert( first, element.data(), element.size() );

    GameObject* pLoaded = manager.createGameObject( hashed_string( "Loaded" ) );
    SW_REQUIRE_NOT_NULL( pLoaded );
    ObjectLoadContext fileContext{ SerializePurpose::Authoring };
    fileContext._sourceName = "duplicated.scene.xml";
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pLoaded, duplicated, SerializeFormat::XML, fileContext ) );
    SW_EXPECT_TRUE( pLoaded->getComponents().empty() ); // 겹친 채 살아 있는 컴포넌트를 남기지 않는다

    // 같은 글에서 겹친 원소만 빼면 읽힌다 — 거절한 까닭이 겹친 id 하나다.
    SW_EXPECT_TRUE( ObjectStateSerializer::load( pLoaded, *savedState, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
}

/**
 * @brief [ObjectStateSerializerTest] 풀지 못한 핸들의 키 글이 바이너리(세이브)를 지나 다른 실행에서도 남는다 — 그 뒤의 글 저장이 해시의 숫자가 아니라 `#<16진>` 을 적는다
 * @details 다른 `GameObjectManager` 가 다른 실행이다(키 글 기억은 매니저마다 따로다). 변이: 바이너리가 지역 id 를 싣지 않으면 `_target="0:<숫자>"` 가 되어 대상이 돌아와도 파일을 읽는 사람 · 린트가 키를 알 수 없다.
 */
SW_TEST_CASE( ObjectStateSerializerTest, UnresolvedHandleKeyTextSurvivesBinary )
{
    SW_EXPECT_LOG( "Object.HandleTargetGone" );
    GameObjectManager manager;
    GameObject*       pObject = createHolderObject( manager );
    SW_REQUIRE_NOT_NULL( pObject );
    ObjectSaveParams fileParams{ SerializePurpose::Authoring };
    fileParams._bOmitExternalParent   = SW_TRUE;
    const expected<string> savedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( savedState.has_value() );
    const uint64                             targetID = pObject->getComponent<HandleTargetTestComponent>()->getStoredLocalID();
    StringBuilder<constant::buffer::kMax128> savedAttribute;
    savedAttribute.appendFormat( "_localID=\"%#\"", targetID );
    StringBuilder<constant::buffer::kMax128> changedAttribute;
    changedAttribute.appendFormat( "_localID=\"%#\"", targetID + 1 );
    const string changed = StringUtil::replace( *savedState, savedAttribute.view(), changedAttribute.view() );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, changed, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ObjectStateSerializer::save( pObject, bytes, ObjectSaveParams{ SerializePurpose::SaveGame } ) );
    GameObjectManager otherManager;
    GameObject*       pOther = otherManager.createGameObject( hashed_string( "Holder" ) );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pOther, bytes.data(), bytes.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) != 0 );
    const expected<string> resavedState = ObjectStateSerializer::save( pOther, SerializeFormat::XML, fileParams );
    SW_REQUIRE_TRUE( resavedState.has_value() );
    StringBuilder<constant::buffer::kMax128> keptHandle;
    keptHandle.appendFormat( "_target=\"0:%#\"", ComponentStableKey::formatKey( targetID ) );
    SW_EXPECT_TRUE( resavedState->find( keptHandle.c_str() ) != string::npos );
}

/** @brief [ObjectStateSerializerTest] 로드를 실패시키지 않는 상태 오류(모르는 타입 · 옛 순번 부착 키)도 어느 파일의 것인지 적는다 */
SW_TEST_CASE( ObjectStateSerializerTest, NonFatalStateLogsNameTheFile )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.ComponentUnknownTypeKept" );
    SW_EXPECT_LOG( "ObjectStateSerializer.AttachKeyNotKeyed" );
    constexpr const utf8* kSourceName = "broken.scene.xml";
    mutex                 lineMutex;
    vector<string>        listLine;
    Subscription          subscription = Logger::registerGlobalListener( SW_DELEGATE_LAMBDA( LogWrittenDelegate, [&lineMutex, &listLine]( const LogEntry& entry )
    {
        if ( StringUtil::contains( entry._message, "(source: " ) == false )
            return;
        scoped_lock<mutex> lock{ lineMutex };
        listLine.push_back( entry._message );
    } ) );

    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Broken" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    ObjectLoadContext context{ SerializePurpose::Authoring };
    context._sourceName = kSourceName;
    SW_EXPECT_TRUE( ObjectStateSerializer::load( pObject,
                                                 "<GameObject _schemaVersion=\"0\" _name=\"Broken\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /><SceneComponent _localID=\"2\" _attachComponent=\"SceneComponent#0\" />"
                                                 "<GoneTypeComponent _localID=\"3\" /></_listComponent></GameObject>",
                                                 SerializeFormat::XML, context ) );
    subscription.reset();

    scoped_lock<mutex> lock{ lineMutex };
    SW_EXPECT_EQUAL( size_t{ 2 }, listLine.size() );
    for ( const string& line : listLine )
    {
        SW_EXPECT_TRUE_MSG( StringUtil::contains( line, kSourceName ), line.c_str() );
    }
}

SW_TEST_FILE_END()
